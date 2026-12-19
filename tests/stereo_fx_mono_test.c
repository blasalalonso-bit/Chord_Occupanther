/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "stereo_fx.h"
#if !FX_MONO_DIAGNOSTIC
#error "Mono FX diagnostic test requires FX_MONO_DIAGNOSTIC"
#endif

static int16_t delay_line[STEREO_FX_MAX_DELAY_FRAMES * 2u];

int main(void)
{
    stereo_fx_t fx;
    int32_t wet_left, wet_right;
    int32_t input[2] = {12000, 24000};

    memset(delay_line, 0, sizeof delay_line);
    stereo_fx_init(&fx, delay_line);
    fx.delay_frames = 1u;
    stereo_fx_set_feedback(&fx, 0);
    stereo_fx_set_damping(&fx, 127);

    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(wet_left == 0 && wet_right == 0);
    assert(delay_line[0] > 0);
    assert(delay_line[1] == 0);

    input[0] = 0;
    input[1] = 0;
    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(wet_left > 0);
    assert(wet_left == wet_right);
    return 0;
}
