/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <assert.h>
#include "ar_envelope.h"
#include "attack_table.h"

int main(void)
{
    ar_envelope_t env;
    int16_t out;
    uint32_t i, idx;

    printf("Running AR envelope tests...\n");

    /* 1. Initialization: verify sustain is ON by default */
    ar_envelope_init(&env);
    assert(env.state == AR_STATE_IDLE);
    assert(env.level_q16 == 0);
    assert(env.sustain_enabled == 1);

    /* 2. Fast attack (5ms, table index 0): verify monotonic rise, no overflow, hold at sustain */
    ar_envelope_set_attack_index(&env, 0);   /* 5ms */
    ar_envelope_set_release_index(&env, 0);  /* 5ms */
    ar_envelope_note_on(&env);
    assert(env.state == AR_STATE_ATTACK);

    int32_t prev = -1;
    uint32_t attack_steps = 0;
    while (env.state == AR_STATE_ATTACK && attack_steps < 500) {
        out = ar_envelope_process(&env);
        assert(out >= prev);  /* Monotonically increasing */
        assert(out >= 0 && out <= 32767);
        prev = out;
        attack_steps++;
    }

    assert(env.state == AR_STATE_SUSTAIN);
    assert(out == 32767);
    assert(env.level_q16 == 0x7FFF0000);

    /* 3. Non-looping verification: hold for 50,000 samples */
    for (i = 0; i < 50000; i++) {
        out = ar_envelope_process(&env);
        assert(out == 32767);
        assert(env.state == AR_STATE_SUSTAIN);
    }

    /* 4. Release phase: verify monotonic decrease to IDLE, no looping */
    ar_envelope_note_off(&env);
    assert(env.state == AR_STATE_RELEASE);

    prev = 32768;
    uint32_t release_steps = 0;
    while (env.state == AR_STATE_RELEASE && release_steps < 500) {
        out = ar_envelope_process(&env);
        assert(out <= prev);  /* Monotonically decreasing */
        assert(out >= 0 && out <= 32767);
        prev = out;
        release_steps++;
    }

    assert(env.state == AR_STATE_IDLE);
    assert(out == 0);
    assert(env.level_q16 == 0);

    /* Stays idle */
    for (i = 0; i < 1000; i++) {
        out = ar_envelope_process(&env);
        assert(out == 0);
        assert(env.state == AR_STATE_IDLE);
    }

    /* 5. Smooth retrigger: mid-release note-on must not slam to 0 */
    ar_envelope_set_attack_ms(&env, 50);
    ar_envelope_set_release_ms(&env, 200);
    ar_envelope_note_on(&env);
    /* Run to sustain */
    while (env.state == AR_STATE_ATTACK) {
        ar_envelope_process(&env);
    }
    assert(env.state == AR_STATE_SUSTAIN);

    /* Release halfway (200ms = 8800 samples) */
    ar_envelope_note_off(&env);
    for (i = 0; i < 4400; i++) {
        ar_envelope_process(&env);
    }
    assert(env.state == AR_STATE_RELEASE);
    int16_t mid_level = ar_envelope_process(&env);
    assert(mid_level > 5000 && mid_level < 30000);

    /* Retrigger! */
    ar_envelope_note_on(&env);
    assert(env.state == AR_STATE_ATTACK);
    int16_t retriggered_level = ar_envelope_process(&env);
    /* Level should NOT have slammed to 0 */
    assert(retriggered_level >= mid_level);

    /* 6. Verify 2000 ms Release: index 48 must not clamp to 800ms */
    ar_envelope_init(&env);
    ar_envelope_set_release_index(&env, 48);
    /* 2000 ms * 44 samples/ms = 88000 samples. Q16_MAX / 88000 = 24402 */
    assert(env.release_inc == 24402);
    /* Ensure old 800ms cap (release_inc = 61006) is not active */
    assert(env.release_inc < 30000);

    /* Verify full 2000ms decay takes ~88000 samples */
    ar_envelope_set_attack_index(&env, 0); /* 5ms fast attack */
    ar_envelope_note_on(&env);
    while (env.state == AR_STATE_ATTACK) {
        ar_envelope_process(&env);
    }
    assert(env.state == AR_STATE_SUSTAIN);
    ar_envelope_note_off(&env);
    assert(env.state == AR_STATE_RELEASE);
    uint32_t rel_2000_samples = 0;
    while (env.state == AR_STATE_RELEASE) {
        ar_envelope_process(&env);
        rel_2000_samples++;
    }
    assert(env.state == AR_STATE_IDLE);
    /* Exactly 88001 samples */
    assert(rel_2000_samples >= 87900 && rel_2000_samples <= 88100);

    /* 7. Verify all table indices (0..48) for attack and release: no overflow, always reaches sustain */
    for (idx = 0; idx < 49; idx++) {
        ar_envelope_init(&env);
        ar_envelope_set_attack_index(&env, idx);
        ar_envelope_set_release_index(&env, idx);
        ar_envelope_note_on(&env);

        /* Fast forward through attack */
        uint32_t max_cycles = ATTACK_STEP_TABLE[idx] * 44 + 500;
        uint32_t cycles = 0;
        while (env.state == AR_STATE_ATTACK && cycles < max_cycles) {
            out = ar_envelope_process(&env);
            assert(out >= 0 && out <= 32767);
            cycles++;
        }
        assert(env.state == AR_STATE_SUSTAIN);
        assert(env.level_q16 == 0x7FFF0000);

        /* Fast forward through release */
        ar_envelope_note_off(&env);
        assert(env.state == AR_STATE_RELEASE);
        cycles = 0;
        while (env.state == AR_STATE_RELEASE && cycles < max_cycles) {
            out = ar_envelope_process(&env);
            assert(out >= 0 && out <= 32767);
            cycles++;
        }
        assert(env.state == AR_STATE_IDLE);
        assert(env.level_q16 == 0);
    }

    printf("All AR envelope tests passed successfully!\n");
    return 0;
}