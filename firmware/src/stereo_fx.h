/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include "audio_pipeline.h"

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
    int16_t *delay_line;
    fx_delay_line_t channel[2];
} stereo_fx_t;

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
    if (!fx->flutter_depth_q15)
        fx->delay_frames = fx->base_delay_frames;
    return 0;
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
