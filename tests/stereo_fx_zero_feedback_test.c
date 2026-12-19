/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "stereo_fx.h"
#if !FX_ZERO_FEEDBACK_DIAGNOSTIC
#error "Zero-feedback test requires FX_ZERO_FEEDBACK_DIAGNOSTIC"
#endif

static int16_t delay_line[STEREO_FX_MAX_DELAY_FRAMES * 2u];

int main(void)
{
    stereo_fx_t fx;
    int32_t wet_left, wet_right;
    int32_t input[2] = {16000, 16000};

    memset(delay_line, 0, sizeof delay_line);
    stereo_fx_init(&fx, delay_line);
    fx.delay_frames = 1u;
    stereo_fx_set_feedback(&fx, 127);
    stereo_fx_set_damping(&fx, 127);
    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(delay_line[0] != 0);

    input[0] = 0;
    input[1] = 0;
    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(delay_line[2] == 0);
#if FX_MONO_DIAGNOSTIC
    assert(delay_line[3] == 0);
    assert(wet_left == wet_right);
#else
    assert(delay_line[3] == 0);
#endif
    return 0;
}
