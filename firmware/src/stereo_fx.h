/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include "audio_pipeline.h"
#include "clock_engine.h"

#ifndef STEREO_FX_BYPASS
#define STEREO_FX_BYPASS 0
#endif

#ifndef FX_MONO_DIAGNOSTIC
#define FX_MONO_DIAGNOSTIC 0
#endif

#ifndef FX_ZERO_FEEDBACK_DIAGNOSTIC
#define FX_ZERO_FEEDBACK_DIAGNOSTIC 0
#endif

#ifndef DINGHY_HOST
#if defined(__linux__)
#include <stddef.h>
void *memset(void *d, int c, size_t n);
#else
void *memset(void *d, int c, unsigned n);
#endif
#endif

#define STEREO_FX_MAX_DELAY_MS 750u
#define STEREO_FX_MAX_DELAY_FRAMES ((AUDIO_SAMPLE_RATE * STEREO_FX_MAX_DELAY_MS) / 1000u)
#define STEREO_FX_MIN_DELAY_MS 20u
#define STEREO_FX_SEND_VOICES 4u
#define STEREO_FX_MAX_CONCURRENT_SENDS (STEREO_FX_SEND_VOICES * 2u)
#define STEREO_FX_SEND_HEADROOM_Q15 4096
#define STEREO_FX_FEEDBACK_MAX_Q15 31129u

#define JUNO_CHORUS_BUF_FRAMES 512u
#define JUNO_CHORUS_BUF_MASK   (JUNO_CHORUS_BUF_FRAMES - 1u)
#define JUNO_CHORUS_CENTER_Q8  (148 * 256)
#define JUNO_CHORUS_MIN_Q8     (24 * 256)
#define JUNO_CHORUS_MAX_Q8     (480 * 256)

typedef enum {
    JUNO_CHORUS_OFF = 0,
    JUNO_CHORUS_I = 1,
    JUNO_CHORUS_II = 2,
    JUNO_CHORUS_I_II = 3,
    JUNO_CHORUS_COUNT = 4
} juno_chorus_mode_t;

typedef struct {
    int16_t *buffer;          /* interleaved L/R, JUNO_CHORUS_BUF_FRAMES * 2 */
    volatile uint8_t mode;    /* juno_chorus_mode_t */
    uint16_t write_ptr;
    uint32_t phase1;
    uint32_t phase2;
    int32_t cur_delay_l_q8;
    int32_t cur_delay_r_q8;
    int32_t step_l_q8;
    int32_t step_r_q8;
    int32_t lpf_l;
    int32_t lpf_r;
} juno_chorus_t;

typedef enum {
    STEREO_FX_STEREO = 0,
    STEREO_FX_ROUTING_COUNT = 1
} stereo_fx_routing_t;

typedef struct {
    int16_t *buffer;
    uint32_t capacity;
    uint32_t stride;
    uint32_t read_ptr;
    uint32_t write_ptr;
    uint32_t delay_frames;
    int32_t damp_state;
} fx_delay_line_t;

typedef struct {
    volatile uint32_t delay_frames;
    volatile uint16_t delay_ms;
    volatile uint16_t base_delay_frames;
    volatile int16_t flutter_depth_q15;
    volatile uint8_t flutter_amount;
    uint32_t flutter_phase;
    volatile int16_t feedback_q15;
    volatile uint8_t feedback_amount;
    volatile int16_t send_q15[STEREO_FX_SEND_VOICES];
    volatile uint8_t send_amount[STEREO_FX_SEND_VOICES];
    volatile uint8_t pan_step[STEREO_FX_SEND_VOICES];
    volatile int16_t pan_left_q15[STEREO_FX_SEND_VOICES];
    volatile int16_t pan_right_q15[STEREO_FX_SEND_VOICES];
    volatile int16_t wet_q15;
    volatile uint8_t wet_amount;
    volatile int16_t damping_q15;
    volatile uint8_t damping_amount;
    volatile uint8_t routing;
    volatile uint8_t delay_sync_mode;   /* 0 = MS, 1 = SYNC */
    volatile uint8_t delay_sync_div;    /* clock_div_t index (4..15) */
    volatile uint16_t target_delay_frames;
    volatile uint8_t delay_clamped;
    juno_chorus_t chorus;
    int16_t *delay_line;
    fx_delay_line_t channel[2];
} stereo_fx_t;

/* Pure-integer triangle LFO in Q15 [-32767..32767], no LUT required. */
static inline int16_t juno_chorus_tri_q15(uint32_t phase)
{
    uint32_t quad = phase >> 30;
    int32_t ramp = (int32_t)((phase >> 15) & 0x7FFFu);
    if (quad == 0u) return (int16_t)ramp;
    if (quad == 1u) return (int16_t)(32767 - ramp);
    if (quad == 2u) return (int16_t)(-ramp);
    return (int16_t)(ramp - 32767);
}

static inline void juno_chorus_init(juno_chorus_t *ch, int16_t *buffer)
{
    if (!ch)
        return;
    ch->buffer = buffer;
    ch->mode = (uint8_t)JUNO_CHORUS_OFF;
    ch->write_ptr = 0u;
    ch->phase1 = 0u;
    ch->phase2 = 0x40000000u;
    ch->cur_delay_l_q8 = JUNO_CHORUS_CENTER_Q8;
    ch->cur_delay_r_q8 = JUNO_CHORUS_CENTER_Q8;
    ch->step_l_q8 = 0;
    ch->step_r_q8 = 0;
    ch->lpf_l = 0;
    ch->lpf_r = 0;
    if (buffer) {
        memset(buffer, 0, sizeof(int16_t) * JUNO_CHORUS_BUF_FRAMES * 2u);
    }
}

static inline void juno_chorus_set_mode(juno_chorus_t *ch, uint8_t mode)
{
    if (!ch)
        return;
    if (mode >= JUNO_CHORUS_COUNT)
        mode = (uint8_t)JUNO_CHORUS_OFF;
    if (ch->mode == JUNO_CHORUS_OFF && mode != JUNO_CHORUS_OFF && ch->buffer) {
        memset(ch->buffer, 0, sizeof(int16_t) * JUNO_CHORUS_BUF_FRAMES * 2u);
        ch->write_ptr = 0u;
        ch->cur_delay_l_q8 = JUNO_CHORUS_CENTER_Q8;
        ch->cur_delay_r_q8 = JUNO_CHORUS_CENTER_Q8;
        ch->step_l_q8 = 0;
        ch->step_r_q8 = 0;
        ch->lpf_l = 0;
        ch->lpf_r = 0;
    }
    ch->mode = mode;
}

static inline void juno_chorus_process_block(juno_chorus_t *ch, uint16_t block_size)
{
    int32_t mod_q15, depth_q8, offset_q8, target_l, target_r;
    if (!ch || ch->mode == JUNO_CHORUS_OFF || !ch->buffer)
        return;

    /* ~0.51 Hz and ~0.86 Hz at 44.1 kHz */
    ch->phase1 += (uint32_t)block_size * 49670u;
    ch->phase2 += (uint32_t)block_size * 83757u;

    if (ch->mode == JUNO_CHORUS_I) {
        mod_q15 = juno_chorus_tri_q15(ch->phase1);
        depth_q8 = 68 * 256;
    } else if (ch->mode == JUNO_CHORUS_II) {
        mod_q15 = juno_chorus_tri_q15(ch->phase2);
        depth_q8 = 84 * 256;
    } else {
        mod_q15 = ((int32_t)juno_chorus_tri_q15(ch->phase1) +
                   (int32_t)juno_chorus_tri_q15(ch->phase2)) >> 1;
        depth_q8 = 100 * 256;
    }

    offset_q8 = (mod_q15 * depth_q8) >> 15;
    target_l = JUNO_CHORUS_CENTER_Q8 + offset_q8;
    target_r = JUNO_CHORUS_CENTER_Q8 - offset_q8;

    if (target_l < JUNO_CHORUS_MIN_Q8) target_l = JUNO_CHORUS_MIN_Q8;
    else if (target_l > JUNO_CHORUS_MAX_Q8) target_l = JUNO_CHORUS_MAX_Q8;
    if (target_r < JUNO_CHORUS_MIN_Q8) target_r = JUNO_CHORUS_MIN_Q8;
    else if (target_r > JUNO_CHORUS_MAX_Q8) target_r = JUNO_CHORUS_MAX_Q8;

    if (block_size > 0u) {
        ch->step_l_q8 = (target_l - ch->cur_delay_l_q8) / (int32_t)block_size;
        ch->step_r_q8 = (target_r - ch->cur_delay_r_q8) / (int32_t)block_size;
    } else {
        ch->cur_delay_l_q8 = target_l;
        ch->cur_delay_r_q8 = target_r;
        ch->step_l_q8 = 0;
        ch->step_r_q8 = 0;
    }
}

static inline int32_t stereo_fx_clamp_q15(int32_t value);

static inline void juno_chorus_process_sample(juno_chorus_t *ch,
                                              int32_t dry_l, int32_t dry_r,
                                              int32_t *out_l, int32_t *out_r)
{
    if (!ch || ch->mode == JUNO_CHORUS_OFF || !ch->buffer) {
        *out_l = dry_l;
        *out_r = dry_r;
        return;
    }

    uint32_t wp = (uint32_t)ch->write_ptr & JUNO_CHORUS_BUF_MASK;
    ch->buffer[wp * 2u] = (int16_t)stereo_fx_clamp_q15(dry_l);
    ch->buffer[wp * 2u + 1u] = (int16_t)stereo_fx_clamp_q15(dry_r);

    ch->cur_delay_l_q8 += ch->step_l_q8;
    ch->cur_delay_r_q8 += ch->step_r_q8;
    if (ch->cur_delay_l_q8 < JUNO_CHORUS_MIN_Q8) ch->cur_delay_l_q8 = JUNO_CHORUS_MIN_Q8;
    else if (ch->cur_delay_l_q8 > JUNO_CHORUS_MAX_Q8) ch->cur_delay_l_q8 = JUNO_CHORUS_MAX_Q8;
    if (ch->cur_delay_r_q8 < JUNO_CHORUS_MIN_Q8) ch->cur_delay_r_q8 = JUNO_CHORUS_MIN_Q8;
    else if (ch->cur_delay_r_q8 > JUNO_CHORUS_MAX_Q8) ch->cur_delay_r_q8 = JUNO_CHORUS_MAX_Q8;

    uint32_t dl_int = (uint32_t)(ch->cur_delay_l_q8 >> 8);
    int32_t dl_frac = ch->cur_delay_l_q8 & 0xFF;
    uint32_t idx_l0 = (wp - dl_int) & JUNO_CHORUS_BUF_MASK;
    uint32_t idx_l1 = (idx_l0 - 1u) & JUNO_CHORUS_BUF_MASK;
    int32_t s_l0 = (int32_t)ch->buffer[idx_l0 * 2u];
    int32_t s_l1 = (int32_t)ch->buffer[idx_l1 * 2u];
    int32_t wet_l = s_l0 + (((s_l1 - s_l0) * dl_frac) >> 8);

    uint32_t dr_int = (uint32_t)(ch->cur_delay_r_q8 >> 8);
    int32_t dr_frac = ch->cur_delay_r_q8 & 0xFF;
    uint32_t idx_r0 = (wp - dr_int) & JUNO_CHORUS_BUF_MASK;
    uint32_t idx_r1 = (idx_r0 - 1u) & JUNO_CHORUS_BUF_MASK;
    int32_t s_r0 = (int32_t)ch->buffer[idx_r0 * 2u + 1u];
    int32_t s_r1 = (int32_t)ch->buffer[idx_r1 * 2u + 1u];
    int32_t wet_r = s_r0 + (((s_r1 - s_r0) * dr_frac) >> 8);

    /* Warm BBD 1-pole LPF */
    ch->lpf_l += ((wet_l - ch->lpf_l) * 20000) >> 15;
    ch->lpf_r += ((wet_r - ch->lpf_r) * 20000) >> 15;

    int32_t dry_g = (ch->mode == JUNO_CHORUS_I_II) ? 22938 : 24576;
    int32_t wet_g = (ch->mode == JUNO_CHORUS_I_II) ? 22938 : 20480;
    *out_l = stereo_fx_clamp_q15(((dry_l * dry_g) + (ch->lpf_l * wet_g)) >> 15);
    *out_r = stereo_fx_clamp_q15(((dry_r * dry_g) + (ch->lpf_r * wet_g)) >> 15);

    ch->write_ptr = (uint16_t)((wp + 1u) & JUNO_CHORUS_BUF_MASK);
}

static inline int16_t stereo_fx_feedback_gain(uint32_t amount)
{
    if (amount > 127u)
        amount = 127u;
    return (int16_t)((amount * STEREO_FX_FEEDBACK_MAX_Q15 + 63u) / 127u);
}

static inline int32_t stereo_fx_clamp_q15(int32_t value)
{
    if (value > 32767)
        return 32767;
    if (value < -32768)
        return -32768;
    return value;
}

static inline uint32_t fx_delay_wrap_ptr(uint32_t ptr, uint32_t capacity)
{
    return capacity ? ptr % capacity : 0u;
}

static inline int32_t stereo_fx_feedback_sample(int32_t sample, int32_t gain_q15);
static inline int32_t stereo_fx_apply_damping(int32_t input, int32_t *state,
                                               int16_t coefficient_q15);

static inline void fx_delay_line_init(fx_delay_line_t *delay, int16_t *buffer,
                                      uint32_t capacity, uint32_t stride,
                                      uint32_t delay_frames)
{
    if (!delay)
        return;
    delay->buffer = buffer;
    delay->capacity = capacity;
    delay->stride = stride;
    delay->write_ptr = 0;
    delay->damp_state = 0;
    if (!capacity || !buffer || !stride) {
        delay->read_ptr = 0;
        delay->delay_frames = 0;
        return;
    }
    if (delay_frames < 1u)
        delay_frames = 1u;
    else if (delay_frames > capacity)
        delay_frames = capacity;
    delay->delay_frames = delay_frames;
    delay->read_ptr = (capacity - delay_frames) % capacity;
}

static inline void fx_delay_line_set_delay(fx_delay_line_t *delay,
                                           uint32_t delay_frames)
{
    if (!delay || !delay->buffer || !delay->capacity || !delay->stride)
        return;
    if (delay_frames < 1u)
        delay_frames = 1u;
    else if (delay_frames > delay->capacity)
        delay_frames = delay->capacity;
    delay->delay_frames = delay_frames;
    delay->write_ptr = fx_delay_wrap_ptr(delay->write_ptr, delay->capacity);
    delay->read_ptr = (delay->write_ptr + delay->capacity - delay_frames)
                    % delay->capacity;
}

static inline int32_t fx_delay_process_sample(fx_delay_line_t *delay,
                                               int32_t input_sample,
                                               int32_t feedback_q15,
                                               int32_t damp_coeff_q15)
{
    uint32_t read_ptr, write_ptr;
    int32_t delayed, damped_wet, feedback_val, write_val;
    int64_t write_sum;

    if (!delay || !delay->buffer || !delay->capacity || !delay->stride ||
        delay->capacity > STEREO_FX_MAX_DELAY_FRAMES || delay->stride > 2u)
        return 0;
    if (damp_coeff_q15 < 0)
        damp_coeff_q15 = 0;
    else if (damp_coeff_q15 > AUDIO_Q15_MAX)
        damp_coeff_q15 = AUDIO_Q15_MAX;

    read_ptr = fx_delay_wrap_ptr(delay->read_ptr, delay->capacity);
    write_ptr = fx_delay_wrap_ptr(delay->write_ptr, delay->capacity);
    delayed = stereo_fx_clamp_q15(delay->buffer[read_ptr * delay->stride]);
    damped_wet = stereo_fx_apply_damping(delayed, &delay->damp_state,
                                         (int16_t)damp_coeff_q15);
    feedback_val = stereo_fx_feedback_sample(damped_wet, feedback_q15);
    write_sum = (int64_t)input_sample + feedback_val;
    if (write_sum > 32767)
        write_val = 32767;
    else if (write_sum < -32768)
        write_val = -32768;
    else
        write_val = (int32_t)write_sum;
    delay->buffer[write_ptr * delay->stride] = (int16_t)write_val;
    delay->read_ptr = fx_delay_wrap_ptr(read_ptr + 1u, delay->capacity);
    delay->write_ptr = fx_delay_wrap_ptr(write_ptr + 1u, delay->capacity);
    return damped_wet;
}

static inline int32_t stereo_fx_scale_send_sum(int32_t sum)
{
    int32_t maximum =
        (int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX;
    if (sum > maximum)
        sum = maximum;
    else if (sum < -maximum)
        sum = -maximum;
    return (sum * STEREO_FX_SEND_HEADROOM_Q15) >> 15;
}

static inline int32_t stereo_fx_feedback_sample(int32_t sample, int32_t gain_q15)
{
    sample = stereo_fx_clamp_q15(sample);
    if (gain_q15 < 0)
        gain_q15 = 0;
    else if (gain_q15 > (int32_t)STEREO_FX_FEEDBACK_MAX_Q15)
        gain_q15 = (int32_t)STEREO_FX_FEEDBACK_MAX_Q15;
    return (sample * gain_q15) >> 15;
}

static inline int32_t stereo_fx_apply_damping(int32_t input, int32_t *state,
                                               int16_t coefficient_q15)
{
    int32_t difference, increment;
    input = stereo_fx_clamp_q15(input);
    *state = stereo_fx_clamp_q15(*state);
    if (coefficient_q15 < 0)
        coefficient_q15 = 0;
    else if (coefficient_q15 > AUDIO_Q15_MAX)
        coefficient_q15 = AUDIO_Q15_MAX;
    difference = input - *state;
    if (difference > 32767)
        difference = 32767;
    else if (difference < -32768)
        difference = -32768;
    increment = (difference * (int32_t)coefficient_q15) >> 15;
    *state = stereo_fx_clamp_q15(*state + increment);
    return *state;
}

static inline void stereo_fx_init(stereo_fx_t *fx, int16_t *delay_line)
{
    uint32_t i;
    fx->delay_line = delay_line;
    fx->delay_ms = 320u;
    fx->delay_frames = (AUDIO_SAMPLE_RATE * 320u) / 1000u;
    fx->base_delay_frames = (uint16_t)fx->delay_frames;
    fx->flutter_depth_q15 = 0;
    fx->flutter_amount = 0;
    fx->flutter_phase = 0;
    fx->feedback_amount = 75u;
    fx->feedback_q15 = stereo_fx_feedback_gain(fx->feedback_amount);
    fx->wet_q15 = 32767;   /* 100% wet - CHANGED from 16384 */
    fx->wet_amount = 127u;  /* keep consistent with max amount */
    fx->damping_amount = 60u;
    fx->damping_q15 =
        (int16_t)(((uint32_t)fx->damping_amount * AUDIO_Q15_MAX + 63u) / 127u);
    fx->routing = STEREO_FX_STEREO;
    fx->delay_sync_mode = 0u;
    fx->delay_sync_div = (uint8_t)CLOCK_DIV_1_8;
    fx->target_delay_frames = fx->base_delay_frames;
    fx->delay_clamped = 0u;
    juno_chorus_init(&fx->chorus, (int16_t *)0);
    for (i = 0; i < STEREO_FX_SEND_VOICES; i++) {
        fx->send_q15[i] = 8192; /* modest default send */
        fx->send_amount[i] = 32u;
        fx->pan_step[i] = 2u;   /* center */
        fx->pan_left_q15[i] = 23170;
        fx->pan_right_q15[i] = 23170;
    }
    memset(delay_line, 0, sizeof(int16_t) * STEREO_FX_MAX_DELAY_FRAMES * 2u);
    fx_delay_line_init(&fx->channel[0], delay_line,
                       STEREO_FX_MAX_DELAY_FRAMES, 2u, fx->delay_frames);
    fx_delay_line_init(&fx->channel[1], delay_line + 1,
                       STEREO_FX_MAX_DELAY_FRAMES, 2u, fx->delay_frames);
}

static inline int stereo_fx_set_delay_ms(stereo_fx_t *fx, int32_t delay_ms)
{
    if (delay_ms < (int32_t)STEREO_FX_MIN_DELAY_MS)
        delay_ms = STEREO_FX_MIN_DELAY_MS;
    else if (delay_ms > (int32_t)STEREO_FX_MAX_DELAY_MS)
        delay_ms = STEREO_FX_MAX_DELAY_MS;
    fx->delay_ms = (uint16_t)delay_ms;
    fx->base_delay_frames = (uint16_t)((AUDIO_SAMPLE_RATE * (uint32_t)delay_ms + 500u) / 1000u);
    fx->target_delay_frames = fx->base_delay_frames;
    fx->delay_clamped = 0u;
    if (!fx->flutter_depth_q15)
        fx->delay_frames = fx->base_delay_frames;
    return 0;
}

static inline void stereo_fx_set_sync_mode(stereo_fx_t *fx, uint8_t sync)
{
    if (!fx)
        return;
    fx->delay_sync_mode = sync ? 1u : 0u;
    if (!fx->delay_sync_mode) {
        fx->delay_clamped = 0u;
        fx->target_delay_frames = fx->base_delay_frames;
    }
}

static inline void stereo_fx_set_sync_div(stereo_fx_t *fx, uint8_t div_idx)
{
    if (!fx)
        return;
    if (div_idx < CLOCK_DELAY_DIV_MIN) div_idx = CLOCK_DELAY_DIV_MIN;
    if (div_idx > CLOCK_DELAY_DIV_MAX) div_idx = CLOCK_DELAY_DIV_MAX;
    fx->delay_sync_div = div_idx;
}

static inline void stereo_fx_set_sync_target_frames(stereo_fx_t *fx, uint32_t frames, uint8_t clamped)
{
    uint32_t min_frames = (STEREO_FX_MIN_DELAY_MS * AUDIO_SAMPLE_RATE) / 1000u;
    if (!fx)
        return;
    if (frames < min_frames) frames = min_frames;
    else if (frames > STEREO_FX_MAX_DELAY_FRAMES) frames = STEREO_FX_MAX_DELAY_FRAMES;
    fx->target_delay_frames = (uint16_t)frames;
    fx->delay_clamped = clamped ? 1u : 0u;
}

static inline int stereo_fx_set_flutter(stereo_fx_t *fx, int32_t amount)
{
    if (!fx)
        return -1;
    if (amount < 0)
        amount = 0;
    else if (amount > 127)
        amount = 127;
    fx->flutter_amount = (uint8_t)amount;
    fx->flutter_depth_q15 = (int16_t)(((uint32_t)amount * AUDIO_Q15_MAX + 63u) / 127u);
    if (amount == 0)
        fx->delay_frames = fx->base_delay_frames;
    return 0;
}

#define STEREO_FX_FLUTTER_INC_PER_SAMPLE 146088u

static inline void stereo_fx_process_block(stereo_fx_t *fx, uint16_t block_size)
{
    if (!fx)
        return;
    if (fx->delay_sync_mode) {
        int32_t diff = (int32_t)fx->target_delay_frames - (int32_t)fx->base_delay_frames;
        if (diff != 0) {
            int32_t step = diff >> 3;
            if (step == 0)
                step = (diff > 0) ? 1 : -1;
            else if (step > 32)
                step = 32;
            else if (step < -32)
                step = -32;
            fx->base_delay_frames = (uint16_t)((int32_t)fx->base_delay_frames + step);
        }
        fx->delay_ms = (uint16_t)(((uint32_t)fx->base_delay_frames * 1000u + (AUDIO_SAMPLE_RATE / 2u)) / AUDIO_SAMPLE_RATE);
    }
    if (fx->chorus.mode != JUNO_CHORUS_OFF) {
        juno_chorus_process_block(&fx->chorus, block_size);
    }
    if (fx->flutter_depth_q15 == 0) {
        fx->delay_frames = fx->base_delay_frames;
        return;
    }
    uint32_t inc = block_size ? ((uint32_t)block_size * STEREO_FX_FLUTTER_INC_PER_SAMPLE) : 0x01000000UL;
    fx->flutter_phase += inc;

    int16_t lfo_val = va_osc_lookup_linear(va_wavetable_sine, fx->flutter_phase);
    int32_t deviation = ((int32_t)lfo_val * (int32_t)fx->flutter_depth_q15) >> 15;
    int32_t modulated_frames = (int32_t)fx->base_delay_frames + ((deviation * 24) >> 15);

    int32_t min_frames = (int32_t)((STEREO_FX_MIN_DELAY_MS * AUDIO_SAMPLE_RATE) / 1000u);
    if (modulated_frames < min_frames)
        modulated_frames = min_frames;
    else if (modulated_frames > (int32_t)STEREO_FX_MAX_DELAY_FRAMES)
        modulated_frames = (int32_t)STEREO_FX_MAX_DELAY_FRAMES;

    fx->delay_frames = (uint32_t)modulated_frames;
}

static inline int stereo_fx_set_feedback(stereo_fx_t *fx, int32_t amount)
{
    if (amount < 0)
        amount = 0;
    else if (amount > 127)
        amount = 127;
    fx->feedback_amount = (uint8_t)amount;
    fx->feedback_q15 = stereo_fx_feedback_gain((uint32_t)amount);
    return 0;
}

static inline int stereo_fx_set_damping(stereo_fx_t *fx, int32_t amount)
{
    if (amount < 0)
        amount = 0;
    else if (amount > 127)
        amount = 127;
    fx->damping_amount = (uint8_t)amount;
    fx->damping_q15 =
        (int16_t)(((uint32_t)amount * AUDIO_Q15_MAX + 63u) / 127u);
    return 0;
}

static inline int stereo_fx_set_wet(stereo_fx_t *fx, int32_t amount)
{
    if (amount < 0)
        amount = 0;
    else if (amount > 127)
        amount = 127;
    fx->wet_amount = (uint8_t)amount;
    fx->wet_q15 = (int16_t)(((uint32_t)amount * AUDIO_Q15_MAX + 63u) / 127u);
    return 0;
}

static inline int32_t fx_send_step_to_q15(int32_t step)
{
    if (step <= 0)
        return 0;
    if (step >= 48)
        return 32767;
    if (step <= 12) {
        return (step * 4125) / 12;
    } else if (step <= 24) {
        return 4125 + ((step - 12) * (16413 - 4125)) / 12;
    } else if (step <= 36) {
        return 16413 + ((step - 24) * (23170 - 16413)) / 12;
    } else {
        return 23170 + ((step - 36) * (32767 - 23170)) / 12;
    }
}

static inline int stereo_fx_set_send_step(stereo_fx_t *fx, uint32_t voice, int32_t step)
{
    if (voice >= STEREO_FX_SEND_VOICES)
        return -1;
    if (step < 0)
        step = 0;
    else if (step > 48)
        step = 48;
    fx->send_amount[voice] = (uint8_t)((step * 127u + 24u) / 48u);
    fx->send_q15[voice] = (int16_t)fx_send_step_to_q15(step);
    return 0;
}

static inline int stereo_fx_set_send(stereo_fx_t *fx, uint32_t voice, int32_t amount)
{
    if (amount < 0)
        amount = 0;
    else if (amount > 127)
        amount = 127;
    return stereo_fx_set_send_step(fx, voice, (amount * 48u + 63u) / 127u);
}

static inline int stereo_fx_set_pan(stereo_fx_t *fx, uint32_t voice, int32_t step, int16_t left_q15, int16_t right_q15)
{
    if (voice >= STEREO_FX_SEND_VOICES)
        return -1;
    fx->pan_step[voice] = (uint8_t)step;
    fx->pan_left_q15[voice] = left_q15;
    fx->pan_right_q15[voice] = right_q15;
    return 0;
}

static inline int stereo_fx_set_routing(stereo_fx_t *fx, int32_t routing)
{
    if (routing < 0 || routing >= (int32_t)STEREO_FX_ROUTING_COUNT)
        return -1;
    fx->routing = (uint8_t)routing;
    return 0;
}

static inline void stereo_fx_add_send(stereo_fx_t *fx, uint32_t voice, int16_t sample,
                                      int16_t pan_left_q15, int16_t pan_right_q15,
                                      int32_t input[2])
{
#if STEREO_FX_BYPASS
    (void)fx;
    (void)voice;
    (void)sample;
    (void)pan_left_q15;
    (void)pan_right_q15;
    (void)input;
    return;
#else
    int16_t send;
    int32_t sent;
    if (voice >= STEREO_FX_SEND_VOICES)
        return;
    send = fx->send_q15[voice];
    if (!send)
        return;
    sent = (int32_t)(((int64_t)audio_q15_saturate(sample) * (int64_t)send) >> 15);
    input[0] += (int32_t)(((int64_t)sent * (int64_t)pan_left_q15) >> 15);
    input[1] += (int32_t)(((int64_t)sent * (int64_t)pan_right_q15) >> 15);
#endif
}

static inline void stereo_fx_process(stereo_fx_t *fx, const int32_t input[2],
                                     int32_t *wet_left, int32_t *wet_right)
{
#if STEREO_FX_BYPASS
    (void)fx;
    (void)input;
    *wet_left = 0;
    *wet_right = 0;
#else
    uint32_t delay_frames = fx->delay_frames;
    if (delay_frames < 1u)
        delay_frames = 1u;
    else if (delay_frames > STEREO_FX_MAX_DELAY_FRAMES)
        delay_frames = STEREO_FX_MAX_DELAY_FRAMES;
    if (fx->channel[0].delay_frames != delay_frames)
        fx_delay_line_set_delay(&fx->channel[0], delay_frames);
    if (fx->channel[1].delay_frames != delay_frames)
        fx_delay_line_set_delay(&fx->channel[1], delay_frames);

#if FX_MONO_DIAGNOSTIC
    {
        int32_t input_left = input[0];
        int32_t input_right = input[1];
        int32_t mono_input, filtered_sample;
#if !FX_ZERO_FEEDBACK_DIAGNOSTIC
        int32_t feedback_q15 = fx->feedback_q15;
#endif

        if (input_left > (int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX)
            input_left = (int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX;
        else if (input_left < -(int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX)
            input_left = -(int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX;
        if (input_right > (int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX)
            input_right = (int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX;
        else if (input_right < -(int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX)
            input_right = -(int32_t)STEREO_FX_MAX_CONCURRENT_SENDS * AUDIO_Q15_MAX;

        mono_input = stereo_fx_scale_send_sum((input_left + input_right) / 2);
#if FX_ZERO_FEEDBACK_DIAGNOSTIC
        filtered_sample = fx_delay_process_sample(&fx->channel[0], mono_input, 0,
                                                   fx->damping_q15);
#else
        filtered_sample = fx_delay_process_sample(&fx->channel[0], mono_input,
                                                   feedback_q15, fx->damping_q15);
#endif
        *wet_left = filtered_sample;
        *wet_right = filtered_sample;
    }
#else
    {
        int32_t send_left = stereo_fx_scale_send_sum(input[0]);
        int32_t send_right = stereo_fx_scale_send_sum(input[1]);
#if !FX_ZERO_FEEDBACK_DIAGNOSTIC
        int32_t feedback_q15 = fx->feedback_q15;
#endif
#if FX_ZERO_FEEDBACK_DIAGNOSTIC
        *wet_left = fx_delay_process_sample(&fx->channel[0], send_left, 0,
                                            fx->damping_q15);
        *wet_right = fx_delay_process_sample(&fx->channel[1], send_right, 0,
                                             fx->damping_q15);
#else
        *wet_left = fx_delay_process_sample(&fx->channel[0], send_left,
                                            feedback_q15, fx->damping_q15);
        *wet_right = fx_delay_process_sample(&fx->channel[1], send_right,
                                             feedback_q15, fx->damping_q15);
#endif
    }
#endif
#endif
}
