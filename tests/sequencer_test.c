/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include "chord_mapper.h"
#include "sequencer.h"

int main(void)
{
    printf("=== Running Sequencer Tests ===\n");
    sequencer_t seq;
    chord_mapper_t mapper;
    chord_mapper_factory_init(&mapper);

    seq_init(&seq, 0);

    /* Test 1: Step calculation for various time signatures, bars, and subdivisions */
    printf("Testing step calculations...\n");
    seq.time_sig = SEQ_TIME_SIG_4_4;
    seq.bars = 1;
    seq.subdiv = SEQ_SUBDIV_16TH;
    assert(seq_get_total_steps(&seq) == 16);

    seq.time_sig = SEQ_TIME_SIG_3_4;
    seq.bars = 1;
    seq.subdiv = SEQ_SUBDIV_16TH;
    assert(seq_get_total_steps(&seq) == 12);

    seq.time_sig = SEQ_TIME_SIG_5_4;
    seq.bars = 1;
    seq.subdiv = SEQ_SUBDIV_16TH;
    assert(seq_get_total_steps(&seq) == 20);

    seq.time_sig = SEQ_TIME_SIG_4_4;
    seq.bars = 4;
    seq.subdiv = SEQ_SUBDIV_16TH;
    assert(seq_get_total_steps(&seq) == 64);

    /* 5/4 with 4 bars at 16th would be 80, clamped to 64 */
    seq.time_sig = SEQ_TIME_SIG_5_4;
    seq.bars = 4;
    seq.subdiv = SEQ_SUBDIV_16TH;
    assert(seq_get_total_steps(&seq) == 64);

    /* 8th note subdivisions */
    seq.time_sig = SEQ_TIME_SIG_4_4;
    seq.bars = 1;
    seq.subdiv = SEQ_SUBDIV_8TH;
    assert(seq_get_total_steps(&seq) == 8);

    seq.time_sig = SEQ_TIME_SIG_3_4;
    seq.bars = 1;
    seq.subdiv = SEQ_SUBDIV_8TH;
    assert(seq_get_total_steps(&seq) == 6);

    seq.time_sig = SEQ_TIME_SIG_5_4;
    seq.bars = 1;
    seq.subdiv = SEQ_SUBDIV_8TH;
    assert(seq_get_total_steps(&seq) == 10);
    printf("  Step calculations OK.\n");

    /* Test 2: Live step-recording and clock advance */
    printf("Testing live step-recording...\n");
    seq_init(&seq, 0);
    seq_set_time_sig(&seq, SEQ_TIME_SIG_4_4);
    seq_set_bars(&seq, 1);
    seq_set_subdiv(&seq, SEQ_SUBDIV_16TH);
    seq_set_state(&seq, SEQ_STATE_REC);
    assert(seq_is_recording(&seq));
    assert(seq.current_step == 0);

    /* Receive MIDI note-on at step 0 */
    seq_record_note(&seq, 60, 100);
    assert(seq.steps[0] == 60);
    assert(seq.velocities[0] == 100);
    assert(seq.current_step == 0); /* Still on step 0 until clock advances */

    /* Advance clock across 16th note step: 6 clocks per step */
    uint32_t c;
    for (c = 0; c < 6; c++) {
        seq_clock_tick(&seq);
    }
    /* Now current_step should have stepped forward to 1 */
    assert(seq.current_step == 1);

    /* Receive next note at step 1 */
    seq_record_note(&seq, 64, 110);
    assert(seq.steps[1] == 64);
    assert(seq.velocities[1] == 110);

    for (c = 0; c < 6; c++) {
        seq_clock_tick(&seq);
    }
    assert(seq.current_step == 2);
    printf("  Live step-recording OK.\n");

    /* Test 3: Playback and Chord Mapper integration */
    printf("Testing playback & chord mapper triggering...\n");
    seq_set_state(&seq, SEQ_STATE_PLAY);
    assert(seq.state == SEQ_STATE_PLAY);
    assert(seq.current_step == 0);

    seq_event_t ev;
    assert(seq_take_event(&seq, &ev));
    assert(ev.gate == 1);
    assert(ev.note == 60);

    /* Map note 60 through chord mapper */
    int8_t chord_notes[CHORD_VOICE_COUNT];
    assert(chord_mapper_get(&mapper, ev.note, chord_notes) == 1);
    assert(chord_notes[0] == 60);
    assert(chord_notes[1] == 64);
    assert(chord_notes[2] == 67);
    assert(chord_notes[3] == 72);

    /* Check gate duration: gate off after 4 clocks (for 16th note) */
    for (c = 0; c < 4; c++) {
        seq_clock_tick(&seq);
    }
    assert(seq_take_event(&seq, &ev));
    assert(ev.gate == 0); /* Gate off */

    /* Remaining 2 clocks to complete step */
    seq_clock_tick(&seq);
    seq_clock_tick(&seq);

    /* Step 1 triggers note 64 */
    assert(seq.current_step == 1);
    assert(seq_take_event(&seq, &ev));
    assert(ev.gate == 1);
    assert(ev.note == 64);

    /* Map note 64 through chord mapper */
    assert(chord_mapper_get(&mapper, ev.note, chord_notes) == 1);
    assert(chord_notes[0] == 64);

    printf("  Playback & chord mapper OK.\n");

    /* Test 4: Step navigation (next / prev) and Step Erasure */
    printf("Testing step navigation & step erase...\n");
    seq_set_state(&seq, SEQ_STATE_STOP);
    assert(seq.state == SEQ_STATE_STOP);
    /* Currently seq.current_step is 0 after seq_stop */
    assert(seq.current_step == 0);
    assert(seq.steps[0] == 60);

    /* Erase step 0 */
    seq_erase_current_step(&seq);
    assert(seq.steps[0] == NOTE_NONE);

    /* Navigate to next step */
    seq_step_next(&seq);
    assert(seq.current_step == 1);
    assert(seq.steps[1] == 64);

    /* Erase step 1 */
    seq_erase_current_step(&seq);
    assert(seq.steps[1] == NOTE_NONE);

    /* Navigate prev back to step 0 */
    seq_step_prev(&seq);
    assert(seq.current_step == 0);

    /* Wrap around prev: 0 -> total_steps - 1 (15 for 4/4 1 bar 16th) */
    seq_step_prev(&seq);
    assert(seq.current_step == 15);

    /* Wrap around next: 15 -> 0 */
    seq_step_next(&seq);
    assert(seq.current_step == 0);

    printf("  Step navigation & erase OK.\n");


    printf("=== ALL SEQUENCER TESTS PASSED! ===\n");
    return 0;
}
