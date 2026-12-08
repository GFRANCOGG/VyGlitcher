#include "audio.h"
#include <stdatomic.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_WAV
#define MA_NO_MP3
#define MA_NO_FLAC
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-parameter"

#define MA_API static
#define MINIAUDIO_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"

#define ma_atomic_global_lock myvisual_ma_atomic_global_lock
#define MA_API static
#define MINIAUDIO_IMPLEMENTATION
#include "external/miniaudio.h"
#undef ma_atomic_global_lock

#pragma GCC diagnostic pop
#include "external/miniaudio.h"

#pragma GCC diagnostic pop

#define RING_BUFFER_SIZE 16384
#define RING_MASK        (RING_BUFFER_SIZE - 1)

typedef struct {
    char name[256];
    int raw_index;
    bool is_loopback;
} AudioDeviceEntry;

static ma_context g_context;
static ma_device g_device;
static bool g_context_initialized = false;
static bool g_device_initialized = false;

static float g_ring_buffer[RING_BUFFER_SIZE];
static atomic_size_t g_write_pos = 0;

static AudioDeviceEntry g_devices[AUDIO_MAX_DEVICES];
static int g_device_count = 0;
static int g_selected_device = -1;
static AudioSourceMode g_source_mode = AUDIO_SOURCE_SYSTEM_APP;
static char g_active_label[256] = "Sistema / App (Default)";

static void to_lower_copy(const char *src, char *dst, size_t max_len)
{
    size_t i = 0;
    while (src[i] != '\0' && i + 1 < max_len) {
        dst[i] = (char)tolower((unsigned char)src[i]);
        i++;
    }
    dst[i] = '\0';
}

static bool name_looks_like_loopback(const char *name)
{
    char low[256];
    to_lower_copy(name, low, sizeof(low));
    return (strstr(low, "monitor") != NULL) ||
           (strstr(low, "loopback") != NULL) ||
           (strstr(low, "stereo mix") != NULL) ||
           (strstr(low, "missaggio stereo") != NULL) ||
           (strstr(low, "what u hear") != NULL);
}

static void audio_data_callback(ma_device *pDevice, void *pOutput, const void *pInput, ma_uint32 frameCount)
{
    (void)pOutput;

    if (pInput != NULL && pDevice != NULL) {
        const float *samples = (const float *)pInput;
        ma_uint32 channels = pDevice->capture.channels;
        if (channels == 0) {
            channels = 1;
        }

        size_t pos = atomic_load_explicit(&g_write_pos, memory_order_relaxed);

        for (ma_uint32 i = 0; i < frameCount; i++) {
            float mono = 0.0f;
            for (ma_uint32 c = 0; c < channels; c++) {
                mono += samples[i * channels + c];
            }
            mono /= (float)channels;

            g_ring_buffer[pos & RING_MASK] = mono;
            pos++;
        }

        atomic_store_explicit(&g_write_pos, pos, memory_order_release);
    }
}

static void stop_active_device(void)
{
    if (g_device_initialized) {
        ma_device_uninit(&g_device);
        g_device_initialized = false;
    }
}

void audio_refresh_devices(void)
{
    if (!g_context_initialized) {
        return;
    }

    g_device_count = 0;

    ma_device_info *pPlaybackInfos = NULL;
    ma_uint32 playbackCount = 0;
    ma_device_info *pCaptureInfos = NULL;
    ma_uint32 captureCount = 0;

    if (ma_context_get_devices(&g_context, &pPlaybackInfos, &playbackCount, &pCaptureInfos, &captureCount) != MA_SUCCESS) {
        return;
    }

#if defined(_WIN32)
    // Uscite di sistema (cattura l'audio riprodotto dalle app su quella scheda audio)
    if (g_context.backend == ma_backend_wasapi) {
        for (ma_uint32 i = 0; i < playbackCount && g_device_count < AUDIO_MAX_DEVICES; i++) {
            int slot = g_device_count;
            snprintf(g_devices[slot].name, sizeof(g_devices[slot].name), "[Sistema/App] %.230s", pPlaybackInfos[i].name);
            g_devices[slot].raw_index = (int)i;
            g_devices[slot].is_loopback = true;
            g_device_count++;
        }
    }
#endif

    // Ingressi fisici (microfoni, line-in, ingressi scheda audio)
    for (ma_uint32 i = 0; i < captureCount && g_device_count < AUDIO_MAX_DEVICES; i++) {
        int slot = g_device_count;
        bool isLoop = name_looks_like_loopback(pCaptureInfos[i].name);
        if (isLoop) {
            snprintf(g_devices[slot].name, sizeof(g_devices[slot].name), "[Sistema/App] %.230s", pCaptureInfos[i].name);
        } else {
            snprintf(g_devices[slot].name, sizeof(g_devices[slot].name), "[Mic/In] %.235s", pCaptureInfos[i].name);
        }
        g_devices[slot].raw_index = (int)i;
        g_devices[slot].is_loopback = isLoop;
        g_device_count++;
    }
}

bool audio_select_source(AudioSourceMode mode, int device_index)
{
    if (!g_context_initialized) {
        if (ma_context_init(NULL, 0, NULL, &g_context) != MA_SUCCESS) {
            return false;
        }
        g_context_initialized = true;
    }

    stop_active_device();
    memset(g_ring_buffer, 0, sizeof(g_ring_buffer));
    atomic_store(&g_write_pos, 0);

    g_source_mode = mode;

    if (mode == AUDIO_SOURCE_FILE) {
        g_selected_device = -1;
        snprintf(g_active_label, sizeof(g_active_label), "File Audio");
        return true;
    }

    audio_refresh_devices();
    if (g_device_count <= 0) {
        g_selected_device = -1;
        snprintf(g_active_label, sizeof(g_active_label), "Nessun dispositivo");
        return false;
    }

    bool wantLoopback = (mode == AUDIO_SOURCE_SYSTEM_APP);
    int chosen = device_index;

    if (chosen < 0 || chosen >= g_device_count) {
        chosen = 0;
        for (int i = 0; i < g_device_count; i++) {
            if (g_devices[i].is_loopback == wantLoopback) {
                chosen = i;
                break;
            }
        }
    }

    ma_device_info *pPlaybackInfos = NULL;
    ma_uint32 playbackCount = 0;
    ma_device_info *pCaptureInfos = NULL;
    ma_uint32 captureCount = 0;
    ma_context_get_devices(&g_context, &pPlaybackInfos, &playbackCount, &pCaptureInfos, &captureCount);

    AudioDeviceEntry entry = g_devices[chosen];
    ma_device_config config;

#if defined(_WIN32)
    if (entry.is_loopback && g_context.backend == ma_backend_wasapi &&
        entry.raw_index >= 0 && (ma_uint32)entry.raw_index < playbackCount) {
        config = ma_device_config_init(ma_device_type_loopback);
        config.capture.pDeviceID = &pPlaybackInfos[entry.raw_index].id;
    } else
#endif
    {
        config = ma_device_config_init(ma_device_type_capture);
        if (entry.raw_index >= 0 && (ma_uint32)entry.raw_index < captureCount) {
            config.capture.pDeviceID = &pCaptureInfos[entry.raw_index].id;
        }
    }

    config.capture.format   = ma_format_f32;
    config.capture.channels = 2;
    config.sampleRate       = AUDIO_SAMPLE_RATE;
    config.dataCallback     = audio_data_callback;

    if (ma_device_init(&g_context, &config, &g_device) != MA_SUCCESS) {
        g_selected_device = -1;
        snprintf(g_active_label, sizeof(g_active_label), "Errore apertura device");
        return false;
    }

    if (ma_device_start(&g_device) != MA_SUCCESS) {
        ma_device_uninit(&g_device);
        g_selected_device = -1;
        snprintf(g_active_label, sizeof(g_active_label), "Errore avvio stream");
        return false;
    }

    g_device_initialized = true;
    g_selected_device = chosen;
    snprintf(g_active_label, sizeof(g_active_label), "%s", entry.name);
    return true;
}

bool audio_init(void)
{
    if (g_device_initialized) {
        return true;
    }
    return audio_select_source(AUDIO_SOURCE_SYSTEM_APP, -1);
}

bool audio_cycle_source_mode(void)
{
    AudioSourceMode nextMode = (AudioSourceMode)(((int)g_source_mode + 1) % 3);
    return audio_select_source(nextMode, -1);
}

bool audio_cycle_device_in_current_mode(void)
{
    if (g_source_mode == AUDIO_SOURCE_FILE || g_device_count <= 0) {
        return false;
    }

    bool wantLoopback = (g_source_mode == AUDIO_SOURCE_SYSTEM_APP);
    int start = (g_selected_device >= 0) ? g_selected_device : 0;

    for (int step = 1; step <= g_device_count; step++) {
        int cand = (start + step) % g_device_count;
        if (g_devices[cand].is_loopback == wantLoopback) {
            return audio_select_source(g_source_mode, cand);
        }
    }

    int fallbackNext = (start + 1) % g_device_count;
    return audio_select_source(g_source_mode, fallbackNext);
}

void audio_push_external_samples(const float *mono_samples, size_t sample_count)
{
    if (mono_samples == NULL || sample_count == 0) {
        return;
    }

    size_t pos = atomic_load_explicit(&g_write_pos, memory_order_relaxed);
    for (size_t i = 0; i < sample_count; i++) {
        g_ring_buffer[pos & RING_MASK] = mono_samples[i];
        pos++;
    }
    atomic_store_explicit(&g_write_pos, pos, memory_order_release);
}

void audio_get_latest_samples(float *out_buffer, size_t sample_count)
{
    if (out_buffer == NULL || sample_count == 0 || sample_count > RING_BUFFER_SIZE) {
        return;
    }

    size_t write_pos = atomic_load_explicit(&g_write_pos, memory_order_acquire);
    size_t start_pos = write_pos - sample_count;

    for (size_t i = 0; i < sample_count; i++) {
        out_buffer[i] = g_ring_buffer[(start_pos + i) & RING_MASK];
    }
}

int audio_get_device_count(void)
{
    return g_device_count;
}

const char *audio_get_device_name(int index)
{
    if (index < 0 || index >= g_device_count) {
        return "";
    }
    return g_devices[index].name;
}

bool audio_device_is_loopback(int index)
{
    if (index < 0 || index >= g_device_count) {
        return false;
    }
    return g_devices[index].is_loopback;
}

int audio_get_selected_device_index(void)
{
    return g_selected_device;
}

AudioSourceMode audio_get_source_mode(void)
{
    return g_source_mode;
}

const char *audio_get_active_label(void)
{
    return g_active_label;
}

void audio_close(void)
{
    stop_active_device();
    if (g_context_initialized) {
        ma_context_uninit(&g_context);
        g_context_initialized = false;
    }
}