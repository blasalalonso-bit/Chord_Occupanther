/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include <stdint.h>
#include "va_osc.h"
#include "attack_table.h"

#define GLIDE_BLOCK_SIZE 32u
#define GLIDE_SAMPLES_PER_MS 44u
#define GLIDE_DEFAULT_VEL_THRESH 64u

typedef enum {
    GLIDE_MODE_OFF     = 0,  /* Never glide */
    GLIDE_MODE_ALL     = 1,  /* Always glide */
    GLIDE_MODE_VEL_LOW = 2,  /* Glide when note velocity <= threshold (softer notes glide) */
    GLIDE_MODE_COUNT   = 3
} glide_mode_t;

static inline uint8_t glide_should_trigger(uint8_t mode, uint8_t vel_thresh, uint8_t vel)
{
    if (mode == GLIDE_MODE_ALL)     return 1u;
    if (mode == GLIDE_MODE_VEL_LOW) return (vel <= vel_thresh) ? 1u : 0u;
    return 0u;
}

typedef struct {
    uint32_t target_inc;    /* Target unbent phase increment */
    uint32_t start_inc;     /* Starting unbent phase increment at glide onset */
    int32_t  cur_inc;       /* Current interpolated unbent phase increment (signed) */
    int32_t  block_delta;   /* Precomputed per-block increment step (signed) */
    uint16_t blocks_left;   /* Blocks remaining in the glide trajectory */
    uint16_t rem;           /* Remainder counter to distribute fractional remainder */
    uint8_t  active;        /* 1 if currently gliding, 0 if idle/snapped */
} glide_t;

/**
 * @brief Initialize a glide trajectory from start_inc to target_inc
 * @param g Glide state pointer
 * @param start_inc Starting unbent phase increment
 * @param target_inc Target unbent phase increment
 * @param attack_idx Attack speed index (0..48) from ATTACK_STEP_TABLE
 */
static inline void glide_init(glide_t *g, uint32_t start_inc, uint32_t target_inc, uint8_t attack_idx)
{
    if (attack_idx > 48u) attack_idx = 48u;
    uint32_t ms = ATTACK_STEP_TABLE[attack_idx];
    uint32_t samples = ms * GLIDE_SAMPLES_PER_MS;
    uint32_t blocks = samples / GLIDE_BLOCK_SIZE;
    if (blocks < 1u) blocks = 1u;
    if (blocks > 65535u) blocks = 65535u;

    g->start_inc = start_inc;
    g->target_inc = target_inc;
    g->cur_inc = (int32_t)start_inc;
    g->blocks_left = (uint16_t)blocks;

    if (target_inc >= start_inc) {
        uint32_t delta_u = target_inc - start_inc;
        g->block_delta = (int32_t)(delta_u / blocks);
        g->rem = (uint16_t)(delta_u % blocks);
    } else {
        uint32_t delta_u = start_inc - target_inc;
        g->block_delta = -(int32_t)(delta_u / blocks);
        g->rem = (uint16_t)(delta_u % blocks);
    }
    g->active = 1u;
}

/**
 * @brief Advance the glide trajectory by one audio block (32 samples)
 * @param g Glide state pointer
 */
static inline void glide_tick(glide_t *g)
{
    if (!g->active) return;

    if (g->blocks_left > 0u) {
        int32_t step_delta = g->block_delta;
        if (g->rem > 0u) {
            if (g->block_delta < 0 || (g->block_delta == 0 && g->target_inc < g->start_inc)) {
                step_delta -= 1;
            } else {
                step_delta += 1;
            }
            g->rem--;
        }
        g->cur_inc += step_delta;
        if (g->cur_inc < 0) g->cur_inc = 0;
        else if ((uint32_t)g->cur_inc > VA_OSC_PHASE_NYQUIST) g->cur_inc = (int32_t)VA_OSC_PHASE_NYQUIST;

        g->blocks_left--;
        if (g->blocks_left == 0u) {
            g->cur_inc = (int32_t)g->target_inc;
            g->active = 0u;
        }
    } else {
        g->cur_inc = (int32_t)g->target_inc;
        g->active = 0u;
    }
}
