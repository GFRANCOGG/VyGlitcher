#ifndef IMMAGINE_H
#define IMMAGINE_H

#include "raylib.h"

typedef struct {
    float nx;
    float ny;
    float relY;
    int origX;
    int origY;
    float borderScore;
    int preferredBand;
} FeaturePoint;

typedef struct {
    FeaturePoint *points;
    int count;
    int origWidth;
    int origHeight;
    float aspectRatio;
} ImageFeatureMap;

void ComputeSubjectMaskAndEdges(
    const Color *pixels,
    int width,
    int height,
    float *outSubjectMask,
    float *outEdgeScoreMap
);

void BuildElasticSubjectField(
    const float *subjectMask,
    int width,
    int height,
    float *outElasticField
);

int FillFeatureArrayFromEdgeGrid(
    const float *edgeScoreMap,
    int width,
    int height,
    int origWidth,
    int origHeight,
    FeaturePoint *outPoints,
    int maxFeatures
);

ImageFeatureMap BuildFeatureMapFromEdgeGrid(
    const float *edgeScoreMap,
    int width,
    int height,
    int origWidth,
    int origHeight,
    int maxFeatures
);

ImageFeatureMap LoadImageFeatureMap(const char *filePath, int maxFeatures);
void UnloadImageFeatureMap(ImageFeatureMap *map);

#endif