/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include "glide.h"
#include "attack_table.h"

typedef struct {
    uint32_t inc;
    uint32_t last_chord_inc;
    int32_t gate;
    int8_t note;
    uint8_t attack_idx;
    uint8_t glide_mode;
    uint8_t glide_vel_thresh;
    glide_t glide;
} mock_voice_t;

static const uint32_t MOCK_INC_C9[12] = {
    815363807u, 863847862u, 915214929u, 969636441u, 1027294024u, 1088380105u,
    1153098554u, 1221665363u, 1294309365u, 1371273005u, 1452813141u, 1539201906u
};

static uint32_t mock_note_phase_inc(uint32_t note)
{
    return MOCK_INC_C9[note % 12u] >> (10u - note / 12u);
}

static void trigger_voice_note(mock_voice_t *v, int8_t new_note, int32_t new_gate, uint8_t new_vel)
{
    if (new_note != -1 && new_gate > 0) {
        uint32_t new_inc = mock_note_phase_inc((uint8_t)new_note);
        uint32_t cur_pitch = v->glide.active ? (uint32_t)v->glide.cur_inc : v->inc;
        uint32_t start_pitch = (cur_pitch != 0u) ? cur_pitch : v->last_chord_inc;
        uint8_t do_glide = glide_should_trigger(v->glide_mode, v->glide_vel_thresh, new_vel);

        if (do_glide && start_pitch != 0u && start_pitch != new_inc) {
            glide_init(&v->glide, start_pitch, new_inc, v->attack_idx);
            v->inc = start_pitch;
        } else {
            v->glide.active = 0;
            v->inc = new_inc;
        }
        v->last_chord_inc = new_inc;
        v->note = new_note;
        v->gate = new_gate;
    } else {
        v->glide.active = 0;
        v->note = -1;
        v->gate = 0;
        v->inc = 0;
    }
}

static void render_block(mock_voice_t *v)
{
    if (v->glide.active) {
        glide_tick(&v->glide);
        v->inc = (uint32_t)v->glide.cur_inc;
    }
}

int main(void)
{
    printf("Running Voice Glide Integration tests...\n");

    mock_voice_t voices[4] = {0};
    for (int i = 0; i < 4; i++) {
        voices[i].note = -1;
        voices[i].attack_idx = 0; /* 5ms -> 6 blocks */
        voices[i].glide_mode = GLIDE_MODE_OFF;
        voices[i].glide_vel_thresh = GLIDE_DEFAULT_VEL_THRESH;
    }

    voices[2].glide_mode = GLIDE_MODE_ALL;

    /* 1: Cold start verification */
    printf("  1. Testing Cold Start behavior...\n");
    trigger_voice_note(&voices[2], 60, 100, 100);
    assert(voices[2].glide.active == 0);
    assert(voices[2].inc == mock_note_phase_inc(60));
    printf("     Cold start snapped instantly (OK).\n");

    /* 2: Legato transition on Voice 3 */
    printf("  2. Testing Legato Glide transition on Voice 3...\n");
    uint32_t c4_inc = mock_note_phase_inc(60);
    uint32_t g4_inc = mock_note_phase_inc(67);
    trigger_voice_note(&voices[2], 67, 100, 100);
    assert(voices[2].glide.active == 1);
    assert(voices[2].glide.start_inc == c4_inc);
    assert(voices[2].glide.target_inc == g4_inc);

    uint32_t prev_pitch = c4_inc;
    while (voices[2].glide.active) {
        render_block(&voices[2]);
        assert(voices[2].inc >= prev_pitch);
        prev_pitch = voices[2].inc;
    }
    assert(voices[2].inc == g4_inc);
    printf("     Voice 3 glided smoothly C4->G4 and reached target (OK).\n");

    /* 3: Zero Cross-Voice Bleed */
    printf("  3. Testing Zero Cross-Voice Bleed...\n");
    trigger_voice_note(&voices[0], 48, 100, 100);
    uint32_t f3_inc = mock_note_phase_inc(53);
    uint32_t d4_inc = mock_note_phase_inc(62);

    trigger_voice_note(&voices[0], 53, 100, 100);
    trigger_voice_note(&voices[2], 62, 100, 100);

    assert(voices[0].glide.active == 0);
    assert(voices[0].inc == f3_inc);
    assert(voices[2].glide.active == 1);
    assert(voices[2].glide.start_inc == g4_inc);
    assert(voices[2].glide.target_inc == d4_inc);

    while (voices[2].glide.active) {
        render_block(&voices[0]);
        render_block(&voices[2]);
        assert(voices[0].inc == f3_inc); /* ZERO BLEED */
    }
    assert(voices[0].inc == f3_inc);
    assert(voices[2].inc == d4_inc);
    printf("     Voice 0 stable at F3 while Voice 2 glided downward (OK).\n");

    /* 4: Note-off immediate abort */
    printf("  4. Testing Note-Off abort...\n");
    trigger_voice_note(&voices[2], 72, 100, 100);
    assert(voices[2].glide.active == 1);
    render_block(&voices[2]);
    trigger_voice_note(&voices[2], -1, 0, 0);
    assert(voices[2].glide.active == 0);
    printf("     Glide aborted immediately on release (OK).\n");

    /* 5: Interrupted mid-glide transition (reset last_chord_inc so C4 starts fresh) */
    printf("  5. Testing Interrupted mid-glide transition...\n");
    voices[2].last_chord_inc = 0;
    trigger_voice_note(&voices[2], 60, 100, 100);
    trigger_voice_note(&voices[2], 72, 100, 100);
    render_block(&voices[2]);
    render_block(&voices[2]);
    uint32_t mid_pitch = voices[2].inc;
    assert(mid_pitch > mock_note_phase_inc(60) && mid_pitch < mock_note_phase_inc(72));

    uint32_t e4_inc = mock_note_phase_inc(64);
    trigger_voice_note(&voices[2], 64, 100, 100);
    assert(voices[2].glide.active == 1);
    assert(voices[2].glide.start_inc == mid_pitch);
    assert(voices[2].glide.target_inc == e4_inc);
    while (voices[2].glide.active) {
        render_block(&voices[2]);
    }
    assert(voices[2].inc == e4_inc);
    printf("     Mid-glide interruption glided seamlessly from interrupted pitch (OK).\n");

    /* 6: Detached (post-release) glide from last_chord_inc */
    printf("  6. Testing detached glide from last_chord_inc...\n");
    trigger_voice_note(&voices[2], -1, 0, 0);
    assert(voices[2].inc == 0);
    assert(voices[2].last_chord_inc == e4_inc);
    trigger_voice_note(&voices[2], 69, 100, 100);
    assert(voices[2].glide.active == 1);
    assert(voices[2].glide.start_inc == e4_inc);
    assert(voices[2].glide.target_inc == mock_note_phase_inc(69));
    while (voices[2].glide.active) {
        render_block(&voices[2]);
    }
    assert(voices[2].inc == mock_note_phase_inc(69));
    printf("     Detached glide from last_chord_inc OK.\n");

    /* 7: Velocity-gated glide (VEL_LOW: softer notes glide, harder notes snap) */
    printf("  7. Testing VEL_LOW velocity-gated glide on Voice 2...\n");
    voices[1].glide_mode = GLIDE_MODE_VEL_LOW;
    voices[1].glide_vel_thresh = 70;
    trigger_voice_note(&voices[1], 60, 100, 100); /* cold start */
    assert(voices[1].glide.active == 0);

    trigger_voice_note(&voices[1], 67, 100, 71);  /* harder than threshold -> snap */
    assert(voices[1].glide.active == 0);
    assert(voices[1].inc == mock_note_phase_inc(67));

    trigger_voice_note(&voices[1], 60, 100, 70);  /* at threshold -> glide */
    assert(voices[1].glide.active == 1);
    assert(voices[1].glide.start_inc == mock_note_phase_inc(67));
    while (voices[1].glide.active) {
        render_block(&voices[1]);
    }
    assert(voices[1].inc == mock_note_phase_inc(60));

    trigger_voice_note(&voices[1], -1, 0, 0);     /* detach */
    trigger_voice_note(&voices[1], 72, 100, 40);  /* soft detached -> glide from C4 */
    assert(voices[1].glide.active == 1);
    assert(voices[1].glide.start_inc == mock_note_phase_inc(60));
    assert(voices[1].glide.target_inc == mock_note_phase_inc(72));
    printf("     VEL_LOW soft/hard & detached glide OK.\n");

    printf("\nAll Voice Glide Integration tests PASSED successfully!\n");
    return 0;
}
