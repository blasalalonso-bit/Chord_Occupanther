/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#define STEREO_FX_BYPASS 1
#include "stereo_fx.h"

static int16_t delay_line[STEREO_FX_MAX_DELAY_FRAMES * 2u];

int main(void)
{
    stereo_fx_t fx;
    int32_t input[2] = {12000, -12000};
    int32_t wet_left = 1, wet_right = 1;
    uint32_t write_frame;

    stereo_fx_init(&fx, delay_line);
    write_frame = fx.channel[0].write_ptr;
    stereo_fx_add_send(&fx, 0, 20000, AUDIO_Q15_MAX, AUDIO_Q15_MAX, input);
    assert(input[0] == 12000 && input[1] == -12000);

    delay_line[0] = 1234;
    stereo_fx_process(&fx, input, &wet_left, &wet_right);
    assert(wet_left == 0 && wet_right == 0);
    assert(fx.channel[0].write_ptr == write_frame);
    assert(delay_line[0] == 1234);
    return 0;
}
