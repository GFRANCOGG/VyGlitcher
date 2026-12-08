#include "./render.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

#define BORDER_PRESENCE_RADIUS_PX 2
#define BORDER_LOST_GRACE_SECONDS 0.14f
#define ANALYSIS_MAX_DIM 320
#define TEXTURE_HARD_LIMIT 8192

static bool sShowPointers = false;
static bool sBypassGlitch = false;

void SetTelemetryPointersVisible(bool visible) {
    sShowPointers = visible;
}

void ToggleTelemetryPointers(void) {
    sShowPointers = !sShowPointers;
}

bool AreTelemetryPointersVisible(void) {
    return sShowPointers;
}

void SetGlitchEffectBypassed(bool bypassed) {
    sBypassGlitch = bypassed;
}

void ToggleGlitchEffectBypass(void) {
    sBypassGlitch = !sBypassGlitch;
}

bool IsGlitchEffectBypassed(void) {
    return sBypassGlitch;
}

bool IsGhostHoldActive(const RenderState *state) {
    bool active = false;
    if (state != NULL) {
        active = state->ghostHoldActive;
    }
    return active;
}

static float Clamp01(float v) {
    float res = v;
    if (res < 0.0f) {
        res = 0.0f;
    }
    if (res > 1.0f) {
        res = 1.0f;
    }
    return res;
}

static unsigned char ClampByte(int v) {
    unsigned char res = 0;
    if (v > 255) {
        res = 255;
    } else if (v > 0) {
        res = (unsigned char)v;
    }
    return res;
}

static bool IsBandEnabledForInputMode(GlitchInputMode mode, int bandIndex) {
    bool enabled = true;
    if (mode == GLITCH_INPUT_LOW) {
        enabled = (bandIndex == 0 || bandIndex == 1);
    } else if (mode == GLITCH_INPUT_HIGH) {
        enabled = (bandIndex == 4 || bandIndex == 5);
    }
    return enabled;
}

static float HashCell01(int a, int b, int seed) {
    unsigned int h = (unsigned int)(a * 374761393 + b * 668265263 + seed * 1442695041);
    h = (h ^ (h >> 13)) * 1274126177U;
    h = h ^ (h >> 16);
    return (float)(h & 0xFFFFU) / 65535.0f;
}

static void ComputeAnalysisDims(int fullW, int fullH, int *outAw, int *outAh) {
    int aw = (fullW > 10) ? fullW : 10;
    int ah = (fullH > 10) ? fullH : 10;
    int maxDim = (aw > ah) ? aw : ah;

    if (maxDim > ANALYSIS_MAX_DIM) {
        float aspect = (float)aw / (float)ah;
        if (aw >= ah) {
            aw = ANALYSIS_MAX_DIM;
            ah = (int)((float)ANALYSIS_MAX_DIM / aspect);
        } else {
            ah = ANALYSIS_MAX_DIM;
            aw = (int)((float)ANALYSIS_MAX_DIM * aspect);
        }
        if (aw < 24) { aw = 24; }
        if (ah < 24) { ah = 24; }
    }

    *outAw = aw;
    *outAh = ah;
}

static void DownsamplePixelsForAnalysis(
    const Color *srcPixels,
    int fullW,
    int fullH,
    Color *dstPixels,
    int aw,
    int ah
) {
    if (srcPixels != NULL && dstPixels != NULL && fullW >= 2 && fullH >= 2 && aw >= 2 && ah >= 2) {
        for (int ay = 0; ay < ah; ay++) {
            int sy = (int)(((long long)ay * (long long)(fullH - 1)) / (long long)(ah - 1));
            int srcRow = sy * fullW;
            int dstRow = ay * aw;
            for (int ax = 0; ax < aw; ax++) {
                int sx = (int)(((long long)ax * (long long)(fullW - 1)) / (long long)(aw - 1));
                dstPixels[dstRow + ax] = srcPixels[srcRow + sx];
            }
        }
    }
}

static void ComputeSceneLumaGrid(const Color *pixels, int fullW, int fullH, int aw, int ah, float *outLuma) {
    if (pixels != NULL && outLuma != NULL && fullW >= 2 && fullH >= 2 && aw >= 2 && ah >= 2) {
        for (int ay = 0; ay < ah; ay++) {
            int sy = (int)(((long long)ay * (long long)(fullH - 1)) / (long long)(ah - 1));
            int srcRow = sy * fullW;
            int dstRow = ay * aw;
            for (int ax = 0; ax < aw; ax++) {
                int sx = (int)(((long long)ax * (long long)(fullW - 1)) / (long long)(aw - 1));
                Color c = pixels[srcRow + sx];
                float luma = (0.299f * (float)c.r + 0.587f * (float)c.g + 0.114f * (float)c.b) / 255.0f;
                outLuma[dstRow + ax] = luma;
            }
        }
    }
}

static void ComputeFrameRect(
    int screenW,
    int screenH,
    bool guiVisible,
    float imgAspect,
    float *outX,
    float *outY,
    float *outW,
    float *outH
) {
    float sw = (float)screenW;
    float sh = (float)screenH;
    float topMargin = guiVisible ? 32.0f : 0.0f;
    float usableH = guiVisible ? (sh - 44.0f) : sh;
    float fillRatio = guiVisible ? 0.95f : 0.98f;

    if (usableH < 120.0f) {
        usableH = sh;
        topMargin = 0.0f;
    }

    float screenAspect = sw / usableH;
    float safeAspect = (imgAspect > 0.05f) ? imgAspect : 1.0f;

    if (safeAspect < screenAspect) {
        *outH = usableH * fillRatio;
        *outW = (*outH) * safeAspect;
    } else {
        *outW = sw * fillRatio;
        *outH = (*outW) / safeAspect;
    }

    *outX = (sw - (*outW)) * 0.5f;
    *outY = topMargin + (usableH - (*outH)) * 0.5f;
}

static float QueryLocalEdgeStrength(const RenderState *state, float nx, float ny, int radiusPx) {
    float best = 0.0f;
    if (state != NULL && state->liveEdgeMap != NULL && state->texWidth >= 10 && state->texHeight >= 10) {
        int aw = 0;
        int ah = 0;
        ComputeAnalysisDims(state->texWidth, state->texHeight, &aw, &ah);

        int cx = (int)(Clamp01(nx) * (float)(aw - 1));
        int cy = (int)(Clamp01(ny) * (float)(ah - 1));

        for (int dy = -radiusPx; dy <= radiusPx; dy++) {
            int py = cy + dy;
            if (py >= 0 && py < ah) {
                int row = py * aw;
                for (int dx = -radiusPx; dx <= radiusPx; dx++) {
                    int px = cx + dx;
                    if (px >= 0 && px < aw) {
                        float val = state->liveEdgeMap[row + px];
                        if (val > best) {
                            best = val;
                        }
                    }
                }
            }
        }
    }
    return best;
}

static float QuerySalienceAt(const RenderState *state, float nx, float ny) {
    float sal = 0.5f;
    if (state != NULL && state->subjectMask != NULL && state->texWidth >= 4 && state->texHeight >= 4) {
        int aw = 0;
        int ah = 0;
        ComputeAnalysisDims(state->texWidth, state->texHeight, &aw, &ah);

        int px = (int)(Clamp01(nx) * (float)(aw - 1));
        int py = (int)(Clamp01(ny) * (float)(ah - 1));
        sal = state->subjectMask[py * aw + px];
    }
    return sal;
}

static float EvaluateSubjectAffinityAtGridIdx(
    const float *subjectMask,
    const float *elasticField,
    const float *liveEdgeMap,
    int aIdx
) {
    float sal = (subjectMask != NULL) ? subjectMask[aIdx] : 0.0f;
    float field = (elasticField != NULL) ? elasticField[aIdx] : sal;
    float edge = (liveEdgeMap != NULL) ? liveEdgeMap[aIdx] : 0.0f;

    float coreSal = (sal > field * 0.92f) ? sal : (field * 0.92f);
    float combined = coreSal * 0.72f + edge * 0.58f;

    float res = 0.0f;
    if (combined >= 0.28f || edge >= 0.26f) {
        float norm = (combined - 0.22f) / 0.68f;
        norm = Clamp01(norm);
        res = norm * norm * (3.0f - 2.0f * norm);
    }
    return res;
}

static float EvaluateModeAffinityAtGridIdx(
    GlitchTargetMode mode,
    const float *subjectMask,
    const float *elasticField,
    const float *liveEdgeMap,
    int aIdx
) {
    float aff = 1.0f;
    if (mode != GLITCH_TARGET_ALL) {
        float subjAff = EvaluateSubjectAffinityAtGridIdx(subjectMask, elasticField, liveEdgeMap, aIdx);
        if (mode == GLITCH_TARGET_SUBJECT) {
            aff = subjAff;
        } else {
            if (subjAff > 0.32f) {
                aff = 0.0f;
            } else {
                aff = Clamp01(1.0f - (subjAff / 0.32f));
            }
        }
    }
    return aff;
}

static void RefreshLiveBorderCandidates(RenderState *state) {
    if (state != NULL && state->liveEdgeMap != NULL && state->liveCandidates != NULL) {
        int aw = 0;
        int ah = 0;
        ComputeAnalysisDims(state->texWidth, state->texHeight, &aw, &ah);

        state->liveCandidateCount = FillFeatureArrayFromEdgeGrid(
            state->liveEdgeMap,
            aw,
            ah,
            state->origImageWidth,
            state->origImageHeight,
            state->liveCandidates,
            MAX_LIVE_CANDIDATES
        );
    }
}

static bool PickSalientFocalPoint(const RenderState *state, float *outNx, float *outNy, float *outBoost) {
    bool picked = false;

    if (state != NULL) {
        if (state->targetMode == GLITCH_TARGET_ALL) {
            if (state->liveCandidates != NULL && state->liveCandidateCount > 0 && GetRandomValue(0, 99) < 55) {
                int idx = GetRandomValue(0, state->liveCandidateCount - 1);
                *outNx = state->liveCandidates[idx].nx;
                *outNy = state->liveCandidates[idx].ny;
                *outBoost = Clamp01(0.45f + state->liveCandidates[idx].borderScore * 0.55f);
            } else {
                *outNx = (float)GetRandomValue(60, 940) / 1000.0f;
                *outNy = (float)GetRandomValue(60, 940) / 1000.0f;
                *outBoost = 0.65f;
            }
            picked = true;
        } else if (state->targetMode == GLITCH_TARGET_BACKGROUND) {
            int aw = 0;
            int ah = 0;
            ComputeAnalysisDims(state->texWidth, state->texHeight, &aw, &ah);

            int bestX = -1;
            int bestY = -1;
            float bestBgScore = -1.0f;

            for (int attempt = 0; attempt < 64; attempt++) {
                int sx = GetRandomValue(6, aw - 7);
                int sy = GetRandomValue(6, ah - 7);
                int aIdx = sy * aw + sx;
                float subjAff = EvaluateSubjectAffinityAtGridIdx(state->subjectMask, state->elasticField, state->liveEdgeMap, aIdx);
                if (subjAff <= 0.12f) {
                    float bgScore = (1.0f - subjAff) + ((float)GetRandomValue(0, 200) / 1000.0f);
                    if (bgScore > bestBgScore) {
                        bestBgScore = bgScore;
                        bestX = sx;
                        bestY = sy;
                    }
                }
            }

            if (bestX >= 0 && bestY >= 0) {
                *outNx = (float)bestX / (float)(aw - 1);
                *outNy = (float)bestY / (float)(ah - 1);
                *outBoost = 0.70f;
            } else {
                *outNx = (GetRandomValue(0, 1) == 0) ? 0.12f : 0.88f;
                *outNy = (float)GetRandomValue(120, 880) / 1000.0f;
                *outBoost = 0.60f;
            }
            picked = true;
        } else {
            int activeList[MAX_POINTERS];
            float activeWeights[MAX_POINTERS];
            int activeCount = 0;
            float totalWeight = 0.0f;

            for (int i = 0; i < MAX_POINTERS; i++) {
                if (state->pointers[i].active && !state->pointers[i].fadingOut) {
                    float sal = QuerySalienceAt(state, state->pointers[i].nx, state->pointers[i].ny);
                    float edg = QueryLocalEdgeStrength(state, state->pointers[i].nx, state->pointers[i].ny, 2);
                    if (sal > 0.34f || edg > 0.36f) {
                        float act = state->pointers[i].callFlash * 1.5f + state->pointers[i].receiveFlash * 1.1f;
                        float wgt = (0.25f + act) * (0.40f + sal * 1.4f + edg * 0.8f);
                        activeList[activeCount] = i;
                        activeWeights[activeCount] = wgt;
                        totalWeight += wgt;
                        activeCount++;
                    }
                }
            }

            bool useSalientPointer = (activeCount > 0) && (GetRandomValue(0, 99) < 62);
            if (useSalientPointer && totalWeight > 0.0f) {
                float pickVal = ((float)GetRandomValue(0, 10000) / 10000.0f) * totalWeight;
                float acc = 0.0f;
                int chosenIdx = activeList[0];
                bool found = false;

                for (int k = 0; k < activeCount && !found; k++) {
                    acc += activeWeights[k];
                    if (pickVal <= acc) {
                        chosenIdx = activeList[k];
                        found = true;
                    }
                }

                float jitterX = ((float)GetRandomValue(-10, 10)) / 1000.0f;
                float jitterY = ((float)GetRandomValue(-10, 10)) / 1000.0f;
                float nx = Clamp01(state->pointers[chosenIdx].nx + jitterX);
                float ny = Clamp01(state->pointers[chosenIdx].ny + jitterY);
                float sal = QuerySalienceAt(state, nx, ny);
                float edg = QueryLocalEdgeStrength(state, nx, ny, 2);

                if (sal > 0.28f || edg > 0.30f) {
                    *outNx = nx;
                    *outNy = ny;
                    *outBoost = Clamp01(0.45f + ((sal > edg) ? sal : edg) * 0.55f);
                    picked = true;
                }
            }

            if (!picked && state->liveCandidates != NULL && state->liveCandidateCount > 0) {
                int pool = state->liveCandidateCount / 2;
                if (pool < 1) { pool = state->liveCandidateCount; }

                int bestCand = -1;
                float bestScore = 0.30f;

                for (int attempt = 0; attempt < 32; attempt++) {
                    int idx = GetRandomValue(0, pool - 1);
                    FeaturePoint fp = state->liveCandidates[idx];
                    float sal = QuerySalienceAt(state, fp.nx, fp.ny);
                    float sc = fp.borderScore * 0.60f + sal * 0.55f + ((float)GetRandomValue(0, 80) / 1000.0f);
                    if (sc > bestScore) {
                        bestScore = sc;
                        bestCand = idx;
                    }
                }

                if (bestCand >= 0) {
                    *outNx = state->liveCandidates[bestCand].nx;
                    *outNy = state->liveCandidates[bestCand].ny;
                    *outBoost = Clamp01(bestScore);
                    picked = true;
                }
            }

            if (!picked && state->subjectMask != NULL && state->texWidth > 10 && state->texHeight > 10) {
                int aw = 0;
                int ah = 0;
                ComputeAnalysisDims(state->texWidth, state->texHeight, &aw, &ah);

                int bestX = -1;
                int bestY = -1;
                float bestScore = 0.36f;

                for (int attempt = 0; attempt < 64; attempt++) {
                    int sx = GetRandomValue(4, aw - 5);
                    int sy = GetRandomValue(4, ah - 5);
                    int aIdx = sy * aw + sx;
                    float aff = EvaluateSubjectAffinityAtGridIdx(state->subjectMask, state->elasticField, state->liveEdgeMap, aIdx);
                    float jitter = ((float)GetRandomValue(0, 90)) / 1000.0f;
                    if (aff > 0.25f && (aff + jitter) > bestScore) {
                        bestScore = aff + jitter;
                        bestX = sx;
                        bestY = sy;
                    }
                }

                if (bestX >= 0 && bestY >= 0) {
                    *outNx = (float)bestX / (float)(aw - 1);
                    *outNy = (float)bestY / (float)(ah - 1);
                    *outBoost = Clamp01(bestScore);
                    picked = true;
                }
            }
        }
    }

    return picked;
}

static float ComputeTargetedPixelWeight(
    GlitchTargetMode mode,
    const float *subjectMask,
    const float *elasticField,
    const float *liveEdgeMap,
    int fullW,
    int fullH,
    int aw,
    int ah,
    int x,
    int y,
    int focusX,
    int focusY,
    int radX,
    int radY
) {
    float weight = 0.0f;
    float safeRadX = (radX > 4) ? (float)radX : 4.0f;
    float safeRadY = (radY > 4) ? (float)radY : 4.0f;

    float dx = (float)(x - focusX) / safeRadX;
    float dy = (float)(y - focusY) / safeRadY;
    float distSq = dx * dx + dy * dy;

    if (distSq < 1.0f) {
        int ax = (int)(((long long)x * (long long)(aw - 1)) / (long long)(fullW - 1));
        int ay = (int)(((long long)y * (long long)(ah - 1)) / (long long)(fullH - 1));
        int aIdx = ay * aw + ax;

        float affinity = EvaluateModeAffinityAtGridIdx(mode, subjectMask, elasticField, liveEdgeMap, aIdx);
        if (affinity > 0.01f) {
            float radial = 1.0f - distSq;
            radial = radial * radial;
            weight = radial * affinity;
        }
    }
    return weight;
}

static void ApplySharpHorizontalSliceGlitch(
    Color *targetPixels,
    GlitchTargetMode mode,
    const float *subjectMask,
    const float *elasticField,
    const float *liveEdgeMap,
    int w,
    int h,
    int aw,
    int ah,
    int focusX,
    int focusY,
    int radX,
    int radY,
    int yStart,
    int sliceHeight,
    int shiftPx,
    int rgbSplitPx
) {
    if (targetPixels != NULL && w >= 12 && h >= 12) {
        int xStart = focusX - radX;
        int xEnd = focusX + radX;
        if (xStart < 1) { xStart = 1; }
        if (xEnd > w - 1) { xEnd = w - 1; }

        if (xEnd - xStart > 0) {
            Color *rowScratch = (Color *)malloc((size_t)w * sizeof(Color));
            if (rowScratch != NULL) {
                int yEnd = yStart + sliceHeight;
                if (yStart < 1) { yStart = 1; }
                if (yEnd > h - 1) { yEnd = h - 1; }

                for (int y = yStart; y < yEnd; y++) {
                    int rowOffset = y * w;
                    memcpy(rowScratch, &targetPixels[rowOffset], (size_t)w * sizeof(Color));

                    for (int x = xStart; x < xEnd; x++) {
                        float weight = ComputeTargetedPixelWeight(
                            mode,
                            subjectMask,
                            elasticField,
                            liveEdgeMap,
                            w,
                            h,
                            aw,
                            ah,
                            x,
                            y,
                            focusX,
                            focusY,
                            radX,
                            radY
                        );

                        if (weight > 0.04f) {
                            int localShift = (int)roundf((float)shiftPx * weight);
                            int localRgb = (int)roundf((float)rgbSplitPx * weight);
                            int srcG = x - localShift;
                            int srcR = srcG - localRgb;
                            int srcB = srcG + localRgb;

                            if (srcG < 0) { srcG = 0; }
                            if (srcG >= w) { srcG = w - 1; }
                            if (srcR < 0) { srcR = 0; }
                            if (srcR >= w) { srcR = w - 1; }
                            if (srcB < 0) { srcB = 0; }
                            if (srcB >= w) { srcB = w - 1; }

                            Color c;
                            c.r = rowScratch[srcR].r;
                            c.g = rowScratch[srcG].g;
                            c.b = rowScratch[srcB].b;
                            c.a = 255;
                            targetPixels[rowOffset + x] = c;
                        }
                    }
                }

                free(rowScratch);
            }
        }
    }
}

static void ApplySharpBlockGlitch(
    Color *targetPixels,
    GlitchTargetMode mode,
    const float *subjectMask,
    const float *elasticField,
    const float *liveEdgeMap,
    int w,
    int h,
    int aw,
    int ah,
    int focusX,
    int focusY,
    int radX,
    int radY,
    int boxX,
    int boxY,
    int boxW,
    int boxH,
    int dx,
    int dy
) {
    if (targetPixels != NULL && boxW >= 3 && boxH >= 3) {
        int totalBox = boxW * boxH;
        Color *patch = (Color *)malloc((size_t)totalBox * sizeof(Color));
        if (patch != NULL) {
            for (int py = 0; py < boxH; py++) {
                int sy = boxY + py;
                if (sy < 0) { sy = 0; }
                if (sy >= h) { sy = h - 1; }
                for (int px = 0; px < boxW; px++) {
                    int sx = boxX + px;
                    if (sx < 0) { sx = 0; }
                    if (sx >= w) { sx = w - 1; }
                    patch[py * boxW + px] = targetPixels[sy * w + sx];
                }
            }

            for (int py = 0; py < boxH; py++) {
                int ty = boxY + py + dy;
                if (ty >= 1 && ty < h - 1) {
                    int rowOffset = ty * w;
                    for (int px = 0; px < boxW; px++) {
                        int tx = boxX + px + dx;
                        if (tx >= 1 && tx < w - 1) {
                            float weight = ComputeTargetedPixelWeight(
                                mode,
                                subjectMask,
                                elasticField,
                                liveEdgeMap,
                                w,
                                h,
                                aw,
                                ah,
                                tx,
                                ty,
                                focusX,
                                focusY,
                                radX,
                                radY
                            );

                            if (weight > 0.12f) {
                                targetPixels[rowOffset + tx] = patch[py * boxW + px];
                            }
                        }
                    }
                }
            }

            free(patch);
        }
    }
}

static void RestoreCleanSubjectLayer(
    Color *targetPixels,
    const Color *cleanPixels,
    const float *subjectMask,
    const float *elasticField,
    const float *liveEdgeMap,
    int w,
    int h,
    int aw,
    int ah
) {
    if (targetPixels != NULL && cleanPixels != NULL && subjectMask != NULL) {
        for (int y = 0; y < h; y++) {
            int ay = (int)(((long long)y * (long long)(ah - 1)) / (long long)(h - 1));
            int aRow = ay * aw;
            int rowOffset = y * w;
            for (int x = 0; x < w; x++) {
                int ax = (int)(((long long)x * (long long)(aw - 1)) / (long long)(w - 1));
                float subjAff = EvaluateSubjectAffinityAtGridIdx(subjectMask, elasticField, liveEdgeMap, aRow + ax);
                if (subjAff > 0.30f) {
                    targetPixels[rowOffset + x] = cleanPixels[rowOffset + x];
                }
            }
        }
    }
}

static void CaptureGhostAfterimage(RenderState *state, float intensity) {
    if (state != NULL && state->hasImageTexture && state->originalPixels != NULL &&
        state->ghostPixels != NULL && state->ghostMask != NULL) {
        int w = state->texWidth;
        int h = state->texHeight;
        int aw = 0;
        int ah = 0;
        ComputeAnalysisDims(w, h, &aw, &ah);
        int aTotal = aw * ah;

        size_t pixelBytes = (size_t)w * (size_t)h * sizeof(Color);
        const Color *srcSnap = (state->workingPixels != NULL) ? state->workingPixels : state->originalPixels;
        memcpy(state->ghostPixels, srcSnap, pixelBytes);

        for (int i = 0; i < aTotal; i++) {
            float subjAff = EvaluateSubjectAffinityAtGridIdx(
                state->subjectMask,
                state->elasticField,
                state->liveEdgeMap,
                i
            );
            float modeMask = 1.0f;
            if (state->targetMode == GLITCH_TARGET_SUBJECT) {
                modeMask = (subjAff > 0.24f) ? Clamp01((subjAff - 0.20f) / 0.55f) : 0.0f;
            } else if (state->targetMode == GLITCH_TARGET_BACKGROUND) {
                modeMask = (subjAff <= 0.28f) ? Clamp01(1.0f - (subjAff / 0.28f)) : 0.0f;
            }
            state->ghostMask[i] = modeMask;
        }

        state->hasGhostSnapshot = true;
        state->ghostEnergy = Clamp01(intensity);
        state->ghostCooldown = 0.0f;
        int dir = (GetRandomValue(0, 1) == 0) ? -1 : 1;
        int shiftBase = w / 120;
        if (shiftBase < 2) {
            shiftBase = 2;
        }
        state->ghostShiftX = dir * (shiftBase + GetRandomValue(0, shiftBase));
    }
}

static void ApplyGhostAfterimageToWorking(RenderState *state) {
    if (state != NULL && state->ghostHoldActive && state->hasGhostSnapshot &&
        state->workingPixels != NULL && state->ghostPixels != NULL &&
        state->ghostMask != NULL && state->ghostEnergy > 0.02f) {
        int w = state->texWidth;
        int h = state->texHeight;
        int aw = 0;
        int ah = 0;
        ComputeAnalysisDims(w, h, &aw, &ah);

        float gAmt = Clamp01(state->ghostEnergy);
        int shiftX = (int)roundf((float)state->ghostShiftX * gAmt);
        int rgbSplit = (w / 220 > 1) ? (w / 220) : 1;

        for (int y = 0; y < h; y++) {
            int ay = (int)(((long long)y * (long long)(ah - 1)) / (long long)(h - 1));
            int aRow = ay * aw;
            int rowOffset = y * w;

            for (int x = 0; x < w; x++) {
                int ax = (int)(((long long)x * (long long)(aw - 1)) / (long long)(w - 1));
                float regionWeight = state->ghostMask[aRow + ax];

                if (regionWeight > 0.03f) {
                    int sx = x - shiftX;
                    int sxR = sx - rgbSplit;
                    int sxB = sx + rgbSplit;
                    if (sx < 0) { sx = 0; }
                    if (sx >= w) { sx = w - 1; }
                    if (sxR < 0) { sxR = 0; }
                    if (sxR >= w) { sxR = w - 1; }
                    if (sxB < 0) { sxB = 0; }
                    if (sxB >= w) { sxB = w - 1; }

                    float blend = Clamp01(gAmt * regionWeight * 0.86f);
                    float inv = 1.0f - blend;

                    Color cur = state->workingPixels[rowOffset + x];
                    unsigned char gR = state->ghostPixels[rowOffset + sxR].r;
                    unsigned char gG = state->ghostPixels[rowOffset + sx].g;
                    unsigned char gB = state->ghostPixels[rowOffset + sxB].b;

                    int rOut = (int)((float)cur.r * inv + (float)gR * blend);
                    int gOut = (int)((float)cur.g * inv + (float)gG * blend);
                    int bOut = (int)((float)cur.b * inv + (float)gB * blend);

                    Color outC;
                    outC.r = ClampByte(rOut);
                    outC.g = ClampByte(gOut);
                    outC.b = ClampByte(bOut);
                    outC.a = 255;
                    state->workingPixels[rowOffset + x] = outC;
                }
            }
        }
    }
}

static void GenerateNextGlitchKeyframe(RenderState *state, float intensity) {
    if (state != NULL && state->hasImageTexture && state->originalPixels != NULL &&
        state->prevKeyframePixels != NULL && state->nextKeyframePixels != NULL) {
        int w = state->texWidth;
        int h = state->texHeight;
        int aw = 0;
        int ah = 0;
        ComputeAnalysisDims(w, h, &aw, &ah);

        size_t pixelBytes = (size_t)w * (size_t)h * sizeof(Color);
        memcpy(state->nextKeyframePixels, state->originalPixels, pixelBytes);

        float resScale = (float)w / (float)ANALYSIS_MAX_DIM;
        if (resScale < 1.0f) {
            resScale = 1.0f;
        }

        int minSliceH = (int)roundf(2.0f * resScale);
        int maxSliceH = (int)roundf(6.0f * resScale);
        if (minSliceH < 2) { minSliceH = 2; }
        if (maxSliceH <= minSliceH) { maxSliceH = minSliceH + 2; }

        int minRgb = (int)roundf(2.0f * resScale);
        int maxRgb = (int)roundf(4.0f * resScale);
        if (minRgb < 2) { minRgb = 2; }
        if (maxRgb <= minRgb) { maxRgb = minRgb + 1; }

        float clampedInt = Clamp01(intensity);
        int clusterCount = (state->targetMode == GLITCH_TARGET_SUBJECT)
            ? ((clampedInt > 0.72f) ? 3 : 2)
            : ((clampedInt > 0.65f) ? 5 : 3);

        for (int c = 0; c < clusterCount; c++) {
            float fnx = 0.5f;
            float fny = 0.5f;
            float fBoost = 0.5f;
            if (PickSalientFocalPoint(state, &fnx, &fny, &fBoost)) {
                int focusX = (int)(fnx * (float)(w - 1));
                int focusY = (int)(fny * (float)(h - 1));

                float localStrength = Clamp01(clampedInt * 0.60f + fBoost * 0.40f);
                float radiusBase = (state->targetMode == GLITCH_TARGET_SUBJECT) ? 0.055f : 0.14f;
                float radiusScale = (state->targetMode == GLITCH_TARGET_SUBJECT) ? 0.045f : 0.11f;

                int radX = (int)((float)w * (radiusBase + localStrength * radiusScale));
                int radY = (int)((float)h * (radiusBase + localStrength * radiusScale));
                if (radX < 14) { radX = 14; }
                if (radY < 12) { radY = 12; }

                int minShift = (int)roundf(4.0f * resScale);
                int maxShift = (radX / 3) + (int)(localStrength * (float)(radX / 2));
                if (minShift < 4) { minShift = 4; }
                if (maxShift <= minShift) { maxShift = minShift + 4; }

                int slicesPerCluster = 4 + (int)(localStrength * 4.0f);
                int yMin = focusY - radY;
                int yMax = focusY + radY - maxSliceH;
                if (yMin < 4) { yMin = 4; }
                if (yMax <= yMin) { yMax = yMin + 1; }

                for (int s = 0; s < slicesPerCluster; s++) {
                    int yStart = GetRandomValue(yMin, yMax);
                    int sliceH = GetRandomValue(minSliceH, maxSliceH);
                    int dir = (GetRandomValue(0, 1) == 0) ? -1 : 1;
                    int shiftPx = dir * GetRandomValue(minShift, maxShift);
                    int rgbSplit = (GetRandomValue(0, 1) == 0) ? (dir * GetRandomValue(minRgb, maxRgb)) : 0;

                    ApplySharpHorizontalSliceGlitch(
                        state->nextKeyframePixels,
                        state->targetMode,
                        state->subjectMask,
                        state->elasticField,
                        state->liveEdgeMap,
                        w,
                        h,
                        aw,
                        ah,
                        focusX,
                        focusY,
                        radX,
                        radY,
                        yStart,
                        sliceH,
                        shiftPx,
                        rgbSplit
                    );
                }

                int blocksPerCluster = (localStrength > 0.55f) ? 2 : 1;
                for (int b = 0; b < blocksPerCluster; b++) {
                    int bw = GetRandomValue(w / 34, w / 18);
                    int bh = GetRandomValue(h / 34, h / 18);
                    if (bw < 5) { bw = 5; }
                    if (bh < 5) { bh = 5; }

                    int bxMin = focusX - radX / 2 - bw / 2;
                    int bxMax = focusX + radX / 2 - bw / 2;
                    int byMin = focusY - radY / 2 - bh / 2;
                    int byMax = focusY + radY / 2 - bh / 2;

                    if (bxMin < 2) { bxMin = 2; }
                    if (bxMax < bxMin) { bxMax = bxMin; }
                    if (byMin < 2) { byMin = 2; }
                    if (byMax < byMin) { byMax = byMin; }

                    int bx = GetRandomValue(bxMin, bxMax);
                    int by = GetRandomValue(byMin, byMax);
                    int dx = GetRandomValue(-(radX / 3), radX / 3);
                    int dy = GetRandomValue(-(radY / 4), radY / 4);

                    ApplySharpBlockGlitch(
                        state->nextKeyframePixels,
                        state->targetMode,
                        state->subjectMask,
                        state->elasticField,
                        state->liveEdgeMap,
                        w,
                        h,
                        aw,
                        ah,
                        focusX,
                        focusY,
                        radX,
                        radY,
                        bx,
                        by,
                        bw,
                        bh,
                        dx,
                        dy
                    );
                }
            }
        }

        if (state->targetMode == GLITCH_TARGET_BACKGROUND) {
            RestoreCleanSubjectLayer(
                state->nextKeyframePixels,
                state->originalPixels,
                state->subjectMask,
                state->elasticField,
                state->liveEdgeMap,
                w,
                h,
                aw,
                ah
            );
        }
    }
}

static void ComposeGlitchDisplayFrame(RenderState *state, bool forceUpload) {
    if (state != NULL && state->hasImageTexture && state->originalPixels != NULL &&
        state->prevKeyframePixels != NULL && state->nextKeyframePixels != NULL &&
        state->workingPixels != NULL) {
        static unsigned int sLastTexId = 0;
        static float sLastPulse = -1.0f;
        static float sLastGhost = -1.0f;
        static int sLastSeed = -1;
        static int sLastGen = -1;
        static GlitchTargetMode sLastMode = GLITCH_TARGET_SUBJECT;
        static bool sLastBypass = false;
        static bool sLastGhostHold = false;

        int w = state->texWidth;
        int h = state->texHeight;
        size_t pixelBytes = (size_t)w * (size_t)h * sizeof(Color);
        float pulse = Clamp01(state->bassPulse);
        bool ghostOn = state->ghostHoldActive && state->hasGhostSnapshot && (state->ghostEnergy > 0.02f) && !sBypassGlitch;
        float ghostVal = ghostOn ? Clamp01(state->ghostEnergy) : 0.0f;
        bool uploadNeeded = forceUpload || state->videoFrameDirty;

        if (sBypassGlitch) {
            if (uploadNeeded || !sLastBypass || state->imageTexture.id != sLastTexId) {
                memcpy(state->workingPixels, state->originalPixels, pixelBytes);
                UpdateTexture(state->imageTexture, state->workingPixels);

                sLastTexId = state->imageTexture.id;
                sLastBypass = true;
                sLastGhostHold = false;
                state->videoFrameDirty = false;
            }
        } else if (pulse <= 0.01f && !ghostOn) {
            if (uploadNeeded || sLastBypass || sLastGhostHold || sLastPulse > 0.01f || sLastGhost > 0.02f ||
                state->imageTexture.id != sLastTexId) {
                memcpy(state->workingPixels, state->originalPixels, pixelBytes);
                UpdateTexture(state->imageTexture, state->workingPixels);

                sLastTexId = state->imageTexture.id;
                sLastPulse = pulse;
                sLastGhost = 0.0f;
                sLastBypass = false;
                sLastGhostHold = false;
                state->videoFrameDirty = false;
            }
        } else {
            bool sameTex = (state->imageTexture.id == sLastTexId);
            bool sameGen = (state->generationIndex == sLastGen);
            bool sameSeed = (state->glitchPatternSeed == sLastSeed);
            bool sameMode = (state->targetMode == sLastMode);
            bool samePulse = (fabsf(pulse - sLastPulse) < 0.004f);
            bool sameGhost = (fabsf(ghostVal - sLastGhost) < 0.006f) && (ghostOn == sLastGhostHold);

            if (uploadNeeded || sLastBypass || !sameTex || !sameGen || !sameSeed || !sameMode || !samePulse || !sameGhost) {
                if (pulse <= 0.01f) {
                    memcpy(state->workingPixels, state->originalPixels, pixelBytes);
                } else if (pulse >= 0.96f) {
                    memcpy(state->workingPixels, state->nextKeyframePixels, pixelBytes);
                } else {
                    int seed = state->glitchPatternSeed;
                    float seamBand = 0.11f;

                    int bandH = h / 115;
                    if (bandH < 3) { bandH = 3; }

                    int blockW = w / 28;
                    if (blockW < 14) { blockW = 14; }

                    int seamRgbPx = w / 150;
                    if (seamRgbPx < 2) { seamRgbPx = 2; }

                    for (int y = 0; y < h; y++) {
                        int bandY = y / bandH;
                        float rowJitter = HashCell01(bandY, 17, seed);
                        int rowOffset = y * w;

                        int x = 0;
                        int blockX = 0;
                        while (x < w) {
                            int xEnd = x + blockW;
                            if (xEnd > w) {
                                xEnd = w;
                            }
                            int segLen = xEnd - x;

                            float blockVal = HashCell01(blockX, bandY, seed + 31);
                            float cellThreshold = rowJitter * 0.65f + blockVal * 0.35f;

                            if (cellThreshold < pulse) {
                                if (cellThreshold > pulse - seamBand) {
                                    for (int sx = x; sx < xEnd; sx++) {
                                        int idx = rowOffset + sx;
                                        Color curNext = state->nextKeyframePixels[idx];
                                        Color curOrig = state->originalPixels[idx];
                                        if (state->targetMode == GLITCH_TARGET_ALL ||
                                            curNext.r != curOrig.r || curNext.g != curOrig.g || curNext.b != curOrig.b) {
                                            int rIdx = sx - seamRgbPx;
                                            int bIdx = sx + seamRgbPx;
                                            if (rIdx < 0) { rIdx = 0; }
                                            if (bIdx >= w) { bIdx = w - 1; }

                                            Color c;
                                            c.r = state->nextKeyframePixels[rowOffset + rIdx].r;
                                            c.g = curNext.g;
                                            c.b = state->nextKeyframePixels[rowOffset + bIdx].b;
                                            c.a = 255;
                                            state->workingPixels[idx] = c;
                                        } else {
                                            state->workingPixels[idx] = curNext;
                                        }
                                    }
                                } else {
                                    memcpy(&state->workingPixels[rowOffset + x], &state->nextKeyframePixels[rowOffset + x], (size_t)segLen * sizeof(Color));
                                }
                            } else {
                                memcpy(&state->workingPixels[rowOffset + x], &state->originalPixels[rowOffset + x], (size_t)segLen * sizeof(Color));
                            }

                            x = xEnd;
                            blockX++;
                        }
                    }
                }

                if (state->targetMode == GLITCH_TARGET_BACKGROUND && state->subjectMask != NULL) {
                    int aw = 0;
                    int ah = 0;
                    ComputeAnalysisDims(w, h, &aw, &ah);
                    RestoreCleanSubjectLayer(
                        state->workingPixels,
                        state->originalPixels,
                        state->subjectMask,
                        state->elasticField,
                        state->liveEdgeMap,
                        w,
                        h,
                        aw,
                        ah
                    );
                }

                if (ghostOn) {
                    ApplyGhostAfterimageToWorking(state);
                }

                UpdateTexture(state->imageTexture, state->workingPixels);

                sLastTexId = state->imageTexture.id;
                sLastPulse = pulse;
                sLastGhost = ghostVal;
                sLastSeed = state->glitchPatternSeed;
                sLastGen = state->generationIndex;
                sLastMode = state->targetMode;
                sLastBypass = false;
                sLastGhostHold = ghostOn;
                state->videoFrameDirty = false;
            }
        }
    }
}

void SetGhostHoldActive(RenderState *state, bool held, float intensity) {
    if (state != NULL && state->hasImageTexture && !sBypassGlitch) {
        if (held) {
            if (!state->ghostHoldActive || !state->hasGhostSnapshot) {
                CaptureGhostAfterimage(state, Clamp01(intensity));
            }
            state->ghostHoldActive = true;
            state->hasGhostSnapshot = true;
            state->ghostEnergy = Clamp01(intensity);
            ComposeGlitchDisplayFrame(state, true);
        } else {
            if (state->ghostHoldActive || state->hasGhostSnapshot || state->ghostEnergy > 0.0f) {
                state->ghostHoldActive = false;
                state->hasGhostSnapshot = false;
                state->ghostEnergy = 0.0f;
                ComposeGlitchDisplayFrame(state, true);
            }
        }
    } else if (state != NULL) {
        state->ghostHoldActive = false;
        state->hasGhostSnapshot = false;
        state->ghostEnergy = 0.0f;
    }
}

void SetGlitchTargetMode(RenderState *state, GlitchTargetMode mode) {
    if (state != NULL && state->targetMode != mode) {
        state->targetMode = mode;
        state->glitchPatternSeed += 23;
        state->hasGhostSnapshot = false;
        state->ghostEnergy = 0.0f;
        if (state->hasImageTexture && state->originalPixels != NULL && state->nextKeyframePixels != NULL) {
            GenerateNextGlitchKeyframe(state, 0.75f);
            ComposeGlitchDisplayFrame(state, true);
        }
    }
}

void CycleGlitchTargetMode(RenderState *state) {
    if (state != NULL) {
        GlitchTargetMode next = (GlitchTargetMode)(((int)state->targetMode + 1) % 3);
        SetGlitchTargetMode(state, next);
    }
}

GlitchTargetMode GetGlitchTargetMode(const RenderState *state) {
    GlitchTargetMode res = GLITCH_TARGET_SUBJECT;
    if (state != NULL) {
        res = state->targetMode;
    }
    return res;
}

const char *GetGlitchTargetModeLabel(GlitchTargetMode mode) {
    const char *label = "SOGGETTO";
    if (mode == GLITCH_TARGET_BACKGROUND) {
        label = "SFONDO";
    } else if (mode == GLITCH_TARGET_ALL) {
        label = "TUTTO";
    }
    return label;
}

void SetGlitchInputMode(RenderState *state, GlitchInputMode mode) {
    if (state != NULL && state->inputMode != mode) {
        state->inputMode = mode;
        state->bassPulse = 0.0f;
        state->prevBassEnergy = 0.0f;
        state->prevMidHighPeak = 0.0f;
        for (int b = 0; b < NUM_FREQ_BANDS; b++) {
            state->prevBandRaw[b] = 0.0f;
        }
        if (state->hasImageTexture && state->originalPixels != NULL && state->nextKeyframePixels != NULL) {
            GenerateNextGlitchKeyframe(state, 0.75f);
            ComposeGlitchDisplayFrame(state, true);
        }
    }
}

void CycleGlitchInputMode(RenderState *state) {
    if (state != NULL) {
        GlitchInputMode next = (GlitchInputMode)(((int)state->inputMode + 1) % 3);
        SetGlitchInputMode(state, next);
    }
}

GlitchInputMode GetGlitchInputMode(const RenderState *state) {
    GlitchInputMode res = GLITCH_INPUT_ALL;
    if (state != NULL) {
        res = state->inputMode;
    }
    return res;
}

const char *GetGlitchInputModeLabel(GlitchInputMode mode) {
    const char *label = "TUTTE";
    if (mode == GLITCH_INPUT_LOW) {
        label = "BASSI";
    } else if (mode == GLITCH_INPUT_HIGH) {
        label = "ALTI";
    }
    return label;
}

static bool IsPositionTooCloseToExisting(const RenderState *state, float nx, float ny, float minDistSq) {
    bool blocked = false;
    for (int i = 0; i < MAX_POINTERS && !blocked; i++) {
        if (state->pointers[i].active) {
            float dx = state->pointers[i].nx - nx;
            float dy = state->pointers[i].ny - ny;
            if ((dx * dx + dy * dy) < minDistSq) {
                blocked = true;
            }
        }
    }
    return blocked;
}

static bool SelectLiveSubjectBorderPosition(
    const RenderState *state,
    int bandIndex,
    float *outNx,
    float *outNy
) {
    bool found = false;

    if (state != NULL && state->liveCandidates != NULL && state->liveCandidateCount > 0) {
        int count = state->liveCandidateCount;
        int topPool = (count * 3) / 5;
        if (topPool < 1) {
            topPool = count;
        }

        float targetRelY = 1.0f - ((float)bandIndex / (float)(NUM_FREQ_BANDS - 1));
        float minDistSq = 0.011f;

        int bestIdx = -1;
        float bestWeighted = -1.0f;

        for (int attempt = 0; attempt < 96; attempt++) {
            int candIdx = GetRandomValue(0, topPool - 1);
            FeaturePoint fp = state->liveCandidates[candIdx];

            int bandDiff = fp.preferredBand - bandIndex;
            if (bandDiff < 0) {
                bandDiff = -bandDiff;
            }

            if (bandDiff <= 1 && !IsPositionTooCloseToExisting(state, fp.nx, fp.ny, minDistSq)) {
                float sal = QuerySalienceAt(state, fp.nx, fp.ny);
                float heightMatch = 1.0f - fabsf(fp.relY - targetRelY);
                float weighted = fp.borderScore * 0.35f + heightMatch * 0.30f + sal * 0.35f;
                if (weighted > bestWeighted) {
                    bestWeighted = weighted;
                    bestIdx = candIdx;
                }
            }
        }

        if (bestIdx == -1) {
            for (int fallback = 0; fallback < 96; fallback++) {
                int candIdx = GetRandomValue(0, count - 1);
                FeaturePoint fp = state->liveCandidates[candIdx];

                if (!IsPositionTooCloseToExisting(state, fp.nx, fp.ny, minDistSq * 0.65f)) {
                    float sal = QuerySalienceAt(state, fp.nx, fp.ny);
                    float heightMatch = 1.0f - fabsf(fp.relY - targetRelY);
                    float weighted = fp.borderScore * 0.30f + heightMatch * 0.35f + sal * 0.35f;
                    if (weighted > bestWeighted) {
                        bestWeighted = weighted;
                        bestIdx = candIdx;
                    }
                }
            }
        }

        if (bestIdx >= 0) {
            *outNx = state->liveCandidates[bestIdx].nx;
            *outNy = state->liveCandidates[bestIdx].ny;
            found = true;
        }
    }

    return found;
}

static int FindFreePointerSlot(const RenderState *state) {
    int freeSlot = -1;
    for (int i = 0; i < MAX_POINTERS && freeSlot == -1; i++) {
        if (!state->pointers[i].active) {
            freeSlot = i;
        }
    }
    return freeSlot;
}

static int FindMostRecentActivePointer(const RenderState *state, int excludeIdx) {
    int latestIdx = -1;
    float latestCall = -999999.0f;

    for (int i = 0; i < MAX_POINTERS; i++) {
        if (i != excludeIdx && state->pointers[i].active && !state->pointers[i].fadingOut) {
            if (state->pointers[i].lastCalledTime >= latestCall) {
                latestCall = state->pointers[i].lastCalledTime;
                latestIdx = i;
            }
        }
    }

    return latestIdx;
}

static int FindNetworkBridgeTarget(const RenderState *state, int selfIdx, int excludeIdx, float nx, float ny) {
    int bestIdx = -1;
    float bestDistSq = 0.24f;

    for (int i = 0; i < MAX_POINTERS; i++) {
        if (i != selfIdx && i != excludeIdx && state->pointers[i].active && !state->pointers[i].fadingOut) {
            bool alreadyLinked = (state->pointers[i].netLink == selfIdx) ||
                                 (state->pointers[i].chainPrev == selfIdx) ||
                                 (state->pointers[i].chainNext == selfIdx);
            if (!alreadyLinked) {
                float dx = state->pointers[i].nx - nx;
                float dy = state->pointers[i].ny - ny;
                float distSq = dx * dx + dy * dy;
                if (distSq < bestDistSq) {
                    bestDistSq = distSq;
                    bestIdx = i;
                }
            }
        }
    }

    return bestIdx;
}

static void DetachPointerFromChainAndNetwork(RenderState *state, int idx) {
    if (idx >= 0 && idx < MAX_POINTERS) {
        int prevNode = state->pointers[idx].chainPrev;
        int nextNode = state->pointers[idx].chainNext;

        if (prevNode >= 0 && prevNode < MAX_POINTERS && state->pointers[prevNode].active) {
            state->pointers[prevNode].chainNext = nextNode;
        }
        if (nextNode >= 0 && nextNode < MAX_POINTERS && state->pointers[nextNode].active) {
            state->pointers[nextNode].chainPrev = prevNode;
        }

        for (int i = 0; i < MAX_POINTERS; i++) {
            if (i != idx && state->pointers[i].active) {
                if (state->pointers[i].chainPrev == idx) {
                    state->pointers[i].chainPrev = -1;
                }
                if (state->pointers[i].chainNext == idx) {
                    state->pointers[i].chainNext = -1;
                }
                if (state->pointers[i].netLink == idx) {
                    state->pointers[i].netLink = -1;
                }
            }
        }

        state->pointers[idx].chainPrev = -1;
        state->pointers[idx].chainNext = -1;
        state->pointers[idx].netLink = -1;
    }
}

static void LightUpEdgeBetween(RenderState *state, int idxA, int idxB) {
    if (idxA >= 0 && idxA < MAX_POINTERS && idxB >= 0 && idxB < MAX_POINTERS) {
        if (state->pointers[idxA].chainNext == idxB) {
            state->pointers[idxA].chainNextFlash = 1.0f;
        }
        if (state->pointers[idxB].chainNext == idxA) {
            state->pointers[idxB].chainNextFlash = 1.0f;
        }
        if (state->pointers[idxA].netLink == idxB) {
            state->pointers[idxA].netLinkFlash = 1.0f;
        }
        if (state->pointers[idxB].netLink == idxA) {
            state->pointers[idxB].netLinkFlash = 1.0f;
        }
    }
}

static int PickNextNodeInChainOrNetwork(const RenderState *state, int currentIdx, int avoidIdx) {
    int candidates[4] = { -1, -1, -1, -1 };
    int count = 0;

    if (currentIdx >= 0 && currentIdx < MAX_POINTERS && state->pointers[currentIdx].active) {
        int cNext = state->pointers[currentIdx].chainNext;
        int cPrev = state->pointers[currentIdx].chainPrev;
        int nOut  = state->pointers[currentIdx].netLink;

        if (cNext >= 0 && cNext != avoidIdx && state->pointers[cNext].active && !state->pointers[cNext].fadingOut) {
            candidates[count] = cNext;
            count++;
        }
        if (cPrev >= 0 && cPrev != avoidIdx && state->pointers[cPrev].active && !state->pointers[cPrev].fadingOut) {
            candidates[count] = cPrev;
            count++;
        }
        if (nOut >= 0 && nOut != avoidIdx && state->pointers[nOut].active && !state->pointers[nOut].fadingOut) {
            candidates[count] = nOut;
            count++;
        }

        for (int i = 0; i < MAX_POINTERS && count < 4; i++) {
            if (i != currentIdx && i != avoidIdx && state->pointers[i].active && !state->pointers[i].fadingOut &&
                state->pointers[i].netLink == currentIdx) {
                candidates[count] = i;
                count++;
            }
        }
    }

    int chosen = -1;
    float oldestReceived = 999999.0f;
    for (int k = 0; k < count; k++) {
        int idx = candidates[k];
        if (state->pointers[idx].lastReceivedTime < oldestReceived) {
            oldestReceived = state->pointers[idx].lastReceivedTime;
            chosen = idx;
        }
    }

    return chosen;
}

static void ScheduleImpulseStep(RenderState *state, int fromIdx, int destIdx, float delay) {
    if (destIdx >= 0 && destIdx < MAX_POINTERS && state->pointers[destIdx].active && !state->pointers[destIdx].fadingOut) {
        bool placed = false;
        for (int k = 0; k < MAX_IMPULSES && !placed; k++) {
            if (!state->impulses[k].active) {
                state->impulses[k].active = true;
                state->impulses[k].fromPtr = fromIdx;
                state->impulses[k].targetPtr = destIdx;
                state->impulses[k].delay = delay;
                placed = true;
            }
        }
    }
}

static void DrawRefinedSquarePointer(Vector2 pos, float visibility, float callFlash, float receiveFlash) {
    float vis = Clamp01(visibility);
    if (vis > 0.01f) {
        float maxActivity = (callFlash > receiveFlash) ? callFlash : receiveFlash;
        int halfSize = 5 + (int)(receiveFlash * 3.0f);
        int fullSize = halfSize * 2;

        float strokeAlpha = (0.72f + maxActivity * 0.28f) * vis;
        Color strokeCol = Fade(WHITE, strokeAlpha);

        if (receiveFlash > 0.05f) {
            DrawRectangle(
                (int)pos.x - halfSize,
                (int)pos.y - halfSize,
                fullSize,
                fullSize,
                Fade(WHITE, receiveFlash * 0.36f * vis)
            );
        }

        DrawRectangleLines((int)pos.x - halfSize, (int)pos.y - halfSize, fullSize, fullSize, strokeCol);
        DrawRectangle((int)pos.x - 1, (int)pos.y - 1, 2, 2, Fade(WHITE, vis));

        if (receiveFlash > 0.04f) {
            int expand = (int)((1.0f - receiveFlash) * 14.0f) + 3;
            int outerHalf = halfSize + expand;
            DrawRectangleLines(
                (int)pos.x - outerHalf,
                (int)pos.y - outerHalf,
                outerHalf * 2,
                outerHalf * 2,
                Fade(WHITE, receiveFlash * 0.88f * vis)
            );
        } else if (callFlash > 0.14f) {
            int callHalf = halfSize + 3;
            DrawRectangleLines(
                (int)pos.x - callHalf,
                (int)pos.y - callHalf,
                callHalf * 2,
                callHalf * 2,
                Fade(WHITE, callFlash * 0.60f * vis)
            );
        }
    }
}

RenderState InitTelemetryVisualizer(int width, int height) {
    RenderState state;
    state.width = (width > 16) ? width : 16;
    state.height = (height > 16) ? height : 16;
    state.activeCount = 0;
    state.elapsedTime = 0.0f;
    state.guiVisible = true;
    state.targetMode = GLITCH_TARGET_SUBJECT;
    state.inputMode = GLITCH_INPUT_ALL;

    state.bassPulse = 0.0f;
    state.prevBassEnergy = 0.0f;
    state.prevMidHighPeak = 0.0f;
    state.midHighCommitCooldown = 0.0f;
    state.commitFlash = 0.0f;
    state.slowMutationCooldown = 0.0f;
    state.edgeScanCooldown = 0.0f;
    state.glitchPatternSeed = 1;
    state.generationIndex = 1;
    state.globalSpawnCooldown = 0.25f;

    state.ghostEnergy = 0.0f;
    state.ghostCooldown = 0.0f;
    state.ghostShiftX = 6;
    state.hasGhostSnapshot = false;
    state.ghostHoldActive = false;

    state.originalPixels = NULL;
    state.prevKeyframePixels = NULL;
    state.nextKeyframePixels = NULL;
    state.workingPixels = NULL;
    state.ghostPixels = NULL;
    state.subjectMask = NULL;
    state.elasticField = NULL;
    state.liveEdgeMap = NULL;
    state.ghostMask = NULL;
    state.prevSceneLuma = NULL;
    state.liveCandidates = NULL;
    state.liveCandidateCount = 0;
    state.videoFrameDirty = false;
    state.texWidth = 0;
    state.texHeight = 0;
    state.origImageWidth = 1;
    state.origImageHeight = 1;
    state.hasImageTexture = false;

    for (int i = 0; i < MAX_POINTERS; i++) {
        state.pointers[i].active = false;
        state.pointers[i].fadingOut = false;
        state.pointers[i].visibility = 0.0f;
        state.pointers[i].lostBorderTimer = 0.0f;
        state.pointers[i].chainPrev = -1;
        state.pointers[i].chainNext = -1;
        state.pointers[i].netLink = -1;
        state.pointers[i].chainNextFlash = 0.0f;
        state.pointers[i].netLinkFlash = 0.0f;
        state.pointers[i].callFlash = 0.0f;
        state.pointers[i].receiveFlash = 0.0f;
        state.pointers[i].lastCalledTime = -10.0f;
        state.pointers[i].lastReceivedTime = -10.0f;
    }
    for (int k = 0; k < MAX_IMPULSES; k++) {
        state.impulses[k].active = false;
    }
    for (int b = 0; b < NUM_FREQ_BANDS; b++) {
        state.bandSpawnCooldown[b] = 0.0f;
        state.bandCallCooldown[b] = 0.0f;
        state.prevBandRaw[b] = 0.0f;
    }

    return state;
}

void LoadBaseImageTexture(RenderState *state, const char *filePath) {
    if (state != NULL && filePath != NULL) {
        Image img = LoadImage(filePath);
        if (img.data != NULL && img.width > 10 && img.height > 10) {
            if (state->hasImageTexture) {
                UnloadTexture(state->imageTexture);
                state->hasImageTexture = false;
            }
            free(state->originalPixels);
            free(state->prevKeyframePixels);
            free(state->nextKeyframePixels);
            free(state->workingPixels);
            free(state->ghostPixels);
            free(state->subjectMask);
            free(state->elasticField);
            free(state->liveEdgeMap);
            free(state->ghostMask);
            free(state->prevSceneLuma);
            free(state->liveCandidates);

            state->originalPixels = NULL;
            state->prevKeyframePixels = NULL;
            state->nextKeyframePixels = NULL;
            state->workingPixels = NULL;
            state->ghostPixels = NULL;
            state->subjectMask = NULL;
            state->elasticField = NULL;
            state->liveEdgeMap = NULL;
            state->ghostMask = NULL;
            state->prevSceneLuma = NULL;
            state->liveCandidates = NULL;
            state->liveCandidateCount = 0;
            state->ghostEnergy = 0.0f;
            state->hasGhostSnapshot = false;
            state->ghostHoldActive = false;

            state->origImageWidth = img.width;
            state->origImageHeight = img.height;

            int maxDim = (img.width > img.height) ? img.width : img.height;
            if (maxDim > TEXTURE_HARD_LIMIT) {
                float aspect = (float)img.width / (float)img.height;
                int newW = TEXTURE_HARD_LIMIT;
                int newH = TEXTURE_HARD_LIMIT;
                if (img.width >= img.height) {
                    newH = (int)((float)TEXTURE_HARD_LIMIT / aspect);
                } else {
                    newW = (int)((float)TEXTURE_HARD_LIMIT * aspect);
                }
                if (newW < 24) { newW = 24; }
                if (newH < 24) { newH = 24; }
                ImageResize(&img, newW, newH);
            }

            ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
            size_t totalPixels = (size_t)img.width * (size_t)img.height;
            size_t pixelBytes = totalPixels * sizeof(Color);

            int aw = 0;
            int ah = 0;
            ComputeAnalysisDims(img.width, img.height, &aw, &ah);
            size_t analysisFloatBytes = (size_t)aw * (size_t)ah * sizeof(float);

            Color *loaded = LoadImageColors(img);
            Color *analysisPixels = (Color *)malloc((size_t)aw * (size_t)ah * sizeof(Color));
            state->originalPixels = (Color *)malloc(pixelBytes);
            state->prevKeyframePixels = (Color *)malloc(pixelBytes);
            state->nextKeyframePixels = (Color *)malloc(pixelBytes);
            state->workingPixels = (Color *)malloc(pixelBytes);
            state->ghostPixels = (Color *)malloc(pixelBytes);
            state->subjectMask = (float *)malloc(analysisFloatBytes);
            state->elasticField = (float *)malloc(analysisFloatBytes);
            state->liveEdgeMap = (float *)malloc(analysisFloatBytes);
            state->ghostMask = (float *)malloc(analysisFloatBytes);
            state->prevSceneLuma = (float *)malloc(analysisFloatBytes);
            state->liveCandidates = (FeaturePoint *)malloc((size_t)MAX_LIVE_CANDIDATES * sizeof(FeaturePoint));

            if (loaded != NULL && analysisPixels != NULL && state->originalPixels != NULL &&
                state->prevKeyframePixels != NULL && state->nextKeyframePixels != NULL &&
                state->workingPixels != NULL && state->ghostPixels != NULL &&
                state->subjectMask != NULL && state->elasticField != NULL &&
                state->liveEdgeMap != NULL && state->ghostMask != NULL &&
                state->prevSceneLuma != NULL && state->liveCandidates != NULL) {
                memcpy(state->originalPixels, loaded, pixelBytes);
                memcpy(state->prevKeyframePixels, loaded, pixelBytes);
                memcpy(state->workingPixels, loaded, pixelBytes);
                memcpy(state->ghostPixels, loaded, pixelBytes);
                memset(state->ghostMask, 0, analysisFloatBytes);
                state->texWidth = img.width;
                state->texHeight = img.height;

                ComputeSceneLumaGrid(state->originalPixels, img.width, img.height, aw, ah, state->prevSceneLuma);
                DownsamplePixelsForAnalysis(state->workingPixels, img.width, img.height, analysisPixels, aw, ah);

                ComputeSubjectMaskAndEdges(
                    analysisPixels,
                    aw,
                    ah,
                    state->subjectMask,
                    state->liveEdgeMap
                );

                BuildElasticSubjectField(
                    state->subjectMask,
                    aw,
                    ah,
                    state->elasticField
                );

                RefreshLiveBorderCandidates(state);

                state->imageTexture = LoadTextureFromImage(img);
                state->hasImageTexture = (state->imageTexture.id > 0);
                if (state->hasImageTexture) {
                    SetTextureFilter(state->imageTexture, TEXTURE_FILTER_BILINEAR);
                }

                state->generationIndex = 1;
                state->bassPulse = 0.0f;

                GenerateNextGlitchKeyframe(state, 0.75f);
                ComposeGlitchDisplayFrame(state, true);
            }

            free(analysisPixels);
            if (loaded != NULL) {
                UnloadImageColors(loaded);
            }
            UnloadImage(img);
        }
    }
}

void UpdateBaseVideoFrame(RenderState *state, const Color *framePixels, int w, int h) {
    if (state != NULL && framePixels != NULL && w >= 16 && h >= 16) {
        size_t totalPixels = (size_t)w * (size_t)h;
        size_t pixelBytes = totalPixels * sizeof(Color);

        int aw = 0;
        int ah = 0;
        ComputeAnalysisDims(w, h, &aw, &ah);
        size_t analysisFloatBytes = (size_t)aw * (size_t)ah * sizeof(float);

        if (!state->hasImageTexture || state->texWidth != w || state->texHeight != h ||
            state->originalPixels == NULL || state->prevKeyframePixels == NULL ||
            state->nextKeyframePixels == NULL || state->workingPixels == NULL ||
            state->ghostPixels == NULL || state->ghostMask == NULL ||
            state->prevSceneLuma == NULL) {
            if (state->hasImageTexture) {
                UnloadTexture(state->imageTexture);
                state->hasImageTexture = false;
            }
            free(state->originalPixels);
            free(state->prevKeyframePixels);
            free(state->nextKeyframePixels);
            free(state->workingPixels);
            free(state->ghostPixels);
            free(state->subjectMask);
            free(state->elasticField);
            free(state->liveEdgeMap);
            free(state->ghostMask);
            free(state->prevSceneLuma);
            free(state->liveCandidates);

            state->originalPixels = (Color *)malloc(pixelBytes);
            state->prevKeyframePixels = (Color *)malloc(pixelBytes);
            state->nextKeyframePixels = (Color *)malloc(pixelBytes);
            state->workingPixels = (Color *)malloc(pixelBytes);
            state->ghostPixels = (Color *)malloc(pixelBytes);
            state->subjectMask = (float *)malloc(analysisFloatBytes);
            state->elasticField = (float *)malloc(analysisFloatBytes);
            state->liveEdgeMap = (float *)malloc(analysisFloatBytes);
            state->ghostMask = (float *)malloc(analysisFloatBytes);
            state->prevSceneLuma = (float *)malloc(analysisFloatBytes);
            state->liveCandidates = (FeaturePoint *)malloc((size_t)MAX_LIVE_CANDIDATES * sizeof(FeaturePoint));

            if (state->originalPixels != NULL && state->prevKeyframePixels != NULL &&
                state->nextKeyframePixels != NULL && state->workingPixels != NULL &&
                state->ghostPixels != NULL && state->subjectMask != NULL &&
                state->elasticField != NULL && state->liveEdgeMap != NULL &&
                state->ghostMask != NULL && state->prevSceneLuma != NULL &&
                state->liveCandidates != NULL) {
                state->texWidth = w;
                state->texHeight = h;
                state->origImageWidth = w;
                state->origImageHeight = h;
                state->ghostEnergy = 0.0f;
                state->hasGhostSnapshot = false;
                state->ghostHoldActive = false;
                memset(state->ghostMask, 0, analysisFloatBytes);

                Image blank = GenImageColor(w, h, BLACK);
                ImageFormat(&blank, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8);
                state->imageTexture = LoadTextureFromImage(blank);
                UnloadImage(blank);
                state->hasImageTexture = (state->imageTexture.id > 0);
                if (state->hasImageTexture) {
                    SetTextureFilter(state->imageTexture, TEXTURE_FILTER_BILINEAR);
                }

                memcpy(state->originalPixels, framePixels, pixelBytes);
                memcpy(state->prevKeyframePixels, framePixels, pixelBytes);
                memcpy(state->nextKeyframePixels, framePixels, pixelBytes);
                memcpy(state->workingPixels, framePixels, pixelBytes);
                memcpy(state->ghostPixels, framePixels, pixelBytes);

                ComputeSceneLumaGrid(state->originalPixels, w, h, aw, ah, state->prevSceneLuma);

                Color *analysisPixels = (Color *)malloc((size_t)aw * (size_t)ah * sizeof(Color));
                if (analysisPixels != NULL) {
                    DownsamplePixelsForAnalysis(state->originalPixels, w, h, analysisPixels, aw, ah);
                    ComputeSubjectMaskAndEdges(analysisPixels, aw, ah, state->subjectMask, state->liveEdgeMap);
                    BuildElasticSubjectField(state->subjectMask, aw, ah, state->elasticField);
                    RefreshLiveBorderCandidates(state);
                    free(analysisPixels);
                }
                GenerateNextGlitchKeyframe(state, 0.75f);
            }
        } else {
            ComputeSceneLumaGrid(framePixels, w, h, aw, ah, state->prevSceneLuma);
            memcpy(state->originalPixels, framePixels, pixelBytes);
            state->videoFrameDirty = true;

            if (state->edgeScanCooldown <= 0.0f) {
                Color *analysisPixels = (Color *)malloc((size_t)aw * (size_t)ah * sizeof(Color));
                if (analysisPixels != NULL) {
                    DownsamplePixelsForAnalysis(state->originalPixels, w, h, analysisPixels, aw, ah);
                    ComputeSubjectMaskAndEdges(analysisPixels, aw, ah, state->subjectMask, state->liveEdgeMap);
                    BuildElasticSubjectField(state->subjectMask, aw, ah, state->elasticField);
                    RefreshLiveBorderCandidates(state);
                    free(analysisPixels);
                }
                state->edgeScanCooldown = 0.12f;
            }
        }

        ComposeGlitchDisplayFrame(state, false);
    }
}

void ResetVisualizerAndImage(RenderState *state) {
    if (state != NULL) {
        for (int i = 0; i < MAX_POINTERS; i++) {
            state->pointers[i].active = false;
            state->pointers[i].fadingOut = false;
            state->pointers[i].visibility = 0.0f;
            state->pointers[i].lostBorderTimer = 0.0f;
            state->pointers[i].chainPrev = -1;
            state->pointers[i].chainNext = -1;
            state->pointers[i].netLink = -1;
            state->pointers[i].chainNextFlash = 0.0f;
            state->pointers[i].netLinkFlash = 0.0f;
            state->pointers[i].callFlash = 0.0f;
            state->pointers[i].receiveFlash = 0.0f;
            state->pointers[i].lastCalledTime = -10.0f;
            state->pointers[i].lastReceivedTime = -10.0f;
        }
        for (int k = 0; k < MAX_IMPULSES; k++) {
            state->impulses[k].active = false;
        }
        for (int b = 0; b < NUM_FREQ_BANDS; b++) {
            state->bandSpawnCooldown[b] = 0.0f;
            state->bandCallCooldown[b] = 0.0f;
            state->prevBandRaw[b] = 0.0f;
        }

        state->activeCount = 0;
        state->bassPulse = 0.0f;
        state->prevBassEnergy = 0.0f;
        state->prevMidHighPeak = 0.0f;
        state->midHighCommitCooldown = 0.0f;
        state->slowMutationCooldown = 0.0f;
        state->edgeScanCooldown = 0.0f;
        state->commitFlash = 0.0f;
        state->generationIndex = 1;
        state->globalSpawnCooldown = 0.25f;
        state->videoFrameDirty = false;
        state->ghostEnergy = 0.0f;
        state->ghostCooldown = 0.0f;
        state->hasGhostSnapshot = false;
        state->ghostHoldActive = false;

        if (state->hasImageTexture && state->originalPixels != NULL &&
            state->prevKeyframePixels != NULL && state->workingPixels != NULL) {
            size_t pixelBytes = (size_t)state->texWidth * (size_t)state->texHeight * sizeof(Color);
            memcpy(state->prevKeyframePixels, state->originalPixels, pixelBytes);
            memcpy(state->workingPixels, state->originalPixels, pixelBytes);
            if (state->ghostPixels != NULL) {
                memcpy(state->ghostPixels, state->originalPixels, pixelBytes);
            }

            GenerateNextGlitchKeyframe(state, 0.75f);

            if (state->liveEdgeMap != NULL) {
                int aw = 0;
                int ah = 0;
                ComputeAnalysisDims(state->texWidth, state->texHeight, &aw, &ah);
                Color *analysisPixels = (Color *)malloc((size_t)aw * (size_t)ah * sizeof(Color));
                if (analysisPixels != NULL) {
                    DownsamplePixelsForAnalysis(state->workingPixels, state->texWidth, state->texHeight, analysisPixels, aw, ah);
                    ComputeSubjectMaskAndEdges(analysisPixels, aw, ah, NULL, state->liveEdgeMap);
                    free(analysisPixels);
                    RefreshLiveBorderCandidates(state);
                }
            }

            ComposeGlitchDisplayFrame(state, true);
        }
    }
}

void UpdateTelemetryVisualizer(
    RenderState *state,
    const ImageFeatureMap *map,
    AudioSpectrum spectrum,
    float volumeThreshold,
    float deltaTime
) {
    if (state != NULL) {
        float dt = deltaTime;
        if (dt <= 0.0f || dt > 0.1f) {
            dt = 0.0166f;
        }
        state->elapsedTime += dt;

        if (state->globalSpawnCooldown > 0.0f) {
            state->globalSpawnCooldown -= dt;
        }
        if (state->midHighCommitCooldown > 0.0f) {
            state->midHighCommitCooldown -= dt;
        }
        if (state->slowMutationCooldown > 0.0f) {
            state->slowMutationCooldown -= dt;
        }
        if (state->edgeScanCooldown > 0.0f) {
            state->edgeScanCooldown -= dt;
        }
        if (state->ghostCooldown > 0.0f) {
            state->ghostCooldown -= dt;
        }
        if (state->commitFlash > 0.0f) {
            state->commitFlash -= dt * 3.5f;
            if (state->commitFlash < 0.0f) {
                state->commitFlash = 0.0f;
            }
        }

        if (!state->ghostHoldActive || sBypassGlitch) {
            state->ghostEnergy = 0.0f;
            state->hasGhostSnapshot = false;
        }

        float b0 = Clamp01(spectrum.raw[0]);
        float b1 = Clamp01(spectrum.raw[1]);
        float b2 = Clamp01(spectrum.raw[2]);
        float b3 = Clamp01(spectrum.raw[3]);
        float b4 = Clamp01(spectrum.raw[4]);
        float b5 = Clamp01(spectrum.raw[5]);

        float lowEnergy = (b0 > b1) ? b0 : b1;
        float highEnergy = (b4 > b5) ? b4 : b5;

        float allPeak = lowEnergy;
        if (b2 > allPeak) { allPeak = b2; }
        if (b3 > allPeak) { allPeak = b3; }
        if (highEnergy > allPeak) { allPeak = highEnergy; }

        float selectedEnergy = allPeak;
        if (state->inputMode == GLITCH_INPUT_LOW) {
            selectedEnergy = lowEnergy;
        } else if (state->inputMode == GLITCH_INPUT_HIGH) {
            selectedEnergy = highEnergy;
        }

        float thresh = (volumeThreshold > 0.01f) ? volumeThreshold : 0.01f;
        bool overThreshold = (selectedEnergy >= thresh);
        float excess = overThreshold ? Clamp01((selectedEnergy - thresh) / (1.0f - thresh + 0.001f)) : 0.0f;
        float keyIntensity = Clamp01(0.45f + excess * 0.55f);

        bool forceTextureRefresh = false;

        if (state->hasImageTexture && overThreshold && state->midHighCommitCooldown <= 0.0f) {
            GenerateNextGlitchKeyframe(state, keyIntensity);
            state->generationIndex++;
            state->glitchPatternSeed += 17;
            state->midHighCommitCooldown = 0.14f;
            forceTextureRefresh = true;
        }

        if (state->hasImageTexture) {
            float targetPulse = 0.0f;
            if (overThreshold) {
                targetPulse = 0.25f + powf(excess, 0.75f) * 0.75f;
            }

            if (targetPulse > state->bassPulse) {
                state->bassPulse += (targetPulse - state->bassPulse) * Clamp01(dt * 38.0f);
            } else {
                state->bassPulse += (targetPulse - state->bassPulse) * Clamp01(dt * 24.0f);
            }

            ComposeGlitchDisplayFrame(state, forceTextureRefresh);

            if (state->liveEdgeMap != NULL && state->edgeScanCooldown <= 0.0f) {
                int aw = 0;
                int ah = 0;
                ComputeAnalysisDims(state->texWidth, state->texHeight, &aw, &ah);
                const Color *srcForEdges = (state->originalPixels != NULL) ? state->originalPixels : state->workingPixels;
                Color *analysisPixels = (Color *)malloc((size_t)aw * (size_t)ah * sizeof(Color));

                if (analysisPixels != NULL && srcForEdges != NULL) {
                    DownsamplePixelsForAnalysis(srcForEdges, state->texWidth, state->texHeight, analysisPixels, aw, ah);
                    ComputeSubjectMaskAndEdges(analysisPixels, aw, ah, NULL, state->liveEdgeMap);
                    free(analysisPixels);
                    RefreshLiveBorderCandidates(state);
                }

                state->edgeScanCooldown = 0.12f;

                for (int i = 0; i < MAX_POINTERS; i++) {
                    TargetPointer *ptr = &state->pointers[i];
                    if (ptr->active && !ptr->fadingOut) {
                        float currentBorder = QueryLocalEdgeStrength(
                            state,
                            ptr->nx,
                            ptr->ny,
                            BORDER_PRESENCE_RADIUS_PX
                        );

                        if (currentBorder < 0.24f) {
                            ptr->lostBorderTimer += 0.12f;
                            if (ptr->lostBorderTimer >= BORDER_LOST_GRACE_SECONDS) {
                                ptr->fadingOut = true;
                            }
                        } else {
                            ptr->lostBorderTimer = 0.0f;
                        }
                    }
                }
            }
        }

        state->prevBassEnergy = selectedEnergy;
        state->prevMidHighPeak = selectedEnergy;

        for (int i = 0; i < MAX_POINTERS; i++) {
            TargetPointer *ptr = &state->pointers[i];
            if (ptr->active) {
                if (ptr->fadingOut) {
                    ptr->visibility -= dt * 5.0f;
                    if (ptr->visibility <= 0.0f) {
                        DetachPointerFromChainAndNetwork(state, i);
                        ptr->active = false;
                        ptr->fadingOut = false;
                        ptr->visibility = 0.0f;
                        ptr->lostBorderTimer = 0.0f;
                        if (state->activeCount > 0) {
                            state->activeCount--;
                        }
                    }
                } else if (ptr->visibility < 1.0f) {
                    ptr->visibility += dt * 5.0f;
                    if (ptr->visibility > 1.0f) {
                        ptr->visibility = 1.0f;
                    }
                }

                if (ptr->active) {
                    if (ptr->callFlash > 0.0f) {
                        ptr->callFlash -= dt * 2.4f;
                        if (ptr->callFlash < 0.0f) {
                            ptr->callFlash = 0.0f;
                        }
                    }
                    if (ptr->receiveFlash > 0.0f) {
                        ptr->receiveFlash -= dt * 2.1f;
                        if (ptr->receiveFlash < 0.0f) {
                            ptr->receiveFlash = 0.0f;
                        }
                    }
                    if (ptr->chainNextFlash > 0.0f) {
                        ptr->chainNextFlash -= dt * 2.5f;
                        if (ptr->chainNextFlash < 0.0f) {
                            ptr->chainNextFlash = 0.0f;
                        }
                    }
                    if (ptr->netLinkFlash > 0.0f) {
                        ptr->netLinkFlash -= dt * 2.8f;
                        if (ptr->netLinkFlash < 0.0f) {
                            ptr->netLinkFlash = 0.0f;
                        }
                    }
                }
            }
        }

        for (int k = 0; k < MAX_IMPULSES; k++) {
            PendingImpulse *imp = &state->impulses[k];
            if (imp->active) {
                imp->delay -= dt;
                if (imp->delay <= 0.0f) {
                    int target = imp->targetPtr;
                    if (target >= 0 && target < MAX_POINTERS &&
                        state->pointers[target].active && !state->pointers[target].fadingOut) {
                        state->pointers[target].receiveFlash = 1.0f;
                        state->pointers[target].lastReceivedTime = state->elapsedTime;
                        LightUpEdgeBetween(state, imp->fromPtr, target);
                    }
                    imp->active = false;
                }
            }
        }

        bool imageLoaded = (state->hasImageTexture && state->liveCandidateCount > 0) ||
                           (map != NULL && map->count > 0);

        if (imageLoaded) {
            for (int b = 0; b < NUM_FREQ_BANDS; b++) {
                if (state->bandSpawnCooldown[b] > 0.0f) {
                    state->bandSpawnCooldown[b] -= dt;
                }
                if (state->bandCallCooldown[b] > 0.0f) {
                    state->bandCallCooldown[b] -= dt;
                }

                float curRaw = Clamp01(spectrum.raw[b]);
                float prevRaw = state->prevBandRaw[b];
                bool bandActive = IsBandEnabledForInputMode(state->inputMode, b) && (curRaw >= thresh);

                bool isAttack = bandActive && (curRaw > prevRaw + 0.018f);
                bool isSustained = bandActive && (state->bandCallCooldown[b] <= 0.0f);

                int freeSlot = FindFreePointerSlot(state);
                if (isAttack && freeSlot >= 0 && state->globalSpawnCooldown <= 0.0f && state->bandSpawnCooldown[b] <= 0.0f) {
                    float newNx = 0.0f;
                    float newNy = 0.0f;

                    if (SelectLiveSubjectBorderPosition(state, b, &newNx, &newNy)) {
                        int prevInChain = FindMostRecentActivePointer(state, freeSlot);
                        int bridgeTarget = FindNetworkBridgeTarget(state, freeSlot, prevInChain, newNx, newNy);

                        state->pointers[freeSlot].active = true;
                        state->pointers[freeSlot].fadingOut = false;
                        state->pointers[freeSlot].visibility = 0.15f;
                        state->pointers[freeSlot].lostBorderTimer = 0.0f;
                        state->pointers[freeSlot].nx = newNx;
                        state->pointers[freeSlot].ny = newNy;
                        state->pointers[freeSlot].origX = (int)(newNx * (float)(state->origImageWidth - 1));
                        state->pointers[freeSlot].origY = (int)(newNy * (float)(state->origImageHeight - 1));
                        state->pointers[freeSlot].bandIndex = b;
                        state->pointers[freeSlot].callFlash = 1.0f;
                        state->pointers[freeSlot].receiveFlash = 0.0f;
                        state->pointers[freeSlot].lastCalledTime = state->elapsedTime;
                        state->pointers[freeSlot].lastReceivedTime = state->elapsedTime - 5.0f;
                        state->pointers[freeSlot].chainPrev = prevInChain;
                        state->pointers[freeSlot].chainNext = -1;
                        state->pointers[freeSlot].netLink = bridgeTarget;
                        state->pointers[freeSlot].chainNextFlash = 0.0f;
                        state->pointers[freeSlot].netLinkFlash = 0.0f;

                        if (prevInChain >= 0) {
                            state->pointers[prevInChain].chainNext = freeSlot;
                            state->pointers[prevInChain].chainNextFlash = 1.0f;
                            ScheduleImpulseStep(state, freeSlot, prevInChain, 0.07f);
                        }

                        state->activeCount++;
                        state->globalSpawnCooldown = 0.45f;
                        state->bandSpawnCooldown[b] = 0.95f;
                        state->bandCallCooldown[b] = 0.25f;
                    }
                } else if ((isAttack || isSustained) && state->bandCallCooldown[b] <= 0.0f && state->activeCount > 0) {
                    int chosenPtr = -1;
                    int bestBandDiff = 99;
                    float oldestCall = 999999.0f;

                    for (int i = 0; i < MAX_POINTERS; i++) {
                        if (state->pointers[i].active && !state->pointers[i].fadingOut) {
                            int diff = state->pointers[i].bandIndex - b;
                            if (diff < 0) {
                                diff = -diff;
                            }

                            if (diff < bestBandDiff || (diff == bestBandDiff && state->pointers[i].lastCalledTime < oldestCall)) {
                                bestBandDiff = diff;
                                oldestCall = state->pointers[i].lastCalledTime;
                                chosenPtr = i;
                            }
                        }
                    }

                    if (chosenPtr >= 0) {
                        state->pointers[chosenPtr].callFlash = 1.0f;
                        state->pointers[chosenPtr].lastCalledTime = state->elapsedTime;
                        state->bandCallCooldown[b] = 0.25f;

                        int hop1 = PickNextNodeInChainOrNetwork(state, chosenPtr, -1);
                        if (hop1 >= 0) {
                            ScheduleImpulseStep(state, chosenPtr, hop1, 0.07f);

                            if (curRaw > thresh * 1.4f) {
                                int hop2 = PickNextNodeInChainOrNetwork(state, hop1, chosenPtr);
                                if (hop2 >= 0) {
                                    ScheduleImpulseStep(state, hop1, hop2, 0.15f);

                                    if (curRaw > thresh * 2.0f) {
                                        int hop3 = PickNextNodeInChainOrNetwork(state, hop2, hop1);
                                        if (hop3 >= 0) {
                                            ScheduleImpulseStep(state, hop2, hop3, 0.23f);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                state->prevBandRaw[b] = curRaw;
            }
        }
    }
}

void DrawTelemetryVisualizer(
    const RenderState *state,
    const ImageFeatureMap *map,
    float imageVisibility
) {
    if (state != NULL) {
        float imgAspect = 16.0f / 9.0f;
        if (state->hasImageTexture && state->origImageHeight > 0) {
            imgAspect = (float)state->origImageWidth / (float)state->origImageHeight;
        } else if (map != NULL && map->aspectRatio > 0.05f) {
            imgAspect = map->aspectRatio;
        }

        float rectX = 0.0f;
        float rectY = 0.0f;
        float rectW = 0.0f;
        float rectH = 0.0f;
        ComputeFrameRect(state->width, state->height, state->guiVisible, imgAspect, &rectX, &rectY, &rectW, &rectH);

        if (state->hasImageTexture && imageVisibility > 0.01f) {
            Rectangle src = { 0.0f, 0.0f, (float)state->imageTexture.width, (float)state->imageTexture.height };
            Rectangle dst = { rectX, rectY, rectW, rectH };
            DrawTexturePro(state->imageTexture, src, dst, (Vector2){ 0.0f, 0.0f }, 0.0f, Fade(WHITE, Clamp01(imageVisibility)));
        }

        if (state->guiVisible) {
            float flashBoost = sBypassGlitch ? 0.0f : (state->commitFlash * 0.65f);
            float frameAlpha = 0.24f + flashBoost;
            DrawRectangleLines((int)rectX, (int)rectY, (int)rectW, (int)rectH, Fade(WHITE, frameAlpha));
        }

        if (sShowPointers) {
            Color tickCol = Fade(WHITE, 0.14f);
            for (int c = 1; c < 6; c++) {
                int gx = (int)(rectX + (rectW * (float)c) / 6.0f);
                for (int r = 1; r < 6; r++) {
                    int gy = (int)(rectY + (rectH * (float)r) / 6.0f);
                    DrawLine(gx - 3, gy, gx + 3, gy, tickCol);
                    DrawLine(gx, gy - 3, gx, gy + 3, tickCol);
                }
            }

            for (int i = 0; i < MAX_POINTERS; i++) {
                const TargetPointer *ptr = &state->pointers[i];
                if (ptr->active && ptr->netLink >= 0 && ptr->netLink < MAX_POINTERS && state->pointers[ptr->netLink].active) {
                    const TargetPointer *other = &state->pointers[ptr->netLink];
                    float linkVis = (ptr->visibility < other->visibility) ? ptr->visibility : other->visibility;
                    Vector2 pA = { rectX + ptr->nx * rectW, rectY + ptr->ny * rectH };
                    Vector2 pB = { rectX + other->nx * rectW, rectY + other->ny * rectH };

                    float netAlpha = (0.22f + ptr->netLinkFlash * 0.68f) * linkVis;
                    DrawLineV(pA, pB, Fade(WHITE, netAlpha));
                }
            }

            for (int i = 0; i < MAX_POINTERS; i++) {
                const TargetPointer *ptr = &state->pointers[i];
                if (ptr->active && ptr->chainNext >= 0 && ptr->chainNext < MAX_POINTERS && state->pointers[ptr->chainNext].active) {
                    const TargetPointer *nextPtr = &state->pointers[ptr->chainNext];
                    float linkVis = (ptr->visibility < nextPtr->visibility) ? ptr->visibility : nextPtr->visibility;
                    Vector2 pA = { rectX + ptr->nx * rectW, rectY + ptr->ny * rectH };
                    Vector2 pB = { rectX + nextPtr->nx * rectW, rectY + nextPtr->ny * rectH };

                    float chainAlpha = (0.44f + ptr->chainNextFlash * 0.56f) * linkVis;
                    float thickness = 1.25f + ptr->chainNextFlash * 0.85f;
                    DrawLineEx(pA, pB, thickness, Fade(WHITE, chainAlpha));
                }
            }

            for (int i = 0; i < MAX_POINTERS; i++) {
                const TargetPointer *ptr = &state->pointers[i];
                if (ptr->active && ptr->visibility > 0.01f) {
                    float vis = ptr->visibility;
                    Vector2 pos = { rectX + ptr->nx * rectW, rectY + ptr->ny * rectH };
                    float maxAct = (ptr->callFlash > ptr->receiveFlash) ? ptr->callFlash : ptr->receiveFlash;

                    DrawRefinedSquarePointer(pos, vis, ptr->callFlash, ptr->receiveFlash);

                    bool alignLeft = (pos.x > rectX + rectW - 92.0f);
                    int elbowX = alignLeft ? ((int)pos.x - 10) : ((int)pos.x + 10);
                    int elbowY = (pos.y < rectY + 14.0f) ? ((int)pos.y + 8) : ((int)pos.y - 8);
                    int labelX = alignLeft ? (elbowX - 66) : (elbowX + 4);
                    int labelY = elbowY - 5;

                    Color leaderCol = Fade(WHITE, (0.45f + maxAct * 0.55f) * vis);
                    int startX = (int)pos.x + (alignLeft ? -5 : 5);
                    int startY = (int)pos.y + (elbowY > (int)pos.y ? 5 : -5);
                    int endX = alignLeft ? (elbowX - 4) : (elbowX + 4);

                    DrawLine(startX, startY, elbowX, elbowY, leaderCol);
                    DrawLine(elbowX, elbowY, endX, elbowY, leaderCol);

                    const char *coordStr = TextFormat("X:%04d Y:%04d", ptr->origX, ptr->origY);
                    DrawText(coordStr, labelX + 1, labelY + 1, 10, Fade(BLACK, 0.85f * vis));
                    DrawText(coordStr, labelX, labelY, 10, Fade(WHITE, vis));
                }
            }
        }
    }
}

void UnloadTelemetryVisualizer(RenderState *state) {
    if (state != NULL) {
        if (state->hasImageTexture) {
            UnloadTexture(state->imageTexture);
            state->hasImageTexture = false;
        }
        free(state->originalPixels);
        free(state->prevKeyframePixels);
        free(state->nextKeyframePixels);
        free(state->workingPixels);
        free(state->ghostPixels);
        free(state->subjectMask);
        free(state->elasticField);
        free(state->liveEdgeMap);
        free(state->ghostMask);
        free(state->prevSceneLuma);
        free(state->liveCandidates);

        state->originalPixels = NULL;
        state->prevKeyframePixels = NULL;
        state->nextKeyframePixels = NULL;
        state->workingPixels = NULL;
        state->ghostPixels = NULL;
        state->subjectMask = NULL;
        state->elasticField = NULL;
        state->liveEdgeMap = NULL;
        state->ghostMask = NULL;
        state->prevSceneLuma = NULL;
        state->liveCandidates = NULL;
    }
}