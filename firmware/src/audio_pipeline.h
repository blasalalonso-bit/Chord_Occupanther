/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

#include "va_osc.h"

#define AUDIO_SAMPLE_RATE 44100u
#define AUDIO_Q15_MAX 32767
#define AUDIO_Q15_MIN (-32767)
#define VA_PHASE_NYQUIST 0x80000000u

static inline int16_t audio_q15_saturate(int32_t value)
{
    return (int16_t)(value > AUDIO_Q15_MAX ? AUDIO_Q15_MAX
                    : value < AUDIO_Q15_MIN ? AUDIO_Q15_MIN : value);
}

static inline int16_t q15_add_saturate(int32_t a, int32_t b)
{
    int32_t sum = a + b;
    if (sum > 32767)
        return 32767;
    if (sum < -32768)
        return -32768;
    return (int16_t)sum;
}

static inline int16_t audio_q15_mul(int16_t a, int16_t b)
{
    return audio_q15_saturate(((int32_t)a * b) >> 15);
}

static inline int16_t audio_q15_soft_clip(int32_t sample)
{
    const uint32_t knee = 24576u;
    const uint32_t knee_width = 16384u;
    uint32_t magnitude = sample < 0 ? 0u - (uint32_t)sample : (uint32_t)sample;
    uint32_t clipped;

    if (magnitude <= knee) {
        clipped = magnitude;
    } else {
        uint32_t over = magnitude - knee;
        if (over > knee_width)
            over = knee_width;
        clipped = knee + over - ((over * over) >> 15);
        if (clipped > AUDIO_Q15_MAX)
            clipped = AUDIO_Q15_MAX;
    }
    return (int16_t)(sample < 0 ? -(int32_t)clipped : (int32_t)clipped);
}

static inline void audio_pipeline_add_sample(int32_t *stereo, va_osc_t *osc,
                                              int16_t amplitude_q15)
{
    int32_t sample = audio_q15_mul(va_osc_process(osc), amplitude_q15);
    stereo[0] += sample;
    stereo[1] += sample;
}
