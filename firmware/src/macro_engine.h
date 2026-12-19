#pragma once

#include <stdint.h>
#include <stdbool.h>

#define MACRO_SLOT_COUNT 2
#define MACRO_LINKS_PER_SLOT 12

/* Parameter Destination IDs for Macro assignment */
typedef enum {
    MACRO_DEST_NONE = 0,

    /* Per-voice Cutoff (0..3) */
    MACRO_DEST_V1_CUTOFF,
    MACRO_DEST_V2_CUTOFF,
    MACRO_DEST_V3_CUTOFF,
    MACRO_DEST_V4_CUTOFF,

    /* Per-voice HPF Mode (0..3) */
    MACRO_DEST_V1_HPF,
    MACRO_DEST_V2_HPF,
    MACRO_DEST_V3_HPF,
    MACRO_DEST_V4_HPF,

    /* Per-voice Env Mod (0..3) */
    MACRO_DEST_V1_FMOD,
    MACRO_DEST_V2_FMOD,
    MACRO_DEST_V3_FMOD,
    MACRO_DEST_V4_FMOD,

    /* Per-voice Level (0..3) */
    MACRO_DEST_V1_LEVEL,
    MACRO_DEST_V2_LEVEL,
    MACRO_DEST_V3_LEVEL,
    MACRO_DEST_V4_LEVEL,

    /* Per-voice Pan (0..3) */
    MACRO_DEST_V1_PAN,
    MACRO_DEST_V2_PAN,
    MACRO_DEST_V3_PAN,
    MACRO_DEST_V4_PAN,

    /* Per-voice Attack (0..3) */
    MACRO_DEST_V1_ATTACK,
    MACRO_DEST_V2_ATTACK,
    MACRO_DEST_V3_ATTACK,
    MACRO_DEST_V4_ATTACK,

    /* Per-voice Release (0..3) */
    MACRO_DEST_V1_RELEASE,
    MACRO_DEST_V2_RELEASE,
    MACRO_DEST_V3_RELEASE,
    MACRO_DEST_V4_RELEASE,

    /* Per-voice Waveform (0..3) */
    MACRO_DEST_V1_WAVE,
    MACRO_DEST_V2_WAVE,
    MACRO_DEST_V3_WAVE,
    MACRO_DEST_V4_WAVE,

    /* Per-voice Sub / Pulse Width (0..3) */
    MACRO_DEST_V1_SPW,
    MACRO_DEST_V2_SPW,
    MACRO_DEST_V3_SPW,
    MACRO_DEST_V4_SPW,

    /* Per-voice Drift (0..3) */
    MACRO_DEST_V1_DRIFT,
    MACRO_DEST_V2_DRIFT,
    MACRO_DEST_V3_DRIFT,
    MACRO_DEST_V4_DRIFT,

    /* FX Parameters */
    MACRO_DEST_DELAY_TIME,
    MACRO_DEST_DELAY_FEEDBACK,
    MACRO_DEST_DELAY_FLUTTER,

    /* FX Send Levels (0..3) */
    MACRO_DEST_V1_FX_SEND,
    MACRO_DEST_V2_FX_SEND,
    MACRO_DEST_V3_FX_SEND,
    MACRO_DEST_V4_FX_SEND,

    /* FX Send Pan (0..3) */
    MACRO_DEST_V1_FX_PAN,
    MACRO_DEST_V2_FX_PAN,
    MACRO_DEST_V3_FX_PAN,
    MACRO_DEST_V4_FX_PAN,

    /* LFO Global Parameters */
    MACRO_DEST_LFO1_RATE,
    MACRO_DEST_LFO2_RATE,

    /* Per-voice LFO1 parameters */
    MACRO_DEST_V1_LFO1_DST,
    MACRO_DEST_V2_LFO1_DST,
    MACRO_DEST_V3_LFO1_DST,
    MACRO_DEST_V4_LFO1_DST,

    /* Per-voice LFO1 level / pan */
    MACRO_DEST_V1_LFO1_LVL,
    MACRO_DEST_V2_LFO1_LVL,
    MACRO_DEST_V3_LFO1_LVL,
    MACRO_DEST_V4_LFO1_LVL,

    MACRO_DEST_V1_LFO1_PAN,
    MACRO_DEST_V2_LFO1_PAN,
    MACRO_DEST_V3_LFO1_PAN,
    MACRO_DEST_V4_LFO1_PAN,

    /* Per-voice LFO2 parameters */
    MACRO_DEST_V1_LFO2_TUN,
    MACRO_DEST_V2_LFO2_TUN,
    MACRO_DEST_V3_LFO2_TUN,
    MACRO_DEST_V4_LFO2_TUN,

    MACRO_DEST_V1_LFO2_PWM,
    MACRO_DEST_V2_LFO2_PWM,
    MACRO_DEST_V3_LFO2_PWM,
    MACRO_DEST_V4_LFO2_PWM,

    MACRO_DEST_V1_LFO2_CUT,
    MACRO_DEST_V2_LFO2_CUT,
    MACRO_DEST_V3_LFO2_CUT,
    MACRO_DEST_V4_LFO2_CUT,

    MACRO_DEST_COUNT
} macro_dest_t;

/* Single parameter link definition */
typedef struct {
    uint8_t dest_id;    /* macro_dest_t */
    int8_t  depth_pct;  /* -100 to +100% (0 = inactive / unlinked) */
    int16_t base_value; /* live value captured at bind time */
} macro_link_t;

/* Macro slot structure */
typedef struct {
    uint8_t cc_source;  /* Driving MIDI CC number (0-127). Default: CC 11 for M1, CC 1 for M2 */
    macro_link_t links[MACRO_LINKS_PER_SLOT];
} macro_slot_t;

/* Entire macro system state */
typedef struct {
    macro_slot_t slots[MACRO_SLOT_COUNT];
} macro_system_t;

/* Destination descriptor for names and ranges */
typedef struct {
    const char *name;
    int16_t min_val;
    int16_t max_val;
} macro_dest_info_t;

static const macro_dest_info_t MACRO_DEST_INFO[MACRO_DEST_COUNT] = {
    [MACRO_DEST_NONE]           = { "---",         0,   0 },

    [MACRO_DEST_V1_CUTOFF]      = { "V1 Cutoff",   0,  63 },
    [MACRO_DEST_V2_CUTOFF]      = { "V2 Cutoff",   0,  63 },
    [MACRO_DEST_V3_CUTOFF]      = { "V3 Cutoff",   0,  63 },
    [MACRO_DEST_V4_CUTOFF]      = { "V4 Cutoff",   0,  63 },

    [MACRO_DEST_V1_HPF]         = { "V1 HPF",      0,   3 },
    [MACRO_DEST_V2_HPF]         = { "V2 HPF",      0,   3 },
    [MACRO_DEST_V3_HPF]         = { "V3 HPF",      0,   3 },
    [MACRO_DEST_V4_HPF]         = { "V4 HPF",      0,   3 },

    [MACRO_DEST_V1_FMOD]        = { "V1 Fmod",     0,  48 },
    [MACRO_DEST_V2_FMOD]        = { "V2 Fmod",     0,  48 },
    [MACRO_DEST_V3_FMOD]        = { "V3 Fmod",     0,  48 },
    [MACRO_DEST_V4_FMOD]        = { "V4 Fmod",     0,  48 },

    [MACRO_DEST_V1_LEVEL]       = { "V1 Level",    0,  48 },
    [MACRO_DEST_V2_LEVEL]       = { "V2 Level",    0,  48 },
    [MACRO_DEST_V3_LEVEL]       = { "V3 Level",    0,  48 },
    [MACRO_DEST_V4_LEVEL]       = { "V4 Level",    0,  48 },

    [MACRO_DEST_V1_PAN]         = { "V1 Pan",      0,  48 },
    [MACRO_DEST_V2_PAN]         = { "V2 Pan",      0,  48 },
    [MACRO_DEST_V3_PAN]         = { "V3 Pan",      0,  48 },
    [MACRO_DEST_V4_PAN]         = { "V4 Pan",      0,  48 },

    [MACRO_DEST_V1_ATTACK]      = { "V1 Attack",   0,  48 },
    [MACRO_DEST_V2_ATTACK]      = { "V2 Attack",   0,  48 },
    [MACRO_DEST_V3_ATTACK]      = { "V3 Attack",   0,  48 },
    [MACRO_DEST_V4_ATTACK]      = { "V4 Attack",   0,  48 },

    [MACRO_DEST_V1_RELEASE]     = { "V1 Release",  0,  48 },
    [MACRO_DEST_V2_RELEASE]     = { "V2 Release",  0,  48 },
    [MACRO_DEST_V3_RELEASE]     = { "V3 Release",  0,  48 },
    [MACRO_DEST_V4_RELEASE]     = { "V4 Release",  0,  48 },

    [MACRO_DEST_V1_WAVE]        = { "V1 Wave",     0,  48 },
    [MACRO_DEST_V2_WAVE]        = { "V2 Wave",     0,  48 },
    [MACRO_DEST_V3_WAVE]        = { "V3 Wave",     0,  48 },
    [MACRO_DEST_V4_WAVE]        = { "V4 Wave",     0,  48 },

    [MACRO_DEST_V1_SPW]         = { "V1 S/Pw",     0,  48 },
    [MACRO_DEST_V2_SPW]         = { "V2 S/Pw",     0,  48 },
    [MACRO_DEST_V3_SPW]         = { "V3 S/Pw",     0,  48 },
    [MACRO_DEST_V4_SPW]         = { "V4 S/Pw",     0,  48 },

    [MACRO_DEST_V1_DRIFT]       = { "V1 Drift",    0,  48 },
    [MACRO_DEST_V2_DRIFT]       = { "V2 Drift",    0,  48 },
    [MACRO_DEST_V3_DRIFT]       = { "V3 Drift",    0,  48 },
    [MACRO_DEST_V4_DRIFT]       = { "V4 Drift",    0,  48 },

    [MACRO_DEST_DELAY_TIME]     = { "Dly Time",   20, 750 },
    [MACRO_DEST_DELAY_FEEDBACK] = { "Dly Fbk",     0,  99 },
    [MACRO_DEST_DELAY_FLUTTER]  = { "Dly Flut",    0, 127 },

    [MACRO_DEST_V1_FX_SEND]     = { "V1 FxSnd",    0,  48 },
    [MACRO_DEST_V2_FX_SEND]     = { "V2 FxSnd",    0,  48 },
    [MACRO_DEST_V3_FX_SEND]     = { "V3 FxSnd",    0,  48 },
    [MACRO_DEST_V4_FX_SEND]     = { "V4 FxSnd",    0,  48 },

    [MACRO_DEST_V1_FX_PAN]      = { "V1 FxPan",    0,  48 },
    [MACRO_DEST_V2_FX_PAN]      = { "V2 FxPan",    0,  48 },
    [MACRO_DEST_V3_FX_PAN]      = { "V3 FxPan",    0,  48 },
    [MACRO_DEST_V4_FX_PAN]      = { "V4 FxPan",    0,  48 },

    [MACRO_DEST_LFO1_RATE]      = { "L1 Rate",     1, 250 },
    [MACRO_DEST_LFO2_RATE]      = { "L2 Rate",     1, 250 },

    /* Per-voice LFO1 destination (0..1) */
    [MACRO_DEST_V1_LFO1_DST]    = { "V1 L1Dst",    0,  1 },
    [MACRO_DEST_V2_LFO1_DST]    = { "V2 L1Dst",    0,  1 },
    [MACRO_DEST_V3_LFO1_DST]    = { "V3 L1Dst",    0,  1 },
    [MACRO_DEST_V4_LFO1_DST]    = { "V4 L1Dst",    0,  1 },

    /* Per-voice LFO1 level / depth (0..48) */
    [MACRO_DEST_V1_LFO1_LVL]    = { "V1 L1Lvl",    0, 48 },
    [MACRO_DEST_V2_LFO1_LVL]    = { "V2 L1Lvl",    0, 48 },
    [MACRO_DEST_V3_LFO1_LVL]    = { "V3 L1Lvl",    0, 48 },
    [MACRO_DEST_V4_LFO1_LVL]    = { "V4 L1Lvl",    0, 48 },

    /* Per-voice LFO1 pan (0..48) */
    [MACRO_DEST_V1_LFO1_PAN]    = { "V1 L1Pan",    0, 48 },
    [MACRO_DEST_V2_LFO1_PAN]    = { "V2 L1Pan",    0, 48 },
    [MACRO_DEST_V3_LFO1_PAN]    = { "V3 L1Pan",    0, 48 },
    [MACRO_DEST_V4_LFO1_PAN]    = { "V4 L1Pan",    0, 48 },

    /* Per-voice LFO2 tune (0..48) */
    [MACRO_DEST_V1_LFO2_TUN]    = { "V1 L2Tun",    0, 48 },
    [MACRO_DEST_V2_LFO2_TUN]    = { "V2 L2Tun",    0, 48 },
    [MACRO_DEST_V3_LFO2_TUN]    = { "V3 L2Tun",    0, 48 },
    [MACRO_DEST_V4_LFO2_TUN]    = { "V4 L2Tun",    0, 48 },

    /* Per-voice LFO2 PWM / sub (0..48) */
    [MACRO_DEST_V1_LFO2_PWM]    = { "V1 L2Pwm",    0, 48 },
    [MACRO_DEST_V2_LFO2_PWM]    = { "V2 L2Pwm",    0, 48 },
    [MACRO_DEST_V3_LFO2_PWM]    = { "V3 L2Pwm",    0, 48 },
    [MACRO_DEST_V4_LFO2_PWM]    = { "V4 L2Pwm",    0, 48 },

    /* Per-voice LFO2 cutoff (0..48) */
    [MACRO_DEST_V1_LFO2_CUT]    = { "V1 L2Cut",    0, 48 },
    [MACRO_DEST_V2_LFO2_CUT]    = { "V2 L2Cut",    0, 48 },
    [MACRO_DEST_V3_LFO2_CUT]    = { "V3 L2Cut",    0, 48 },
    [MACRO_DEST_V4_LFO2_CUT]    = { "V4 L2Cut",    0, 48 },
};

/* Initialize macro system */
static inline void macro_system_init(macro_system_t *sys)
{
    uint32_t m, i;
    for (m = 0; m < MACRO_SLOT_COUNT; m++) {
        sys->slots[m].cc_source = (m == 0) ? 11 : 1; /* Macro 1: CC11 Expression, Macro 2: CC1 Mod Wheel */
        for (i = 0; i < MACRO_LINKS_PER_SLOT; i++) {
            sys->slots[m].links[i].dest_id = MACRO_DEST_NONE;
            sys->slots[m].links[i].depth_pct = 0;
            sys->slots[m].links[i].base_value = 0;
        }
    }
}

/* Assign or update a parameter link in a macro slot */
static inline int macro_assign_link(macro_system_t *sys, uint8_t macro_idx, uint8_t dest_id, int16_t live_val)
{
    if (macro_idx >= MACRO_SLOT_COUNT || dest_id == MACRO_DEST_NONE || dest_id >= MACRO_DEST_COUNT)
        return -1;

    macro_slot_t *slot = &sys->slots[macro_idx];
    int free_idx = -1;
    uint32_t i;

    /* Check if already bound */
    for (i = 0; i < MACRO_LINKS_PER_SLOT; i++) {
        if (slot->links[i].dest_id == dest_id) {
            slot->links[i].base_value = live_val;
            return (int)i;
        }
        if (free_idx < 0 && slot->links[i].dest_id == MACRO_DEST_NONE) {
            free_idx = (int)i;
        }
    }

    if (free_idx >= 0) {
        slot->links[free_idx].dest_id = dest_id;
        slot->links[free_idx].base_value = live_val;
        slot->links[free_idx].depth_pct = 0; /* Default 0% depth (active, no variation) */
        return free_idx;
    }

    return -1; /* All 12 slots full */
}

/* Unlink a slot */
static inline void macro_unlink(macro_system_t *sys, uint8_t macro_idx, uint8_t link_idx)
{
    if (macro_idx < MACRO_SLOT_COUNT && link_idx < MACRO_LINKS_PER_SLOT) {
        sys->slots[macro_idx].links[link_idx].depth_pct = 0;
        sys->slots[macro_idx].links[link_idx].dest_id = MACRO_DEST_NONE;
        sys->slots[macro_idx].links[link_idx].base_value = 0;
    }
}

/* Evaluate macro modulation for a destination, relative to the recorded knob position.
 * When a link is assigned, the current CC knob position (0..127) is stored as base_value.
 * Modulation only deviates from base_value when the CC moves away from that position.
 * depth_pct (-100..+100) controls how far the value can go from base_value toward min/max.
 * At depth_pct=100, CC=0 reaches min_v and CC=127 reaches max_v (clamped).
 *
 * Formula:
 *   if cc_val <= base_value:
 *       delta = -(base_value - cc_val) * (base_value - min_v) / base_value * depth_pct / 100
 *   else:
 *       delta =  (cc_val - base_value) * (max_v - base_value) / (127 - base_value) * depth_pct / 100
 * Effective_Param = base_value + delta, clamped to [min_v, max_v]
 * Both Macro 1 and Macro 2 modulate additively.
 */
static inline int32_t macro_eval_effective(const macro_system_t *sys, uint8_t dest_id,
                                          const uint8_t cc_vals[128], int16_t fallback_base)
{
    if (dest_id == MACRO_DEST_NONE || dest_id >= MACRO_DEST_COUNT)
        return fallback_base;

    int32_t min_v = MACRO_DEST_INFO[dest_id].min_val;
    int32_t max_v = MACRO_DEST_INFO[dest_id].max_val;
    int32_t range = max_v - min_v;
    if (range <= 0) return fallback_base;

    int32_t base_accum = fallback_base;
    int32_t mod_accum = 0;
    bool found_base = false;
    uint32_t m, i;

    for (m = 0; m < MACRO_SLOT_COUNT; m++) {
        const macro_slot_t *slot = &sys->slots[m];
        uint8_t cc_num = slot->cc_source & 127u;
        uint8_t cc_val = cc_vals[cc_num];

        for (i = 0; i < MACRO_LINKS_PER_SLOT; i++) {
            if (slot->links[i].dest_id == dest_id && slot->links[i].depth_pct != 0) {
                if (!found_base) {
                    base_accum = slot->links[i].base_value;
                    found_base = true;
                }
                int32_t base_val = slot->links[i].base_value; /* recorded knob position 0..127 */
                int32_t depth_pct = slot->links[i].depth_pct; /* -100..+100 */
                int32_t delta = 0;

                if (cc_val <= base_val) {
                    /* Moving down from base position toward min_v */
                    if (base_val > 0) {
                        int32_t max_down = base_val - min_v;
                        int32_t deviation = base_val - cc_val;
                        delta = -(deviation * max_down / base_val);
                    }
                } else {
                    /* Moving up from base position toward max_v */
                    if (base_val < 127) {
                        int32_t max_up = max_v - base_val;
                        int32_t deviation = cc_val - base_val;
                        delta = (deviation * max_up / (127 - base_val));
                    }
                }

                /* Apply depth percentage */
                delta = (delta * depth_pct) / 100;

                mod_accum += delta;
            }
        }
    }

    int32_t effective = base_accum + mod_accum;
    if (effective < min_v) effective = min_v;
    if (effective > max_v) effective = max_v;
    return effective;
}

/* Check if a destination is modulated by any active macro */
static inline bool macro_is_dest_active(const macro_system_t *sys, uint8_t dest_id)
{
    uint32_t m, i;
    for (m = 0; m < MACRO_SLOT_COUNT; m++) {
        for (i = 0; i < MACRO_LINKS_PER_SLOT; i++) {
            if (sys->slots[m].links[i].dest_id == dest_id)
                return true;
        }
    }
    return false;
}
