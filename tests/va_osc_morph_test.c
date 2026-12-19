/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <math.h>

#include "va_osc.h"

static void test_wavetables(void)
{
    printf("Testing wavetables...\n");
    assert(va_wavetable_sine[0] == 0);
    assert(va_wavetable_sine[128] == 32767);
    assert(va_wavetable_sine[256] == 0);
    assert(va_wavetable_sine[384] == -32767);

    assert(va_wavetable_triangle[0] == 0);
    assert(va_wavetable_triangle[128] == 32767);
    assert(va_wavetable_triangle[256] == 0);
    assert(va_wavetable_triangle[384] == -32767);

    assert(va_wavetable_saw[0] == -32767);
    assert(va_wavetable_saw[511] == 32767);

    assert(va_wavetable_square[0] == 32767);
    assert(va_wavetable_square[255] == 32767);
    assert(va_wavetable_square[256] == -32767);
    assert(va_wavetable_square[511] == -32767);

    assert(va_osc_lookup_linear(va_wavetable_sine, 0) == 0);
    assert(va_osc_lookup_linear(va_wavetable_sine, 128u << 23) == 32767);

    int16_t s0 = va_wavetable_sine[0];
    int16_t s1 = va_wavetable_sine[1];
    int16_t mid = va_osc_lookup_linear(va_wavetable_sine, 16384u << 8);
    assert(mid == (s0 + s1) / 2);

    uint32_t wrap_phase = (511u << 23) | (16384u << 8);
    int16_t wrap_val = va_osc_lookup_linear(va_wavetable_sine, wrap_phase);
    int32_t exp_wrap = va_wavetable_sine[511] + (((va_wavetable_sine[0] - va_wavetable_sine[511]) * 16384) >> 15);
    assert(wrap_val == (int16_t)exp_wrap);
    printf("  Wavetables and interpolation OK.\n");
}

static void test_morphing(void)
{
    printf("Testing continuous morphing...\n");
    va_osc_t osc;
    va_osc_init(&osc);
    osc.phase_inc = 0;

    va_osc_set_type(&osc, 0);
    osc.phase = 128u << 23;
    assert(va_osc_process(&osc) == 32767);
    osc.phase = 64u << 23;
    assert(va_osc_process(&osc) == va_wavetable_sine[64]);

    va_osc_set_type(&osc, 10923);
    osc.phase = 64u << 23;
    assert(abs(va_osc_process(&osc) - va_wavetable_triangle[64]) <= 2);

    va_osc_set_type(&osc, 21845);
    osc.phase = 64u << 23;
    assert(abs(va_osc_process(&osc) - va_wavetable_saw[64]) <= 2);

    va_osc_set_type(&osc, 32767);
    va_osc_set_pwm_sub(&osc, 32767);
    osc.phase = 64u << 23;
    assert(va_osc_process(&osc) == 32767);
    osc.phase = 300u << 23;
    assert(va_osc_process(&osc) == -32767);

    osc.phase = 100u << 23;
    int16_t prev = 0;
    for (int t = 0; t <= 32767; t += 128) {
        va_osc_set_type(&osc, t);
        int16_t val = va_osc_process(&osc);
        if (t > 0) {
            assert(abs(val - prev) < 1000);
        }
        prev = val;
    }
    printf("  Morphing continuity OK.\n");
}

static void test_analog_drift(void)
{
    printf("Testing per-voice analog drift...\n");
    va_osc_t voices[4];
    for (int v = 0; v < 4; v++) {
        va_osc_init_voice(&voices[v], v);
        va_osc_set_phase_inc(&voices[v], 0x10000000u);
        va_osc_set_drift(&voices[v], 32767);
    }

    assert(voices[0].rng_state != voices[1].rng_state);
    assert(voices[1].rng_state != voices[2].rng_state);
    assert(voices[2].rng_state != voices[3].rng_state);

    int32_t min_inc[4], max_inc[4];
    for (int v = 0; v < 4; v++) {
        min_inc[v] = 0x7FFFFFFF;
        max_inc[v] = 0;
    }

    for (int step = 0; step < 500; step++) {
        for (int v = 0; v < 4; v++) {
            va_osc_update_drift(&voices[v]);
            uint32_t inc = voices[v].phase_inc;
            if ((int32_t)inc < min_inc[v]) min_inc[v] = (int32_t)inc;
            if ((int32_t)inc > max_inc[v]) max_inc[v] = (int32_t)inc;

            int32_t diff = (int32_t)inc - (int32_t)0x10000000u;
            assert(abs(diff) <= 2400000);
        }
    }

    for (int v = 0; v < 4; v++) {
        assert(max_inc[v] > min_inc[v]);
    }
    assert(voices[0].phase_inc != voices[1].phase_inc);
    printf("  Analog drift bounds and voice decorrelation OK.\n");
}

static void test_context_aware_pwm_sub(void)
{
    printf("Testing context-aware PWM / Sub...\n");
    va_osc_t osc;
    va_osc_init(&osc);
    osc.phase_inc = 0;

    va_osc_set_type(&osc, 0);
    va_osc_set_pwm_sub(&osc, 0);
    osc.phase = 128u << 23;
    osc.sub_phase = 300u << 23;
    assert(va_osc_process(&osc) == 32767);

    va_osc_set_pwm_sub(&osc, 32767);
    osc.phase = 128u << 23;
    osc.sub_phase = 300u << 23;
    assert(va_osc_process(&osc) == -32767);

    va_osc_set_type(&osc, 32767);

    va_osc_set_pwm_sub(&osc, 0);
    assert(osc.pulse_edge == VA_OSC_PWM_MIN_EDGE);
    osc.phase = 100000000u;
    assert(va_osc_process(&osc) == 32767);
    osc.phase = 300000000u;
    assert(va_osc_process(&osc) == -32767);

    va_osc_set_pwm_sub(&osc, 32767);
    assert(osc.pulse_edge == VA_OSC_PWM_MAX_EDGE);
    osc.phase = 0x40000000u;
    assert(va_osc_process(&osc) == 32767);
    osc.phase = 0xC0000000u;
    assert(va_osc_process(&osc) == -32767);

    va_osc_set_pwm_sub(&osc, 16384);
    for (int t = 20000; t <= 23000; t += 50) {
        va_osc_set_type(&osc, t);
        for (int p = 0; p < 100; p++) {
            osc.phase += 0x01000000u;
            osc.sub_phase += 0x00800000u;
            int32_t s = va_osc_process(&osc);
            assert(s >= -32767 && s <= 32767);
        }
    }
    printf("  Context-aware PWM/Sub OK.\n");
}

int main(void)
{
    printf("=== Running VA Oscillator Morphing Engine Tests ===\n");
    test_wavetables();
    test_morphing();
    test_analog_drift();
    test_context_aware_pwm_sub();
    printf("=== ALL VA OSCILLATOR TESTS PASSED! ===\n");
    return 0;
}
