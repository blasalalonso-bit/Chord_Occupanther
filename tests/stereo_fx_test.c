/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define FX_MONO_DIAGNOSTIC 0
#define FX_ZERO_FEEDBACK_DIAGNOSTIC 0
#include "va_osc_tables.h"
#include "stereo_fx.h"
#if STEREO_FX_BYPASS
#error "Stereo FX regression requires active FX processing"
#endif

static int16_t delay_line[STEREO_FX_MAX_DELAY_FRAMES * 2u];

int main(void)
{
    stereo_fx_t fx;
    int32_t input[2] = {0, 0};
    int32_t wet_left, wet_right;
    uint32_t i;

    memset(delay_line, 0xA5, sizeof delay_line);
    stereo_fx_init(&fx, delay_line);
    assert(fx.delay_ms == 320u);
    assert(fx.routing == STEREO_FX_STEREO);
    assert(fx.send_amount[0] == 32u);
    assert(fx.feedback_amount == 75u && fx.feedback_q15 == 18383);
    assert(fx.damping_q15 ==
           (int16_t)((60u * AUDIO_Q15_MAX + 63u) / 127u));
    for (i = 0; i < STEREO_FX_MAX_DELAY_FRAMES * 2u; i++)
        assert(delay_line[i] == 0);
    stereo_fx_set_delay_ms(&fx, 20);
    assert(fx.delay_ms == 20u && fx.delay_frames == 882u);
    stereo_fx_set_feedback(&fx, 127);
    assert(fx.feedback_q15 == STEREO_FX_FEEDBACK_MAX_Q15);
    assert(fx.feedback_q15 < AUDIO_Q15_MAX);
    stereo_fx_set_feedback(&fx, 120);
    assert(fx.feedback_q15 == 29413);
    stereo_fx_set_feedback(&fx, -1);
    assert(fx.feedback_amount == 0u && fx.feedback_q15 == 0);
    stereo_fx_set_feedback(&fx, 128);
    assert(fx.feedback_amount == 127u &&
           fx.feedback_q15 == STEREO_FX_FEEDBACK_MAX_Q15);

    stereo_fx_process(&fx, (int32_t[2]){32767, -16384}, &wet_left, &wet_right);
    assert(wet_left == 0 && wet_right == 0);
    for (i = 1; i < 882u; i++)
        stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(wet_left == 0 && wet_right == 0);
    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(wet_left > 0 && wet_right < 0);

    assert(stereo_fx_set_send(&fx, 0, 127) == 0);
    assert(stereo_fx_set_send(&fx, STEREO_FX_SEND_VOICES, 40) == -1);
    assert(stereo_fx_set_routing(&fx, STEREO_FX_STEREO) == 0);
    assert(stereo_fx_set_send(&fx, 0, 0) == 0);
    input[0] = input[1] = 0;
    stereo_fx_add_send(&fx, 0, AUDIO_Q15_MAX, AUDIO_Q15_MAX, 0, input);
    assert(input[0] == 0 && input[1] == 0);
    assert(stereo_fx_set_send(&fx, 0, 127) == 0);
    input[0] = input[1] = 0;
    stereo_fx_add_send(&fx, 0, 12000, AUDIO_Q15_MAX, 0, input);
    assert(input[0] > 0 && input[1] == 0);
    stereo_fx_add_send(&fx, 0, 30000, AUDIO_Q15_MAX, 0, input);
    assert(input[0] > AUDIO_Q15_MAX);

    assert(stereo_fx_set_routing(&fx, STEREO_FX_ROUTING_COUNT) == -1);
    assert(stereo_fx_scale_send_sum(8 * AUDIO_Q15_MAX) == 32767);
    assert(stereo_fx_scale_send_sum(INT32_MAX) == 32767);
    assert(stereo_fx_scale_send_sum(INT32_MIN) == -32767);
    assert(stereo_fx_feedback_sample(32767, 31129) == 31128);
    assert(stereo_fx_feedback_sample(-32768, 31129) == -31129);
    assert(stereo_fx_feedback_sample(INT32_MAX, INT32_MAX) == 31128);
    assert(stereo_fx_feedback_sample(INT32_MIN, -1) == 0);
    assert(fx_delay_wrap_ptr(STEREO_FX_MAX_DELAY_FRAMES,
                             STEREO_FX_MAX_DELAY_FRAMES) == 0u);
    assert(fx_delay_wrap_ptr(UINT32_MAX, STEREO_FX_MAX_DELAY_FRAMES) ==
           UINT32_MAX % STEREO_FX_MAX_DELAY_FRAMES);
    {
        int32_t filter_state = 0;
        assert(stereo_fx_apply_damping(16000, &filter_state, 16384) == 8000);
        assert(filter_state == 8000);
        assert(stereo_fx_apply_damping(16000, &filter_state, AUDIO_Q15_MAX) == 15999);
        assert(filter_state == 15999);
        filter_state = INT32_MAX;
        assert(stereo_fx_apply_damping(INT32_MIN, &filter_state, AUDIO_Q15_MAX) == 0);
        assert(filter_state == 0);
        assert(stereo_fx_apply_damping(INT32_MAX, &filter_state, AUDIO_Q15_MAX) == 32766);
        assert(filter_state == 32766);
    }
    {
        int16_t small_buffer[4] = {0, 0, 0, 0};
        fx_delay_line_t delay;
        fx_delay_line_init(&delay, small_buffer, 4u, 1u, 1u);
        assert(fx_delay_process_sample(&delay, INT32_MAX, 0, INT32_MAX) == 0);
        assert(small_buffer[0] == AUDIO_Q15_MAX);
        assert(delay.read_ptr == 0u && delay.write_ptr == 1u);
        assert(fx_delay_process_sample(&delay, INT32_MIN, 0, INT32_MAX) == 32766);
        assert(small_buffer[1] == -32768);
        assert(delay.read_ptr == 1u && delay.write_ptr == 2u);
        delay.read_ptr = UINT32_MAX;
        delay.write_ptr = UINT32_MAX;
        (void)fx_delay_process_sample(&delay, 0, 0, 0);
        assert(delay.read_ptr == 0u && delay.write_ptr == 0u);
    }
    stereo_fx_set_damping(&fx, 0);
    assert(fx.damping_q15 == 0);
    assert(stereo_fx_set_damping(&fx, 127) == 0);
    assert(fx.damping_q15 == AUDIO_Q15_MAX);
    assert(stereo_fx_set_wet(&fx, 127) == 0);
    assert(fx.wet_q15 == AUDIO_Q15_MAX);

    stereo_fx_init(&fx, delay_line);
    stereo_fx_set_delay_ms(&fx, 20);
    stereo_fx_set_feedback(&fx, 0);
    stereo_fx_set_damping(&fx, 127);
    stereo_fx_set_send(&fx, 0, 127);
    input[0] = input[1] = 0;
    stereo_fx_add_send(&fx, 0, 16000, AUDIO_Q15_MAX, 0, input);
    assert(input[0] > 0 && input[1] == 0);
    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(wet_left == 0 && wet_right == 0);
    input[0] = input[1] = 0;
    for (i = 1; i < 882u; i++)
        stereo_fx_process(&fx, input, &wet_left, &wet_right);
    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(wet_left > 0 && wet_right == 0);

    stereo_fx_init(&fx, delay_line);
    fx.delay_frames = 1u;
    stereo_fx_set_feedback(&fx, 0);
    stereo_fx_process(&fx,
                      (int32_t[2]){8 * AUDIO_Q15_MAX, -8 * AUDIO_Q15_MAX},
                      &wet_left, &wet_right);
    assert(delay_line[0] == AUDIO_Q15_MAX);
    assert(delay_line[1] == -AUDIO_Q15_MAX);
    fx.channel[0].write_ptr = UINT32_MAX;
    fx.delay_frames = UINT32_MAX;
    stereo_fx_process(&fx, (int32_t[2]){0, 0}, &wet_left, &wet_right);
    assert(fx.channel[0].write_ptr < STEREO_FX_MAX_DELAY_FRAMES);

    /* Tape Flutter / Delay Modulation tests */
    stereo_fx_init(&fx, delay_line);
    assert(fx.flutter_depth_q15 == 0);
    assert(fx.flutter_amount == 0);
    assert(fx.flutter_phase == 0);
    assert(fx.base_delay_frames == fx.delay_frames);

    stereo_fx_set_flutter(&fx, -5);
    assert(fx.flutter_amount == 0 && fx.flutter_depth_q15 == 0);
    stereo_fx_set_flutter(&fx, 200);
    assert(fx.flutter_amount == 127 && fx.flutter_depth_q15 == AUDIO_Q15_MAX);
    stereo_fx_set_flutter(&fx, 64);
    assert(fx.flutter_amount == 64);

    /* When flutter is 0, process_block preserves base_delay_frames */
    stereo_fx_set_flutter(&fx, 0);
    stereo_fx_set_delay_ms(&fx, 250);
    uint32_t expected_base = (AUDIO_SAMPLE_RATE * 250u + 500u) / 1000u;
    assert(fx.base_delay_frames == expected_base);
    assert(fx.delay_frames == expected_base);
    stereo_fx_process_block(&fx, 32);
    assert(fx.delay_frames == expected_base);

    /* When flutter is enabled, delay_frames modulates within +-24 frames of base */
    stereo_fx_set_flutter(&fx, 127);
    uint32_t min_seen = UINT32_MAX, max_seen = 0;
    for (i = 0; i < 2000; i++) {
        stereo_fx_process_block(&fx, 32);
        if (fx.delay_frames < min_seen) min_seen = fx.delay_frames;
        if (fx.delay_frames > max_seen) max_seen = fx.delay_frames;
        assert(fx.delay_frames >= (STEREO_FX_MIN_DELAY_MS * AUDIO_SAMPLE_RATE) / 1000u);
        assert(fx.delay_frames <= STEREO_FX_MAX_DELAY_FRAMES);
        assert(fx.delay_frames >= expected_base - 25u && fx.delay_frames <= expected_base + 25u);
    }
    /* Verify modulation actually moved around base */
    assert(min_seen < expected_base);
    assert(max_seen > expected_base);
    assert(fx.flutter_phase != 0);

    /* Disabling flutter restores base_delay_frames */
    stereo_fx_set_flutter(&fx, 0);
    assert(fx.delay_frames == expected_base);
    stereo_fx_process_block(&fx, 32);
    assert(fx.delay_frames == expected_base);

    /* Tempo-synced delay slew & clamping tests */
    stereo_fx_set_sync_mode(&fx, 1u);
    stereo_fx_set_sync_div(&fx, CLOCK_DIV_1_8);
    stereo_fx_set_sync_target_frames(&fx, 20000u, 0u);
    assert(fx.delay_sync_mode == 1u && fx.target_delay_frames == 20000u && fx.delay_clamped == 0u);
    uint32_t prev_base = fx.base_delay_frames;
    stereo_fx_process_block(&fx, 32);
    /* Must slew smoothly, not jump immediately */
    assert(fx.base_delay_frames > prev_base && fx.base_delay_frames < 20000u);
    for (i = 0; i < 600; i++)
        stereo_fx_process_block(&fx, 32);
    assert(fx.base_delay_frames == 20000u);
    assert(fx.delay_frames == 20000u);

    /* Clamping out-of-range sync targets */
    stereo_fx_set_sync_target_frames(&fx, STEREO_FX_MAX_DELAY_FRAMES + 5000u, 1u);
    assert(fx.target_delay_frames == STEREO_FX_MAX_DELAY_FRAMES);
    assert(fx.delay_clamped == 1u);
    stereo_fx_set_sync_mode(&fx, 0u);
    assert(fx.delay_sync_mode == 0u && fx.delay_clamped == 0u);

    /* Juno BBD Stereo Chorus tests */
    {
        static int16_t chorus_buf[JUNO_CHORUS_BUF_FRAMES * 2u];
        juno_chorus_t ch;
        int32_t out_l = 0, out_r = 0;
        juno_chorus_init(&ch, chorus_buf);
        assert(ch.mode == JUNO_CHORUS_OFF);

        /* OFF mode is bit-exact bypass */
        juno_chorus_process_sample(&ch, 12345, -6789, &out_l, &out_r);
        assert(out_l == 12345 && out_r == -6789);

        /* Mode I, II, I+II produce bounded stereo-widened output */
        for (uint8_t m = 1u; m < JUNO_CHORUS_COUNT; m++) {
            int32_t max_diff = 0;
            juno_chorus_set_mode(&ch, m);
            assert(ch.mode == m);
            for (uint32_t blk = 0; blk < 120u; blk++) {
                juno_chorus_process_block(&ch, 32u);
                for (uint32_t s = 0; s < 32u; s++) {
                    int32_t sig = ((int32_t)((blk * 32u + s) * 900u) & 0x7FFFu) - 16384;
                    juno_chorus_process_sample(&ch, sig, sig, &out_l, &out_r);
                    assert(out_l >= -32768 && out_l <= 32767);
                    assert(out_r >= -32768 && out_r <= 32767);
                    int32_t d = out_l - out_r;
                    if (d < 0) d = -d;
                    if (d > max_diff) max_diff = d;
                }
            }
            /* Anti-phase stereo modulation must create L/R difference */
            assert(max_diff > 100);
        }

        /* Switching back to OFF restores bypass */
        juno_chorus_set_mode(&ch, JUNO_CHORUS_OFF);
        juno_chorus_process_sample(&ch, 4321, -8765, &out_l, &out_r);
        assert(out_l == 4321 && out_r == -8765);

        /* Safe NULL buffer handling */
        juno_chorus_init(&ch, (int16_t *)0);
        juno_chorus_set_mode(&ch, JUNO_CHORUS_I);
        juno_chorus_process_block(&ch, 32u);
        juno_chorus_process_sample(&ch, 100, -100, &out_l, &out_r);
        assert(out_l == 100 && out_r == -100);
    }

    return 0;
}
