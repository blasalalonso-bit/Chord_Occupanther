/* SPDX-License-Identifier: GPL-3.0-only */
#include "voice_lfo.h"

/* Fixed-point phase increment mapping constants:
 * Audio sample rate = 44100 Hz.
 * Phase accumulator is 32-bit (2^32 = 4294967296).
 * Phase increment per sample per Hz = 2^32 / 44100 = 97391.85... ~ 97392.
 * Range:
 *   Min rate: 0.05 Hz => 0.05 * 97392 = 4870 inc/sample
 *   Max rate: 25.0 Hz => 25.0 * 97392 = 2434800 inc/sample
 * Span: 2434800 - 4870 = 2429930.
 */
#define LFO_INC_MIN_PER_SAMPLE 4870u
#define LFO_INC_SPAN_PER_SAMPLE 2429930u

/* Smoothing shift factor for 1-pole filter:
 * y[n] += (target - y[n-1]) >> LFO_SMOOTH_SHIFT
 * At ~1378 blocks/sec, shift 3 gives ~8 blocks time constant (~6 ms),
 * effectively eliminating any clicks when switching destination between VCA and FX. */
#define LFO_SMOOTH_SHIFT 3u

/* Linear PRNG step */
static inline uint32_t voice_lfo_next_prng(uint32_t state)
{
    return state * 1664525u + 1013904223u;
}

/* Calculate 32-bit phase increment per audio block */
static inline uint32_t voice_lfo_calc_block_inc(uint16_t rate_q15, uint32_t block_size)
{
    /* Q15 multiplication without 64-bit division */
    uint32_t inc_per_sample = LFO_INC_MIN_PER_SAMPLE +
        (uint32_t)(((uint64_t)LFO_INC_SPAN_PER_SAMPLE * rate_q15) >> 15);
    return inc_per_sample * block_size;
}

/* Evaluate LFO waveform from existing Flash wavetables or PRNG */
static inline int16_t voice_lfo_eval_wave(voice_lfo_t *lfo, uint32_t phase_inc_block)
{
    uint32_t prev_phase = lfo->phase_accumulator;
    uint32_t next_phase = prev_phase + phase_inc_block;
    lfo->phase_accumulator = next_phase;

    switch (lfo->wave) {
        case LFO_WAVE_SINE:
            return va_osc_lookup_linear(va_wavetable_sine, next_phase);

        case LFO_WAVE_TRI:
            return va_osc_lookup_linear(va_wavetable_triangle, next_phase);

        case LFO_WAVE_SAW:
            return va_osc_lookup_linear(va_wavetable_saw, next_phase);

        case LFO_WAVE_SQUARE:
            return va_osc_lookup_linear(va_wavetable_square, next_phase);

        case LFO_WAVE_NOISE:
        default:
            /* Detect phase wrap around 2^32 for Sample-and-Hold */
            if (next_phase < prev_phase || lfo->noise_val == 0) {
                lfo->rng_state = voice_lfo_next_prng(lfo->rng_state);
                int32_t raw = (int32_t)(lfo->rng_state >> 16); /* 0..65535 */
                lfo->noise_val = (int16_t)(raw - 32768);       /* [-32768, 32767] */
            }
            return lfo->noise_val;
    }
}

void voice_lfo_system_init(voice_lfo_system_t *sys)
{
    uint8_t v, l;
    sys->clock_quarter_inc = clock_quarter_us_to_lfo_inc(500000u);
    sys->last_start_epoch = 0u;
    for (v = 0; v < VOICE_LFO_VOICE_COUNT; v++) {
        voice_lfo_voice_t *voice = &sys->voices[v];

        voice->smooth_vca_level = 0;
        voice->smooth_vca_pan = 0;
        voice->smooth_fx_level = 0;
        voice->smooth_fx_pan = 0;
        voice->mod_pitch_ratio_q15 = 0;
        voice->mod_pwm_sub_q15 = 0;
        voice->mod_cutoff_q15 = 0;

        for (l = 0; l < VOICE_LFO_COUNT_PER_VOICE; l++) {
            voice_lfo_t *lfo = &voice->lfo[l];
            lfo->wave = LFO_WAVE_TRI;
            lfo->rate_q15 = 8192; /* ~1-2 Hz default */
            lfo->phase_accumulator = 0;
            lfo->trig_mode = 0;
            lfo->sync_div = (l == 0u) ? (uint8_t)CLOCK_DIV_1_4 : (uint8_t)CLOCK_DIV_1_8;
            lfo->delay_samples = 0;
            lfo->delay_sample_counter = 0;
            lfo->delay_gain_q15 = 32767; /* Free-running by default */
            lfo->rng_state = 0x12345678u + (v * 0x9e3779b9u) + (l * 0x7feb352du);
            lfo->out_q15 = 0;
            lfo->noise_val = 0;

            lfo->dest_target = LFO_DEST_VCA;
            lfo->level_depth_q15 = 0;
            lfo->pan_depth_q15 = 0;

            lfo->tune_depth_q15 = 0;
            lfo->sub_pwm_depth_q15 = 0;
            lfo->cutoff_depth_q15 = 0;
        }
    }
}

void voice_lfo_note_on(voice_lfo_system_t *sys, uint8_t voice_idx)
{
    if (voice_idx >= VOICE_LFO_VOICE_COUNT)
        return;

    voice_lfo_voice_t *voice = &sys->voices[voice_idx];
    uint8_t l;
    for (l = 0; l < VOICE_LFO_COUNT_PER_VOICE; l++) {
        voice_lfo_t *lfo = &voice->lfo[l];
        lfo->delay_sample_counter = 0;
        lfo->delay_gain_q15 = 0;
        if (lfo->trig_mode & 1u) {
            lfo->phase_accumulator = 0;
            lfo->rng_state = voice_lfo_next_prng(lfo->rng_state);
            int32_t raw = (int32_t)(lfo->rng_state >> 16);
            lfo->noise_val = (int16_t)(raw - 32768);
        }
    }
}

void voice_lfo_set_clock(voice_lfo_system_t *sys, uint32_t quarter_inc_per_sample, uint32_t start_epoch)
{
    if (!sys)
        return;
    sys->clock_quarter_inc = quarter_inc_per_sample;
    if (start_epoch != sys->last_start_epoch) {
        uint8_t v, l;
        sys->last_start_epoch = start_epoch;
        for (v = 0; v < VOICE_LFO_VOICE_COUNT; v++) {
            for (l = 0; l < VOICE_LFO_COUNT_PER_VOICE; l++) {
                voice_lfo_t *lfo = &sys->voices[v].lfo[l];
                if (lfo->trig_mode & 2u) {
                    lfo->phase_accumulator = 0;
                }
            }
        }
    }
}

void voice_lfo_set_sync_div(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint8_t div_idx)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT && lfo_idx < VOICE_LFO_COUNT_PER_VOICE) {
        if (div_idx >= CLOCK_DIV_COUNT)
            div_idx = CLOCK_DIV_COUNT - 1u;
        sys->voices[voice_idx].lfo[lfo_idx].sync_div = div_idx;
    }
}

void voice_lfo_set_rate(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint32_t rate_q15)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT && lfo_idx < VOICE_LFO_COUNT_PER_VOICE) {
        if (rate_q15 > VOICE_LFO_Q15_MAX) rate_q15 = VOICE_LFO_Q15_MAX;
        sys->voices[voice_idx].lfo[lfo_idx].rate_q15 = (uint16_t)rate_q15;
    }
}

void voice_lfo_set_wave(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, voice_lfo_wave_t wave)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT && lfo_idx < VOICE_LFO_COUNT_PER_VOICE) {
        if (wave >= LFO_WAVE_COUNT) wave = LFO_WAVE_COUNT - 1;
        sys->voices[voice_idx].lfo[lfo_idx].wave = wave;
    }
}

void voice_lfo_set_retrigger(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint8_t retrigger)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT && lfo_idx < VOICE_LFO_COUNT_PER_VOICE) {
        if (retrigger >= LFO_MODE_COUNT)
            retrigger = LFO_MODE_COUNT - 1u;
        sys->voices[voice_idx].lfo[lfo_idx].trig_mode = retrigger;
    }
}

void voice_lfo_set_global_retrigger(voice_lfo_system_t *sys, uint8_t lfo_idx, uint8_t retrigger)
{
    if (lfo_idx >= VOICE_LFO_COUNT_PER_VOICE)
        return;
    if (retrigger >= LFO_MODE_COUNT)
        retrigger = LFO_MODE_COUNT - 1u;
    for (uint8_t v = 0; v < VOICE_LFO_VOICE_COUNT; v++) {
        sys->voices[v].lfo[lfo_idx].trig_mode = retrigger;
    }
}

void voice_lfo_set_delay(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t lfo_idx, uint32_t delay_ms)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT && lfo_idx < VOICE_LFO_COUNT_PER_VOICE) {
        /* 44100 Hz = 44.1 samples / ms */
        sys->voices[voice_idx].lfo[lfo_idx].delay_samples = delay_ms * 44u;
    }
}

void voice_lfo1_set_dest(voice_lfo_system_t *sys, uint8_t voice_idx, uint8_t dest_target)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT) {
        sys->voices[voice_idx].lfo[0].dest_target = dest_target ? 1u : 0u;
    }
}

void voice_lfo1_set_level_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT) {
        if (depth_q15 < 0) depth_q15 = 0;
        if (depth_q15 > VOICE_LFO_Q15_MAX) depth_q15 = VOICE_LFO_Q15_MAX;
        sys->voices[voice_idx].lfo[0].level_depth_q15 = (int16_t)depth_q15;
    }
}

void voice_lfo1_set_pan_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT) {
        if (depth_q15 < 0) depth_q15 = 0;
        if (depth_q15 > VOICE_LFO_Q15_MAX) depth_q15 = VOICE_LFO_Q15_MAX;
        sys->voices[voice_idx].lfo[0].pan_depth_q15 = (int16_t)depth_q15;
    }
}

void voice_lfo2_set_tune_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT) {
        if (depth_q15 < 0) depth_q15 = 0;
        if (depth_q15 > VOICE_LFO_Q15_MAX) depth_q15 = VOICE_LFO_Q15_MAX;
        sys->voices[voice_idx].lfo[1].tune_depth_q15 = (int16_t)depth_q15;
    }
}

void voice_lfo2_set_sub_pwm_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT) {
        if (depth_q15 < 0) depth_q15 = 0;
        if (depth_q15 > VOICE_LFO_Q15_MAX) depth_q15 = VOICE_LFO_Q15_MAX;
        sys->voices[voice_idx].lfo[1].sub_pwm_depth_q15 = (int16_t)depth_q15;
    }
}

void voice_lfo2_set_cutoff_depth(voice_lfo_system_t *sys, uint8_t voice_idx, int32_t depth_q15)
{
    if (voice_idx < VOICE_LFO_VOICE_COUNT) {
        if (depth_q15 < 0) depth_q15 = 0;
        if (depth_q15 > VOICE_LFO_Q15_MAX) depth_q15 = VOICE_LFO_Q15_MAX;
        sys->voices[voice_idx].lfo[1].cutoff_depth_q15 = (int16_t)depth_q15;
    }
}
void voice_lfo_process_block(voice_lfo_system_t *sys, uint32_t block_size)
{
    uint8_t v;
    for (v = 0; v < VOICE_LFO_VOICE_COUNT; v++) {
        voice_lfo_voice_t *voice = &sys->voices[v];

        /* --- 1. Process LFO 1 --- */
        voice_lfo_t *lfo1 = &voice->lfo[0];
        
        if (lfo1->delay_sample_counter < lfo1->delay_samples) {
            lfo1->delay_sample_counter += block_size;
            lfo1->delay_gain_q15 = 0;
        } else {
            /* Fade in over ~50ms = ~2205 samples.
             * 32767 / (2205 / block_size) = step size.
             * Assuming block size ~64, step is ~950. */
            uint32_t gain = (uint32_t)lfo1->delay_gain_q15 + (950 * block_size / 64);
            if (gain > 32767) gain = 32767;
            lfo1->delay_gain_q15 = (uint16_t)gain;
        }

        uint32_t inc1 = (lfo1->trig_mode & 2u)
            ? (clock_div_inc_per_sample(sys->clock_quarter_inc, lfo1->sync_div) * block_size)
            : voice_lfo_calc_block_inc(lfo1->rate_q15, block_size);
        int16_t out1_raw = voice_lfo_eval_wave(lfo1, inc1);
        int16_t out1 = (int16_t)(((int32_t)out1_raw * lfo1->delay_gain_q15) >> 15);
        lfo1->out_q15 = out1;

        /* Modulation depth scaling: out1 is [-32768, 32767], depth is [0, 32767] */
        int32_t target_mod_lvl = (int32_t)(((int32_t)out1 * (int32_t)lfo1->level_depth_q15) >> 15);
        int32_t target_mod_pan = (int32_t)(((int32_t)out1 * (int32_t)lfo1->pan_depth_q15) >> 15);

        int32_t target_vca_lvl = 0, target_vca_pan = 0;
        int32_t target_fx_lvl = 0, target_fx_pan = 0;

        if (lfo1->dest_target == LFO_DEST_VCA) {
            target_vca_lvl = target_mod_lvl;
            target_vca_pan = target_mod_pan;
        } else {
            target_fx_lvl = target_mod_lvl;
            target_fx_pan = target_mod_pan;
        }

        /* 1-pole low-pass smoothing across blocks eliminates switching zipper/click noise */
        voice->smooth_vca_level += (int16_t)((target_vca_lvl - voice->smooth_vca_level) >> LFO_SMOOTH_SHIFT);
        voice->smooth_vca_pan   += (int16_t)((target_vca_pan - voice->smooth_vca_pan) >> LFO_SMOOTH_SHIFT);
        voice->smooth_fx_level  += (int16_t)((target_fx_lvl - voice->smooth_fx_level) >> LFO_SMOOTH_SHIFT);
        voice->smooth_fx_pan    += (int16_t)((target_fx_pan - voice->smooth_fx_pan) >> LFO_SMOOTH_SHIFT);

        /* --- 2. Process LFO 2 --- */
        voice_lfo_t *lfo2 = &voice->lfo[1];
        
        if (lfo2->delay_sample_counter < lfo2->delay_samples) {
            lfo2->delay_sample_counter += block_size;
            lfo2->delay_gain_q15 = 0;
        } else {
            uint32_t gain = (uint32_t)lfo2->delay_gain_q15 + (950 * block_size / 64);
            if (gain > 32767) gain = 32767;
            lfo2->delay_gain_q15 = (uint16_t)gain;
        }

        uint32_t inc2 = (lfo2->trig_mode & 2u)
            ? (clock_div_inc_per_sample(sys->clock_quarter_inc, lfo2->sync_div) * block_size)
            : voice_lfo_calc_block_inc(lfo2->rate_q15, block_size);
        int16_t out2_raw = voice_lfo_eval_wave(lfo2, inc2);
        int16_t out2 = (int16_t)(((int32_t)out2_raw * lfo2->delay_gain_q15) >> 15);
        lfo2->out_q15 = out2;

        /* Pitch vibrato: max +-1 semitone range.
         * 1 semitone ratio is 2^(1/12) - 1 = 0.05946 => ~1948 in Q15. */
        int32_t raw_tune = ((int32_t)out2 * (int32_t)lfo2->tune_depth_q15) >> 15;
        voice->mod_pitch_ratio_q15 = (int16_t)(((int32_t)raw_tune * 1948) >> 15);

        /* Sub / PWM modulation: halved range [-16384, 16383] with optional 1-pole block smoothing */
        int32_t target_pwm_sub = ((int32_t)out2 * (int32_t)lfo2->sub_pwm_depth_q15) >> 16;
#if LFO_PWM_SMOOTH_ENABLED
        int32_t diff_pwm = target_pwm_sub - voice->mod_pwm_sub_q15;
        if (diff_pwm > 0) diff_pwm += (1 << LFO_PWM_SMOOTH_SHIFT) - 1;
        voice->mod_pwm_sub_q15 += (int16_t)(diff_pwm >> LFO_PWM_SMOOTH_SHIFT);
#else
        voice->mod_pwm_sub_q15 = (int16_t)target_pwm_sub;
#endif

        /* Filter cutoff modulation offset: range roughly -32 to +32 steps */
        int32_t cut_scaled = ((int32_t)out2 * (int32_t)lfo2->cutoff_depth_q15) >> 15;
        voice->mod_cutoff_q15 = (int16_t)(((int32_t)cut_scaled * 32) >> 15);

        /* CC11 and Aftertouch modulation application at control-rate block (unipolar Q15) */

    }
}

