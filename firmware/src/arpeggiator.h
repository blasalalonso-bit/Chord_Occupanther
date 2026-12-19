/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include "chord_mapper.h"

#define ARP_CLOCKS_PER_QUARTER 24u
#define ARP_CLOCKS_PER_STEP 6u
#define ARP_INTERNAL_BPM_DEFAULT 120u
#define ARP_EXTERNAL_TIMEOUT_MS 2000u

typedef enum {
    ARP_ORDER_1234 = 0,
    ARP_ORDER_1324,
    ARP_ORDER_1423,
    ARP_ORDER_COUNT
} arp_order_t;

static const uint8_t ARP_VOICE_ORDER_TABLE[ARP_ORDER_COUNT][4] = {
    [ARP_ORDER_1234] = { 0, 1, 2, 3 },
    [ARP_ORDER_1324] = { 0, 2, 1, 3 },
    [ARP_ORDER_1423] = { 0, 3, 1, 2 }
};

typedef enum {
    ARP_RATE_1_4 = 0,
    ARP_RATE_1_4_D,
    ARP_RATE_1_4_T,
    ARP_RATE_1_8,
    ARP_RATE_1_8_D,
    ARP_RATE_1_8_T,
    ARP_RATE_1_16,
    ARP_RATE_1_16_D,
    ARP_RATE_1_16_T,
    ARP_RATE_1_32,
    ARP_RATE_1_32_T,
    ARP_RATE_COUNT
} arp_rate_t;

typedef struct {
    const char *name;
    uint8_t clocks;
} arp_rate_info_t;

static const arp_rate_info_t ARP_RATE_TABLE[ARP_RATE_COUNT] = {
    [ARP_RATE_1_4]    = { "1/4",   24u },
    [ARP_RATE_1_4_D]  = { "1/4D",  36u },
    [ARP_RATE_1_4_T]  = { "1/4T",  16u },
    [ARP_RATE_1_8]    = { "1/8",   12u },
    [ARP_RATE_1_8_D]  = { "1/8D",  18u },
    [ARP_RATE_1_8_T]  = { "1/8T",  8u },
    [ARP_RATE_1_16]   = { "1/16",  6u },
    [ARP_RATE_1_16_D] = { "1/16D", 9u },
    [ARP_RATE_1_16_T] = { "1/16T", 4u },
    [ARP_RATE_1_32]   = { "1/32",  3u },
    [ARP_RATE_1_32_T] = { "1/32T", 2u }
};

typedef enum {
    ARP_OFF = 0,
    ARP_UP,
    ARP_DOWN,
    ARP_UP_DOWN,
    ARP_RANDOM,
    ARP_STRUM
} arp_mode_t;

typedef struct {
    int8_t release_voice;
    int8_t voice;
    int8_t note;
    uint8_t gate;
} arp_event_t;

typedef struct {
    arp_mode_t mode;
    arp_rate_t rate;
    uint8_t order;
    uint8_t swing_pct;
    uint8_t step_parity;
    uint32_t step_clock_target;
    uint32_t tempo_bpm;
    uint32_t phase_units;
    uint32_t last_ms;
    uint32_t external_last_ms;
    uint32_t external_clock_count;
    uint32_t internal_clock_count;
    uint32_t random_state;
    int8_t notes[CHORD_VOICE_COUNT];
    int8_t voices[CHORD_VOICE_COUNT];
    int8_t trigger_note;
    int8_t previous_voice;
    uint8_t count;
    uint8_t cursor;
    int8_t direction;
    uint8_t strum_done;
    uint8_t external_clock;
    uint8_t active;
    uint8_t event_pending;
    arp_event_t event;
} arpeggiator_t;

static inline uint32_t arp_get_step_clocks(const arpeggiator_t *arp)
{
    uint32_t rate_idx = arp->rate < ARP_RATE_COUNT ? (uint32_t)arp->rate : (uint32_t)ARP_RATE_1_16;
    uint32_t base = ARP_RATE_TABLE[rate_idx].clocks;
    if (arp->swing_pct <= 50u || base < 2u)
        return base;

    uint32_t pair_clocks = base * 2u;
    uint32_t step0 = (pair_clocks * (uint32_t)arp->swing_pct + 50u) / 100u;
    if (step0 >= pair_clocks)
        step0 = pair_clocks - 1u;
    uint32_t step1 = pair_clocks - step0;

    return (arp->step_parity == 0u) ? step0 : step1;
}

static inline void arp_init(arpeggiator_t *arp, uint32_t now_ms)
{
    uint32_t i;
    arp->mode = ARP_STRUM;
    arp->rate = ARP_RATE_1_16;
    arp->order = ARP_ORDER_1234;
    arp->swing_pct = 50u;
    arp->step_parity = 0;
    arp->step_clock_target = 6u;
    arp->tempo_bpm = ARP_INTERNAL_BPM_DEFAULT;
    arp->phase_units = 0;
    arp->last_ms = now_ms;
    arp->external_last_ms = now_ms;
    arp->external_clock_count = 0;
    arp->internal_clock_count = 0;
    arp->random_state = 0x6D2B79F5u;
    arp->trigger_note = NOTE_NONE;
    arp->previous_voice = -1;
    arp->count = 0;
    arp->cursor = 0;
    arp->direction = 1;
    arp->strum_done = 0;
    arp->external_clock = 0;
    arp->active = 0;
    arp->event_pending = 0;
    arp->event.release_voice = -1;
    arp->event.voice = -1;
    arp->event.note = NOTE_NONE;
    arp->event.gate = 0;
    for (i = 0; i < CHORD_VOICE_COUNT; i++) {
        arp->notes[i] = NOTE_NONE;
        arp->voices[i] = (int8_t)i;
    }
}

static inline void arp_set_tempo(arpeggiator_t *arp, uint32_t bpm)
{
    if (bpm < 30u)
        bpm = 30u;
    else if (bpm > 300u)
        bpm = 300u;
    arp->tempo_bpm = bpm;
}

static inline int arp_set_rate(arpeggiator_t *arp, arp_rate_t rate)
{
    if (rate >= ARP_RATE_COUNT)
        return -1;
    arp->rate = rate;
    arp->step_clock_target = arp_get_step_clocks(arp);
    return 0;
}

static inline void arp_set_swing(arpeggiator_t *arp, uint32_t swing)
{
    if (swing < 50u)
        swing = 50u;
    else if (swing > 75u)
        swing = 75u;
    arp->swing_pct = (uint8_t)swing;
    arp->step_clock_target = arp_get_step_clocks(arp);
}

static inline int arp_set_order(arpeggiator_t *arp, arp_order_t order)
{
    if (order >= ARP_ORDER_COUNT)
        return -1;
    arp->order = (uint8_t)order;
    arp->cursor = 0;
    arp->direction = 1;
    arp->strum_done = 0;
    return 0;
}

static inline arp_order_t arp_get_order(const arpeggiator_t *arp)
{
    return arp->order < ARP_ORDER_COUNT ? (arp_order_t)arp->order : ARP_ORDER_1234;
}

static inline int arp_set_mode(arpeggiator_t *arp, arp_mode_t mode)
{
    if (mode < ARP_OFF || mode > ARP_STRUM)
        return -1;
    arp->mode = mode;
    arp->cursor = 0;
    arp->direction = 1;
    arp->strum_done = 0;
    if (mode == ARP_OFF)
        arp->active = 0;
    return 0;
}

static inline void arp_toggle(arpeggiator_t *arp)
{
    arp->mode = arp->mode == ARP_OFF ? ARP_STRUM : ARP_OFF;
    arp->cursor = 0;
    arp->direction = 1;
    arp->strum_done = 0;
    if (arp->mode == ARP_OFF)
        arp->active = 0;
}

static inline void arp_cycle_mode(arpeggiator_t *arp)
{
    if (arp->mode != ARP_OFF) {
        arp->mode = arp->mode == ARP_STRUM ? ARP_UP : (arp_mode_t)(arp->mode + 1);
        arp->cursor = 0;
        arp->direction = 1;
        arp->strum_done = 0;
    }
}

static inline void arp_cycle_mode_by(arpeggiator_t *arp, int32_t steps)
{
    int32_t index, offset;
    if (arp->mode == ARP_OFF)
        return;
    index = (int32_t)arp->mode - (int32_t)ARP_UP;
    offset = steps % 5;
    index = (index + offset + 5) % 5;
    arp->mode = (arp_mode_t)(ARP_UP + index);
    arp->cursor = 0;
    arp->direction = 1;
    arp->strum_done = 0;
}

static inline void arp_trigger(arpeggiator_t *arp, uint32_t trigger_note,
                               const int8_t voice_notes[CHORD_VOICE_COUNT])
{
    uint32_t voice;

    arp->count = 0;
    arp->cursor = 0;
    arp->direction = 1;
    arp->strum_done = 0;
    arp->step_parity = 0;
    arp->step_clock_target = arp_get_step_clocks(arp);
    arp->trigger_note = (int8_t)trigger_note;
    arp->active = arp->mode != ARP_OFF;
    arp->previous_voice = -1;
    arp->event_pending = 0;
    for (voice = 0; voice < CHORD_VOICE_COUNT; voice++) {
        if (voice_notes[voice] != NOTE_NONE) {
            arp->notes[arp->count] = voice_notes[voice];
            arp->voices[arp->count] = (int8_t)voice;
            arp->count++;
        }
    }
}

static inline void arp_release(arpeggiator_t *arp, uint32_t trigger_note)
{
    if (!arp->active || arp->trigger_note != (int8_t)trigger_note)
        return;
    arp->active = 0;
    arp->strum_done = 1;
    arp->event_pending = 1;
    arp->event.release_voice = arp->previous_voice;
    arp->event.voice = -1;
    arp->event.note = NOTE_NONE;
    arp->event.gate = 0;
    arp->previous_voice = -1;
}

static inline uint32_t arp_random(arpeggiator_t *arp)
{
    uint32_t value = arp->random_state;
    value ^= value << 13;
    value ^= value >> 17;
    value ^= value << 5;
    arp->random_state = value;
    return value;
}

static inline void arp_clock_step(arpeggiator_t *arp)
{
    uint32_t index, seq[CHORD_VOICE_COUNT], seq_len = 0, i;
    uint32_t slot;
    uint32_t order_idx;

    if (!arp->active || !arp->count || arp->mode == ARP_OFF)
        return;
    if (arp->mode == ARP_STRUM && arp->strum_done)
        return;

    order_idx = arp->order < ARP_ORDER_COUNT ? (uint32_t)arp->order : (uint32_t)ARP_ORDER_1234;
    for (i = 0; i < 4u; i++) {
        uint8_t s = ARP_VOICE_ORDER_TABLE[order_idx][i];
        if (s < arp->count && arp->notes[s] != NOTE_NONE) {
            seq[seq_len++] = s;
        }
    }

    if (seq_len == 0u)
        return;

    if (arp->mode == ARP_RANDOM) {
        index = arp_random(arp) % seq_len;
    } else {
        index = arp->cursor;
        if (index >= seq_len)
            index = 0u;

        if (arp->mode == ARP_DOWN) {
            if (arp->cursor == 0u && arp->previous_voice < 0)
                index = seq_len - 1u;
        } else if (arp->mode == ARP_UP_DOWN && seq_len > 1u) {
            if (arp->direction > 0 && index >= seq_len - 1u) {
                arp->direction = -1;
                index = seq_len - 1u;
            } else if (arp->direction < 0 && index == 0u) {
                arp->direction = 1;
                index = 0u;
            }
        }
    }

    slot = seq[index];

    arp->event_pending = 1;
    arp->event.release_voice = (arp->mode == ARP_STRUM) ? -1 : arp->previous_voice;
    arp->event.voice = arp->voices[slot];
    arp->event.note = arp->notes[slot];
    arp->event.gate = 1;
    arp->previous_voice = arp->voices[slot];

    if (arp->mode == ARP_STRUM) {
        if (index + 1u >= seq_len) {
            arp->strum_done = 1;
        } else {
            arp->cursor = (uint8_t)(index + 1u);
        }
    } else if (arp->mode == ARP_DOWN) {
        arp->cursor = (uint8_t)(index ? index - 1u : seq_len - 1u);
    } else if (arp->mode == ARP_UP_DOWN && seq_len > 1u) {
        arp->cursor = (uint8_t)((int32_t)index + arp->direction);
    } else if (arp->mode == ARP_RANDOM) {
        arp->cursor = 0;
    } else {
        arp->cursor = (uint8_t)((index + 1u) % seq_len);
    }

    arp->step_parity ^= 1u;
    arp->step_clock_target = arp_get_step_clocks(arp);
}

static inline void arp_external_clock(arpeggiator_t *arp, uint32_t now_ms)
{
    uint32_t target;
    if (!arp->external_clock) {
        arp->phase_units = 0;
        arp->internal_clock_count = 0;
        arp->external_clock_count = 0;
    }
    arp->external_clock = 1;
    arp->external_last_ms = now_ms;
    arp->external_clock_count++;
    target = arp->step_clock_target ? arp->step_clock_target : ARP_CLOCKS_PER_STEP;
    if (arp->external_clock_count >= target) {
        arp->external_clock_count = 0;
        arp_clock_step(arp);
    }
}

static inline void arp_poll(arpeggiator_t *arp, uint32_t now_ms)
{
    uint32_t elapsed, target;

    if (arp->external_clock) {
        if (now_ms - arp->external_last_ms < ARP_EXTERNAL_TIMEOUT_MS)
            return;
        arp->external_clock = 0;
        arp->phase_units = 0;
        arp->last_ms = now_ms;
        arp->external_clock_count = 0;
        arp->internal_clock_count = 0;
        return;
    }

    elapsed = now_ms - arp->last_ms;
    arp->last_ms = now_ms;
    arp->phase_units += elapsed * arp->tempo_bpm * ARP_CLOCKS_PER_QUARTER;
    target = arp->step_clock_target ? arp->step_clock_target : ARP_CLOCKS_PER_STEP;
    while (arp->phase_units >= 60000u) {
        arp->phase_units -= 60000u;
        arp->internal_clock_count++;
        if (arp->internal_clock_count >= target) {
            arp->internal_clock_count = 0;
            arp_clock_step(arp);
            target = arp->step_clock_target ? arp->step_clock_target : ARP_CLOCKS_PER_STEP;
        }
    }
}

static inline int arp_take_event(arpeggiator_t *arp, arp_event_t *event)
{
    if (!arp->event_pending)
        return 0;
    *event = arp->event;
    arp->event_pending = 0;
    return 1;
}
