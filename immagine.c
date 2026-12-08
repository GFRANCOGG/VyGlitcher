#include "immagine.h"
#include <stdlib.h>
#include <math.h>
#include <stdbool.h>

typedef struct {
    int x;
    int y;
    float score;
} RidgeCandidate;

static float ComputeLuminance(Color c) {
    return 0.299f * (float)c.r + 0.587f * (float)c.g + 0.114f * (float)c.b;
}

static float ComputeChannelSobel(const float *buf, int width, int x, int y, float *outGx, float *outGy) {
    int rowTop = (y - 1) * width;
    int rowMid = y * width;
    int rowBot = (y + 1) * width;

    float tl = buf[rowTop + (x - 1)];
    float tc = buf[rowTop + x];
    float tr = buf[rowTop + (x + 1)];

    float ml = buf[rowMid + (x - 1)];
    float mr = buf[rowMid + (x + 1)];

    float bl = buf[rowBot + (x - 1)];
    float bc = buf[rowBot + x];
    float br = buf[rowBot + (x + 1)];

    *outGx = (tr + 2.0f * mr + br) - (tl + 2.0f * ml + bl);
    *outGy = (bl + 2.0f * bc + br) - (tl + 2.0f * tc + tr);

    return sqrtf((*outGx) * (*outGx) + (*outGy) * (*outGy));
}

static bool IsOnGradientRidge(const float *scoreMap, int width, int x, int y, float gx, float gy) {
    float center = scoreMap[y * width + x];
    if (center <= 0.0f) {
        return false;
    }

    float absGx = fabsf(gx);
    float absGy = fabsf(gy);
    int dx = 0;
    int dy = 0;

    if (absGx > absGy * 2.4142f) {
        dx = 1;
        dy = 0;
    } else if (absGy > absGx * 2.4142f) {
        dx = 0;
        dy = 1;
    } else if ((gx * gy) > 0.0f) {
        dx = 1;
        dy = 1;
    } else {
        dx = 1;
        dy = -1;
    }

    float n1 = scoreMap[(y - dy) * width + (x - dx)];
    float n2 = scoreMap[(y + dy) * width + (x + dx)];

    return (center >= n1 && center >= n2);
}

static int BandFromRelativeHeight(float relY) {
    float clamped = relY;
    if (clamped < 0.0f) {
        clamped = 0.0f;
    }
    if (clamped > 1.0f) {
        clamped = 1.0f;
    }

    int band = (int)((1.0f - clamped) * 5.99f);
    if (band < 0) {
        band = 0;
    }
    if (band > 5) {
        band = 5;
    }
    return band;
}

static float SmoothStep(float edge0, float edge1, float x) {
    float t = (x - edge0) / (edge1 - edge0);
    if (t < 0.0f) {
        t = 0.0f;
    }
    if (t > 1.0f) {
        t = 1.0f;
    }
    return t * t * (3.0f - 2.0f * t);
}

static void BuildIntegralImage(const float *src, double *sat, int width, int height) {
    for (int y = 0; y < height; y++) {
        double rowAcc = 0.0;
        int row = y * width;
        int prevRow = (y - 1) * width;
        for (int x = 0; x < width; x++) {
            rowAcc += (double)src[row + x];
            double above = (y > 0) ? sat[prevRow + x] : 0.0;
            sat[row + x] = rowAcc + above;
        }
    }
}

static float QueryIntegralMean(const double *sat, int width, int height, int cx, int cy, int rad) {
    int x0 = cx - rad - 1;
    int y0 = cy - rad - 1;
    int x1 = cx + rad;
    int y1 = cy + rad;

    if (x1 >= width) { x1 = width - 1; }
    if (y1 >= height) { y1 = height - 1; }

    int countX = x1 - ((x0 >= 0) ? x0 : -1);
    int countY = y1 - ((y0 >= 0) ? y0 : -1);
    int area = countX * countY;
    if (area <= 0) {
        return 0.0f;
    }

    double br = sat[y1 * width + x1];
    double bl = (x0 >= 0) ? sat[y1 * width + x0] : 0.0;
    double tr = (y0 >= 0) ? sat[y0 * width + x1] : 0.0;
    double tl = (x0 >= 0 && y0 >= 0) ? sat[y0 * width + x0] : 0.0;

    return (float)((br - bl - tr + tl) / (double)area);
}

void ComputeSubjectMaskAndEdges(
    const Color *pixels,
    int width,
    int height,
    float *outSubjectMask,
    float *outEdgeScoreMap
) {
    if (pixels == NULL || width < 10 || height < 10) {
        return;
    }

    int total = width * height;
    float *luma = (float *)malloc((size_t)total * sizeof(float));
    float *chanR = (float *)malloc((size_t)total * sizeof(float));
    float *chanG = (float *)malloc((size_t)total * sizeof(float));
    float *chanB = (float *)malloc((size_t)total * sizeof(float));
    float *bgDist = (float *)malloc((size_t)total * sizeof(float));
    float *edgeMag = (float *)malloc((size_t)total * sizeof(float));
    float *gradX = (float *)malloc((size_t)total * sizeof(float));
    float *gradY = (float *)malloc((size_t)total * sizeof(float));
    float *rawScore = (float *)malloc((size_t)total * sizeof(float));
    float *saliency = (float *)malloc((size_t)total * sizeof(float));
    double *satScratch = (double *)malloc((size_t)total * sizeof(double));

    if (luma != NULL && chanR != NULL && chanG != NULL && chanB != NULL &&
        bgDist != NULL && edgeMag != NULL && gradX != NULL && gradY != NULL &&
        rawScore != NULL && saliency != NULL && satScratch != NULL) {

        double sumR = 0.0;
        double sumG = 0.0;
        double sumB = 0.0;
        int borderSamples = 0;

        for (int x = 0; x < width; x++) {
            Color topC = pixels[x];
            Color botC = pixels[(height - 1) * width + x];
            sumR += (double)topC.r + (double)botC.r;
            sumG += (double)topC.g + (double)botC.g;
            sumB += (double)topC.b + (double)botC.b;
            borderSamples += 2;
        }
        for (int y = 1; y < height - 1; y++) {
            Color leftC = pixels[y * width];
            Color rightC = pixels[y * width + (width - 1)];
            sumR += (double)leftC.r + (double)rightC.r;
            sumG += (double)leftC.g + (double)rightC.g;
            sumB += (double)leftC.b + (double)rightC.b;
            borderSamples += 2;
        }

        float bgR = (borderSamples > 0) ? (float)(sumR / (double)borderSamples) : 0.0f;
        float bgG = (borderSamples > 0) ? (float)(sumG / (double)borderSamples) : 0.0f;
        float bgB = (borderSamples > 0) ? (float)(sumB / (double)borderSamples) : 0.0f;

        for (int i = 0; i < total; i++) {
            luma[i] = ComputeLuminance(pixels[i]);
            chanR[i] = (float)pixels[i].r;
            chanG[i] = (float)pixels[i].g;
            chanB[i] = (float)pixels[i].b;

            float dr = chanR[i] - bgR;
            float dg = chanG[i] - bgG;
            float db = chanB[i] - bgB;
            bgDist[i] = sqrtf(dr * dr + dg * dg + db * db) / 441.67f;

            edgeMag[i] = 0.0f;
            gradX[i] = 0.0f;
            gradY[i] = 0.0f;
            rawScore[i] = 0.0f;
            saliency[i] = 0.0f;
            if (outEdgeScoreMap != NULL) {
                outEdgeScoreMap[i] = 0.0f;
            }
        }

        for (int y = 1; y < height - 1; y++) {
            for (int x = 1; x < width - 1; x++) {
                float gx = 0.0f;
                float gy = 0.0f;
                float bestMag = ComputeChannelSobel(luma, width, x, y, &gx, &gy);
                float bestGx = gx;
                float bestGy = gy;

                float magR = ComputeChannelSobel(chanR, width, x, y, &gx, &gy) * 0.90f;
                if (magR > bestMag) { bestMag = magR; bestGx = gx; bestGy = gy; }

                float magG = ComputeChannelSobel(chanG, width, x, y, &gx, &gy) * 0.90f;
                if (magG > bestMag) { bestMag = magG; bestGx = gx; bestGy = gy; }

                float magB = ComputeChannelSobel(chanB, width, x, y, &gx, &gy) * 0.90f;
                if (magB > bestMag) { bestMag = magB; bestGx = gx; bestGy = gy; }

                int idx = y * width + x;
                edgeMag[idx] = bestMag;
                gradX[idx] = bestGx;
                gradY[idx] = bestGy;
            }
        }

        int detailRad = ((width < height) ? width : height) / 22;
        if (detailRad < 6) { detailRad = 6; }

        int surroundRad = ((width < height) ? width : height) / 8;
        if (surroundRad < 18) { surroundRad = 18; }

        float *localMagMean = (float *)malloc((size_t)total * sizeof(float));
        float *localGxMean = (float *)malloc((size_t)total * sizeof(float));
        float *localGyMean = (float *)malloc((size_t)total * sizeof(float));
        float *localColorSal = (float *)malloc((size_t)total * sizeof(float));

        if (localMagMean != NULL && localGxMean != NULL && localGyMean != NULL && localColorSal != NULL) {
            BuildIntegralImage(edgeMag, satScratch, width, height);
            for (int y = 0; y < height; y++) {
                int row = y * width;
                for (int x = 0; x < width; x++) {
                    localMagMean[row + x] = QueryIntegralMean(satScratch, width, height, x, y, detailRad);
                }
            }

            BuildIntegralImage(gradX, satScratch, width, height);
            for (int y = 0; y < height; y++) {
                int row = y * width;
                for (int x = 0; x < width; x++) {
                    localGxMean[row + x] = QueryIntegralMean(satScratch, width, height, x, y, detailRad);
                }
            }

            BuildIntegralImage(gradY, satScratch, width, height);
            for (int y = 0; y < height; y++) {
                int row = y * width;
                for (int x = 0; x < width; x++) {
                    localGyMean[row + x] = QueryIntegralMean(satScratch, width, height, x, y, detailRad);
                }
            }

            BuildIntegralImage(chanR, satScratch, width, height);
            for (int y = 0; y < height; y++) {
                int row = y * width;
                for (int x = 0; x < width; x++) {
                    float avgR = QueryIntegralMean(satScratch, width, height, x, y, surroundRad);
                    float diffR = chanR[row + x] - avgR;
                    localColorSal[row + x] = diffR * diffR;
                }
            }

            BuildIntegralImage(chanG, satScratch, width, height);
            for (int y = 0; y < height; y++) {
                int row = y * width;
                for (int x = 0; x < width; x++) {
                    float avgG = QueryIntegralMean(satScratch, width, height, x, y, surroundRad);
                    float diffG = chanG[row + x] - avgG;
                    localColorSal[row + x] += diffG * diffG;
                }
            }

            BuildIntegralImage(chanB, satScratch, width, height);
            for (int y = 0; y < height; y++) {
                int row = y * width;
                for (int x = 0; x < width; x++) {
                    float avgB = QueryIntegralMean(satScratch, width, height, x, y, surroundRad);
                    float diffB = chanB[row + x] - avgB;
                    float totalDiff = sqrtf(localColorSal[row + x] + diffB * diffB) / 441.67f;
                    localColorSal[row + x] = totalDiff;
                }
            }

            float maxSal = 0.001f;
            float invW = 1.0f / (float)(width - 1);
            float invH = 1.0f / (float)(height - 1);

            for (int y = 0; y < height; y++) {
                float ny = (float)y * invH;
                float marginV = SmoothStep(0.03f, 0.14f, ny) * SmoothStep(0.03f, 0.14f, 1.0f - ny);
                int row = y * width;
                for (int x = 0; x < width; x++) {
                    float nx = (float)x * invW;
                    float marginH = SmoothStep(0.03f, 0.14f, nx) * SmoothStep(0.03f, 0.14f, 1.0f - nx);
                    int idx = row + x;

                    float magM = localMagMean[idx];
                    float vecM = sqrtf(localGxMean[idx] * localGxMean[idx] + localGyMean[idx] * localGyMean[idx]);
                    float isotropy = (magM > 2.0f) ? (1.0f - (vecM / (magM + 0.01f))) : 0.0f;
                    if (isotropy < 0.0f) { isotropy = 0.0f; }

                    float detailScore = (magM / 180.0f) * (0.20f + isotropy * 1.35f);
                    if (detailScore > 1.2f) { detailScore = 1.2f; }

                    float colorScore = localColorSal[idx] * 1.45f;
                    float bgBonus = 0.55f + bgDist[idx] * 0.65f;

                    float sal = (detailScore * 0.64f + colorScore * 0.36f) * bgBonus * marginH * marginV;
                    saliency[idx] = sal;
                    if (sal > maxSal) {
                        maxSal = sal;
                    }
                }
            }

            float invMaxSal = 1.0f / maxSal;
            for (int i = 0; i < total; i++) {
                float normSal = saliency[i] * invMaxSal;
                float focused = SmoothStep(0.32f, 0.76f, normSal);
                saliency[i] = focused;
                if (outSubjectMask != NULL) {
                    outSubjectMask[i] = focused;
                }
            }
        }

        if (localColorSal != NULL) { free(localColorSal); }
        if (localGyMean != NULL) { free(localGyMean); }
        if (localGxMean != NULL) { free(localGxMean); }
        if (localMagMean != NULL) { free(localMagMean); }

        double scoreSum = 0.0;
        int validCount = 0;

        for (int y = 3; y < height - 3; y++) {
            for (int x = 3; x < width - 3; x++) {
                int idx = y * width + x;
                float mag = edgeMag[idx];

                if (mag > 34.0f) {
                    float maxBg = 0.0f;
                    float minBg = 1.0f;

                    for (int dy = -2; dy <= 2; dy++) {
                        int row = (y + dy) * width;
                        for (int dx = -2; dx <= 2; dx++) {
                            float distVal = bgDist[row + (x + dx)];
                            if (distVal > maxBg) { maxBg = distVal; }
                            if (distVal < minBg) { minBg = distVal; }
                        }
                    }

                    float silhouetteJump = maxBg - minBg;
                    float salWeight = 0.28f + saliency[idx] * 1.45f;
                    if (maxBg >= 0.06f || mag >= 105.0f) {
                        float sc = mag * (0.20f + maxBg * 1.15f + silhouetteJump * 1.75f) * salWeight;
                        rawScore[idx] = sc;
                        scoreSum += (double)sc;
                        validCount++;
                    }
                }
            }
        }

        if (outEdgeScoreMap != NULL) {
            float refScale = (validCount > 0) ? (float)(scoreSum / (double)validCount) * 2.0f : 120.0f;
            if (refScale < 75.0f) {
                refScale = 75.0f;
            }
            float invRef = 1.0f / refScale;

            for (int y = 4; y < height - 4; y++) {
                for (int x = 4; x < width - 4; x++) {
                    int idx = y * width + x;
                    if (IsOnGradientRidge(rawScore, width, x, y, gradX[idx], gradY[idx])) {
                        float normVal = rawScore[idx] * invRef;
                        if (normVal > 1.0f) {
                            normVal = 1.0f;
                        }
                        outEdgeScoreMap[idx] = normVal;
                    }
                }
            }
        }
    }

    if (satScratch != NULL) { free(satScratch); }
    if (saliency != NULL) { free(saliency); }
    if (rawScore != NULL) { free(rawScore); }
    if (gradY != NULL) { free(gradY); }
    if (gradX != NULL) { free(gradX); }
    if (edgeMag != NULL) { free(edgeMag); }
    if (bgDist != NULL) { free(bgDist); }
    if (chanB != NULL) { free(chanB); }
    if (chanG != NULL) { free(chanG); }
    if (chanR != NULL) { free(chanR); }
    if (luma != NULL) { free(luma); }
}

void BuildElasticSubjectField(
    const float *subjectMask,
    int width,
    int height,
    float *outElasticField
) {
    if (subjectMask == NULL || outElasticField == NULL || width < 10 || height < 10) {
        return;
    }

    int total = width * height;
    float *tempBuf = (float *)malloc((size_t)total * sizeof(float));
    if (tempBuf == NULL) {
        for (int i = 0; i < total; i++) {
            outElasticField[i] = subjectMask[i];
        }
        return;
    }

    for (int i = 0; i < total; i++) {
        outElasticField[i] = subjectMask[i];
    }

    int blurRadius = (width < height ? width : height) / 16;
    if (blurRadius < 7) {
        blurRadius = 7;
    }

    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < height; y++) {
            int row = y * width;
            for (int x = 0; x < width; x++) {
                int x0 = x - blurRadius;
                int x1 = x + blurRadius;
                if (x0 < 0) { x0 = 0; }
                if (x1 >= width) { x1 = width - 1; }

                float acc = 0.0f;
                int cnt = 0;
                for (int k = x0; k <= x1; k += 2) {
                    acc += outElasticField[row + k];
                    cnt++;
                }
                tempBuf[row + x] = (cnt > 0) ? (acc / (float)cnt) : 0.0f;
            }
        }

        for (int y = 0; y < height; y++) {
            int y0 = y - blurRadius;
            int y1 = y + blurRadius;
            if (y0 < 0) { y0 = 0; }
            if (y1 >= height) { y1 = height - 1; }

            int row = y * width;
            for (int x = 0; x < width; x++) {
                float acc = 0.0f;
                int cnt = 0;
                for (int k = y0; k <= y1; k += 2) {
                    acc += tempBuf[k * width + x];
                    cnt++;
                }
                float val = (cnt > 0) ? (acc / (float)cnt) : 0.0f;
                float combined = val * 1.15f + subjectMask[row + x] * 0.65f;
                if (combined > 1.0f) {
                    combined = 1.0f;
                }
                outElasticField[row + x] = combined;
            }
        }
    }

    float invW = 1.0f / (float)(width - 1);
    float invH = 1.0f / (float)(height - 1);
    for (int y = 0; y < height; y++) {
        float ny = (float)y * invH;
        float marginV = SmoothStep(0.02f, 0.11f, ny) * SmoothStep(0.02f, 0.11f, 1.0f - ny);
        int row = y * width;
        for (int x = 0; x < width; x++) {
            float nx = (float)x * invW;
            float marginH = SmoothStep(0.02f, 0.11f, nx) * SmoothStep(0.02f, 0.11f, 1.0f - nx);
            outElasticField[row + x] *= (marginH * marginV);
        }
    }

    free(tempBuf);
}

int FillFeatureArrayFromEdgeGrid(
    const float *edgeScoreMap,
    int width,
    int height,
    int origWidth,
    int origHeight,
    FeaturePoint *outPoints,
    int maxFeatures
) {
    if (edgeScoreMap == NULL || outPoints == NULL || width < 10 || height < 10 || maxFeatures < 16) {
        return 0;
    }

    int ridgeCount = 0;
    for (int y = 4; y < height - 4; y++) {
        for (int x = 4; x < width - 4; x++) {
            if (edgeScoreMap[y * width + x] > 0.14f) {
                ridgeCount++;
            }
        }
    }

    int finalCount = 0;
    if (ridgeCount > 0) {
        RidgeCandidate *candidates = (RidgeCandidate *)malloc((size_t)ridgeCount * sizeof(RidgeCandidate));
        if (candidates != NULL) {
            int cIdx = 0;
            for (int y = 4; y < height - 4; y++) {
                for (int x = 4; x < width - 4; x++) {
                    float sc = edgeScoreMap[y * width + x];
                    if (sc > 0.14f && cIdx < ridgeCount) {
                        candidates[cIdx].x = x;
                        candidates[cIdx].y = y;
                        candidates[cIdx].score = sc;
                        cIdx++;
                    }
                }
            }

            for (int i = 1; i < cIdx; i++) {
                RidgeCandidate key = candidates[i];
                int j = i - 1;
                while (j >= 0 && candidates[j].score < key.score) {
                    candidates[j + 1] = candidates[j];
                    j--;
                }
                candidates[j + 1] = key;
            }

            finalCount = (cIdx < maxFeatures) ? cIdx : maxFeatures;

            float invW = 1.0f / (float)(width - 1);
            float invH = 1.0f / (float)(height - 1);

            float minNormY = 1.0f;
            float maxNormY = 0.0f;
            for (int k = 0; k < finalCount; k++) {
                float ny = (float)candidates[k].y * invH;
                if (ny < minNormY) { minNormY = ny; }
                if (ny > maxNormY) { maxNormY = ny; }
            }
            float spanY = maxNormY - minNormY;

            for (int k = 0; k < finalCount; k++) {
                int px = candidates[k].x;
                int py = candidates[k].y;

                float normX = (float)px * invW;
                float normY = (float)py * invH;
                float relY = (spanY > 0.005f) ? ((normY - minNormY) / spanY) : 0.5f;

                outPoints[k].nx = normX;
                outPoints[k].ny = normY;
                outPoints[k].relY = relY;
                outPoints[k].origX = (int)(normX * (float)(origWidth - 1));
                outPoints[k].origY = (int)(normY * (float)(origHeight - 1));
                outPoints[k].borderScore = candidates[k].score;
                outPoints[k].preferredBand = BandFromRelativeHeight(relY);
            }

            free(candidates);
        }
    }

    return finalCount;
}

ImageFeatureMap BuildFeatureMapFromEdgeGrid(
    const float *edgeScoreMap,
    int width,
    int height,
    int origWidth,
    int origHeight,
    int maxFeatures
) {
    ImageFeatureMap map = { NULL, 0, origWidth, origHeight, 1.0f };
    if (origHeight > 0) {
        map.aspectRatio = (float)origWidth / (float)origHeight;
    }

    if (edgeScoreMap != NULL && width >= 10 && height >= 10 && maxFeatures >= 16) {
        map.points = (FeaturePoint *)malloc((size_t)maxFeatures * sizeof(FeaturePoint));
        if (map.points != NULL) {
            map.count = FillFeatureArrayFromEdgeGrid(
                edgeScoreMap,
                width,
                height,
                origWidth,
                origHeight,
                map.points,
                maxFeatures
            );
        }
    }

    return map;
}

ImageFeatureMap LoadImageFeatureMap(const char *filePath, int maxFeatures) {
    ImageFeatureMap map = { NULL, 0, 1, 1, 1.0f };

    if (filePath != NULL && maxFeatures > 16) {
        Image img = LoadImage(filePath);
        if (img.data != NULL && img.width > 10 && img.height > 10) {
            int origW = img.width;
            int origH = img.height;
            float aspect = (float)origW / (float)origH;

            int maxDim = (img.width > img.height) ? img.width : img.height;
            if (maxDim > 420) {
                int newW = 420;
                int newH = 420;
                if (img.width >= img.height) {
                    newH = (int)(420.0f / aspect);
                } else {
                    newW = (int)(420.0f * aspect);
                }
                if (newW < 24) { newW = 24; }
                if (newH < 24) { newH = 24; }
                ImageResize(&img, newW, newH);
            }

            int w = img.width;
            int h = img.height;
            Color *pixels = LoadImageColors(img);
            float *edgeGrid = (float *)malloc((size_t)(w * h) * sizeof(float));

            if (pixels != NULL && edgeGrid != NULL) {
                ComputeSubjectMaskAndEdges(pixels, w, h, NULL, edgeGrid);
                map = BuildFeatureMapFromEdgeGrid(edgeGrid, w, h, origW, origH, maxFeatures);
            }

            if (edgeGrid != NULL) { free(edgeGrid); }
            if (pixels != NULL) { UnloadImageColors(pixels); }
            UnloadImage(img);
        }
    }

    return map;
}

void UnloadImageFeatureMap(ImageFeatureMap *map) {
    if (map != NULL) {
        if (map->points != NULL) {
            free(map->points);
            map->points = NULL;
        }
        map->count = 0;
        map->origWidth = 1;
        map->origHeight = 1;
        map->aspectRatio = 1.0f;
    }
}