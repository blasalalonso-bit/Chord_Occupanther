/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "chord_mapper.h"

#define SEQ_MAX_STEPS 64u
#define SEQ_CLOCKS_PER_QUARTER 24u
#define SEQ_INTERNAL_BPM_DEFAULT 120u
#define SEQ_EXTERNAL_TIMEOUT_MS 2000u

typedef enum {
    SEQ_STATE_STOP = 0,
    SEQ_STATE_PLAY = 1,
    SEQ_STATE_REC  = 2
} seq_state_t;

typedef enum {
    SEQ_TIME_SIG_4_4 = 0,
    SEQ_TIME_SIG_3_4 = 1,
    SEQ_TIME_SIG_5_4 = 2,
    SEQ_TIME_SIG_COUNT
} seq_time_sig_t;

typedef enum {
    SEQ_SUBDIV_16TH = 0,
    SEQ_SUBDIV_8TH  = 1,
    SEQ_SUBDIV_COUNT
} seq_subdiv_t;

typedef struct {
    int8_t note;
    uint8_t vel;
    uint8_t gate;
} seq_event_t;

typedef struct {
    seq_state_t state;
    seq_time_sig_t time_sig;
    uint8_t bars;
    seq_subdiv_t subdiv;
    uint8_t current_step;
    uint32_t tempo_bpm;
    uint32_t phase_units;
    uint32_t last_ms;
    uint32_t external_last_ms;
    uint32_t external_clock_count;
    uint32_t internal_clock_count;
    uint8_t external_clock;
    uint8_t clock_counter;
    uint8_t event_pending;
    seq_event_t event;
    int8_t steps[SEQ_MAX_STEPS];
    uint8_t velocities[SEQ_MAX_STEPS];
} sequencer_t;

static const uint8_t SEQ_BEATS_PER_BAR[SEQ_TIME_SIG_COUNT] = { 4u, 3u, 5u };
static const char * const SEQ_TIME_SIG_NAMES[SEQ_TIME_SIG_COUNT] = { "4/4", "3/4", "5/4" };

static const uint8_t SEQ_STEPS_PER_BEAT[SEQ_SUBDIV_COUNT] = { 4u, 2u };
static const uint8_t SEQ_CLOCKS_PER_STEP[SEQ_SUBDIV_COUNT] = { 6u, 12u };
static const char * const SEQ_SUBDIV_NAMES[SEQ_SUBDIV_COUNT] = { "16th", "8th" };
static const char * const SEQ_STATE_NAMES[3] = { "STOP", "PLAY", "REC" };

static inline uint8_t seq_get_total_steps(const sequencer_t *seq)
{
    uint32_t beats = SEQ_BEATS_PER_BAR[seq->time_sig < SEQ_TIME_SIG_COUNT ? seq->time_sig : SEQ_TIME_SIG_4_4];
    uint32_t spb = SEQ_STEPS_PER_BEAT[seq->subdiv < SEQ_SUBDIV_COUNT ? seq->subdiv : SEQ_SUBDIV_16TH];
    uint32_t bars = (seq->bars >= 1u && seq->bars <= 4u) ? seq->bars : 1u;
    uint32_t total = beats * bars * spb;
    if (total > SEQ_MAX_STEPS)
        total = SEQ_MAX_STEPS;
    if (total == 0u)
        total = 1u;
    return (uint8_t)total;
}

static inline uint8_t seq_get_step_clocks(const sequencer_t *seq)
{
    uint32_t sub = seq->subdiv < SEQ_SUBDIV_COUNT ? (uint32_t)seq->subdiv : 0u;
    return SEQ_CLOCKS_PER_STEP[sub];
}

static inline uint8_t seq_get_gate_clocks(const sequencer_t *seq)
{
    uint32_t step_clocks = seq_get_step_clocks(seq);
    return (uint8_t)((step_clocks * 3u) / 4u);
}

static inline void seq_clear(sequencer_t *seq)
{
    uint32_t i;
    for (i = 0; i < SEQ_MAX_STEPS; i++) {
        seq->steps[i] = NOTE_NONE;
        seq->velocities[i] = 100u;
    }
}

static inline void seq_init(sequencer_t *seq, uint32_t now_ms)
{
    seq->state = SEQ_STATE_STOP;
    seq->time_sig = SEQ_TIME_SIG_4_4;
    seq->bars = 1u;
    seq->subdiv = SEQ_SUBDIV_16TH;
    seq->current_step = 0;
    seq->tempo_bpm = SEQ_INTERNAL_BPM_DEFAULT;
    seq->phase_units = 0;
    seq->last_ms = now_ms;
    seq->external_last_ms = now_ms;
    seq->external_clock_count = 0;
    seq->internal_clock_count = 0;
    seq->external_clock = 0;
    seq->clock_counter = 0;
    seq->event_pending = 0;
    seq->event.note = NOTE_NONE;
    seq->event.vel = 0;
    seq->event.gate = 0;
    seq_clear(seq);
}

static inline void seq_start(sequencer_t *seq)
{
    seq->state = SEQ_STATE_PLAY;
    seq->current_step = 0;
    seq->clock_counter = 0;
    int8_t note = seq->steps[0];
    if (note != NOTE_NONE) {
        seq->event.note = note;
        seq->event.vel = seq->velocities[0];
        seq->event.gate = 1u;
        seq->event_pending = 1u;
    }
}

static inline void seq_start_rec(sequencer_t *seq)
{
    seq->state = SEQ_STATE_REC;
    seq->current_step = 0;
    seq->clock_counter = 0;
    int8_t note = seq->steps[0];
    if (note != NOTE_NONE) {
        seq->event.note = note;
        seq->event.vel = seq->velocities[0];
        seq->event.gate = 1u;
        seq->event_pending = 1u;
    }
}

static inline void seq_stop(sequencer_t *seq)
{
    seq->state = SEQ_STATE_STOP;
    seq->clock_counter = 0;
    seq->current_step = 0;
    seq->event.note = NOTE_NONE;
    seq->event.vel = 0;
    seq->event.gate = 0;
    seq->event_pending = 1u;
}

static inline void seq_set_state(sequencer_t *seq, seq_state_t state)
{
    if (state == seq->state)
        return;
    if (state == SEQ_STATE_STOP) {
        seq_stop(seq);
    } else if (state == SEQ_STATE_PLAY) {
        seq_start(seq);
    } else if (state == SEQ_STATE_REC) {
        seq_start_rec(seq);
    }
}

static inline void seq_set_time_sig(sequencer_t *seq, seq_time_sig_t ts)
{
    if (ts < SEQ_TIME_SIG_COUNT) {
        seq->time_sig = ts;
        uint8_t total = seq_get_total_steps(seq);
        if (seq->current_step >= total)
            seq->current_step = 0;
    }
}

static inline void seq_set_bars(sequencer_t *seq, uint8_t bars)
{
    if (bars >= 1u && bars <= 4u) {
        seq->bars = bars;
        uint8_t total = seq_get_total_steps(seq);
        if (seq->current_step >= total)
            seq->current_step = 0;
    }
}

static inline void seq_set_subdiv(sequencer_t *seq, seq_subdiv_t subdiv)
{
    if (subdiv < SEQ_SUBDIV_COUNT) {
        seq->subdiv = subdiv;
        uint8_t total = seq_get_total_steps(seq);
        if (seq->current_step >= total)
            seq->current_step = 0;
    }
}

static inline void seq_set_tempo(sequencer_t *seq, uint32_t bpm)
{
    if (bpm < 30u) bpm = 30u;
    if (bpm > 300u) bpm = 300u;
    seq->tempo_bpm = bpm;
}

static inline bool seq_is_recording(const sequencer_t *seq)
{
    return (seq->state == SEQ_STATE_REC);
}

static inline void seq_record_note(sequencer_t *seq, uint32_t note, uint32_t vel)
{
    if (seq->current_step < SEQ_MAX_STEPS && note <= 127u) {
        seq->steps[seq->current_step] = (int8_t)note;
        seq->velocities[seq->current_step] = (uint8_t)(vel ? vel : 100u);
    }
}

static inline void seq_erase_current_step(sequencer_t *seq)
{
    if (seq->current_step < SEQ_MAX_STEPS) {
        seq->steps[seq->current_step] = NOTE_NONE;
        seq->velocities[seq->current_step] = 100u;
    }
}

static inline void seq_step_next(sequencer_t *seq)
{
    uint8_t total = seq_get_total_steps(seq);
    seq->current_step = (uint8_t)((seq->current_step + 1u) % total);
}

static inline void seq_step_prev(sequencer_t *seq)
{
    uint8_t total = seq_get_total_steps(seq);
    if (seq->current_step == 0u)
        seq->current_step = (uint8_t)(total - 1u);
    else
        seq->current_step = (uint8_t)(seq->current_step - 1u);
}


static inline void seq_advance_step(sequencer_t *seq)
{
    uint8_t total = seq_get_total_steps(seq);
    seq->current_step = (uint8_t)((seq->current_step + 1u) % total);

    int8_t note = seq->steps[seq->current_step];
    if (note != NOTE_NONE) {
        seq->event.note = note;
        seq->event.vel = seq->velocities[seq->current_step];
        seq->event.gate = 1u;
        seq->event_pending = 1u;
    } else {
        seq->event.note = NOTE_NONE;
        seq->event.vel = 0;
        seq->event.gate = 0;
        seq->event_pending = 1u;
    }
}

static inline void seq_clock_tick(sequencer_t *seq)
{
    if (seq->state == SEQ_STATE_STOP)
        return;

    seq->clock_counter++;
    uint8_t step_clocks = seq_get_step_clocks(seq);
    uint8_t gate_clocks = seq_get_gate_clocks(seq);

    if (seq->clock_counter == gate_clocks) {
        seq->event.note = NOTE_NONE;
        seq->event.vel = 0;
        seq->event.gate = 0;
        seq->event_pending = 1u;
    }

    if (seq->clock_counter >= step_clocks) {
        seq->clock_counter = 0;
        seq_advance_step(seq);
    }
}

static inline void seq_external_clock(sequencer_t *seq, uint32_t now_ms)
{
    if (!seq->external_clock) {
        seq->phase_units = 0;
        seq->internal_clock_count = 0;
        seq->external_clock_count = 0;
    }
    seq->external_clock = 1u;
    seq->external_last_ms = now_ms;
    seq_clock_tick(seq);
}

static inline void seq_poll(sequencer_t *seq, uint32_t now_ms)
{
    if (seq->external_clock) {
        if (now_ms - seq->external_last_ms < SEQ_EXTERNAL_TIMEOUT_MS)
            return;
        seq->external_clock = 0u;
        seq->phase_units = 0;
        seq->last_ms = now_ms;
        seq->external_clock_count = 0;
        seq->internal_clock_count = 0;
        return;
    }

    uint32_t elapsed = now_ms - seq->last_ms;
    seq->last_ms = now_ms;
    seq->phase_units += elapsed * seq->tempo_bpm * SEQ_CLOCKS_PER_QUARTER;
    while (seq->phase_units >= 60000u) {
        seq->phase_units -= 60000u;
        seq_clock_tick(seq);
    }
}

static inline int seq_take_event(sequencer_t *seq, seq_event_t *event)
{
    if (!seq->event_pending)
        return 0;
    *event = seq->event;
    seq->event_pending = 0;
    return 1;
}
