#include "raylib.h"
#include "./spettro.h"
#include "./audio.h"
#include "./immagine.h"
#include "./video.h"
#include "./render.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_IMAGE_FEATURES 2048

static AudioSpectrum ConvertBandeToSpectrum(BandeAudio bande) {
    AudioSpectrum spec;
    spec.raw[0] = bande.bassi;
    spec.raw[1] = bande.bassi * 0.85f + bande.medi * 0.15f;
    spec.raw[2] = bande.medi * 0.90f;
    spec.raw[3] = bande.medi * 0.65f + bande.alti * 0.35f;
    spec.raw[4] = bande.alti * 0.90f;
    spec.raw[5] = bande.alti;

    float maxVal = bande.bassi;
    if (bande.medi > maxVal) { maxVal = bande.medi; }
    if (bande.alti > maxVal) { maxVal = bande.alti; }
    if (bande.picco > maxVal) { maxVal = bande.picco; }
    spec.overall = maxVal;

    return spec;
}

static bool HasImageExtension(const char *path) {
    bool isImg = false;
    if (path != NULL) {
        isImg = IsFileExtension(path, ".png")  ||
                IsFileExtension(path, ".jpg")  ||
                IsFileExtension(path, ".jpeg") ||
                IsFileExtension(path, ".bmp")  ||
                IsFileExtension(path, ".tga")  ||
                IsFileExtension(path, ".webp");
    }
    return isImg;
}

static bool HasVideoExtension(const char *path) {
    bool isVid = false;
    if (path != NULL) {
        isVid = IsFileExtension(path, ".mp4")  ||
                IsFileExtension(path, ".mkv")  ||
                IsFileExtension(path, ".mov")  ||
                IsFileExtension(path, ".avi")  ||
                IsFileExtension(path, ".webm") ||
                IsFileExtension(path, ".m4v")  ||
                IsFileExtension(path, ".gif");
    }
    return isVid;
}

static bool IsBandHighlightedForInput(GlitchInputMode inputMode, int bandIndex) {
    bool active = true;
    if (inputMode == GLITCH_INPUT_LOW) {
        active = (bandIndex == 0 || bandIndex == 1);
    } else if (inputMode == GLITCH_INPUT_HIGH) {
        active = (bandIndex == 4 || bandIndex == 5);
    }
    return active;
}

static void DrawSpectrumAndThresholdHUD(
    AudioSpectrum spec,
    float threshold,
    bool showGui,
    bool hasImage,
    bool showPointers,
    bool bypassGlitch,
    GlitchTargetMode targetMode,
    GlitchInputMode inputMode,
    const char *statusMsg,
    float statusTimer
) {
    if (showGui) {
        int sw = GetScreenWidth();
        int sh = GetScreenHeight();

        const char *modeLabel = GetGlitchTargetModeLabel(targetMode);
        const char *inputLabel = GetGlitchInputModeLabel(inputMode);

        if (video_is_active()) {
            const char *pauseState = video_is_paused() ? "PAUSA" : "PLAY";
            DrawText(
                TextFormat(
                    "Sorgente: %s [%s] | [M] Target: %s | [B] Freq: %s | [N] Impronta (tieni) | [V] Cam  [C] Cambia Cam  [SPAZIO] Pausa  [X] Stop  [F] Fullscreen  [H] HUD  [P] Punti  [G] Glitch  [R] Reset",
                    video_get_active_label(),
                    pauseState,
                    modeLabel,
                    inputLabel
                ),
                16,
                11,
                11,
                Fade(WHITE, 0.72f)
            );
        } else if (!hasImage) {
            DrawText(
                TextFormat(
                    "Trascina IMMAGINE o VIDEO (.mp4/.mkv/.mov) | [M] Target: %s | [B] Freq: %s | [N] Impronta (tieni) | [V] Webcam  [A] Audio: %s  [F] Fullscreen  [H] HUD  [P] Punti  [G] Glitch  [R] Reset",
                    modeLabel,
                    inputLabel,
                    audio_get_active_label()
                ),
                16,
                11,
                11,
                Fade(WHITE, 0.65f)
            );
        } else {
            DrawText(
                TextFormat(
                    "Sorgente: Immagine | [M] Target: %s | [B] Freq: %s | [N] Impronta (tieni) | [V] Webcam  [A] Audio  [F] Fullscreen  [H] HUD  [P] Punti (%s)  [G] Glitch (%s)  [R] Reset",
                    modeLabel,
                    inputLabel,
                    showPointers ? "ON" : "OFF",
                    bypassGlitch ? "OFF" : "ON"
                ),
                16,
                11,
                11,
                Fade(WHITE, 0.60f)
            );
        }

        if (statusTimer > 0.0f && statusMsg != NULL && statusMsg[0] != '\0') {
            float alpha = (statusTimer > 1.0f) ? 1.0f : statusTimer;
            int msgW = MeasureText(statusMsg, 12);
            DrawRectangle(sw / 2 - msgW / 2 - 10, 34, msgW + 20, 22, Fade(BLACK, 0.78f * alpha));
            DrawRectangleLines(sw / 2 - msgW / 2 - 10, 34, msgW + 20, 22, Fade(WHITE, 0.45f * alpha));
            DrawText(statusMsg, sw / 2 - msgW / 2, 39, 12, Fade(WHITE, 0.95f * alpha));
        }

        int panelW = 156;
        int panelH = 100;
        int panelX = sw - panelW - 14;
        int panelY = sh - panelH - 14;

        DrawRectangle(panelX, panelY, panelW, panelH, Fade(BLACK, 0.78f));
        DrawRectangleLines(panelX, panelY, panelW, panelH, Fade(WHITE, 0.30f));

        DrawText(TextFormat("SOGLIA %.2f", threshold), panelX + 8, panelY + 6, 10, Fade(WHITE, 0.85f));
        DrawText(TextFormat("TGT: %s", modeLabel), panelX + 8, panelY + 18, 10, Fade(WHITE, 0.92f));
        DrawText(TextFormat("INP: %s", inputLabel), panelX + 8, panelY + 30, 10, Fade(WHITE, 0.92f));

        int plotX = panelX + 8;
        int plotY = panelY + 44;
        int plotW = panelW - 16;
        int plotH = 44;

        int barGap = 4;
        int barW = (plotW - (NUM_FREQ_BANDS - 1) * barGap) / NUM_FREQ_BANDS;

        for (int b = 0; b < NUM_FREQ_BANDS; b++) {
            float rawVal = spec.raw[b];
            if (rawVal < 0.0f) { rawVal = 0.0f; }
            if (rawVal > 1.0f) { rawVal = 1.0f; }

            bool bandOn = IsBandHighlightedForInput(inputMode, b);
            int bx = plotX + b * (barW + barGap);
            int filledH = (int)(rawVal * (float)plotH);

            DrawRectangle(bx, plotY, barW, plotH, Fade(WHITE, bandOn ? 0.09f : 0.03f));
            if (filledH > 0) {
                float alpha = 0.20f;
                if (bandOn) {
                    alpha = (rawVal >= threshold) ? 0.95f : 0.50f;
                }
                DrawRectangle(bx, plotY + plotH - filledH, barW, filledH, Fade(WHITE, alpha));
            }
        }

        int threshY = plotY + plotH - (int)(threshold * (float)plotH);
        DrawLine(plotX - 2, threshY, plotX + plotW + 2, threshY, WHITE);
        DrawRectangle(plotX - 4, threshY - 2, 3, 5, WHITE);
        DrawRectangle(plotX + plotW + 2, threshY - 2, 3, 5, WHITE);
    }
}

int main(void) {
    const int initWidth = 1280;
    const int initHeight = 720;

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
    InitWindow(initWidth, initHeight, "Audio Reactive Image & Video Glitch Visualizer");
    SetTargetFPS(60);

    bool audioReady = audio_init();
    BandeAudio bandeAudio;
    spettro_init(&bandeAudio);
    float audioSamples[AUDIO_WINDOW_SIZE] = { 0 };

    video_init();

    ImageFeatureMap featureMap;
    memset(&featureMap, 0, sizeof(featureMap));

    RenderState renderState = InitTelemetryVisualizer(initWidth, initHeight);

    float volumeThreshold = 0.25f;
    float imageVisibility = 0.0f;
    bool showGui = true;
    char statusMessage[160] = "";
    float statusTimer = 0.0f;
    bool prevGhostHeld = false;

    while (!WindowShouldClose()) {
        float dt = GetFrameTime();
        if (dt <= 0.0f || dt > 0.1f) {
            dt = 0.0166f;
        }

        if (statusTimer > 0.0f) {
            statusTimer -= dt;
            if (statusTimer < 0.0f) {
                statusTimer = 0.0f;
            }
        }

        bool altEnter = (IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT)) && IsKeyPressed(KEY_ENTER);
        if (IsKeyPressed(KEY_F) || IsKeyPressed(KEY_F11) || altEnter) {
            ToggleBorderlessWindowed();
            renderState.width = GetScreenWidth();
            renderState.height = GetScreenHeight();
        }

        if (IsWindowResized()) {
            renderState.width = GetScreenWidth();
            renderState.height = GetScreenHeight();
        }

        if (IsKeyPressed(KEY_H)) {
            showGui = !showGui;
            renderState.guiVisible = showGui;
        }
        if (IsKeyPressed(KEY_P)) {
            ToggleTelemetryPointers();
        }
        if (IsKeyPressed(KEY_G)) {
            ToggleGlitchEffectBypass();
        }

        bool ghostHeld = IsKeyDown(KEY_N) && renderState.hasImageTexture && !IsGlitchEffectBypassed();
        if (ghostHeld) {
            SetGhostHoldActive(&renderState, true, 0.90f);
            if (!prevGhostHeld) {
                snprintf(statusMessage, sizeof(statusMessage), "Impronta attiva (tieni N)");
                statusTimer = 1.0f;
            }
        } else if (prevGhostHeld) {
            SetGhostHoldActive(&renderState, false, 0.0f);
        }
        prevGhostHeld = ghostHeld;

        if (IsKeyPressed(KEY_M)) {
            CycleGlitchTargetMode(&renderState);
            snprintf(
                statusMessage,
                sizeof(statusMessage),
                "Modalita' target: %s",
                GetGlitchTargetModeLabel(GetGlitchTargetMode(&renderState))
            );
            statusTimer = 2.0f;
        }
        if (IsKeyPressed(KEY_B)) {
            CycleGlitchInputMode(&renderState);
            snprintf(
                statusMessage,
                sizeof(statusMessage),
                "Frequenze attive: %s",
                GetGlitchInputModeLabel(GetGlitchInputMode(&renderState))
            );
            statusTimer = 2.0f;
        }
        if (IsKeyPressed(KEY_A)) {
            if (audio_cycle_device_in_current_mode()) {
                audioReady = true;
                snprintf(statusMessage, sizeof(statusMessage), "Audio: %s", audio_get_active_label());
            } else if (audio_cycle_source_mode()) {
                audioReady = true;
                snprintf(statusMessage, sizeof(statusMessage), "Sorgente audio: %s", audio_get_active_label());
            } else {
                snprintf(statusMessage, sizeof(statusMessage), "Nessun altro dispositivo audio");
            }
            statusTimer = 2.5f;
        }
        if (IsKeyPressed(KEY_R)) {
            ResetVisualizerAndImage(&renderState);
        }

        if (IsKeyPressed(KEY_V)) {
            if (video_get_mode() == VIDEO_SOURCE_CAMERA) {
                video_stop();
                snprintf(statusMessage, sizeof(statusMessage), "Webcam disattivata");
                statusTimer = 2.5f;
            } else {
                if (video_start_camera(0)) {
                    UnloadImageFeatureMap(&featureMap);
                    imageVisibility = 1.0f;
                    snprintf(statusMessage, sizeof(statusMessage), "Webcam avviata: %s", video_get_active_label());
                    statusTimer = 3.0f;
                } else {
                    snprintf(statusMessage, sizeof(statusMessage), "Nessuna webcam rilevata o ffmpeg assente");
                    statusTimer = 3.5f;
                }
            }
        }

        if (IsKeyPressed(KEY_C) && video_get_mode() == VIDEO_SOURCE_CAMERA) {
            if (video_cycle_camera()) {
                snprintf(statusMessage, sizeof(statusMessage), "Cambiata camera: %s", video_get_active_label());
                statusTimer = 2.5f;
            }
        }

        if (IsKeyPressed(KEY_SPACE) && video_get_mode() == VIDEO_SOURCE_FILE) {
            video_toggle_pause();
        }

        if (IsKeyPressed(KEY_X) && video_is_active()) {
            video_stop();
            snprintf(statusMessage, sizeof(statusMessage), "Riproduzione video interrotta");
            statusTimer = 2.5f;
        }

        if (IsKeyDown(KEY_UP)) {
            volumeThreshold += 0.45f * dt;
            if (volumeThreshold > 0.95f) {
                volumeThreshold = 0.95f;
            }
        }
        if (IsKeyDown(KEY_DOWN)) {
            volumeThreshold -= 0.45f * dt;
            if (volumeThreshold < 0.02f) {
                volumeThreshold = 0.02f;
            }
        }

        float wheelMove = GetMouseWheelMove();
        if (fabsf(wheelMove) > 0.01f) {
            volumeThreshold += wheelMove * 0.03f;
            if (volumeThreshold < 0.02f) { volumeThreshold = 0.02f; }
            if (volumeThreshold > 0.95f) { volumeThreshold = 0.95f; }
        }

        if (IsFileDropped()) {
            FilePathList droppedFiles = LoadDroppedFiles();
            bool loadedSomething = false;

            for (unsigned int i = 0; i < droppedFiles.count && !loadedSomething; i++) {
                const char *path = droppedFiles.paths[i];
                if (HasVideoExtension(path)) {
                    if (video_open_file(path)) {
                        UnloadImageFeatureMap(&featureMap);
                        imageVisibility = 1.0f;
                        snprintf(statusMessage, sizeof(statusMessage), "Video caricato: %s", GetFileName(path));
                        statusTimer = 3.0f;
                        loadedSomething = true;
                    } else {
                        snprintf(statusMessage, sizeof(statusMessage), "Errore apertura video (verifica ffmpeg nel PATH)");
                        statusTimer = 4.0f;
                    }
                } else if (HasImageExtension(path)) {
                    video_stop();
                    UnloadImageFeatureMap(&featureMap);
                    featureMap = LoadImageFeatureMap(path, MAX_IMAGE_FEATURES);
                    LoadBaseImageTexture(&renderState, path);
                    imageVisibility = 1.0f;
                    snprintf(statusMessage, sizeof(statusMessage), "Immagine caricata: %s", GetFileName(path));
                    statusTimer = 2.5f;
                    loadedSomething = true;
                }
            }
            UnloadDroppedFiles(droppedFiles);
        }

        if (video_is_active()) {
            Color *videoPixels = NULL;
            int vw = 0;
            int vh = 0;
            if (video_fetch_frame(&videoPixels, &vw, &vh, dt)) {
                UpdateBaseVideoFrame(&renderState, videoPixels, vw, vh);
            }
            imageVisibility = 1.0f;
        }

        AudioSpectrum spectrum = { 0 };
        if (audioReady) {
            audio_get_latest_samples(audioSamples, AUDIO_WINDOW_SIZE);
            spettro_analizza(audioSamples, AUDIO_WINDOW_SIZE, &bandeAudio);
            spectrum = ConvertBandeToSpectrum(bandeAudio);
        }

        if (renderState.hasImageTexture && !video_is_active()) {
            float targetVis = 0.25f + spectrum.overall * 0.75f;
            if (targetVis > 1.0f) {
                targetVis = 1.0f;
            }
            if (targetVis > imageVisibility) {
                imageVisibility += (targetVis - imageVisibility) * 0.22f;
            } else {
                imageVisibility += (targetVis - imageVisibility) * 0.06f;
            }
        }

        UpdateTelemetryVisualizer(
            &renderState,
            &featureMap,
            spectrum,
            volumeThreshold,
            dt
        );

        BeginDrawing();
        ClearBackground(BLACK);

        DrawTelemetryVisualizer(&renderState, &featureMap, imageVisibility);
        DrawSpectrumAndThresholdHUD(
            spectrum,
            volumeThreshold,
            showGui,
            renderState.hasImageTexture,
            AreTelemetryPointersVisible(),
            IsGlitchEffectBypassed(),
            GetGlitchTargetMode(&renderState),
            GetGlitchInputMode(&renderState),
            statusMessage,
            statusTimer
        );

        EndDrawing();
    }

    video_close();
    UnloadTelemetryVisualizer(&renderState);
    UnloadImageFeatureMap(&featureMap);
    if (audioReady) {
        audio_close();
    }
    CloseWindow();

    return 0;
}