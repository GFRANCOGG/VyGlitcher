#ifndef RENDER_H
#define RENDER_H

#include "raylib.h"
#include "./spettro.h"
#include "./audio.h"
#include "./immagine.h"
#include <stdbool.h>

#define NUM_FREQ_BANDS 6
#define MAX_POINTERS 16
#define MAX_IMPULSES 32
#define MAX_LIVE_CANDIDATES 2048

typedef struct {
    float raw[NUM_FREQ_BANDS];
    float overall;
} AudioSpectrum;

typedef enum {
    GLITCH_TARGET_SUBJECT = 0,
    GLITCH_TARGET_BACKGROUND = 1,
    GLITCH_TARGET_ALL = 2
} GlitchTargetMode;

typedef enum {
    GLITCH_INPUT_ALL = 0,
    GLITCH_INPUT_LOW = 1,
    GLITCH_INPUT_HIGH = 2
} GlitchInputMode;

typedef struct {
    bool active;
    bool fadingOut;
    float visibility;
    float lostBorderTimer;
    float nx;
    float ny;
    int origX;
    int origY;
    int bandIndex;
    float callFlash;
    float receiveFlash;
    float lastCalledTime;
    float lastReceivedTime;
    int chainPrev;
    int chainNext;
    int netLink;
    float chainNextFlash;
    float netLinkFlash;
} TargetPointer;

typedef struct {
    bool active;
    int fromPtr;
    int targetPtr;
    float delay;
} PendingImpulse;

typedef struct {
    int width;
    int height;
    TargetPointer pointers[MAX_POINTERS];
    PendingImpulse impulses[MAX_IMPULSES];
    int activeCount;
    float elapsedTime;
    bool guiVisible;

    GlitchTargetMode targetMode;
    GlitchInputMode inputMode;

    Texture2D imageTexture;
    Color *originalPixels;
    Color *prevKeyframePixels;
    Color *nextKeyframePixels;
    Color *workingPixels;
    Color *ghostPixels;
    float *subjectMask;
    float *elasticField;
    float *liveEdgeMap;
    float *ghostMask;
    float *prevSceneLuma;
    FeaturePoint *liveCandidates;
    int liveCandidateCount;
    bool videoFrameDirty;

    int texWidth;
    int texHeight;
    int origImageWidth;
    int origImageHeight;
    bool hasImageTexture;

    float bassPulse;
    float prevBassEnergy;
    float prevMidHighPeak;
    float midHighCommitCooldown;
    float commitFlash;
    float slowMutationCooldown;
    float edgeScanCooldown;
    int glitchPatternSeed;
    int generationIndex;

    float ghostEnergy;
    float ghostCooldown;
    int ghostShiftX;
    bool hasGhostSnapshot;
    bool ghostHoldActive;

    float globalSpawnCooldown;
    float bandSpawnCooldown[NUM_FREQ_BANDS];
    float bandCallCooldown[NUM_FREQ_BANDS];
    float prevBandRaw[NUM_FREQ_BANDS];
} RenderState;

RenderState InitTelemetryVisualizer(int width, int height);
void LoadBaseImageTexture(RenderState *state, const char *filePath);
void UpdateBaseVideoFrame(RenderState *state, const Color *framePixels, int w, int h);
void ResetVisualizerAndImage(RenderState *state);

void SetTelemetryPointersVisible(bool visible);
void ToggleTelemetryPointers(void);
bool AreTelemetryPointersVisible(void);

void SetGlitchEffectBypassed(bool bypassed);
void ToggleGlitchEffectBypass(void);
bool IsGlitchEffectBypassed(void);

void SetGhostHoldActive(RenderState *state, bool held, float intensity);
bool IsGhostHoldActive(const RenderState *state);

void SetGlitchTargetMode(RenderState *state, GlitchTargetMode mode);
void CycleGlitchTargetMode(RenderState *state);
GlitchTargetMode GetGlitchTargetMode(const RenderState *state);
const char *GetGlitchTargetModeLabel(GlitchTargetMode mode);

void SetGlitchInputMode(RenderState *state, GlitchInputMode mode);
void CycleGlitchInputMode(RenderState *state);
GlitchInputMode GetGlitchInputMode(const RenderState *state);
const char *GetGlitchInputModeLabel(GlitchInputMode mode);

void UpdateTelemetryVisualizer(
    RenderState *state,
    const ImageFeatureMap *map,
    AudioSpectrum spectrum,
    float volumeThreshold,
    float deltaTime
);
void DrawTelemetryVisualizer(
    const RenderState *state,
    const ImageFeatureMap *map,
    float imageVisibility
);
void UnloadTelemetryVisualizer(RenderState *state);

#endif