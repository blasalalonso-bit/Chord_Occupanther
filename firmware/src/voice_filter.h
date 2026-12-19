/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include "audio_pipeline.h"

/* Per-voice post-oscillator filters, fixed-point Q15, no floating point.
 * Pipeline position: OSC -> DC blocker -> Juno-106 style 4-pole TPT/ZDF LPF
 * (with 4-mode HPF pre-stage: flat/bass-boost/100Hz/250Hz) -> amplitude scale
 * -> dry/FX split. Coefficients updated once per audio block. */

/* 1-pole low-pass: y[n] = y[n-1] + alpha * (x[n] - y[n-1]).
 * alpha in Q15; ~23000 gives roughly a 15 kHz corner at 44.1 kHz. */
typedef struct {
    int32_t history;            /* y[n-1], Q15 */
    int16_t alpha_q15;          /* cutoff coefficient, Q15 */
} voice_lp_filter_t;

/* DC blocker: y[n] = x[n] - x[n-1] + R * y[n-1], R ~0.995 (Q15 = 32604). */
typedef struct {
    int32_t x1;                 /* x[n-1], Q15 */
    int32_t y1;                 /* y[n-1], Q15 */
} voice_dc_block_t;

#define VOICE_LP_ALPHA_Q15 23000    /* ~15 kHz corner at 44.1 kHz */
#define VOICE_DC_R_Q15 32604        /* ~0.995 pole */

static inline void voice_lp_init(voice_lp_filter_t *f)
{
    f->history = 0;
    f->alpha_q15 = VOICE_LP_ALPHA_Q15;
}

static inline void voice_lp_reset(voice_lp_filter_t *f)
{
    f->history = 0;
}

static inline int32_t voice_lp_process(voice_lp_filter_t *f, int32_t input)
{
    int32_t diff = input - f->history;
    int32_t inc = (int32_t)(((int64_t)diff * (int64_t)f->alpha_q15) >> 15);
    if (inc == 0 && diff != 0)
        f->history = input;        /* snap to input when sub-LSB increment stalls */
    else
        f->history += inc;
    if (f->history > AUDIO_Q15_MAX)
        f->history = AUDIO_Q15_MAX;
    else if (f->history < -32768)
        f->history = -32768;
    return f->history;
}

static inline void voice_dc_init(voice_dc_block_t *dc)
{
    dc->x1 = 0;
    dc->y1 = 0;
}

static inline void voice_dc_reset(voice_dc_block_t *dc)
{
    dc->x1 = 0;
    dc->y1 = 0;
}

static inline int32_t voice_dc_process(voice_dc_block_t *dc, int32_t input)
{
    int32_t output = input - dc->x1
                   + (int32_t)(((int64_t)VOICE_DC_R_Q15 * (int64_t)dc->y1) >> 15);
    if (output > AUDIO_Q15_MAX)
        output = AUDIO_Q15_MAX;
    else if (output < -32768)
        output = -32768;
    dc->x1 = input;
    dc->y1 = output;
    return output;
}
