/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

#define CHORD_TRIGGER_FIRST 21
#define CHORD_TRIGGER_LAST  108
#define CHORD_TRIGGER_COUNT (CHORD_TRIGGER_LAST - CHORD_TRIGGER_FIRST + 1)
#define CHORD_VOICE_COUNT 4u
#define NOTE_NONE ((int8_t)-1)

typedef struct {
    int8_t voice_notes[CHORD_TRIGGER_COUNT][CHORD_VOICE_COUNT];
} chord_mapper_t;

static inline void chord_mapper_factory_init(chord_mapper_t *mapper)
{
    static const uint8_t third_by_root[12] = {
        4, 3, 3, 4, 3, 4, 3, 4, 3, 3, 4, 3
    };
    uint32_t input;

    for (input = 0; input < CHORD_TRIGGER_COUNT; input++) {
        int32_t root = CHORD_TRIGGER_FIRST + (int32_t)input;
        int32_t third = root + third_by_root[root % 12];
        int32_t fifth = root + 7;
        int32_t octave = root + 12;
        if (octave > 108) octave = 108;

        mapper->voice_notes[input][0] = (int8_t)root;
        mapper->voice_notes[input][1] = (int8_t)third;
        mapper->voice_notes[input][2] = (int8_t)fifth;
        mapper->voice_notes[input][3] = (int8_t)octave;
    }
}

static inline uint32_t chord_mapper_index(uint32_t trigger_note)
{
    return trigger_note - CHORD_TRIGGER_FIRST;
}

static inline int chord_mapper_get(const chord_mapper_t *mapper,
                                   uint32_t trigger_note,
                                   int8_t notes[CHORD_VOICE_COUNT])
{
    uint32_t voice;

    if (trigger_note > 127u) {
        for (voice = 0; voice < CHORD_VOICE_COUNT; voice++)
            notes[voice] = NOTE_NONE;
        return 0;
    }
    if (trigger_note < CHORD_TRIGGER_FIRST ||
        trigger_note > CHORD_TRIGGER_LAST) {
        notes[0] = (int8_t)trigger_note;
        for (voice = 1; voice < CHORD_VOICE_COUNT; voice++)
            notes[voice] = NOTE_NONE;
        return 0;
    }

    for (voice = 0; voice < CHORD_VOICE_COUNT; voice++)
        notes[voice] = mapper->voice_notes[chord_mapper_index(trigger_note)][voice];
    if (notes[0] == NOTE_NONE)
        notes[0] = (int8_t)trigger_note;
    return 1;
}

static inline int chord_mapper_set(chord_mapper_t *mapper, uint32_t trigger_note,
                                   uint32_t voice, int32_t target_note)
{
    if (trigger_note < CHORD_TRIGGER_FIRST ||
        trigger_note > CHORD_TRIGGER_LAST ||
        voice >= CHORD_VOICE_COUNT ||
        (target_note != NOTE_NONE && (target_note < 21 || target_note > 108)))
        return -1;

    mapper->voice_notes[chord_mapper_index(trigger_note)][voice] = (int8_t)target_note;
    return 0;
}

static inline int chord_mapper_adjust(chord_mapper_t *mapper, uint32_t trigger_note,
                                      uint32_t voice, int32_t semitones)
{
    int32_t target;

    if (trigger_note < CHORD_TRIGGER_FIRST ||
        trigger_note > CHORD_TRIGGER_LAST ||
        voice >= CHORD_VOICE_COUNT)
        return -1;

    target = mapper->voice_notes[chord_mapper_index(trigger_note)][voice];
    if (target == NOTE_NONE)
        target = (int32_t)trigger_note;
    if (semitones > 0) {
        if (INT32_MAX - target < semitones)
            target = 108;
        else
            target += semitones;
    } else {
        if (target < INT32_MIN - semitones)
            target = 21;
        else
            target += semitones;
    }
    /* Piano range: A0=21 .. C8=108 */
    if (target < 21) target = 21;
    if (target > 108) target = 108;
    /* Below C1 (24): voice off */
    if (target < 24) target = NOTE_NONE;
    mapper->voice_notes[chord_mapper_index(trigger_note)][voice] = (int8_t)target;
    return 0;
}


static inline void chord_shortcut_invert_octave(chord_mapper_t *mapper, uint32_t trigger, int32_t dir)
{
    if (trigger < CHORD_TRIGGER_FIRST || trigger > CHORD_TRIGGER_LAST) return;
    uint32_t idx = chord_mapper_index(trigger);
    int8_t *notes = mapper->voice_notes[idx];
    
    if (dir > 0) {
        int32_t min_note = 128;
        uint32_t min_v = 0;
        for (uint32_t v = 0; v < CHORD_VOICE_COUNT; v++) {
            if (notes[v] != NOTE_NONE && notes[v] < min_note) {
                min_note = notes[v];
                min_v = v;
            }
        }
        if (min_note != 128 && min_note + 12 <= 108) {
            notes[min_v] += 12;
        }
    } else if (dir < 0) {
        int32_t max_note = -1;
        uint32_t max_v = 0;
        for (uint32_t v = 0; v < CHORD_VOICE_COUNT; v++) {
            if (notes[v] != NOTE_NONE && notes[v] > max_note) {
                max_note = notes[v];
                max_v = v;
            }
        }
        if (max_note != -1 && max_note - 12 >= 21) {
            notes[max_v] -= 12;
            if (notes[max_v] < 24) notes[max_v] = NOTE_NONE;
        }
    }
}

static inline void chord_shortcut_cycle_interval(chord_mapper_t *mapper, uint32_t trigger, uint32_t voice, int32_t dir, const int32_t *intervals, uint32_t num_intervals)
{
    if (trigger < CHORD_TRIGGER_FIRST || trigger > CHORD_TRIGGER_LAST || voice >= CHORD_VOICE_COUNT) return;
    uint32_t idx = chord_mapper_index(trigger);
    int8_t *notes = mapper->voice_notes[idx];
    int32_t target_note = notes[voice];
    if (target_note == NOTE_NONE) target_note = (int32_t)trigger;
    
    int32_t root_note = notes[0];
    if (root_note == NOTE_NONE) root_note = (int32_t)trigger;
    
    int32_t current_interval = (target_note - root_note) % 12;
    if (current_interval < 0) current_interval += 12;
    
    uint32_t i;
    int32_t current_idx = -1;
    for (i = 0; i < num_intervals; i++) {
        if (intervals[i] == current_interval) {
            current_idx = (int32_t)i;
            break;
        }
    }
    
    int32_t octave_base = target_note - current_interval;
    int32_t next_idx;
    
    if (dir > 0) {
        if (current_idx == -1) {
            next_idx = 0;
            for (i = 0; i < num_intervals; i++) {
                if (intervals[i] > current_interval) {
                    next_idx = (int32_t)i;
                    break;
                }
            }
        } else {
            next_idx = current_idx + 1;
            if (next_idx >= (int32_t)num_intervals) {
                next_idx = 0;
                octave_base += 12;
            }
        }
    } else if (dir < 0) {
        if (current_idx == -1) {
            next_idx = (int32_t)(num_intervals - 1);
            for (i = num_intervals; i > 0; i--) {
                if (intervals[i-1] < current_interval) {
                    next_idx = (int32_t)(i - 1);
                    break;
                }
            }
        } else {
            next_idx = current_idx - 1;
            if (next_idx < 0) {
                next_idx = (int32_t)(num_intervals - 1);
                octave_base -= 12;
            }
        }
    } else {
        return;
    }
    
    int32_t new_note = octave_base + intervals[next_idx];
    if (new_note < 21) new_note = 21;
    if (new_note > 108) new_note = 108;
    if (new_note < 24) new_note = NOTE_NONE;
    
    notes[voice] = (int8_t)new_note;
}

static inline void chord_shortcut_set_third_sus(chord_mapper_t *mapper, uint32_t trigger, int32_t dir)
{
    static const int32_t intervals[] = {2, 3, 4, 5};
    chord_shortcut_cycle_interval(mapper, trigger, 1, dir, intervals, 4);
}

static inline void chord_shortcut_set_fifth(chord_mapper_t *mapper, uint32_t trigger, int32_t dir)
{
    static const int32_t intervals[] = {6, 7, 8};
    chord_shortcut_cycle_interval(mapper, trigger, 2, dir, intervals, 3);
}

static inline void chord_shortcut_set_ext(chord_mapper_t *mapper, uint32_t trigger, int32_t dir)
{
    static const int32_t intervals[] = {9, 10, 11, 14};
    chord_shortcut_cycle_interval(mapper, trigger, 3, dir, intervals, 4);
}
