/* SPDX-License-Identifier: GPL-3.0-only */
#include "va_osc.h"
#include "va_osc_tables.h"

int16_t va_osc_process(va_osc_t *osc)
{
    uint32_t phase = osc->phase;
    uint32_t phase_inc = osc->phase_inc;
    uint32_t type = osc->type;

    /* 3-zone continuous morphing */
    uint32_t scaled = type * 3u;
    uint32_t zone = scaled >> 15;
    int32_t morph_frac = (int32_t)(scaled & 0x7FFFu);
    if (zone >= 2u) {
        zone = 2u;
        if (type >= (uint32_t)VA_OSC_Q15_MAX)
            morph_frac = VA_OSC_Q15_MAX;
    }

    int32_t main_sample;
    if (zone == 0u) {
        /* Zone 0: Sine -> Triangle */
        int32_t sA = va_osc_lookup_linear(va_wavetable_sine, phase);
        int32_t sB = va_osc_lookup_linear(va_wavetable_triangle, phase);
        if (morph_frac <= 0) main_sample = sA;
        else if (morph_frac >= VA_OSC_Q15_MAX) main_sample = sB;
        else main_sample = sA + (((sB - sA) * morph_frac) >> 15);
    } else if (zone == 1u) {
        /* Zone 1: Triangle -> Saw */
        int32_t sA = va_osc_lookup_linear(va_wavetable_triangle, phase);
        int32_t sB = va_osc_lookup_linear(va_wavetable_saw, phase);
        if (morph_frac <= 0) main_sample = sA;
        else if (morph_frac >= VA_OSC_Q15_MAX) main_sample = sB;
        else main_sample = sA + (((sB - sA) * morph_frac) >> 15);
    } else {
        /* Zone 2: Saw -> Square (with context-aware PWM phase warping) */
        int32_t sA = va_osc_lookup_linear(va_wavetable_saw, phase);

        uint32_t mapped_phase;
        if (phase < osc->pulse_edge) {
            mapped_phase = (uint32_t)(((uint64_t)phase * osc->pwm_scale_hi) >> 16);
            if (mapped_phase >= 0x80000000u)
                mapped_phase = 0x7FFFFFFFu;
        } else {
            uint32_t offset = phase - osc->pulse_edge;
            mapped_phase = 0x80000000u + (uint32_t)(((uint64_t)offset * osc->pwm_scale_lo) >> 16);
        }
        int32_t sB = va_osc_lookup_linear(va_wavetable_square, mapped_phase);
        if (morph_frac <= 0) main_sample = sA;
        else if (morph_frac >= VA_OSC_Q15_MAX) main_sample = sB;
        else main_sample = sA + (((sB - sA) * morph_frac) >> 15);
    }

    /* Sub-oscillator processing:
     * In Zones 0 and 1, P3 is sub-oscillator mix level (0% to 100%).
     * In Zone 2, sub mix seamlessly fades out with morph fraction. */
    uint32_t sub_phase = osc->sub_phase;
    uint32_t sub_inc = phase_inc >> 1;
    int32_t sub_mix = (int32_t)osc->pwm_sub;
    int32_t active_sub_mix;
    if (zone < 2u) {
        active_sub_mix = sub_mix;
    } else {
        active_sub_mix = (sub_mix * (VA_OSC_Q15_MAX - morph_frac)) >> 15;
    }

    int32_t out_sample;
    if (active_sub_mix <= 0) {
        out_sample = main_sample;
    } else if (active_sub_mix >= VA_OSC_Q15_MAX) {
        out_sample = va_osc_lookup_linear(va_wavetable_square, sub_phase);
    } else {
        int32_t sub_sample = va_osc_lookup_linear(va_wavetable_square, sub_phase);
        int32_t dry = (main_sample * (VA_OSC_Q15_MAX - active_sub_mix)) >> 15;
        int32_t sub = (sub_sample * active_sub_mix) >> 15;
        out_sample = dry + sub;
    }

    /* Advance phase accumulators */
    osc->phase = phase + phase_inc;
    osc->sub_phase = sub_phase + sub_inc;

    /* Saturated Q15 clamp */
    if (out_sample > VA_OSC_Q15_MAX)
        out_sample = VA_OSC_Q15_MAX;
    else if (out_sample < VA_OSC_Q15_MIN)
        out_sample = VA_OSC_Q15_MIN;

    return (int16_t)out_sample;
}
