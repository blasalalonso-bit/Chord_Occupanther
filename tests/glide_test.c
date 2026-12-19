/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include "glide.h"

int main(void)
{
    printf("Running Glide unit tests...\n");

    /* 1. Upward glide test */
    {
        printf("  Testing upward glide...\n");
        glide_t g = {0};
        uint32_t start = 100000;
        uint32_t target = 250000;
        uint8_t att_idx = 0; /* 5ms -> 5 * 44 = 220 samples -> 220 / 32 = 6 blocks */

        glide_init(&g, start, target, att_idx);
        assert(g.active == 1);
        assert(g.start_inc == start);
        assert(g.target_inc == target);
        assert(g.blocks_left == 6);
        assert(g.cur_inc == (int32_t)start);

        uint32_t prev = start;
        for (int b = 0; b < 6; b++) {
            glide_tick(&g);
            assert((uint32_t)g.cur_inc >= prev); /* Monotonically increasing */
            prev = (uint32_t)g.cur_inc;
        }
        assert(g.active == 0);
        assert(g.cur_inc == (int32_t)target);
        assert(g.blocks_left == 0);
        printf("    Upward glide OK (exact convergence to target).\n");
    }

    /* 2. Downward glide test */
    {
        printf("  Testing downward glide...\n");
        glide_t g = {0};
        uint32_t start = 300000;
        uint32_t target = 120000;
        uint8_t att_idx = 5; /* 11ms -> 11 * 44 = 484 samples -> 484 / 32 = 15 blocks */

        glide_init(&g, start, target, att_idx);
        assert(g.active == 1);
        assert(g.start_inc == start);
        assert(g.target_inc == target);
        assert(g.blocks_left == 15);
        assert(g.cur_inc == (int32_t)start);

        uint32_t prev = start;
        for (int b = 0; b < 15; b++) {
            glide_tick(&g);
            assert((uint32_t)g.cur_inc <= prev); /* Monotonically decreasing */
            prev = (uint32_t)g.cur_inc;
        }
        assert(g.active == 0);
        assert(g.cur_inc == (int32_t)target);
        assert(g.blocks_left == 0);
        printf("    Downward glide OK (exact convergence to target).\n");
    }

    /* 3. Small delta test (remainder > block_delta) */
    {
        printf("  Testing small delta with remainder distribution...\n");
        glide_t g = {0};
        uint32_t start = 1000;
        uint32_t target = 1003;
        uint8_t att_idx = 0; /* 6 blocks */

        glide_init(&g, start, target, att_idx);
        assert(g.block_delta == 0);
        assert(g.rem == 3);

        for (int b = 0; b < 6; b++) {
            glide_tick(&g);
        }
        assert(g.cur_inc == (int32_t)target);
        assert(g.active == 0);

        /* Downward small delta */
        glide_init(&g, target, start, att_idx);
        assert(g.block_delta == 0);
        assert(g.rem == 3);

        for (int b = 0; b < 6; b++) {
            glide_tick(&g);
        }
        assert(g.cur_inc == (int32_t)start);
        assert(g.active == 0);
        printf("    Small delta OK.\n");
    }

    /* 4. Attack curve tie-in verification */
    {
        printf("  Testing Attack curve block computation...\n");
        glide_t g = {0};
        /* Check 5ms (step 0): 220 samples / 32 = 6 blocks */
        glide_init(&g, 1000, 2000, 0);
        assert(g.blocks_left == 6);

        /* Check 2000ms (step 34): 88000 samples / 32 = 2750 blocks */
        glide_init(&g, 1000, 2000, 34);
        assert(g.blocks_left == 2750);
        printf("    Attack curve tie-in OK.\n");
    }

    /* 5. Inactive glide tick safety */
    {
        printf("  Testing inactive tick...\n");
        glide_t g = {0};
        g.active = 0;
        g.cur_inc = 50000;
        glide_tick(&g);
        assert(g.cur_inc == 50000);
        assert(g.active == 0);
        printf("    Inactive safety OK.\n");
    }

    /* 6. Velocity trigger predicate (OFF / ALL / VEL_LOW) */
    {
        printf("  Testing velocity-gated glide modes...\n");
        /* OFF never glides */
        assert(glide_should_trigger(GLIDE_MODE_OFF, 64, 1) == 0);
        assert(glide_should_trigger(GLIDE_MODE_OFF, 64, 64) == 0);
        assert(glide_should_trigger(GLIDE_MODE_OFF, 64, 127) == 0);

        /* ALL always glides */
        assert(glide_should_trigger(GLIDE_MODE_ALL, 64, 1) == 1);
        assert(glide_should_trigger(GLIDE_MODE_ALL, 64, 64) == 1);
        assert(glide_should_trigger(GLIDE_MODE_ALL, 64, 127) == 1);

        /* VEL_LOW glides on softer notes (vel <= threshold) */
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 64, 1) == 1);
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 64, 63) == 1);
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 64, 64) == 1);
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 64, 65) == 0);
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 64, 127) == 0);

        /* Extreme thresholds */
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 1, 1) == 1);
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 1, 2) == 0);
        assert(glide_should_trigger(GLIDE_MODE_VEL_LOW, 127, 127) == 1);
        printf("    Velocity-gated glide modes OK.\n");
    }

    printf("All Glide unit tests passed!\n");
    return 0;
}
