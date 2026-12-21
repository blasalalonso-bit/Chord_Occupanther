/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define main dinghy_host_main
#include "../firmware/src/dinghy.c"
#undef main

int main(void)
{
    uint32_t k;
    patch_preset_t saved;
    int8_t notes[CHORD_VOICE_COUNT];
    static const uint8_t GLIDE_MODES[4] = { GLIDE_MODE_OFF, GLIDE_MODE_ALL, GLIDE_MODE_VEL_LOW, GLIDE_MODE_ALL };
    static const uint8_t LFO1_DIVS[4] = { CLOCK_DIV_1_1, CLOCK_DIV_1_2D, CLOCK_DIV_1_4, CLOCK_DIV_1_8T };
    static const uint8_t LFO2_DIVS[4] = { CLOCK_DIV_1_16, CLOCK_DIV_1_8D, CLOCK_DIV_1_2, CLOCK_DIV_1_4T };
    static const uint8_t LFO1_TRIGS[4] = { 0u, 1u, 2u, 3u };
    static const uint8_t LFO2_TRIGS[4] = { 3u, 2u, 1u, 0u };

    printf("Starting V2.0 patch serialization round-trip tests...\n");

    chord_mapper_factory_init(&chord_mapper);
    macro_system_init(&macro_sys);
    voice_mixer_init(&voice_mixer);
    memset(delay_line_buffer, 0, sizeof(delay_line_buffer));
    stereo_fx_init(&stereo_fx, delay_line_buffer);
    juno_chorus_init(&stereo_fx.chorus, chorus_line_buffer);
    clock_engine_init(&clock_engine, CLOCK_BPM_DEFAULT, 0u);
    voice_lfo_system_init(&voice_lfos);
    for (k = 0; k < NV; k++) {
        va_osc_init_voice(&voice[k].osc, k);
        juno_filter_init(&voice_juno_filter[k]);
        ar_envelope_init(&voice[k].env);
    }

    /* Populate distinct non-default values for all 38 V2.0 parameter words across all 4 voices */
    for (k = 0; k < 4u; k++) {
        osc_wav[k] = (uint8_t)(5u + k * 11u);           /* 5, 16, 27, 38 */
        edit_glide[k] = GLIDE_MODES[k];                 /* OFF, ALL, VEL, ALL */
        voice[k].glide_mode = edit_glide[k];
        edit_env_mod[k] = (uint8_t)(7u + k * 10u);      /* 7, 17, 27, 37 */
        osc_spw[k] = (uint8_t)(4u + k * 12u);           /* 4, 16, 28, 40 */
        osc_drf[k] = (uint8_t)(9u + k * 9u);            /* 9, 18, 27, 36 */
        lfo1_pv_div[k] = LFO1_DIVS[k];
        lfo1_pv_trig[k] = LFO1_TRIGS[k];
        lfo2_pv_div[k] = LFO2_DIVS[k];
        lfo2_pv_trig[k] = LFO2_TRIGS[k];
        edit_lvl[k] = (uint8_t)(10u + k * 11u);         /* 10, 21, 32, 43 */
        edit_pan[k] = (uint8_t)(6u + k * 13u);          /* 6, 19, 32, 45 */
        voice[k].env.attack_idx = (uint8_t)(3u + k * 12u);  /* 3, 15, 27, 39 */
        voice[k].env.release_idx = (uint8_t)(11u + k * 11u);/* 11, 22, 33, 44 */
        edit_cutoff[k] = (uint8_t)(8u + k * 14u);       /* 8, 22, 36, 50 */
        edit_hpf[k] = (uint8_t)(k & 3u);                /* 0, 1, 2, 3 */
        fx_send_lvl[k] = (uint8_t)(5u + k * 13u);       /* 5, 18, 31, 44 */
    }
    stereo_fx.delay_ms = 345u;
    fx_delay_sync = 1u;
    fx_delay_div = CLOCK_DIV_1_8D;
    fx_feedback_pct = 67u;
    fx_flutter_amt = 89u;
    fx_bypassed = 1u;
    fx_chorus_mode = 3u; /* I+II */

    lfo1_shape = 3u;       /* Sqr */
    lfo1_retrigger = 1u;
    lfo2_shape = 4u;       /* Noise */
    lfo2_retrigger = 1u;
    lfo1_rate_hz10 = 135u;
    lfo2_rate_hz10 = 217u;
    lfo1_delay_idx = 19u;
    lfo2_delay_idx = 42u;

    set.ch = 11u;
    set.pitch_bend_dest = 4u;

    /* Custom chord map notes at boundaries 48 (C3) and 84 (C6) */
    chord_mapper_set(&chord_mapper, 48, 0, 48);
    chord_mapper_set(&chord_mapper, 48, 1, 51);
    chord_mapper_set(&chord_mapper, 48, 2, 55);
    chord_mapper_set(&chord_mapper, 48, 3, 58);

    chord_mapper_set(&chord_mapper, 84, 0, 84);
    chord_mapper_set(&chord_mapper, 84, 1, 89);
    chord_mapper_set(&chord_mapper, 84, 2, 91);
    chord_mapper_set(&chord_mapper, 84, 3, NOTE_NONE);

    /* Custom macro link */
    macro_sys.slots[0].cc_source = 74u;
    macro_sys.slots[0].links[0].dest_id = MACRO_DEST_V2_CUTOFF;
    macro_sys.slots[0].links[0].depth_pct = -45;
    macro_sys.slots[0].links[0].base_value = 30;
    macro_sys.slots[1].cc_source = 1u;
    macro_sys.slots[1].links[1].dest_id = MACRO_DEST_DELAY_FEEDBACK;
    macro_sys.slots[1].links[1].depth_pct = 80;
    macro_sys.slots[1].links[1].base_value = 12;

    memset(&saved, 0, sizeof(saved));
    memcpy(saved.name, "ROUNDTRIP TEST  ", PRESET_NAME_LEN);
    saved.name[PRESET_NAME_LEN] = '\0';
    saved.version = PRESET_SCHEMA_VERSION;
    saved.flags = PRESET_FLAG_USED;
    memcpy(current_patch_name, "ROUNDTRIP TEST ", sizeof(current_patch_name));
    synth_capture_patch_full(&saved);

    /* Verify V3/V4 release indices were not clobbered in params[26..27] */
    assert(saved.synth_parameters[24] == 11);
    assert(saved.synth_parameters[25] == 22);
    assert(saved.synth_parameters[26] == 33);
    assert(saved.synth_parameters[27] == 44);

    /* Overwrite every live field with opposite/different values */
    for (k = 0; k < 4u; k++) {
        osc_wav[k] = 0u;
        edit_glide[k] = (uint8_t)((GLIDE_MODES[k] + 1u) % GLIDE_MODE_COUNT);
        voice[k].glide_mode = edit_glide[k];
        edit_env_mod[k] = 0u;
        osc_spw[k] = 0u;
        osc_drf[k] = 0u;
        lfo1_pv_div[k] = CLOCK_DIV_1_32;
        lfo1_pv_trig[k] = 0u;
        lfo2_pv_div[k] = CLOCK_DIV_1_32;
        lfo2_pv_trig[k] = 0u;
        edit_lvl[k] = 0u;
        edit_pan[k] = 0u;
        voice[k].env.attack_idx = 0u;
        voice[k].env.release_idx = 0u;
        edit_cutoff[k] = 0u;
        edit_hpf[k] = 0u;
        fx_send_lvl[k] = 0u;
    }
    stereo_fx.delay_ms = 20u;
    fx_delay_sync = 0u;
    fx_delay_div = CLOCK_DIV_1_8;
    fx_feedback_pct = 0u;
    fx_flutter_amt = 0u;
    fx_bypassed = 0u;
    fx_chorus_mode = 0u;

    lfo1_shape = 0u;
    lfo1_retrigger = 0u;
    lfo2_shape = 0u;
    lfo2_retrigger = 0u;
    lfo1_rate_hz10 = 10u;
    lfo2_rate_hz10 = 10u;
    lfo1_delay_idx = 0u;
    lfo2_delay_idx = 0u;

    set.ch = 1u;
    set.pitch_bend_dest = 0u;
    chord_mapper_factory_init(&chord_mapper);
    macro_system_init(&macro_sys);
    memcpy(current_patch_name, "DIFFERENT NAME ", sizeof(current_patch_name));

    assert(patch_is_modified());

    /* Recall and verify exact round-trip equality across all V2.0 fields */
    synth_recall_patch_full(&saved);

    for (k = 0; k < 4u; k++) {
        assert(osc_wav[k] == (uint8_t)(5u + k * 11u));
        assert(edit_glide[k] == GLIDE_MODES[k]);
        assert(voice[k].glide_mode == GLIDE_MODES[k]);
        assert(edit_env_mod[k] == (uint8_t)(7u + k * 10u));
        assert(osc_spw[k] == (uint8_t)(4u + k * 12u));
        assert(osc_drf[k] == (uint8_t)(9u + k * 9u));
        assert(lfo1_pv_div[k] == LFO1_DIVS[k]);
        assert(lfo1_pv_trig[k] == LFO1_TRIGS[k]);
        assert(lfo2_pv_div[k] == LFO2_DIVS[k]);
        assert(lfo2_pv_trig[k] == LFO2_TRIGS[k]);
        assert(edit_lvl[k] == (uint8_t)(10u + k * 11u));
        assert(edit_pan[k] == (uint8_t)(6u + k * 13u));
        assert(voice[k].env.attack_idx == (uint8_t)(3u + k * 12u));
        assert(voice[k].env.release_idx == (uint8_t)(11u + k * 11u));
        assert(edit_cutoff[k] == (uint8_t)(8u + k * 14u));
        assert(edit_hpf[k] == (uint8_t)(k & 3u));
        assert(fx_send_lvl[k] == (uint8_t)(5u + k * 13u));
    }
    assert(stereo_fx.delay_ms == 345u);
    assert(fx_delay_sync == 1u);
    assert(fx_delay_div == CLOCK_DIV_1_8D);
    assert(fx_feedback_pct == 67u);
    assert(fx_flutter_amt == 89u);
    assert(fx_bypassed == 1u);
    assert(fx_chorus_mode == 3u);

    assert(lfo1_shape == 3u);
    assert(lfo1_retrigger == 1u);
    assert(lfo2_shape == 4u);
    assert(lfo2_retrigger == 1u);
    assert(lfo1_rate_hz10 == 135u);
    assert(lfo2_rate_hz10 == 217u);
    assert(lfo1_delay_idx == 19u);
    assert(lfo2_delay_idx == 42u);

    assert(set.ch == 11u);
    assert(set.pitch_bend_dest == 4u);

    assert(chord_mapper_get(&chord_mapper, 48, notes));
    assert(notes[0] == 48 && notes[1] == 51 && notes[2] == 55 && notes[3] == 58);
    assert(chord_mapper_get(&chord_mapper, 84, notes));
    assert(notes[0] == 84 && notes[1] == 89 && notes[2] == 91 && notes[3] == NOTE_NONE);

    assert(macro_sys.slots[0].cc_source == 74u);
    assert(macro_sys.slots[0].links[0].dest_id == MACRO_DEST_V2_CUTOFF);
    assert(macro_sys.slots[0].links[0].depth_pct == -45);
    assert(macro_sys.slots[0].links[0].base_value == 30);
    assert(macro_sys.slots[1].cc_source == 1u);
    assert(macro_sys.slots[1].links[1].dest_id == MACRO_DEST_DELAY_FEEDBACK);
    assert(macro_sys.slots[1].links[1].depth_pct == 80);
    assert(macro_sys.slots[1].links[1].base_value == 12);

    assert(!patch_is_modified());

    /* Mutate V4 release, FX bypass, chorus mode, glide mode, LFO1 PV trig, LFO2 rate */
    voice[3].env.release_idx = 12u;
    assert(patch_is_modified());
    voice[3].env.release_idx = 44u;
    assert(!patch_is_modified());

    fx_bypassed = 0u;
    assert(patch_is_modified());
    fx_bypassed = 1u;
    assert(!patch_is_modified());

    fx_chorus_mode = 1u;
    assert(patch_is_modified());
    fx_chorus_mode = 3u;
    assert(!patch_is_modified());

    edit_glide[2] = GLIDE_MODE_OFF;
    assert(patch_is_modified());
    edit_glide[2] = GLIDE_MODE_VEL_LOW;
    assert(!patch_is_modified());

    lfo1_pv_trig[1] = 3u;
    assert(patch_is_modified());
    lfo1_pv_trig[1] = LFO1_TRIGS[1];
    assert(!patch_is_modified());

    lfo2_rate_hz10 = 200u;
    assert(patch_is_modified());
    lfo2_rate_hz10 = 217u;
    assert(!patch_is_modified());

    printf("All V2.0 patch serialization round-trip tests passed!\n");
    return 0;
}
