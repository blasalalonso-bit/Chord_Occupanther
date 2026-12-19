/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include "attack_table.h"
#include "ar_envelope.h"
#include "glide.h"

#define NV 4u
#define NOTE_NONE -1

typedef struct {
    uint32_t phase;
    uint32_t phase_inc;
} mock_osc_t;

typedef struct {
    uint32_t inc;
    int32_t gate;
    int32_t amp;
    ar_envelope_t env;
    mock_osc_t osc;
    int8_t note;
    uint32_t pending_inc;
    int32_t pending_gate;
    int8_t pending_note;
    uint8_t glide_enabled;
    glide_t glide;
    uint8_t legato_takeover;
} voice_mock_t;

static voice_mock_t voice[NV];
static mock_osc_t fading_osc[NV];
static int32_t fading_amp[NV];
static uint32_t fading_inc[NV];
static int8_t fading_note[NV];
static uint32_t fading_chord = 0;
static uint32_t dsp_reset_count[NV] = {0};

static void audio_reset_voice_dsp(uint32_t v) {
    voice[v].osc.phase = 0;
    dsp_reset_count[v]++;
}

static void test_capture_and_install(int experimental_mode) {
    uint32_t v;
    for (v = 0; v < NV; v++) {
        voice[v].legato_takeover = 0;
        if (experimental_mode) {
            /* Non-legato handoff: in AR_STATE_RELEASE or AR_STATE_IDLE, do not spawn fading voice */
            if (voice[v].env.state == AR_STATE_RELEASE || voice[v].env.state == AR_STATE_IDLE) {
                fading_note[v] = NOTE_NONE;
                fading_amp[v] = 0;
                fading_inc[v] = 0;
                voice[v].legato_takeover = 1;
                continue;
            }
        }
        uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
        int legato = voice[v].note != NOTE_NONE &&
                     voice[v].pending_note != NOTE_NONE && voice[v].pending_gate > 0 &&
                     cur_pitch != 0 && cur_pitch != voice[v].pending_inc;
        if (legato) {
            voice[v].legato_takeover = 1;
            fading_note[v] = NOTE_NONE;
            fading_amp[v] = 0;
            fading_inc[v] = 0;
        } else {
            fading_note[v] = voice[v].note;
            fading_amp[v] = voice[v].amp;
            fading_inc[v] = voice[v].inc;
            fading_osc[v].phase = voice[v].osc.phase;
            fading_osc[v].phase_inc = voice[v].osc.phase_inc;
        }
    }

    for (v = 0; v < NV; v++) {
        int8_t new_note = voice[v].pending_note;
        uint32_t new_inc = voice[v].pending_inc;
        int32_t new_gate = voice[v].pending_gate;

        if (new_note != NOTE_NONE && new_gate > 0) {
            uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
            if (experimental_mode) {
                int is_sustain = (voice[v].env.state == AR_STATE_SUSTAIN);
                if (is_sustain && voice[v].glide_enabled && voice[v].note != NOTE_NONE && cur_pitch != 0 && cur_pitch != new_inc) {
                    glide_init(&voice[v].glide, cur_pitch, new_inc, voice[v].env.attack_idx);
                    voice[v].inc = cur_pitch;
                } else {
                    voice[v].glide.active = 0;
                    voice[v].inc = new_inc;
                    if (voice[v].note == NOTE_NONE || voice[v].env.level_q16 == 0)
                        audio_reset_voice_dsp(v);
                }
            } else {
                if (voice[v].glide_enabled && voice[v].note != NOTE_NONE && cur_pitch != 0 && cur_pitch != new_inc) {
                    glide_init(&voice[v].glide, cur_pitch, new_inc, voice[v].env.attack_idx);
                    voice[v].inc = cur_pitch;
                } else {
                    voice[v].glide.active = 0;
                    voice[v].inc = new_inc;
                    if (voice[v].note == NOTE_NONE)
                        audio_reset_voice_dsp(v);
                }
            }
            voice[v].note = new_note;
            voice[v].gate = new_gate;
            ar_envelope_note_on(&voice[v].env);
        } else {
            voice[v].glide.active = 0;
            voice[v].note = NOTE_NONE;
            voice[v].gate = 0;
            voice[v].inc = 0;
            voice[v].env.level_q16 = 0;
            voice[v].env.state = AR_STATE_IDLE;
            voice[v].amp = 0;
            audio_reset_voice_dsp(v);
        }
    }

    if (experimental_mode) {
        uint32_t need_fade = 0;
        for (v = 0; v < NV; v++) {
            if (fading_note[v] != NOTE_NONE && fading_amp[v] > 0)
                need_fade = 1;
        }
        fading_chord = need_fade;
    } else {
        uint32_t active = 0;
        for (v = 0; v < NV; v++) {
            if (voice[v].note != NOTE_NONE && voice[v].amp > 0)
                active = 1;
        }
        fading_chord = active;
    }
}

int main(void) {
    printf("Testing Single-Voice Non-Legato Envelope Handoff vs 8-voice Fading...\n");

    /* TEST 1: Non-legato chord transition under experimental mode */
    {
        printf("  1. Non-legato trigger in experimental mode (state=RELEASE)...\n");
        voice[0].note = 60;
        voice[0].inc = 1000;
        voice[0].gate = 0; /* Released */
        voice[0].amp = 15000;
        voice[0].osc.phase = 12345;
        ar_envelope_init(&voice[0].env);
        ar_envelope_set_attack_ms(&voice[0].env, 50);
        ar_envelope_set_release_ms(&voice[0].env, 200);
        ar_envelope_note_on(&voice[0].env);
        while (voice[0].env.state == AR_STATE_ATTACK) ar_envelope_process(&voice[0].env);
        ar_envelope_note_off(&voice[0].env); /* Enters AR_STATE_RELEASE */
        assert(voice[0].env.state == AR_STATE_RELEASE);

        int i;
        for (i = 0; i < 1000; i++) ar_envelope_process(&voice[0].env);
        int32_t release_level_q16 = voice[0].env.level_q16;
        assert(release_level_q16 > 0 && release_level_q16 < 0x7FFF0000);

        voice[0].pending_note = 64;
        voice[0].pending_inc = 2000;
        voice[0].pending_gate = 9000;
        dsp_reset_count[0] = 0;

        test_capture_and_install(1); /* Experimental mode */

        assert(fading_chord == 0); /* NO 8-voice crossfading triggered! */
        assert(fading_note[0] == NOTE_NONE);
        assert(fading_amp[0] == 0);
        assert(voice[0].note == 64);
        assert(voice[0].osc.phase == 12345); /* Phase preserved, not reset */
        assert(dsp_reset_count[0] == 0); /* DSP continuity preserved */
        assert(voice[0].env.state == AR_STATE_ATTACK);
        assert(voice[0].env.level_q16 == release_level_q16); /* Level preserved! */

        ar_envelope_process(&voice[0].env);
        assert(voice[0].env.level_q16 > release_level_q16);
        assert(voice[0].env.level_q16 == (int32_t)((int64_t)release_level_q16 + voice[0].env.attack_inc));
        printf("     Passed: Single-voice in-place handoff, 0 fading voices, phase & level continuity preserved.\n");
    }

    /* TEST 2: Same non-legato transition under legacy mode (fading_chord = 1) */
    {
        printf("  2. Comparing against legacy mode under same conditions...\n");
        voice[0].note = 60;
        voice[0].inc = 1000;
        voice[0].gate = 0;
        voice[0].amp = 15000;
        voice[0].osc.phase = 12345;
        ar_envelope_init(&voice[0].env);
        ar_envelope_set_attack_ms(&voice[0].env, 50);
        ar_envelope_set_release_ms(&voice[0].env, 200);
        ar_envelope_note_on(&voice[0].env);
        while (voice[0].env.state == AR_STATE_ATTACK) ar_envelope_process(&voice[0].env);
        ar_envelope_note_off(&voice[0].env);
        int i;
        for (i = 0; i < 1000; i++) ar_envelope_process(&voice[0].env);

        voice[0].pending_note = 64;
        voice[0].pending_inc = 2000;
        voice[0].pending_gate = 9000;

        test_capture_and_install(0); /* Legacy mode */

        assert(fading_chord == 1);
        printf("     Legacy mode spawns fading_chord = 1 (8-voice duplicate crossfade).\n");
    }

    /* TEST 3: Preserve sustain / legato takeover behavior */
    {
        printf("  3. Preserved sustain / legato takeover behavior in experimental mode...\n");
        voice[0].note = 60;
        voice[0].inc = 1000;
        voice[0].gate = 9000; /* Key held */
        voice[0].amp = 30000;
        voice[0].osc.phase = 54321;
        voice[0].glide_enabled = 1;
        ar_envelope_init(&voice[0].env);
        ar_envelope_set_attack_ms(&voice[0].env, 50);
        ar_envelope_note_on(&voice[0].env);
        while (voice[0].env.state == AR_STATE_ATTACK) ar_envelope_process(&voice[0].env);
        assert(voice[0].env.state == AR_STATE_SUSTAIN);

        voice[0].pending_note = 67;
        voice[0].pending_inc = 3000;
        voice[0].pending_gate = 9000;

        test_capture_and_install(1); /* Experimental mode */

        assert(voice[0].legato_takeover == 1);
        assert(voice[0].glide.active == 1);
        assert(voice[0].glide.start_inc == 1000);
        assert(voice[0].glide.target_inc == 3000);
        assert(fading_chord == 0);
        assert(voice[0].env.state == AR_STATE_SUSTAIN);
        printf("     Passed: Legato takeover and glide intact on sustaining voice.\n");
    }

    printf("All voice handoff tests passed successfully!\n");
    return 0;
}
