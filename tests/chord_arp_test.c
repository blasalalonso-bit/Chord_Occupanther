/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "chord_mapper.h"
#include "arpeggiator.h"
#include "chord_recognizer.h"
#include "note_names.h"
#include "voice_mixer.h"
#include "voice_filter.h"

static void expect_event(arpeggiator_t *arp, int8_t release_voice, int8_t voice,
                         int8_t note, uint8_t gate)
{
    arp_event_t event;
    assert(arp_take_event(arp, &event));
    assert(event.release_voice == release_voice);
    assert(event.voice == voice);
    assert(event.note == note);
    assert(event.gate == gate);
}

static void external_step(arpeggiator_t *arp, uint32_t *clock_ms)
{
    uint32_t i;
    for (i = 0; i < ARP_CLOCKS_PER_STEP; i++)
        arp_external_clock(arp, (*clock_ms)++);
}

int main(void)
{
    chord_mapper_t mapper;
    arpeggiator_t arp;
    int8_t notes[CHORD_VOICE_COUNT];
    char name[24], note_name[5];
    voice_mixer_t mixer;
    va_osc_t osc;
    juno_filter_t filter;
    
    int32_t stereo[2];
    int16_t mixed;
    uint32_t clock_ms = 1;
    uint32_t i;

    assert(sizeof(chord_mapper_t) == 148u);
    chord_mapper_factory_init(&mapper);
    assert(chord_mapper_get(&mapper, 48, notes));
    assert(notes[0] == 48 && notes[1] == 52 && notes[2] == 55 && notes[3] == 60);
    assert(chord_mapper_get(&mapper, 60, notes));
    assert(notes[0] == 60 && notes[1] == 64 && notes[2] == 67 && notes[3] == 72);
    assert(chord_mapper_get(&mapper, 62, notes));
    assert(notes[0] == 62 && notes[1] == 65 && notes[2] == 69 && notes[3] == 74);
    assert(chord_mapper_get(&mapper, 84, notes));
    assert(notes[0] == 84 && notes[1] == 88 && notes[2] == 91 && notes[3] == 96);
    assert(chord_mapper_get(&mapper, 47, notes) == 0);
    assert(notes[0] == 47 && notes[1] == NOTE_NONE && notes[2] == NOTE_NONE && notes[3] == NOTE_NONE);
    assert(chord_mapper_get(&mapper, 85, notes) == 0);
    assert(notes[0] == 85 && notes[1] == NOTE_NONE && notes[2] == NOTE_NONE && notes[3] == NOTE_NONE);
    assert(chord_mapper_get(&mapper, 20, notes) == 0);
    assert(notes[0] == 20 && notes[1] == NOTE_NONE);
    assert(!chord_mapper_get(&mapper, 128, notes));
    assert(chord_mapper_set(&mapper, 60, 0, NOTE_NONE) == 0);
    assert(chord_mapper_get(&mapper, 60, notes));
    assert(notes[0] == NOTE_NONE);               /* V1 can be muted cleanly */
    assert(chord_mapper_set(&mapper, 60, 1, NOTE_NONE) == 0);
    assert(chord_mapper_get(&mapper, 60, notes));
    assert(notes[1] == NOTE_NONE);
    assert(chord_mapper_set(&mapper, 60, 2, NOTE_NONE) == 0);
    assert(chord_mapper_set(&mapper, 60, 3, NOTE_NONE) == 0);
    assert(chord_mapper_get(&mapper, 60, notes));
    assert(notes[0] == NOTE_NONE && notes[1] == NOTE_NONE &&
           notes[2] == NOTE_NONE && notes[3] == NOTE_NONE);
    assert(chord_mapper_adjust(&mapper, 60, 1, 2) == 0);
    assert(mapper.voice_notes[60 - CHORD_TRIGGER_FIRST][1] == 62);
    assert(chord_mapper_adjust(&mapper, 60, 1, 1000) == 0);
    assert(mapper.voice_notes[60 - CHORD_TRIGGER_FIRST][1] == 108);
    assert(chord_mapper_adjust(&mapper, 60, 1, INT32_MIN) == 0);
    assert(mapper.voice_notes[60 - CHORD_TRIGGER_FIRST][1] == NOTE_NONE);
    assert(chord_mapper_adjust(&mapper, 60, 1, INT32_MAX) == 0);
    assert(mapper.voice_notes[60 - CHORD_TRIGGER_FIRST][1] == 108);
    assert(chord_mapper_set(&mapper, 60, 4, 60) == -1);
    assert(chord_mapper_set(&mapper, 60, 1, 128) == -1);

    assert(midi_note_name(0, note_name) == 0);
    assert(!strcmp(note_name, "C-1"));
    assert(midi_note_name(1, note_name) == 0);
    assert(!strcmp(note_name, "C#-1"));
    assert(midi_note_name(60, note_name) == 0);
    assert(!strcmp(note_name, "C4"));
    assert(midi_note_name(127, note_name) == 0);
    assert(!strcmp(note_name, "G9"));
    assert(midi_note_name(128, note_name) == -1);
    assert(!strcmp(note_name, "-"));

    notes[0] = 60; notes[1] = 64; notes[2] = 67; notes[3] = NOTE_NONE;
    chord_name(notes, name);
    assert(!strcmp(name, "Cmaj"));
    notes[3] = 72;                         /* octave doubles trigger coincidence indicator */
    chord_name(notes, name);
    assert(!strcmp(name, "Cmaj va"));
    notes[0] = 69; notes[1] = 72; notes[2] = 76; notes[3] = NOTE_NONE;
    chord_name(notes, name);
    assert(!strcmp(name, "Am"));
    notes[0] = 67; notes[1] = 71; notes[2] = 74; notes[3] = 77;
    chord_name(notes, name);
    assert(!strcmp(name, "G7"));
    notes[0] = 60; notes[1] = 64; notes[2] = 67; notes[3] = 71;
    chord_name(notes, name);
    assert(!strcmp(name, "Cmaj7"));
    notes[0] = 62; notes[1] = 65; notes[2] = 69; notes[3] = 72;
    chord_name(notes, name);
    assert(!strcmp(name, "Dm7"));
    notes[0] = 59; notes[1] = 62; notes[2] = 65; notes[3] = NOTE_NONE;
    chord_name(notes, name);
    assert(!strcmp(name, "Bdim"));
    notes[0] = 60; notes[1] = 64; notes[2] = 68; notes[3] = NOTE_NONE;
    chord_name(notes, name);
    assert(!strcmp(name, "Caug"));
    notes[0] = 60; notes[1] = 65; notes[2] = 67; notes[3] = NOTE_NONE;
    chord_name(notes, name);
    assert(!strcmp(name, "Csus4"));
    notes[0] = 60; notes[1] = 61; notes[2] = NOTE_NONE; notes[3] = NOTE_NONE;
    chord_name(notes, name);
    assert(!strcmp(name, "jazz!"));
    notes[0] = notes[1] = notes[2] = notes[3] = NOTE_NONE;
    chord_name(notes, name);
    assert(!strcmp(name, "N.C."));

    voice_mixer_init(&mixer);
    assert(mixer.level[0] == 4 && mixer.pan[0] == 2);
    assert(mixer.level_q15[0] == LEVEL_Q15_TABLE[3]);
    assert(mixer.left_q15[0] == 23170 && mixer.right_q15[0] == 23170);
    assert(LEVEL_Q15_TABLE[0] == 0);
    assert(LEVEL_Q15_TABLE[VOICE_MIXER_LEVEL_STEPS - 1u] == 32767);
    for (i = 1; i < VOICE_MIXER_LEVEL_STEPS; i++)
        assert(LEVEL_Q15_TABLE[i] >= LEVEL_Q15_TABLE[i - 1u]);
    assert(PAN_LAW_Q15_TABLE[2].left == 23170 && PAN_LAW_Q15_TABLE[2].right == 23170);
    assert(voice_mixer_set_level(&mixer, 0, -10) == 0);
    assert(mixer.level[0] == 0 && mixer.level_q15[0] == 0);
    assert(voice_mixer_set_level(&mixer, 0, 200) == 0);
    assert(mixer.level[0] == VOICE_MIXER_LEVEL_STEPS - 1u &&
           mixer.level_q15[0] == 32767);
    assert(voice_mixer_set_level(&mixer, VOICE_MIXER_VOICES, 4) == -1);
    assert(voice_mixer_set_pan(&mixer, 0, -1) == 0);
    assert(mixer.left_q15[0] == 32767 && mixer.right_q15[0] == 0);
    assert(voice_mixer_set_pan(&mixer, 0, 127) == 0);
    assert(mixer.left_q15[0] == 0 && mixer.right_q15[0] == 32767);
    assert(voice_mixer_set_pan(&mixer, 0, 2) == 0);
    assert(mixer.left_q15[0] == 23170 && mixer.right_q15[0] == 23170);
    assert(voice_mixer_set_pan(&mixer, VOICE_MIXER_VOICES, 2) == -1);
    va_osc_init(&osc);
    osc.phase = 0x20000000u;
    juno_filter_init(&filter);
    juno_filter_update_coeffs(&filter);
    
    stereo[0] = stereo[1] = 0;
    /* exercise the post-osc filter chain: LP -> envelope -> DC -> EQ -> level */
    {
        voice_lp_filter_t lp;
        voice_dc_block_t dc;
        int32_t s;
        voice_lp_init(&lp);
        voice_dc_init(&dc);
        s = voice_lp_process(&lp, va_osc_process(&osc));
        s = (int32_t)(((int64_t)s * 16384) >> 15);
        s = audio_q15_saturate(s);
        s = voice_dc_process(&dc, s);
        s = juno_filter_process_sample(&filter, (int16_t)s);
        s = (int32_t)(((int64_t)s * mixer.level_q15[0]) >> 15);
        mixed = audio_q15_saturate(s);
    }
    assert(mixed >= -32768 && mixed <= 32767);
    voice_mixer_add_output(&mixer, 0, mixed, stereo);
    assert(stereo[0] == stereo[1]);
    stereo[0] = stereo[1] = 0;
    voice_mixer_set_pan(&mixer, 0, 0);
    voice_mixer_set_pan(&mixer, 1, 0);
    voice_mixer_set_pan(&mixer, 2, 0);
    voice_mixer_set_pan(&mixer, 3, 0);
    for (i = 0; i < VOICE_MIXER_VOICES; i++)
        voice_mixer_add_output(&mixer, i, AUDIO_Q15_MAX, stereo);
    assert(stereo[0] == VOICE_MIXER_VOICES * 32766);
    assert(q15_add_saturate(stereo[0], 0) == 32767);
    assert(q15_add_saturate(INT32_MAX, 0) == 32767);
    assert(q15_add_saturate(INT32_MIN, 0) == -32768);
    stereo[0] = stereo[1] = 0;
    voice_mixer_set_pan(&mixer, 0, 0);
    voice_mixer_set_level(&mixer, 0, 3);
    for (i = 0; i < 16; i++)
        va_osc_process(&osc);
    voice_mixer_set_level(&mixer, 0, 3);
    
    {
        voice_lp_filter_t lp;
        voice_dc_block_t dc;
        int32_t s;
        voice_lp_init(&lp);
        voice_dc_init(&dc);
        s = voice_lp_process(&lp, va_osc_process(&osc));
        s = (int32_t)(((int64_t)s * 16384) >> 15);
        s = audio_q15_saturate(s);
        s = voice_dc_process(&dc, s);
        s = juno_filter_process_sample(&filter, (int16_t)s);
        s = (int32_t)(((int64_t)s * mixer.level_q15[0]) >> 15);
        mixed = audio_q15_saturate(s);
    }
    voice_mixer_add_output(&mixer, 0, mixed, stereo);
    printf("stereo[0]=%d, stereo[1]=%d\n", stereo[0], stereo[1]);
    assert(stereo[1] == 0 && stereo[0] != 0);

    /* zero level and zero amplitude both yield exact silence */
    stereo[0] = stereo[1] = 0;
    voice_mixer_set_level(&mixer, 0, 0);
    assert(mixer.level_q15[0] == 0);
    voice_mixer_set_level(&mixer, 0, 3);
    assert(mixer.level_q15[0] == LEVEL_Q15_TABLE[3]);

    arp_init(&arp, 0);
    assert(arp.mode == ARP_STRUM);
    arp_set_tempo(&arp, 1);
    assert(arp.tempo_bpm == 30);
    arp_set_tempo(&arp, 120);
    arp_set_mode(&arp, ARP_UP);
    assert(arp_set_mode(&arp, (arp_mode_t)-1) == -1);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    for (i = 0; i < ARP_CLOCKS_PER_STEP - 1u; i++)
        arp_external_clock(&arp, clock_ms++);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));
    }
    arp_external_clock(&arp, clock_ms++);
    expect_event(&arp, -1, 0, 60, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 0, 1, 64, 1);
    arp_release(&arp, 60);
    expect_event(&arp, 1, -1, NOTE_NONE, 0);

    arp_set_mode(&arp, ARP_DOWN);
    arp_trigger(&arp, 60, (int8_t[]){67, 60, 72, 64});
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 3, 64, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 3, 2, 72, 1);

    arp_set_mode(&arp, ARP_UP);
    arp_trigger(&arp, 60, (int8_t[]){67, 60, 72, 64});
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 0, 67, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 0, 1, 60, 1);

    arp_set_mode(&arp, ARP_UP_DOWN);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, NOTE_NONE});
    for (i = 0; i < 5; i++) {
        static const int8_t expected_release[5] = {-1, 0, 1, 2, 1};
        static const int8_t expected_voice[5] = {0, 1, 2, 1, 0};
        static const int8_t expected_note[5] = {60, 64, 67, 64, 60};
        external_step(&arp, &clock_ms);
        expect_event(&arp, expected_release[i], expected_voice[i], expected_note[i], 1);
    }

    arp_set_mode(&arp, ARP_RANDOM);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    external_step(&arp, &clock_ms);
    {
        arp_event_t event;
        assert(arp_take_event(&arp, &event));
        assert(event.voice >= 0 && event.voice < 4);
        assert(event.gate);
    }

    /* Additive Strum: each voice is added with release_voice = -1 */
    arp_set_mode(&arp, ARP_STRUM);
    arp_trigger(&arp, 60, (int8_t[]){72, NOTE_NONE, 60, 67});
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 0, 72, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 2, 60, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 3, 67, 1);
    external_step(&arp, &clock_ms);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));   /* holds the stacked chord until release/next trigger */
    }
    assert(arp.strum_done);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    assert(!arp.strum_done);

    /* Voice Order tests: 1-2-3-4, 1-3-2-4, 1-4-2-3 */
    assert(arp_set_order(&arp, (arp_order_t)99) == -1);
    assert(arp_set_order(&arp, ARP_ORDER_1324) == 0);
    assert(arp_get_order(&arp) == ARP_ORDER_1324);
    arp_set_mode(&arp, ARP_UP);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 0, 60, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 0, 2, 67, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 2, 1, 64, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 1, 3, 72, 1);

    assert(arp_set_order(&arp, ARP_ORDER_1423) == 0);
    assert(arp_get_order(&arp) == ARP_ORDER_1423);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 0, 60, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 0, 3, 72, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 3, 1, 64, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, 1, 2, 67, 1);

    /* Additive Strum with ARP_ORDER_1324 */
    arp_set_mode(&arp, ARP_STRUM);
    arp_set_order(&arp, ARP_ORDER_1324);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 0, 60, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 2, 67, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 1, 64, 1);
    external_step(&arp, &clock_ms);
    expect_event(&arp, -1, 3, 72, 1);
    external_step(&arp, &clock_ms);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));
    }
    assert(arp.strum_done);
    arp_set_order(&arp, ARP_ORDER_1234);

    arp_init(&arp, 0);
    arp_set_mode(&arp, ARP_OFF);
    arp_cycle_mode(&arp);
    assert(arp.mode == ARP_OFF);                 /* ARP is enabled by its physical toggle, not mode selection */
    arp_set_mode(&arp, ARP_UP);
    arp_cycle_mode_by(&arp, -1);
    assert(arp.mode == ARP_STRUM);
    arp_cycle_mode_by(&arp, 1);
    assert(arp.mode == ARP_UP);
    arp_trigger(&arp, 60, (int8_t[]){60, NOTE_NONE, NOTE_NONE, NOTE_NONE});
    arp_poll(&arp, 124);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));
    }
    arp_poll(&arp, 125);
    expect_event(&arp, -1, 0, 60, 1);
    arp_external_clock(&arp, 126);
    assert(arp.external_clock);
    arp_poll(&arp, 2127);
    assert(!arp.external_clock);                 /* lost MIDI clock returns to the internal tempo */

    /* Rate divisions, Triplets, and Dotted Notes */
    arp_init(&arp, 0);
    arp_set_mode(&arp, ARP_UP);
    arp_set_tempo(&arp, 120);

    /* 1/16 (default 6 clocks) */
    assert(arp.rate == ARP_RATE_1_16);
    assert(arp.step_clock_target == 6);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    clock_ms = 0;
    for (i = 0; i < 5; i++)
        arp_external_clock(&arp, clock_ms++);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));
    }
    arp_external_clock(&arp, clock_ms++);
    expect_event(&arp, -1, 0, 60, 1);

    /* 1/8 (12 clocks) */
    assert(arp_set_rate(&arp, ARP_RATE_1_8) == 0);
    assert(arp.step_clock_target == 12);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    for (i = 0; i < 11; i++)
        arp_external_clock(&arp, clock_ms++);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));
    }
    arp_external_clock(&arp, clock_ms++);
    expect_event(&arp, -1, 0, 60, 1);

    /* 1/8T Triplet (8 clocks) */
    assert(arp_set_rate(&arp, ARP_RATE_1_8_T) == 0);
    assert(arp.step_clock_target == 8);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    for (i = 0; i < 7; i++)
        arp_external_clock(&arp, clock_ms++);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));
    }
    arp_external_clock(&arp, clock_ms++);
    expect_event(&arp, -1, 0, 60, 1);

    /* 1/16D Dotted (9 clocks) */
    assert(arp_set_rate(&arp, ARP_RATE_1_16_D) == 0);
    assert(arp.step_clock_target == 9);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    for (i = 0; i < 8; i++)
        arp_external_clock(&arp, clock_ms++);
    {
        arp_event_t event;
        assert(!arp_take_event(&arp, &event));
    }
    arp_external_clock(&arp, clock_ms++);
    expect_event(&arp, -1, 0, 60, 1);

    /* 1/4 (24 clocks) */
    assert(arp_set_rate(&arp, ARP_RATE_1_4) == 0);
    assert(arp.step_clock_target == 24);

    /* 1/32 (3 clocks) and 1/32T (2 clocks) */
    assert(arp_set_rate(&arp, ARP_RATE_1_32) == 0);
    assert(arp.step_clock_target == 3);
    assert(arp_set_rate(&arp, ARP_RATE_1_32_T) == 0);
    assert(arp.step_clock_target == 2);

    /* Swing / Shuffle */
    /* 1/16 at 67% swing: Pair = 12 clocks -> Step 0 = 8 clocks, Step 1 = 4 clocks */
    assert(arp_set_rate(&arp, ARP_RATE_1_16) == 0);
    arp_set_swing(&arp, 67);
    arp_trigger(&arp, 60, (int8_t[]){60, 64, 67, 72});
    assert(arp.step_clock_target == 8);

    /* Step 0 fires after 8 clocks */
    for (i = 0; i < 8; i++)
        arp_external_clock(&arp, clock_ms++);
    expect_event(&arp, -1, 0, 60, 1);
    assert(arp.step_clock_target == 4);

    /* Step 1 fires after 4 clocks */
    for (i = 0; i < 4; i++)
        arp_external_clock(&arp, clock_ms++);
    expect_event(&arp, 0, 1, 64, 1);
    assert(arp.step_clock_target == 8);

    return 0;
}
