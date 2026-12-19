/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "audio_pipeline.h"
#include "va_osc.h"
#include "clock_engine.h"

#define VOICE_LFO_VOICE_COUNT 4u
#define VOICE_LFO_COUNT_PER_VOICE 2u
#define VOICE_LFO_TOTAL_COUNT (VOICE_LFO_VOICE_COUNT * VOICE_LFO_COUNT_PER_VOICE) /* 8 LFOs total */

/* Q15 constants */
#define VOICE_LFO_Q15_MAX 32767
#define VOICE_LFO_Q15_MIN (-32768)

/* LFO Waveforms */
typedef enum {
    LFO_WAVE_SINE = 0,
    LFO_WAVE_TRI = 1,
    LFO_WAVE_SAW = 2,
    LFO_WAVE_SQUARE = 3,
    LFO_WAVE_NOISE = 4,
    LFO_WAVE_COUNT = 5
} voice_lfo_wave_t;

/* LFO 1 Fixed Routing Target */
typedef enum {
    LFO_DEST_VCA = 0,   /* Direct voice Level and Pan */
    LFO_DEST_FX = 1     /* Stereo FX Send Level and Pan */
} voice_lfo_dest_t;

/* Sub/PWM modulation smoothing configuration */
#ifndef LFO_PWM_SMOOTH_ENABLED
#define LFO_PWM_SMOOTH_ENABLED 1
#endif

#ifndef LFO_PWM_SMOOTH_SHIFT
#define LFO_PWM_SMOOTH_SHIFT 3u
#endif

/* Individual LFO instance structure */
typedef struct {
    voice_lfo_wave_t wave;              /* SINE, TRI, SAW, SQUARE, NOISE */
    uint16_t rate_q15;                  /* 0..32767 mapping to ~0.05 Hz .. 25.0 Hz */
    uint32_t phase_accumulator;         /* 32-bit phase accumulator */
    uint8_t trig_mode;                  /* bit0: note-on retrigger, bit1: tempo sync */
    uint8_t sync_div;                   /* clock_div_t index (0..15) */
    uint32_t delay_samples;
    uint32_t delay_sample_counter;
    uint16_t delay_gain_q15;                     /* Note-on retrigger flag */
    uint32_t rng_state;                 /* Independent PRNG state per voice/LFO */
    int16_t out_q15;                    /* Current evaluated output sample in Q15 */
    int16_t noise_val;                  /* Bounded Q15 sample-and-hold noise value */

    /* Fixed Routing Parameters:
     * LFO 1 parameters: */
    uint8_t dest_target;                /* 0 = VCA, 1 = FX */
    int16_t level_depth_q15;            /* Modulation depth applied to Level (0..32767) */
    int16_t pan_depth_q15;              /* Modulation depth applied to Pan (0..32767) */

    /* LFO 2 parameters: */
    int16_t tune_depth_q15;             /* Vibrato/pitch modulation depth (0..32767) */
    int16_t sub_pwm_depth_q15;          /* Sub-osc mix / PWM modulation depth (0..32767) */
    int16_t cutoff_depth_q15;           /* Juno filter cutoff depth modulation (0..32767) */
} voice_lfo_t;

/* LFO Trigger / Sync Modes (bit0 = note-on retrigger, bit1 = tempo sync) */
typedef enum {
    LFO_MODE_FREE = 0,
    LFO_MODE_RETRIGGER = 1,
    LFO_MODE_SYNC = 2,
    LFO_MODE_SYNC_RETRIG = 3,
    LFO_MODE_COUNT = 4
} lfo_trig_mode_t;

typedef enum {
    MOD_DEST_OFF = 0,
    MOD_DEST_VOICE_CUTOFF = 1,
    MOD_DEST_LFO1_RATE = 2,
    MOD_DEST_LFO1_LVL = 3,
    MOD_DEST_LFO1_PAN = 4,
    MOD_DEST_LFO2_RATE = 5,
    MOD_DEST_LFO2_TUNE = 6,
    MOD_DEST_LFO2_PWM = 7,
    MOD_DEST_LFO2_CUT = 8
} mod_destination_t;

/* Pitch Bend Destinations */
typedef enum {
    PITCH_BEND_DEST_OFF = 0,
    PITCH_BEND_DEST_VOICE1 = 1,
    PITCH_BEND_DEST_VOICE2 = 2,
    PITCH_BEND_DEST_VOICE3 = 3,
    PITCH_BEND_DEST_VOICE4 = 4,
    PITCH_BEND_DEST_ALL = 5
} pitch_bend_dest_t;


/* Per-voice LFO container (holds LFO 1 and LFO 2 plus control-rate smoothing state) */
typedef struct {
    voice_lfo_t lfo[VOICE_LFO_COUNT_PER_VOICE]; /* lfo[0] = LFO 1, lfo[1] = LFO 2 */

    /* Smoothed modulation outputs for zipper/click-free destination switching */
    int16_t smooth_vca_level;
    int16_t smooth_vca_pan;
    int16_t smooth_fx_level;
    int16_t smooth_fx_pan;

    /* Pitch modulation ratio (Q15 signed offset ratio) */
    int16_t mod_pitch_ratio_q15;
    /* Sub/PWM modulation offset (half-range Q15 signed, roughly [-16384, 16383], 1-pole smoothed) */
    int16_t mod_pwm_sub_q15;
    /* Filter cutoff modulation offset (Q15 signed) */
    int16_t mod_cutoff_q15;
} voice_lfo_voice_t;

/* Global LFO system containing all 4 voices (8 LFOs total) */
typedef struct {
    voice_lfo_voice_t voices[VOICE_LFO_VOICE_COUNT];
    volatile uint32_t clock_quarter_inc;
    uint32_t last_start_epoch;
} voice_lfo_system_t;

/* System lifecycle and configuration */
void voice_lfo_system_init(voice_lfo_system_t *sys);
void voice_lfo_note_on(voice_lfo_system_t *sys, uint8_t voice_idx);
void voice_lfo_set_clock(voice_lfo_system_t *sys, uint32_t quarter_inc_per_sample, uint32_t start_epoch);

/* Parameter setters */
void voice_lfo_set_rate(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint32_t rate_q15);
void voice_lfo_set_sync_div(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint8_t div_idx);
void voice_lfo_set_wave(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, voice_lfo_wave_t wave);
void voice_lfo_set_retrigger(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint8_t retrigger);
void voice_lfo_set_delay(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint32_t delay_ms);
void voice_lfo_set_global_retrigger(voice_lfo_system_t *sys, uint8_t lfo_idx, uint8_t retrigger);

/* LFO 1 routing setters */
void voice_lfo1_set_dest(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t dest_target);
void voice_lfo1_set_level_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15);
void voice_lfo1_set_pan_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15);

/* LFO 2 routing setters */
void voice_lfo2_set_tune_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15);
void voice_lfo2_set_sub_pwm_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15);
void voice_lfo2_set_cutoff_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15);

/* Global MIDI CC11 & Aftertouch routing setters */

/* Control-rate block evaluation:
 * Advances phase accumulators, looks up Flash wavetables, generates S&H noise,
 * and updates smoothed modulation offsets for VCA, FX, and OSC. */
void voice_lfo_process_block(voice_lfo_system_t *sys, uint32_t block_size);
