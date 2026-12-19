/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "../firmware/src/midi_kmi.h"

/* Simulated synth state */
static uint32_t current_trigger = 255u;
static uint32_t play_count = 0;
static uint32_t stop_count = 0;
static uint32_t last_played_note = 0;
static uint32_t last_played_vel = 0;
static uint32_t last_stopped_note = 0;

static void play(uint32_t note, uint32_t vel)
{
    play_count++;
    current_trigger = note;
    last_played_note = note;
    last_played_vel = vel;
}

static void stop(uint32_t note)
{
    if (note != current_trigger) return;
    stop_count++;
    last_stopped_note = note;
    current_trigger = 255u;
}

/* Simulated MIDI queue */
typedef struct {
    uint8_t st, d1, d2;
} test_midi_msg_t;

#define MAX_MSGS 32
static test_midi_msg_t msg_q[MAX_MSGS];
static uint32_t q_w = 0, q_r = 0;

static void queue_midi(uint8_t st, uint8_t d1, uint8_t d2)
{
    assert(q_w < MAX_MSGS);
    msg_q[q_w].st = st;
    msg_q[q_w].d1 = d1;
    msg_q[q_w].d2 = d2;
    q_w++;
}

static int midi_get(uint8_t *st, uint8_t *d1, uint8_t *d2)
{
    if (q_r >= q_w) return 0;
    *st = msg_q[q_r].st;
    *d1 = msg_q[q_r].d1;
    *d2 = msg_q[q_r].d2;
    q_r++;
    return 1;
}

/* Settings and flags under test */
static struct {
    uint8_t ch;
} set = {0};

static uint8_t midi_in_active = 0;
static uint8_t midi_suppress_same_note = 1u;

/* The midi_in implementation under test */
static void midi_in(void)
{
    if (midi_in_active) return;
    midi_in_active = 1;
    uint8_t st, d1, d2;
    int src;
    while ((src = midi_get(&st, &d1, &d2)) != 0) {
        uint32_t ty = st & 0xF0u;
        if (set.ch && (st & 15u) != set.ch - 1u) continue;

        if (ty == 0x90u && d2) {
            /* Same-note Note-On suppression:
             * When enabled and note matches current active trigger, suppress duplicate
             * play() re-triggers so leaning on pedal does not re-trigger. */
            if (midi_suppress_same_note && (uint32_t)d1 == current_trigger) {
                /* Suppress duplicate trigger */
            } else {
                play(d1, d2);
            }
        }
        else if (ty == 0x80u || ty == 0x90u) stop(d1);
        else if (ty == 0xD0u) {
            dinghy_handle_channel_pressure(d1);
        }
    }
    midi_in_active = 0;
}

int main(void)
{
    dinghy_midi_mod_init();

    /* 1. Initial Note-On (Note 60, Vel 100) */
    queue_midi(0x90, 60, 100);
    midi_in();
    assert(play_count == 1);
    assert(current_trigger == 60);
    assert(last_played_note == 60);
    assert(last_played_vel == 100);

    /* 2. Channel Pressure (0xD0, pressure 90) while note 60 is held */
    queue_midi(0xD0, 90, 0);
    midi_in();
    assert(g_midi_cc.channel_pressure == 90);
    assert(g_midi_cc.pressure_q15 > 0);
    assert(play_count == 1); /* play() should NOT have been called */

    /* 3. Duplicate Note-On for same note (Note 60, Vel 110) with suppression enabled */
    queue_midi(0x90, 60, 110);
    midi_in();
    assert(play_count == 1); /* Suppressed! play_count remains 1 */
    assert(current_trigger == 60);

    /* 4. More channel pressure updates pass through normally */
    queue_midi(0xD0, 127, 0);
    midi_in();
    assert(g_midi_cc.channel_pressure == 127);
    assert(g_midi_cc.pressure_q15 >= 32766);
    assert(play_count == 1);

    /* 5. New Note-On for different note (Note 64, Vel 95) */
    queue_midi(0x90, 64, 95);
    midi_in();
    assert(play_count == 2); /* Not suppressed: different note */
    assert(current_trigger == 64);
    assert(last_played_note == 64);

    /* 6. Note-Off for note 64 */
    queue_midi(0x80, 64, 0);
    midi_in();
    assert(stop_count == 1);
    assert(last_stopped_note == 64);
    assert(current_trigger == 255u);

    /* 7. Note-On with velocity 0 is treated as Note-Off */
    queue_midi(0x90, 60, 100); /* Note on */
    midi_in();
    assert(play_count == 3);
    assert(current_trigger == 60);

    queue_midi(0x90, 60, 0);   /* Note-on vel 0 => Note-Off */
    midi_in();
    assert(stop_count == 2);
    assert(last_stopped_note == 60);
    assert(current_trigger == 255u);

    /* 8. If suppression is toggled off, duplicate Note-On re-triggers play() */
    midi_suppress_same_note = 0;
    queue_midi(0x90, 60, 100);
    midi_in();
    assert(play_count == 4);
    assert(current_trigger == 60);

    queue_midi(0x90, 60, 120); /* Duplicate note-on */
    midi_in();
    assert(play_count == 5); /* Allowed when flag is 0 */
    assert(last_played_vel == 120);

    return 0;
}
