/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include <stdbool.h>

#define Q15_MAX            32767
#define Q15_SHIFT          15
#define Q16_ONE            65536UL  // 1.0 in Q16 for pitch multipliers

/* Pitch bend state structure */
typedef struct {
    int16_t  bend_value;   // Raw 14-bit signed bend (-8192 to +8191)
    uint32_t bend_q16;     // Q16 multiplier applied to oscillator phase increments
} midi_pitch_bend_t;

/* MIDI CC & Expression state structure */
typedef struct {
    uint8_t cc_values[128]; // Raw 7-bit MIDI CC values (0-127)
    int16_t cc_q15[128];    // Scaled Q15 values (0 to 32767)
    uint8_t channel_pressure; // 0-127
    int16_t pressure_q15;     // 0-32767
} midi_cc_state_t;

/* Global modulation state */
static midi_pitch_bend_t g_pitch_bend;
static midi_cc_state_t   g_midi_cc;

/**
 * @brief Initialize MIDI modulation states
 */
static inline void dinghy_midi_mod_init(void) {
    g_pitch_bend.bend_value = 0;
    g_pitch_bend.bend_q16 = Q16_ONE; // Unity multiplier (no bend)

    for (int i = 0; i < 128; i++) {
        g_midi_cc.cc_values[i] = 0;
        g_midi_cc.cc_q15[i] = 0;
    }
    g_midi_cc.channel_pressure = 0;
    g_midi_cc.pressure_q15 = 0;
}

/**
 * @brief Handle incoming 14-bit MIDI Pitch Bend message (Status: 0xE0)
 * Fixed +/- 2 semitone range with quadratic Taylor approximation:
 * 2^(s/12) ~ 65536 + (bd * 3785 >> 12) + (((bd * bd) >> 12) * 109 >> 12)
 * @param lsb Lower 7 bits of pitch bend
 * @param msb Upper 7 bits of pitch bend
 */
static inline void dinghy_handle_pitch_bend(uint8_t lsb, uint8_t msb) {
    uint16_t raw_bend = ((uint16_t)(msb & 0x7Fu) << 7) | (lsb & 0x7Fu);
    int16_t signed_bend = (int16_t)raw_bend - 8192;

    /* Add a deadband for foot controllers that might not return perfectly to center */
    if (signed_bend > -128 && signed_bend < 128) {
        signed_bend = 0;
    }

    g_pitch_bend.bend_value = signed_bend;

    if (signed_bend == 0) {
        g_pitch_bend.bend_q16 = Q16_ONE;
        return;
    }

    // Convert raw signed bend [-8192, 8191] to 1/4096 semitones for +/-2 semitones:
    // bd = (signed_bend * 8192) / 8192 = signed_bend (since 8192 is 2 semitones = 2 * 4096)
    int32_t bd = (int32_t)signed_bend;
    if (bd < -8192) bd = -8192;
    if (bd > 8191) bd = 8191;

    // Standard quadratic Taylor series for pitch ratio: 2^(s/12)
    int32_t new_mult = 65536 + (bd * 3785 >> 12) + (((bd * bd) >> 12) * 109 >> 12);
    if (new_mult < 32768)  new_mult = 32768;   // 0.5x min
    if (new_mult > 131072) new_mult = 131072;  // 2.0x max

    g_pitch_bend.bend_q16 = (uint32_t)new_mult;
}

/**
 * @brief Handle incoming MIDI Control Change message (Status: 0xB0)
 * @param cc_num Controller number (e.g. 1 Mod Wheel, 11 Expression, 74 Filter Cutoff)
 * @param value  7-bit controller value (0 to 127)
 */
static inline void dinghy_handle_cc(uint8_t cc_num, uint8_t value) {
    if (cc_num >= 128) return;

    value &= 0x7Fu;
    g_midi_cc.cc_values[cc_num] = value;

    // Scale 7-bit value (0-127) to Q15 (0-32767)
    int32_t q15_scaled = (int32_t)value * 258;
    if (q15_scaled > Q15_MAX) {
        q15_scaled = Q15_MAX;
    }
    g_midi_cc.cc_q15[cc_num] = (int16_t)q15_scaled;
}

/**
 * @brief Handle Channel Pressure / Aftertouch (Status: 0xD0)
 * @param pressure 7-bit pressure value (0 to 127)
 */
static inline void dinghy_handle_channel_pressure(uint8_t pressure) {
    pressure &= 0x7Fu;
    g_midi_cc.channel_pressure = pressure;
    int32_t q15_scaled = (int32_t)pressure * 258;
    if (q15_scaled > Q15_MAX) {
        q15_scaled = Q15_MAX;
    }
    g_midi_cc.pressure_q15 = (int16_t)q15_scaled;
}

/**
 * @brief Handle Polyphonic Key Pressure (Status: 0xA0)
 * @param note Key number (0 to 127)
 * @param pressure 7-bit pressure value (0 to 127)
 */
static inline void dinghy_handle_poly_pressure(uint8_t note, uint8_t pressure) {
    (void)note;
    // Map poly pressure to global pressure if sent by KMI 12Step key tilt/pressure
    dinghy_handle_channel_pressure(pressure);
}

/**
 * @brief Apply pitch bend to oscillator phase increment in voice rendering loop
 * @param base_inc Base phase increment computed from note frequency
 * @return Adjusted phase increment
 */
static inline uint32_t dinghy_apply_pitch_bend_to_osc(uint32_t base_inc) {
    uint64_t scaled = (uint64_t)base_inc * g_pitch_bend.bend_q16;
    return (uint32_t)(scaled >> 16);
}
