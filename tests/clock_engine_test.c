/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "clock_engine.h"

int main(void)
{
    clock_engine_t clk;
    uint8_t clamped = 0;

    printf("=== Running Clock Engine Tests ===\n");

    /* 1. Initialization and BPM bounds */
    clock_engine_init(&clk, 120u, 0u);
    assert(clk.internal_bpm == 120u);
    assert(clk.quarter_us == 500000u);
    assert(clk.ext_locked == 0u);
    assert(clock_engine_get_bpm(&clk) == 120u);

    clock_engine_set_bpm(&clk, 10u);
    assert(clk.internal_bpm == CLOCK_BPM_MIN);
    assert(clk.quarter_us == CLOCK_QUARTER_US_MAX);
    assert(clock_engine_get_bpm(&clk) == CLOCK_BPM_MIN);

    clock_engine_set_bpm(&clk, 500u);
    assert(clk.internal_bpm == CLOCK_BPM_MAX);
    assert(clk.quarter_us == CLOCK_QUARTER_US_MIN);
    assert(clock_engine_get_bpm(&clk) == CLOCK_BPM_MAX);

    /* 2. Sweep BPM 30..300 and verify LFO quarter-note phase inc accuracy */
    for (uint32_t bpm = CLOCK_BPM_MIN; bpm <= CLOCK_BPM_MAX; bpm += 15u) {
        clock_engine_set_bpm(&clk, bpm);
        assert(clock_engine_get_bpm(&clk) == bpm);
        uint32_t inc_1_4 = clock_div_inc_per_sample(clk.quarter_inc_per_sample, CLOCK_DIV_1_4);
        uint32_t inc_1_8 = clock_div_inc_per_sample(clk.quarter_inc_per_sample, CLOCK_DIV_1_8);
        uint32_t inc_1_2 = clock_div_inc_per_sample(clk.quarter_inc_per_sample, CLOCK_DIV_1_2);
        assert(inc_1_4 == clk.quarter_inc_per_sample);
        assert(inc_1_8 >= inc_1_4 * 2u - 2u && inc_1_8 <= inc_1_4 * 2u + 2u);
        assert(inc_1_2 * 2u >= inc_1_4 - 2u && inc_1_2 * 2u <= inc_1_4 + 2u);
        /* Verify 1 quarter note at 120 BPM ~= 194784 inc/sample */
        if (bpm == 120u) {
            assert(inc_1_4 > 194700u && inc_1_4 < 194850u);
        }
    }
    printf("  BPM sweep & LFO increments OK.\n");

    /* 3. Delay frames & strict clamp at 750 ms (33075 frames @ 44.1 kHz) */
    const uint32_t max_frames = 33075u;
    const uint32_t min_frames = 882u;

    /* At 120 BPM (500 ms quarter): 1/4 = 22050 frames, not clamped */
    uint32_t f_1_4 = clock_div_to_delay_frames(500000u, CLOCK_DIV_1_4, min_frames, max_frames, &clamped);
    assert(clamped == 0u);
    assert(f_1_4 == 22050u);

    /* At 120 BPM: 1/8D = 375 ms = 16538 frames */
    uint32_t f_1_8d = clock_div_to_delay_frames(500000u, CLOCK_DIV_1_8D, min_frames, max_frames, &clamped);
    assert(clamped == 0u);
    assert(f_1_8d >= 16537u && f_1_8d <= 16538u);

    /* At 120 BPM: 1/2 = 1000 ms -> strictly clamped to 33075 with clamped=1 */
    uint32_t f_1_2 = clock_div_to_delay_frames(500000u, CLOCK_DIV_1_2, min_frames, max_frames, &clamped);
    assert(clamped == 1u);
    assert(f_1_2 == max_frames);

    /* At 30 BPM (2000 ms quarter): 1/4 is clamped */
    uint32_t f_slow = clock_div_to_delay_frames(2000000u, CLOCK_DIV_1_4, min_frames, max_frames, &clamped);
    assert(clamped == 1u);
    assert(f_slow == max_frames);

    /* At 300 BPM (200 ms quarter): 1/32 = 25 ms = 1103 frames, above min */
    uint32_t f_fast = clock_div_to_delay_frames(200000u, CLOCK_DIV_1_32, min_frames, max_frames, &clamped);
    assert(clamped == 0u);
    assert(f_fast >= min_frames && f_fast <= 1104u);
    printf("  Delay frame math & clamping OK.\n");

    /* 4. External MIDI 0xF8 lock, smoothing, 0xFA epoch, and 2000 ms timeout fallback */
    clock_engine_init(&clk, 120u, 1000u);
    clock_engine_on_midi_start(&clk);
    assert(clk.running == 1u);
    assert(clk.start_epoch == 1u);

    /* Feed 25 ticks at ~150 BPM (400 ms per quarter = 16.67 ms/tick) */
    uint32_t t = 1000u;
    for (uint32_t n = 0; n < 48u; n++) {
        t = 1000u + (n * 400u) / 24u;
        clock_engine_on_midi_clock(&clk, t);
    }
    assert(clk.ext_locked == 1u);
    uint16_t locked_bpm = clock_engine_get_bpm(&clk);
    assert(locked_bpm >= 148u && locked_bpm <= 152u);

    /* Internal BPM change should NOT override active external lock */
    clock_engine_set_bpm(&clk, 90u);
    assert(clk.internal_bpm == 90u);
    assert(clock_engine_get_bpm(&clk) >= 148u);

    /* Poll before timeout keeps lock */
    clock_engine_poll(&clk, t + 1900u);
    assert(clk.ext_locked == 1u);

    /* Poll after >2000 ms timeout falls back cleanly to internal 90 BPM */
    clock_engine_poll(&clk, t + 2001u);
    assert(clk.ext_locked == 0u);
    assert(clk.running == 0u);
    assert(clock_engine_get_bpm(&clk) == 90u);

    /* Stop clears running flag */
    clock_engine_on_midi_start(&clk);
    assert(clk.start_epoch == 2u && clk.running == 1u);
    clock_engine_on_midi_stop(&clk);
    assert(clk.running == 0u);
    printf("  External MIDI clock lock & fallback OK.\n");

    printf("=== ALL CLOCK ENGINE TESTS PASSED! ===\n");
    return 0;
}
