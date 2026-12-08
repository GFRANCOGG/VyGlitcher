#include "spettro.h"
#include <math.h>
#include <stddef.h>

#define FFT_MAX_N 1024

#ifndef M_PI
#define PI 3.14159265358979323846f
#else
#define PI ((float)M_PI)
#endif

static float clamp_01(float val)
{
    if (val < 0.0f) {
        return 0.0f;
    }
    if (val > 1.0f) {
        return 1.0f;
    }
    return val;
}

static float smooth_banda(float attuale, float target, float attack, float release)
{
    float coeff = release;
    if (target > attuale) {
        coeff = attack;
    }
    return attuale + (target - attuale) * coeff;
}

static float calcola_media_bin(const float *mag, size_t start_bin, size_t end_bin, size_t max_bin)
{
    if (start_bin >= max_bin || start_bin > end_bin) {
        return 0.0f;
    }

    size_t limite = end_bin;
    if (limite >= max_bin) {
        limite = max_bin - 1;
    }

    float somma = 0.0f;
    size_t conteggio = 0;

    for (size_t k = start_bin; k <= limite; k++) {
        somma += mag[k];
        conteggio++;
    }

    if (conteggio > 0) {
        return somma / (float)conteggio;
    }
    return 0.0f;
}

void spettro_init(BandeAudio *stato)
{
    if (stato != NULL) {
        stato->bassi = 0.0f;
        stato->medi  = 0.0f;
        stato->alti  = 0.0f;
        stato->picco = 0.0f;
    }
}

void spettro_analizza(const float *campioni, size_t n, BandeAudio *stato)
{
    if (campioni == NULL || stato == NULL || n < 2 || n > FFT_MAX_N || (n & (n - 1)) != 0) {
        return;
    }

    float re[FFT_MAX_N];
    float im[FFT_MAX_N];
    float mag[FFT_MAX_N / 2];

    size_t bits = 0;
    size_t temp_n = n;
    while (temp_n > 1) {
        temp_n >>= 1;
        bits++;
    }

    /* 1. Finestra di Hann e rilevamento picco istantaneo */
    float picco_ist = 0.0f;
    float denom_hann = (float)(n - 1);

    for (size_t i = 0; i < n; i++) {
        float abs_val = fabsf(campioni[i]);
        if (abs_val > picco_ist) {
            picco_ist = abs_val;
        }

        float finestra = 0.5f * (1.0f - cosf((2.0f * PI * (float)i) / denom_hann));
        re[i] = campioni[i] * finestra;
        im[i] = 0.0f;
    }

    /* 2. Riordino bit-reversal */
    for (size_t i = 0; i < n; i++) {
        size_t rev = 0;
        size_t idx = i;

        for (size_t b = 0; b < bits; b++) {
            rev = (rev << 1) | (idx & 1u);
            idx >>= 1;
        }

        if (i < rev) {
            float scambio = re[i];
            re[i] = re[rev];
            re[rev] = scambio;
        }
    }

    /* 3. FFT Radix-2 iterativa (Cooley-Tukey) */
    for (size_t len = 2; len <= n; len <<= 1) {
        size_t half_len = len >> 1;
        float angolo = (-2.0f * PI) / (float)len;
        float w_step_re = cosf(angolo);
        float w_step_im = sinf(angolo);

        for (size_t gruppo = 0; gruppo < n; gruppo += len) {
            float w_re = 1.0f;
            float w_im = 0.0f;

            for (size_t coppia = 0; coppia < half_len; coppia++) {
                size_t pari = gruppo + coppia;
                size_t dispari = pari + half_len;

                float t_re = w_re * re[dispari] - w_im * im[dispari];
                float t_im = w_re * im[dispari] + w_im * re[dispari];

                re[dispari] = re[pari] - t_re;
                im[dispari] = im[pari] - t_im;
                re[pari]    = re[pari] + t_re;
                im[pari]    = im[pari] + t_im;

                float next_re = w_re * w_step_re - w_im * w_step_im;
                float next_im = w_re * w_step_im + w_im * w_step_re;
                w_re = next_re;
                w_im = next_im;
            }
        }
    }

    /* 4. Magnitudine dei bin utili e aggregazione nelle 3 bande */
    size_t half_n = n >> 1;
    float inv_half_n = 1.0f / (float)half_n;

    for (size_t k = 0; k < half_n; k++) {
        mag[k] = sqrtf(re[k] * re[k] + im[k] * im[k]) * inv_half_n;
    }

    float target_bassi = clamp_01(calcola_media_bin(mag, 1, 3, half_n) * 3.5f);
    float target_medi  = clamp_01(calcola_media_bin(mag, 4, 42, half_n) * 7.0f);
    float target_alti  = clamp_01(calcola_media_bin(mag, 43, 340, half_n) * 12.0f);
    float target_picco = clamp_01(picco_ist);

    /* 5. Smoothing Attack / Release */
    stato->bassi = smooth_banda(stato->bassi, target_bassi, 0.50f, 0.12f);
    stato->medi  = smooth_banda(stato->medi,  target_medi,  0.45f, 0.14f);
    stato->alti  = smooth_banda(stato->alti,  target_alti,  0.55f, 0.18f);
    stato->picco = smooth_banda(stato->picco, target_picco, 0.65f, 0.15f);
}