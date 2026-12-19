/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

#define VA_OSC_TABLE_SIZE_LOG2  9u
#define VA_OSC_TABLE_SIZE       (1u << VA_OSC_TABLE_SIZE_LOG2) /* 512 */
#define VA_OSC_TABLE_MASK       (VA_OSC_TABLE_SIZE - 1u)       /* 511 */

#define VA_OSC_Q15_MAX          32767
#define VA_OSC_Q15_MIN          (-32767)
#define VA_OSC_PHASE_NYQUIST    0x80000000u

/* Peak analog drift modulation: +-15 cents.
 * 2^(15/1200) - 1 = 0.0087016 => 0.0087016 * 32768 = ~285 in Q15 */
#define VA_OSC_MAX_DRIFT_CENTS_Q15 285

/* Context-aware PWM duty cycle limits in 32-bit phase space:
 * 5% duty cycle = 0.05 * 2^32 = 214748365u
 * 50% duty cycle = 0.50 * 2^32 = 2147483648u (0x80000000u) */
#define VA_OSC_PWM_MIN_EDGE     214748365u
#define VA_OSC_PWM_MAX_EDGE     2147483648u

/* Compact Flash-based Q15 wavetables (512 entries each) */
extern const int16_t va_wavetable_sine[VA_OSC_TABLE_SIZE];
extern const int16_t va_wavetable_triangle[VA_OSC_TABLE_SIZE];
extern const int16_t va_wavetable_saw[VA_OSC_TABLE_SIZE];
extern const int16_t va_wavetable_square[VA_OSC_TABLE_SIZE];

typedef struct {
    /* Phase accumulators */
    uint32_t phase;                 /* 32-bit main phase accumulator */
    uint32_t sub_phase;             /* 32-bit sub-oscillator phase accumulator (-1 octave) */

    /* Frequency increments */
    volatile uint32_t base_inc;     /* Unmodulated phase step per sample */
    volatile uint32_t phase_inc;    /* Effective phase step including drift modulation */

    /* Synthesizer parameters (Q15: 0..32767) */
    volatile uint16_t type;         /* Morph parameter: Sine(0) -> Tri(10923) -> Saw(21845) -> Sqr(32767) */
    volatile uint16_t drift;        /* Drift depth (0 = off, 32767 = +-15 cents max) */
    volatile uint16_t pwm_sub;      /* Context-aware P3: Sub mix (zones 0-1) or Pulse Width (zone 2) */

    /* Precalculated control-rate PWM parameters (zero divisions inside sample loop) */
    uint32_t pulse_edge;            /* Threshold in 32-bit phase space (5% to 50%) */
    uint32_t pwm_scale_hi;          /* Slope multiplier for phase < pulse_edge */
    uint32_t pwm_scale_lo;          /* Slope multiplier for phase >= pulse_edge */

    /* Per-voice analog drift engine state (filtered pink noise / random walk) */
    uint32_t rng_state;             /* Independent PRNG state per voice */
    int32_t drift_lpf;              /* 1-pole lowpass filter state */
    int32_t drift_walk;             /* Leaky random walk state */
    int16_t drift_offset_q15;       /* Current pitch offset ratio in Q15 */


    /* Voice identifier */
    uint8_t voice_index;            /* 0..3 */
} va_osc_t;

/* Linear interpolation helper from Flash wavetable */
static inline int16_t va_osc_lookup_linear(const int16_t *table, uint32_t phase)
{
    uint32_t idx = phase >> (32u - VA_OSC_TABLE_SIZE_LOG2); /* phase >> 23 */
    uint32_t frac = (phase >> (23u - 15u)) & 0x7FFFu;       /* 15-bit fraction */
    uint32_t next = (idx + 1u) & VA_OSC_TABLE_MASK;
    int32_t s0 = table[idx];
    int32_t s1 = table[next];
    return (int16_t)(s0 + (((s1 - s0) * (int32_t)frac) >> 15));
}

/* Lifecycle and parameter setter APIs */
static inline void va_osc_init_voice(va_osc_t *osc, uint32_t voice_index)
{
    osc->phase = 0;
    osc->sub_phase = 0;
    osc->base_inc = 0;
    osc->phase_inc = 0;
    osc->type = 0;
    osc->drift = 0;
    osc->pwm_sub = 0;
    osc->drift_walk = 0;
    osc->drift_offset_q15 = 0;

    /* Initialize PWM slope scales for standard 50% square */
    osc->pulse_edge = VA_OSC_PWM_MAX_EDGE;
    osc->pwm_scale_hi = 65536u;
    osc->pwm_scale_lo = 65536u;
}

static inline void va_osc_init(va_osc_t *osc)
{
    va_osc_init_voice(osc, 0);
}

static inline void va_osc_set_phase_inc(va_osc_t *osc, uint32_t phase_inc)
{
    if (phase_inc > VA_OSC_PHASE_NYQUIST)
        phase_inc = VA_OSC_PHASE_NYQUIST;
    osc->base_inc = phase_inc;

    if (!osc->drift_offset_q15) {
        osc->phase_inc = phase_inc;
    } else {
        int32_t delta = (int32_t)(((int64_t)phase_inc * osc->drift_offset_q15) >> 15);
        int32_t eff = (int32_t)phase_inc + delta;
        if (eff < 0) eff = 0;
        else if ((uint32_t)eff > VA_OSC_PHASE_NYQUIST) eff = (int32_t)VA_OSC_PHASE_NYQUIST;
        osc->phase_inc = (uint32_t)eff;
    }
}

static inline void va_osc_set_type(va_osc_t *osc, int32_t type_q15)
{
    if (type_q15 < 0)
        type_q15 = 0;
    else if (type_q15 > VA_OSC_Q15_MAX)
        type_q15 = VA_OSC_Q15_MAX;
    osc->type = (uint16_t)type_q15;
}

static inline void va_osc_set_drift(va_osc_t *osc, int32_t drift_q15)
{
    if (drift_q15 < 0)
        drift_q15 = 0;
    else if (drift_q15 > VA_OSC_Q15_MAX)
        drift_q15 = VA_OSC_Q15_MAX;
    osc->drift = (uint16_t)drift_q15;
}

static inline void va_osc_set_pwm_sub(va_osc_t *osc, int32_t val_q15)
{
    if (val_q15 < 0)
        val_q15 = 0;
    else if (val_q15 > VA_OSC_Q15_MAX)
        val_q15 = VA_OSC_Q15_MAX;
    osc->pwm_sub = (uint16_t)val_q15;

    /* Precompute pulse width slopes at control rate for Square/PWM zone */
    if (val_q15 >= VA_OSC_Q15_MAX) {
        osc->pulse_edge = VA_OSC_PWM_MAX_EDGE; /* Exactly 50% square */
        osc->pwm_scale_hi = 65536u;
        osc->pwm_scale_lo = 65536u;
    } else if (val_q15 <= 0) {
        osc->pulse_edge = VA_OSC_PWM_MIN_EDGE; /* Exactly 5% */
        osc->pwm_scale_hi = (uint32_t)(((uint64_t)0x80000000u << 16) / VA_OSC_PWM_MIN_EDGE);
        uint32_t span_lo = 0xFFFFFFFFu - VA_OSC_PWM_MIN_EDGE + 1u;
        osc->pwm_scale_lo = (uint32_t)(((uint64_t)0x80000000u << 16) / span_lo);
    } else {
        uint32_t edge = VA_OSC_PWM_MIN_EDGE +
            (((VA_OSC_PWM_MAX_EDGE - VA_OSC_PWM_MIN_EDGE) * (uint32_t)val_q15) >> 15);
        osc->pulse_edge = edge;
        osc->pwm_scale_hi = (uint32_t)(((uint64_t)0x80000000u << 16) / edge);
        uint32_t span_lo = 0xFFFFFFFFu - edge + 1u;
        osc->pwm_scale_lo = (uint32_t)(((uint64_t)0x80000000u << 16) / span_lo);
    }
}

static inline void va_osc_update_drift(va_osc_t *osc)
{
    /* 32-bit linear congruential generator */
    osc->rng_state = osc->rng_state * 1664525u + 1013904223u;
    int16_t white = (int16_t)(osc->rng_state >> 16);

    /* Filtered pink noise / leaky random walk (1-pole LPF + integrator) */
    osc->drift_lpf += ((white - osc->drift_lpf) * 2048) >> 15;
    osc->drift_walk += osc->drift_lpf - (osc->drift_walk >> 6);

    int32_t wander = osc->drift_walk >> 4;
    if (wander > VA_OSC_Q15_MAX) wander = VA_OSC_Q15_MAX;
    else if (wander < VA_OSC_Q15_MIN) wander = VA_OSC_Q15_MIN;

    /* Scale by drift parameter depth */
    int32_t mod_cents_q15 = (wander * (int32_t)osc->drift) >> 15;

    /* Scale to +-15 cents max pitch ratio in Q15 */
    int32_t delta_ratio_q15 = (mod_cents_q15 * VA_OSC_MAX_DRIFT_CENTS_Q15) >> 15;
    osc->drift_offset_q15 = (int16_t)delta_ratio_q15;

    /* Modulate base increment */
    uint32_t base = osc->base_inc;
    int32_t delta = (int32_t)(((int64_t)base * delta_ratio_q15) >> 15);
    int32_t eff = (int32_t)base + delta;
    if (eff < 0) eff = 0;
    else if ((uint32_t)eff > VA_OSC_PHASE_NYQUIST) eff = (int32_t)VA_OSC_PHASE_NYQUIST;
    osc->phase_inc = (uint32_t)eff;
}

/* Audio sample-rate processing function (pure fixed-point, no divisions) */
int16_t va_osc_process(va_osc_t *osc);
