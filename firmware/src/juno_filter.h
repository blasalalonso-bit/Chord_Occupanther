/* SPDX-License-Identifier: GPL-3.0-only */
/* Roland Juno-106 style filter for M-VAVE FM1 synthesizer (Jieli AC79 chip, Dinghy base, pi32v2 architecture)
 * Fixed-point Q15 arithmetic, block-rate coefficient updates, 4-pole TPT/ZDF LPF + 4-mode HPF pre-stage */

#pragma once

#include <stdint.h>
#include "audio_pipeline.h"

#define JUNO_HPF_MODE_FLAT       0u
#define JUNO_HPF_MODE_BASS_BOOST 1u
#define JUNO_HPF_MODE_100HZ      2u
#define JUNO_HPF_MODE_250HZ      3u
#define JUNO_HPF_MODES           4u

/* Precomputed Q15 HPF step coefficients: g = round((1 - exp(-2*pi*fc/44100)) * 32768) */
#define JUNO_HPF_G_100HZ_Q15  464   /* ~100.1 Hz @ 44.1 kHz */
#define JUNO_HPF_G_250HZ_Q15  1147  /* ~250.1 Hz @ 44.1 kHz */

#define JUNO_CUTOFF_STEPS        64u
#define JUNO_RES_STEPS           32u

/* Precomputed Q15 G = g / (1 + g) lookup table for 64 cutoff steps (~20 Hz to ~18 kHz at 44.1 kHz) */
static const uint16_t JUNO_TAN_LUT[JUNO_CUTOFF_STEPS] = {
       47,    52,    58,    64,    72,    80,    89,    99,
      110,   123,   137,   152,   170,   189,   210,   234,
      261,   290,   323,   359,   400,   445,   495,   550,
      612,   680,   756,   840,   933,  1036,  1150,  1276,
     1415,  1569,  1739,  1926,  2132,  2359,  2607,  2880,
     3179,  3505,  3862,  4250,  4673,  5132,  5630,  6168,
     6750,  7378,  8054,  8782,  9564, 10406, 11313, 12290,
    13348, 14499, 15760, 17157, 18727, 20529, 22656, 25268
};

typedef struct {
    int32_t s1, s2, s3, s4; /* 4-pole integrator states (Q27/Q28 internal precision) */
    int32_t hpf_z1;         /* Pre-filter HPF state */
} juno_filter_state_t;

typedef struct {
    int32_t g;              /* Tuning coefficient (Q15) */
    int32_t k;              /* Resonance feedback coefficient (Q15) */
    uint8_t hpf_mode;       /* HPF mode (0..3) */
} juno_filter_coeffs_t;

typedef struct {
    juno_filter_state_t state;
    juno_filter_coeffs_t coeffs;
    uint16_t cutoff_index;
    uint16_t resonance;
    uint8_t hpf_mode;
} juno_filter_t;

/* Q15 multiplication helper */
static inline int32_t juno_q15_mul(int16_t sample, int32_t coefficient) {
    return (int32_t)(((int64_t)sample * (int64_t)coefficient) >> 15);
}

/* Reset filter states to zero */
static inline void juno_filter_reset(juno_filter_t *filter) {
    filter->state.s1 = 0;
    filter->state.s2 = 0;
    filter->state.s3 = 0;
    filter->state.s4 = 0;
    filter->state.hpf_z1 = 0;
}

/* Block-rate coefficient calculator (called once per audio block to avoid inner-loop overhead) */
static inline void juno_filter_update_coeffs(juno_filter_t *filter) {
    if (filter->cutoff_index >= JUNO_CUTOFF_STEPS) {
        filter->cutoff_index = JUNO_CUTOFF_STEPS - 1;
    }
    
    // Fetch precomputed G = g / (1 + g) scaling parameter (strictly within Q15 0..32767)
    uint32_t raw_g = JUNO_TAN_LUT[filter->cutoff_index];
    filter->coeffs.g = (int32_t)raw_g;

    // Map resonance (0..32767) to feedback k
    filter->coeffs.k = ((int32_t)filter->resonance * 3) >> 1; 
    filter->coeffs.hpf_mode = filter->hpf_mode;
}

/* Initialize filter with default settings */
static inline void juno_filter_init(juno_filter_t *filter) {
    filter->cutoff_index = 48; // Bright default (~10 kHz)
    filter->resonance = 0;     // No resonance
    filter->hpf_mode = JUNO_HPF_MODE_FLAT;
    juno_filter_reset(filter);
    juno_filter_update_coeffs(filter);
}

/* Inner sample processing loop (4-mode HPF pre-stage + 4-pole TPT LPF cascade) */
static inline int16_t juno_filter_process_sample(juno_filter_t *filter, int16_t input) {
    juno_filter_state_t *st = &filter->state;
    const juno_filter_coeffs_t *c = &filter->coeffs;

    // 1. Pre-filter HPF / Juno Bass Compensation Stage
    int32_t hpf_out = input;
    if (c->hpf_mode == JUNO_HPF_MODE_BASS_BOOST) {
        // Mode 1: Bass boost shelf (1-pole LPF boost, unity-safe)
        st->hpf_z1 += ((int32_t)input - (st->hpf_z1 >> 15)) * 1147;
        hpf_out = audio_q15_saturate((int32_t)input + (st->hpf_z1 >> 16));
    } else if (c->hpf_mode == JUNO_HPF_MODE_100HZ) {
        // Mode 2: ~100 Hz 1-pole HPF (Q30 state prevents low-freq truncation grit)
        int32_t lpf = st->hpf_z1 >> 15;
        st->hpf_z1 += ((int32_t)input - lpf) * JUNO_HPF_G_100HZ_Q15;
        hpf_out = audio_q15_saturate((int32_t)input - (st->hpf_z1 >> 15));
    } else if (c->hpf_mode == JUNO_HPF_MODE_250HZ) {
        // Mode 3: ~250 Hz 1-pole HPF
        int32_t lpf = st->hpf_z1 >> 15;
        st->hpf_z1 += ((int32_t)input - lpf) * JUNO_HPF_G_250HZ_Q15;
        hpf_out = audio_q15_saturate((int32_t)input - (st->hpf_z1 >> 15));
    }

    // 2. 4-Pole Cascaded TPT / ZDF Low-Pass Filter Structure
    // Feedback calculation with resonance k (safely saturated)
    int32_t feedback = juno_q15_mul((int16_t)audio_q15_saturate(st->s4), c->k);
    int32_t u = audio_q15_saturate(hpf_out - feedback);

    int32_t g = c->g;
    
    // Stage 1
    int32_t delta1 = audio_q15_saturate(u - st->s1);
    int32_t v1 = (int32_t)(((int64_t)delta1 * g) >> 15);
    int32_t y1 = v1 + st->s1;
    st->s1 = audio_q15_saturate(y1 + v1);

    // Stage 2
    int32_t delta2 = audio_q15_saturate(y1 - st->s2);
    int32_t v2 = (int32_t)(((int64_t)delta2 * g) >> 15);
    int32_t y2 = v2 + st->s2;
    st->s2 = audio_q15_saturate(y2 + v2);

    // Stage 3
    int32_t delta3 = audio_q15_saturate(y2 - st->s3);
    int32_t v3 = (int32_t)(((int64_t)delta3 * g) >> 15);
    int32_t y3 = v3 + st->s3;
    st->s3 = audio_q15_saturate(y3 + v3);

    // Stage 4
    int32_t delta4 = audio_q15_saturate(y3 - st->s4);
    int32_t v4 = (int32_t)(((int64_t)delta4 * g) >> 15);
    int32_t y4 = v4 + st->s4;
    st->s4 = audio_q15_saturate(y4 + v4);

    return (int16_t)audio_q15_saturate(y4);
}

/* Setters for UI / Modulation binding */
static inline void juno_filter_set_cutoff(juno_filter_t *filter, uint16_t cutoff_index) {
    if (cutoff_index >= JUNO_CUTOFF_STEPS) cutoff_index = JUNO_CUTOFF_STEPS - 1;
    filter->cutoff_index = cutoff_index;
    juno_filter_update_coeffs(filter);
}

static inline void juno_filter_set_resonance(juno_filter_t *filter, uint16_t resonance) {
    if (resonance > 32767) resonance = 32767;
    filter->resonance = resonance;
    juno_filter_update_coeffs(filter);
}

static inline void juno_filter_set_hpf_mode(juno_filter_t *filter, uint8_t hpf_mode) {
    if (hpf_mode >= JUNO_HPF_MODES) hpf_mode = JUNO_HPF_MODES - 1;
    if (filter->hpf_mode != hpf_mode) {
        filter->state.hpf_z1 = 0;
    }
    filter->hpf_mode = hpf_mode;
    juno_filter_update_coeffs(filter);
}
