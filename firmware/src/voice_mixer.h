/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include "audio_pipeline.h"
#include "juno_filter.h"
#include "stereo_fx.h"

#define VOICE_MIXER_VOICES 4u
#define VOICE_MIXER_LEVEL_STEPS 9u
#define VOICE_MIXER_PAN_STEPS 5u
#define VOICE_MIXER_FX_STEPS 6u

typedef enum {
    VOICE_MIXER_FX_OUT = 5,
    VOICE_MIXER_FX_MINUS_24DB,
    VOICE_MIXER_FX_MINUS_12DB,
    VOICE_MIXER_FX_MINUS_6DB,
    VOICE_MIXER_FX_MINUS_3DB,
    VOICE_MIXER_FX_MINUS_1DB
} voice_mixer_fx_step_t;

typedef struct {
    int16_t left;
    int16_t right;
} pan_coeff_q15_t;

/* LEVEL discrete steps (OFF, -24..0 dB): Q15 multipliers, 32767 = unity */
static const int16_t LEVEL_Q15_TABLE[VOICE_MIXER_LEVEL_STEPS] = {
    0, 2067, 8227, 16413, 23170, 27588, 29192, 30885, 32767
};

/* PAN -3 dB constant-power law: Q15 (left, right) from hard left to hard right */
static const pan_coeff_q15_t PAN_LAW_Q15_TABLE[VOICE_MIXER_PAN_STEPS] = {
    {32767, 0}, {30273, 12539}, {23170, 23170}, {12539, 30273}, {0, 32767}
};

/* FX send preset attenuations (OUT, -24, -12, -6, -3, -1 dB): Q15 multipliers */
static const int16_t VOICE_MIXER_FX_SEND_Q15[VOICE_MIXER_FX_STEPS] = {
    0, 2067, 8227, 16413, 23170, 29192
};

typedef struct {
    volatile uint8_t level[VOICE_MIXER_VOICES];      /* LEVEL_Q15_TABLE index */
    volatile uint8_t pan[VOICE_MIXER_VOICES];        /* PAN_LAW_Q15_TABLE index */
    volatile uint8_t fx_send_step[VOICE_MIXER_VOICES];
    volatile int16_t level_q15[VOICE_MIXER_VOICES];
    volatile int16_t left_q15[VOICE_MIXER_VOICES];
    volatile int16_t right_q15[VOICE_MIXER_VOICES];
    volatile int16_t fx_send_q15[VOICE_MIXER_VOICES];
} voice_mixer_t;

static inline void voice_mixer_init(voice_mixer_t *mixer)
{
    uint32_t voice;
    for (voice = 0; voice < VOICE_MIXER_VOICES; voice++) {
        mixer->level[voice] = 4u;               /* -3 dB default */
        mixer->pan[voice] = 2u;                 /* center */
        mixer->fx_send_step[voice] = VOICE_MIXER_FX_OUT;
        mixer->level_q15[voice] = LEVEL_Q15_TABLE[3];
        mixer->left_q15[voice] = PAN_LAW_Q15_TABLE[2].left;
        mixer->right_q15[voice] = PAN_LAW_Q15_TABLE[2].right;
        mixer->fx_send_q15[voice] = VOICE_MIXER_FX_SEND_Q15[VOICE_MIXER_FX_OUT];
    }
}

static inline int voice_mixer_set_level(voice_mixer_t *mixer, uint32_t voice, int32_t step)
{
    if (voice >= VOICE_MIXER_VOICES)
        return -1;
    if (step < 0)
        step = 0;
    else if (step >= (int32_t)VOICE_MIXER_LEVEL_STEPS)
        step = VOICE_MIXER_LEVEL_STEPS - 1;
    mixer->level[voice] = (uint8_t)step;
    mixer->level_q15[voice] = LEVEL_Q15_TABLE[step];
    return 0;
}

static inline int voice_mixer_set_pan(voice_mixer_t *mixer, uint32_t voice, int32_t step)
{
    if (voice >= VOICE_MIXER_VOICES)
        return -1;
    if (step < 0)
        step = 0;
    else if (step >= (int32_t)VOICE_MIXER_PAN_STEPS)
        step = VOICE_MIXER_PAN_STEPS - 1;
    mixer->pan[voice] = (uint8_t)step;
    mixer->left_q15[voice] = PAN_LAW_Q15_TABLE[step].left;
    mixer->right_q15[voice] = PAN_LAW_Q15_TABLE[step].right;
    return 0;
}

static inline int voice_mixer_set_fx_send_step(voice_mixer_t *mixer,
                                               uint32_t voice, int32_t step)
{
    if (voice >= VOICE_MIXER_VOICES)
        return -1;
    if (step < 0)
        step = 0;
    else if (step > 48)
        step = 48;
    mixer->fx_send_step[voice] = (uint8_t)step;
    mixer->fx_send_q15[voice] = (int16_t)fx_send_step_to_q15(step);
    return 0;
}

static inline void voice_mixer_add_output(voice_mixer_t *mixer, uint32_t voice,
                                          int32_t sample, int32_t *stereo)
{
    stereo[0] += ((int32_t)sample * mixer->left_q15[voice]) >> 15;
    stereo[1] += ((int32_t)sample * mixer->right_q15[voice]) >> 15;
}

static inline void voice_mixer_add_fx_send(voice_mixer_t *mixer, uint32_t voice,
                                           int32_t sample, int32_t *fx_send)
{
    int16_t send = audio_q15_mul(sample, mixer->fx_send_q15[voice]);
    fx_send[0] += audio_q15_mul(send, mixer->left_q15[voice]);
    fx_send[1] += audio_q15_mul(send, mixer->right_q15[voice]);
}

static inline void voice_mixer_sync_pan_to_fx(voice_mixer_t *mixer, stereo_fx_t *fx, uint32_t voice)
{
    /* Update stereo_fx pan coefficients to match voice_mixer pan.
       This links the FX send pan to the voice pan setting. */
    fx->pan_left_q15[voice] = mixer->left_q15[voice];
    fx->pan_right_q15[voice] = mixer->right_q15[voice];
}

static inline void voice_mixer_finish_master(int32_t voice_sum[2],
                                              int32_t wet_q15,
                                              const int32_t fx_return[2])
{
    /* Scale the Wet parameter to 50% max (Q15 half-scale = 16384) */
    int32_t scaled_wet = wet_q15;
    
    /* voice_sum is Q15 per-voice accumulated.
       8 active voices max = 8 * 32767 = 262136.
       >> 3 gives 8-voice headroom (-18 dB), resulting in 32767 max.
       FX return is Q15; >> 18 total (>>15 for wet mix, >>3 for headroom) matches scale. */
    int32_t master_left = (voice_sum[0] >> 3) + (((fx_return[0] * scaled_wet) >> 15) >> 3);
    int32_t master_right = (voice_sum[1] >> 3) + (((fx_return[1] * scaled_wet) >> 15) >> 3);
    voice_sum[0] = audio_q15_soft_clip(master_left);
    voice_sum[1] = audio_q15_soft_clip(master_right);
}
