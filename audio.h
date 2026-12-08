#ifndef AUDIO_H
#define AUDIO_H

#include <stdbool.h>
#include <stddef.h>

#define AUDIO_SAMPLE_RATE 48000
#define AUDIO_WINDOW_SIZE 1024
#define AUDIO_MAX_DEVICES 32

typedef enum {
    AUDIO_SOURCE_SYSTEM_APP = 0,
    AUDIO_SOURCE_MIC = 1,
    AUDIO_SOURCE_FILE = 2
} AudioSourceMode;

bool audio_init(void);
void audio_get_latest_samples(float *out_buffer, size_t sample_count);
void audio_close(void);

// Gestione dinamica sorgenti e dispositivi (Sistema/App, Microfono, File)
void audio_refresh_devices(void);
int audio_get_device_count(void);
const char *audio_get_device_name(int index);
bool audio_device_is_loopback(int index);
int audio_get_selected_device_index(void);
AudioSourceMode audio_get_source_mode(void);
const char *audio_get_active_label(void);

bool audio_select_source(AudioSourceMode mode, int device_index);
bool audio_cycle_source_mode(void);
bool audio_cycle_device_in_current_mode(void);
void audio_push_external_samples(const float *mono_samples, size_t sample_count);

#endif