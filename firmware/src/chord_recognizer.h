/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include "chord_mapper.h"

typedef struct {
    uint16_t intervals;
    uint8_t priority_x2;
    const char *suffix;
} chord_quality4_t;

static inline uint16_t chord_pitch_mask(const int8_t notes[CHORD_VOICE_COUNT])
{
    uint16_t mask = 0;
    uint32_t voice;
    for (voice = 0; voice < CHORD_VOICE_COUNT; voice++)
        if (notes[voice] >= 0)
            mask |= (uint16_t)(1u << (notes[voice] % 12));
    return mask;
}

/*
 * Detects if any active voices share the same pitch class
 * (coincident notes in the same or spread octaves).
 */
static inline int chord_has_coincidence(const int8_t notes[CHORD_VOICE_COUNT])
{
    uint16_t seen_pc = 0;
    uint32_t voice;
    for (voice = 0; voice < CHORD_VOICE_COUNT; voice++) {
        if (notes[voice] >= 0) {
            uint16_t pc_bit = (uint16_t)(1u << (notes[voice] % 12));
            if (seen_pc & pc_bit)
                return 1; // Duplicate pitch class found across voices
            seen_pc |= pc_bit;
        }
    }
    return 0;
}

static inline const char *chord_recognize4_full(const int8_t notes[CHORD_VOICE_COUNT],
                                        uint8_t *root_pitch, uint8_t *bass_pitch)
{
    static const chord_quality4_t QUALITY[] = {
        /* Triads & Power Chords */
        {0x091u, 2, "maj"},
        {0x089u, 2, "m"},
        {0x111u, 4, "aug"},
        {0x049u, 4, "dim"},
        {0x0A1u, 6, "sus4"},
        {0x085u, 6, "sus2"},
        {0x081u, 8, "5"},

        /* 4-Note & Extended Chords */
        {0x891u, 10, "maj7"},
        {0x491u, 10, "7"},
        {0x489u, 10, "m7"},
        {0x449u, 12, "m7b5"},
        {0x249u, 12, "dim7"},
        {0x889u, 14, "m(maj7)"},
        {0x291u, 14, "6"},
        {0x289u, 14, "m6"},
        {0x451u, 16, "7b5"},
        {0x511u, 16, "7#5"},
        {0x911u, 16, "maj7#5"},
        {0x851u, 16, "maj7b5"},
        {0x4A1u, 18, "7sus4"},
        {0x8A1u, 18, "maj7sus4"},
        {0x485u, 18, "7sus2"},
        {0x885u, 18, "maj7sus2"},
        {0x095u, 20, "add9"},
        {0x08Du, 20, "madd9"},
        {0x0B1u, 20, "add4"},
        {0x0A9u, 20, "madd4"},
        {0x295u, 22, "6/9"},
        {0x28Du, 22, "m6/9"},
        {0x493u, 22, "7(b9)"},
        {0x499u, 22, "7(#9)"}
    };

    uint16_t pitches = chord_pitch_mask(notes);
    uint32_t root, quality;
    int bass_pc = -1;
    int min_note = 128;
    for (uint32_t i = 0; i < CHORD_VOICE_COUNT; i++) {
        if (notes[i] >= 0 && notes[i] < min_note) {
            min_note = notes[i];
        }
    }
    if (min_note < 128) {
        bass_pc = min_note % 12;
    }

    if (!pitches || bass_pc < 0)
        return 0;

    *bass_pitch = (uint8_t)bass_pc;

    int32_t best_score = 999999;
    const char *best_suffix = 0;
    uint8_t best_root = 0;

    for (root = 0; root < 12u; root++) {
        uint16_t relative = (uint16_t)(((pitches >> root) | (pitches << (12u - root))) & 0x0FFFu);
        for (quality = 0; quality < sizeof QUALITY / sizeof QUALITY[0]; quality++) {
            if (relative == QUALITY[quality].intervals) {
                int is_root_pos = (bass_pc == (int)root);
                int32_t score = (int32_t)QUALITY[quality].priority_x2 - (is_root_pos ? 1 : 0);
                if (score < best_score) {
                    best_score = score;
                    best_suffix = QUALITY[quality].suffix;
                    best_root = (uint8_t)root;
                }
            }
        }
    }
    
    if (best_suffix) {
        *root_pitch = best_root;
        return best_suffix;
    }
    return 0;
}

static inline void chord_name(const int8_t notes[CHORD_VOICE_COUNT], char out[24])
{
    static const char *const PITCH[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    uint16_t pitches = chord_pitch_mask(notes);
    uint8_t root = 0;
    uint8_t bass = 0;
    const char *suffix = chord_recognize4_full(notes, &root, &bass);
    uint32_t pos = 0;

    if (!suffix) {
        if (pitches == 0) {
            const char *fallback = "N.C.";
            while (*fallback && pos < 23)
                out[pos++] = *fallback++;
            out[pos] = 0;
            return;
        }
        /* When unrecognized, embrace the avant-garde: it's jazz! */
        const char *fallback = "jazz!";
        while (*fallback && pos < 23)
            out[pos++] = *fallback++;
        out[pos] = 0;
        return;
    }

    {
        const char *pitch = PITCH[root];
        while (*pitch && pos < 23)
            out[pos++] = *pitch++;
    }
    while (*suffix && pos < 23)
        out[pos++] = *suffix++;

    if (root != bass) {
        out[pos++] = '/';
        const char *bass_pitch = PITCH[bass];
        while (*bass_pitch && pos < 23)
            out[pos++] = *bass_pitch++;
    }

    /* Append voice coincidence indicator ("va") if octave/unison doubling is active */
    if (chord_has_coincidence(notes)) {
        const char *va_tag = " va";
        while (*va_tag && pos < 23)
            out[pos++] = *va_tag++;
    }

    out[pos] = 0;
}
