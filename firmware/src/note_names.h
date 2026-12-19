/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>

static inline int midi_note_name(uint32_t note, char out[5])
{
    static const char *const PITCH[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    const char *pitch;
    uint32_t pos = 0;
    int32_t octave;

    if (note > 127u) {
        out[0] = '-';
        out[1] = 0;
        return -1;
    }

    pitch = PITCH[note % 12u];
    while (*pitch)
        out[pos++] = *pitch++;
    octave = (int32_t)(note / 12u) - 1;
    if (octave < 0) {
        out[pos++] = '-';
        octave = -octave;
    }
    if (octave >= 10) {
        out[pos++] = (char)('0' + octave / 10u);
        octave %= 10;
    }
    out[pos++] = (char)('0' + octave);
    out[pos] = 0;
    return 0;
}
