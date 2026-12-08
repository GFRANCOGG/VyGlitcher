#ifndef SPETTRO_H
#define SPETTRO_H

#include <stddef.h>

typedef struct {
    float bassi;
    float medi;
    float alti;
    float picco;
} BandeAudio;

void spettro_init(BandeAudio *stato);
void spettro_analizza(const float *campioni, size_t n, BandeAudio *stato);

#endif