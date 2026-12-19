/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther — unified fixed-point MIDI/internal clock engine.
 * Zero float, zero double, zero 64-bit division/modulo. */
#pragma once

#include <stdint.h>

#define CLOCK_BPM_MIN         30u
#define CLOCK_BPM_MAX         300u
#define CLOCK_BPM_DEFAULT     120u
#define CLOCK_QUARTER_US_MIN  200000u   /* 300 BPM */
#define CLOCK_QUARTER_US_MAX  2000000u  /* 30 BPM */
#define CLOCK_EXT_TIMEOUT_MS  2000u

/* (2^32 / 64) * 1000000 / 44100 = 1521742947.85 -> 1521742948u */
#define CLOCK_LFO_QUARTER_CONST 1521742948u

typedef enum {
    CLOCK_DIV_4_1 = 0,   /* 16 quarters */
    CLOCK_DIV_2_1,       /* 8 quarters */
    CLOCK_DIV_1_1,       /* 4 quarters */
    CLOCK_DIV_1_2D,      /* 3 quarters */
    CLOCK_DIV_1_2,       /* 2 quarters */
    CLOCK_DIV_1_2T,      /* 4/3 quarters */
    CLOCK_DIV_1_4D,      /* 3/2 quarters */
    CLOCK_DIV_1_4,       /* 1 quarter */
    CLOCK_DIV_1_4T,      /* 2/3 quarters */
    CLOCK_DIV_1_8D,      /* 3/4 quarters */
    CLOCK_DIV_1_8,       /* 1/2 quarter */
    CLOCK_DIV_1_8T,      /* 1/3 quarter */
    CLOCK_DIV_1_16D,     /* 3/8 quarter */
    CLOCK_DIV_1_16,      /* 1/4 quarter */
    CLOCK_DIV_1_16T,     /* 1/6 quarter */
    CLOCK_DIV_1_32,      /* 1/8 quarter */
    CLOCK_DIV_COUNT
} clock_div_t;

#define CLOCK_DELAY_DIV_MIN ((uint8_t)CLOCK_DIV_1_2)
#define CLOCK_DELAY_DIV_MAX ((uint8_t)CLOCK_DIV_1_32)

typedef struct {
    const char *name;
    uint8_t q_num;   /* duration in quarter notes = q_num / q_den */
    uint8_t q_den;
} clock_div_info_t;

static const clock_div_info_t CLOCK_DIV_TABLE[CLOCK_DIV_COUNT] = {
    [CLOCK_DIV_4_1]   = { "4/1",  16u, 1u },
    [CLOCK_DIV_2_1]   = { "2/1",   8u, 1u },
    [CLOCK_DIV_1_1]   = { "1/1",   4u, 1u },
    [CLOCK_DIV_1_2D]  = { "1/2D",  3u, 1u },
    [CLOCK_DIV_1_2]   = { "1/2",   2u, 1u },
    [CLOCK_DIV_1_2T]  = { "1/2T",  4u, 3u },
    [CLOCK_DIV_1_4D]  = { "1/4D",  3u, 2u },
    [CLOCK_DIV_1_4]   = { "1/4",   1u, 1u },
    [CLOCK_DIV_1_4T]  = { "1/4T",  2u, 3u },
    [CLOCK_DIV_1_8D]  = { "1/8D",  3u, 4u },
    [CLOCK_DIV_1_8]   = { "1/8",   1u, 2u },
    [CLOCK_DIV_1_8T]  = { "1/8T",  1u, 3u },
    [CLOCK_DIV_1_16D] = { "1/16D", 3u, 8u },
    [CLOCK_DIV_1_16]  = { "1/16",  1u, 4u },
    [CLOCK_DIV_1_16T] = { "1/16T", 1u, 6u },
    [CLOCK_DIV_1_32]  = { "1/32",  1u, 8u }
};

typedef struct {
    uint16_t internal_bpm;
    volatile uint32_t quarter_us;
    volatile uint32_t quarter_inc_per_sample;
    volatile uint32_t start_epoch;
    volatile uint8_t ext_locked;
    uint8_t running;
    uint32_t last_ext_ms;
    uint32_t tick_count;
    uint32_t tick_ring[24];
} clock_engine_t;

static inline uint32_t clock_clamp_quarter_us(uint32_t quarter_us)
{
    if (quarter_us < CLOCK_QUARTER_US_MIN)
        return CLOCK_QUARTER_US_MIN;
    if (quarter_us > CLOCK_QUARTER_US_MAX)
        return CLOCK_QUARTER_US_MAX;
    return quarter_us;
}

static inline uint32_t clock_bpm_to_quarter_us(uint32_t bpm)
{
    if (bpm < CLOCK_BPM_MIN)
        bpm = CLOCK_BPM_MIN;
    else if (bpm > CLOCK_BPM_MAX)
        bpm = CLOCK_BPM_MAX;
    return (60000000u + (bpm >> 1)) / bpm;
}

static inline uint32_t clock_quarter_us_to_lfo_inc(uint32_t quarter_us)
{
    quarter_us = clock_clamp_quarter_us(quarter_us);
    uint32_t denom = (quarter_us + 32u) >> 6;
    if (!denom)
        denom = 1u;
    return (CLOCK_LFO_QUARTER_CONST + (denom >> 1)) / denom;
}

static inline uint32_t clock_div_inc_per_sample(uint32_t quarter_inc, uint8_t div_idx)
{
    const clock_div_info_t *info = &CLOCK_DIV_TABLE[div_idx & 0x0Fu];
    uint32_t num = info->q_num ? (uint32_t)info->q_num : 1u;
    uint32_t den = info->q_den ? (uint32_t)info->q_den : 1u;
    return (quarter_inc * den + (num >> 1)) / num;
}

static inline uint32_t clock_div_to_delay_frames(uint32_t quarter_us,
                                                 uint8_t div_idx,
                                                 uint32_t min_frames,
                                                 uint32_t max_frames,
                                                 uint8_t *out_clamped)
{
    const clock_div_info_t *info = &CLOCK_DIV_TABLE[div_idx & 0x0Fu];
    uint32_t num = info->q_num ? (uint32_t)info->q_num : 1u;
    uint32_t den = info->q_den ? (uint32_t)info->q_den : 1u;
    quarter_us = clock_clamp_quarter_us(quarter_us);
    uint32_t quarter_frames = (quarter_us * 441u + 5000u) / 10000u;
    uint32_t frames = (quarter_frames * num + (den >> 1)) / den;
    uint8_t clamped = 0u;

    if (frames > max_frames) {
        frames = max_frames;
        clamped = 1u;
    } else if (frames < min_frames) {
        frames = min_frames;
    }
    if (out_clamped)
        *out_clamped = clamped;
    return frames;
}

static inline uint16_t clock_engine_get_bpm(const clock_engine_t *clk)
{
    uint32_t q_us = clock_clamp_quarter_us(clk->quarter_us);
    return (uint16_t)((60000000u + (q_us >> 1)) / q_us);
}

static inline void clock_engine_set_bpm(clock_engine_t *clk, uint32_t bpm)
{
    if (bpm < CLOCK_BPM_MIN)
        bpm = CLOCK_BPM_MIN;
    else if (bpm > CLOCK_BPM_MAX)
        bpm = CLOCK_BPM_MAX;
    clk->internal_bpm = (uint16_t)bpm;
    if (!clk->ext_locked) {
        uint32_t q_us = clock_bpm_to_quarter_us(bpm);
        clk->quarter_us = q_us;
        clk->quarter_inc_per_sample = clock_quarter_us_to_lfo_inc(q_us);
    }
}

static inline void clock_engine_init(clock_engine_t *clk, uint32_t bpm, uint32_t now_ms)
{
    uint32_t i;
    if (bpm < CLOCK_BPM_MIN || bpm > CLOCK_BPM_MAX)
        bpm = CLOCK_BPM_DEFAULT;
    clk->internal_bpm = (uint16_t)bpm;
    clk->quarter_us = clock_bpm_to_quarter_us(bpm);
    clk->quarter_inc_per_sample = clock_quarter_us_to_lfo_inc(clk->quarter_us);
    clk->start_epoch = 0u;
    clk->ext_locked = 0u;
    clk->running = 0u;
    clk->last_ext_ms = now_ms;
    clk->tick_count = 0u;
    for (i = 0; i < 24u; i++)
        clk->tick_ring[i] = now_ms;
}

static inline void clock_engine_on_midi_clock(clock_engine_t *clk, uint32_t now_ms)
{
    uint32_t idx = clk->tick_count % 24u;
    clk->last_ext_ms = now_ms;

    if (clk->tick_count >= 24u) {
        uint32_t span_ms = now_ms - clk->tick_ring[idx];
        if (span_ms >= 100u && span_ms <= 2500u) {
            uint32_t measured_us = clock_clamp_quarter_us(span_ms * 1000u);
            uint32_t q_us;
            if (!clk->ext_locked) {
                q_us = measured_us;
            } else {
                int32_t diff = (int32_t)measured_us - (int32_t)clk->quarter_us;
                q_us = clock_clamp_quarter_us((uint32_t)((int32_t)clk->quarter_us + (diff >> 2)));
            }
            clk->quarter_us = q_us;
            clk->quarter_inc_per_sample = clock_quarter_us_to_lfo_inc(q_us);
            clk->ext_locked = 1u;
        }
    }
    clk->tick_ring[idx] = now_ms;
    clk->tick_count++;
}

static inline void clock_engine_on_midi_start(clock_engine_t *clk)
{
    clk->running = 1u;
    clk->tick_count = 0u;
    clk->start_epoch++;
}

static inline void clock_engine_on_midi_stop(clock_engine_t *clk)
{
    clk->running = 0u;
}

static inline void clock_engine_poll(clock_engine_t *clk, uint32_t now_ms)
{
    if (clk->ext_locked && (now_ms - clk->last_ext_ms > CLOCK_EXT_TIMEOUT_MS)) {
        uint32_t q_us = clock_bpm_to_quarter_us(clk->internal_bpm);
        clk->ext_locked = 0u;
        clk->running = 0u;
        clk->tick_count = 0u;
        clk->quarter_us = q_us;
        clk->quarter_inc_per_sample = clock_quarter_us_to_lfo_inc(q_us);
    }
}
