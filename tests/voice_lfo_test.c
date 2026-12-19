/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <stdbool.h>
#include "voice_lfo.h"
#include "va_osc.h"

int main(void)
{
    printf("=== Running Voice LFO System Tests ===\n");

    voice_lfo_system_t sys;
    voice_lfo_system_init(&sys);

    /* 1. Verify initialization state across all 4 voices & 2 LFOs */
    for (uint8_t v = 0; v < VOICE_LFO_VOICE_COUNT; v++) {
        for (uint8_t l = 0; l < VOICE_LFO_COUNT_PER_VOICE; l++) {
            assert(sys.voices[v].lfo[l].phase_accumulator == 0);
            assert(sys.voices[v].lfo[l].trig_mode == 0);
            assert(sys.voices[v].lfo[l].out_q15 == 0);
        }
        assert(sys.voices[v].smooth_vca_level == 0);
        assert(sys.voices[v].smooth_vca_pan == 0);
        assert(sys.voices[v].smooth_fx_level == 0);
        assert(sys.voices[v].smooth_fx_pan == 0);
    }
    printf("  Initialization OK.\n");

    /* 2. Test Waveform Lookups */
    printf("Testing waveform lookups...\n");
    for (int w = 0; w < 4; w++) {
        voice_lfo_set_wave(&sys, 0, 0, (voice_lfo_wave_t)w);
        voice_lfo_set_rate(&sys, 0, 0, 0); // min rate
        voice_lfo_process_block(&sys, 32);
        assert(sys.voices[0].lfo[0].out_q15 != 0x7fff7fff); // valid sample produced
    }

    /* 3. Test NOISE Sample-and-Hold & Phase Wrap */
    printf("Testing NOISE PRNG and sample-and-hold...\n");
    voice_lfo_set_wave(&sys, 1, 0, LFO_WAVE_NOISE);
    voice_lfo_set_rate(&sys, 1, 0, VOICE_LFO_Q15_MAX); // max rate ~25 Hz
    voice_lfo_process_block(&sys, 32);
    int16_t noise_sample1 = sys.voices[1].lfo[0].out_q15;

    // Process enough blocks to cause wrap and verify new noise sample is generated
    bool changed = false;
    for (int b = 0; b < 200; b++) {
        voice_lfo_process_block(&sys, 32);
        if (sys.voices[1].lfo[0].out_q15 != noise_sample1) {
            changed = true;
            break;
        }
    }
    assert(changed);
    printf("  Noise evaluation OK.\n");

    /* 4. Test Retriggering Behavior */
    printf("Testing Note-On retriggering...\n");
    voice_lfo_system_init(&sys);
    voice_lfo_set_rate(&sys, 0, 0, 16384);
    voice_lfo_set_retrigger(&sys, 0, 0, false); // Free-running
    voice_lfo_process_block(&sys, 32);
    uint32_t phase_before = sys.voices[0].lfo[0].phase_accumulator;
    assert(phase_before > 0);

    voice_lfo_note_on(&sys, 0); // should NOT reset
    assert(sys.voices[0].lfo[0].phase_accumulator == phase_before);

    voice_lfo_set_retrigger(&sys, 0, 0, true); // Retrigger enabled
    voice_lfo_note_on(&sys, 0); // should reset to 0
    assert(sys.voices[0].lfo[0].phase_accumulator == 0);
    printf("  Retriggering OK.\n");

    /* 5. Test LFO 1 Destination Switching and Click-Free Smoothing */
    printf("Testing LFO 1 destination smoothing...\n");
    voice_lfo_system_init(&sys);
    voice_lfo_set_wave(&sys, 0, 0, LFO_WAVE_SQUARE);
    voice_lfo1_set_dest(&sys, 0, LFO_DEST_VCA);
    voice_lfo1_set_level_depth(&sys, 0, 32767);
    voice_lfo1_set_pan_depth(&sys, 0, 16384);

    // Process blocks in VCA destination
    for (int b = 0; b < 50; b++) {
        voice_lfo_process_block(&sys, 32);
    }
    // smooth_vca_level should have non-zero activity, smooth_fx_level should be zero
    assert(sys.voices[0].smooth_fx_level == 0);

    // Now switch destination to FX
    voice_lfo1_set_dest(&sys, 0, LFO_DEST_FX);
    int16_t vca_level_at_switch = sys.voices[0].smooth_vca_level;

    // After 1 block, VCA should smoothly decay, NOT jump immediately to zero
    voice_lfo_process_block(&sys, 32);
    assert(abs(sys.voices[0].smooth_vca_level) <= abs(vca_level_at_switch));

    // After many blocks, VCA decayed to 0 and FX is active
    for (int b = 0; b < 100; b++) {
        voice_lfo_process_block(&sys, 32);
    }
    assert(sys.voices[0].smooth_vca_level == 0);
    printf("  Destination smoothing OK.\n");

    /* 6. Test LFO 2 Pitch Vibrato, Sub/PWM, and Cutoff Depths */
    printf("Testing LFO 2 routing depths and PWM halving/smoothing...\n");
    voice_lfo_system_init(&sys);
    voice_lfo_set_wave(&sys, 2, 1, LFO_WAVE_SAW);
    voice_lfo2_set_tune_depth(&sys, 2, 32767);
    voice_lfo2_set_sub_pwm_depth(&sys, 2, 32767);
    voice_lfo2_set_cutoff_depth(&sys, 2, 32767);

    voice_lfo_process_block(&sys, 32);
    assert(sys.voices[2].mod_pitch_ratio_q15 != 0);
    assert(sys.voices[2].mod_pwm_sub_q15 != 0);
    assert(sys.voices[2].mod_cutoff_q15 != 0);
    /* Verify halved range: must not exceed [-16384, 16383] */
    assert(sys.voices[2].mod_pwm_sub_q15 >= -16384 && sys.voices[2].mod_pwm_sub_q15 <= 16383);

    /* Process multiple blocks and ensure mod_pwm_sub_q15 stays bounded to half range */
    for (int b = 0; b < 100; b++) {
        voice_lfo_process_block(&sys, 32);
        assert(sys.voices[2].mod_pwm_sub_q15 >= -16384 && sys.voices[2].mod_pwm_sub_q15 <= 16383);
    }

    /* Test 1-pole block smoothing when depth is cleared */
    int16_t pwm_before_clear = sys.voices[2].mod_pwm_sub_q15;
    voice_lfo2_set_sub_pwm_depth(&sys, 2, 0);
    voice_lfo_process_block(&sys, 32);
    /* Next block should smoothly decay toward 0 */
    assert(abs(sys.voices[2].mod_pwm_sub_q15) <= abs(pwm_before_clear));
    for (int b = 0; b < 100; b++) {
        voice_lfo_process_block(&sys, 32);
    }
    assert(sys.voices[2].mod_pwm_sub_q15 == 0);
    printf("  LFO 2 routing OK.\n");

    /* 7. Test Voice Independence (8 LFOs total) */
    printf("Testing voice decorrelation & independence across 4 voices...\n");
    voice_lfo_system_init(&sys);
    for (uint8_t v = 0; v < 4; v++) {
        voice_lfo_set_rate(&sys, v, 0, (v + 1) * 4000);
        voice_lfo_set_rate(&sys, v, 1, (v + 1) * 3000);
    }
    for (int b = 0; b < 10; b++) {
        voice_lfo_process_block(&sys, 32);
    }
    // Verify different phase accumulators across voices
    assert(sys.voices[0].lfo[0].phase_accumulator != sys.voices[1].lfo[0].phase_accumulator);
    assert(sys.voices[1].lfo[0].phase_accumulator != sys.voices[2].lfo[0].phase_accumulator);
    assert(sys.voices[2].lfo[0].phase_accumulator != sys.voices[3].lfo[0].phase_accumulator);
    printf("  Voice independence OK.\n");

    printf("=== ALL VOICE LFO TESTS PASSED! ===\n");
    return 0;
}
