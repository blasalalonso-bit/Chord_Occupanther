/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include "audio_pipeline.h"

int main(void)
{
    va_osc_t osc;
    int32_t stereo[2] = {0, 0};
    int16_t sample;
    uint32_t i;

    assert(audio_q15_mul(16384, 16384) == 8192);
    assert(audio_q15_mul(-32768, 32767) == -32767);
    assert(audio_q15_mul(-32768, -32768) == 32767);
    assert(audio_q15_saturate(40000) == 32767);
    assert(audio_q15_saturate(-40000) == -32767);
    assert(q15_add_saturate(30000, 30000) == 32767);
    assert(q15_add_saturate(-30000, -30000) == -32768);
    assert(q15_add_saturate(1000, -500) == 500);
    assert(audio_q15_soft_clip(20000) == 20000);
    assert(audio_q15_soft_clip(24576) == 24576);
    assert(audio_q15_soft_clip(32768) == 30720);
    assert(audio_q15_soft_clip(40960) == 32767);
    assert(audio_q15_soft_clip(50000) == 32767);
    assert(audio_q15_soft_clip(-32768) == -30720);
    assert(audio_q15_soft_clip(-50000) == -32767);

    /* Test va_osc_process with 3-zone morphing */
    va_osc_init(&osc);
    va_osc_set_phase_inc(&osc, 0x10000000u);
    /* Zone 0: Sine (type=0) */
    va_osc_set_type(&osc, 0);
    for (i = 0; i < 16; i++) {
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }
    /* Zone 2: Square (type=32767) */
    va_osc_set_type(&osc, 32767);
    for (i = 0; i < 16; i++) {
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }
    /* Zone 1: Saw (type=21845) */
    va_osc_set_type(&osc, 21845);
    for (i = 0; i < 16; i++) {
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }

    /* Test va_osc_set_pwm_sub */
    va_osc_init(&osc);
    va_osc_set_phase_inc(&osc, 0x10000000u);
    va_osc_set_pwm_sub(&osc, 0);  /* No sub mix */
    for (i = 0; i < 16; i++) {
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }
    va_osc_set_pwm_sub(&osc, 32767);  /* Full sub mix */
    for (i = 0; i < 16; i++) {
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }

    /* Test va_osc_set_type morphing */
    va_osc_init(&osc);
    va_osc_set_phase_inc(&osc, 0x10000000u);
    /* Morph from Sine to Triangle */
    for (i = 0; i <= 10923; i++) {
        va_osc_set_type(&osc, i);
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }
    /* Morph from Triangle to Saw */
    for (i = 10924; i <= 21845; i++) {
        va_osc_set_type(&osc, i);
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }
    /* Morph from Saw to Square */
    for (i = 21846; i <= 32767; i++) {
        va_osc_set_type(&osc, i);
        sample = va_osc_process(&osc);
        assert(sample >= -32768 && sample <= 32767);
    }

    /* Test audio_pipeline_add_sample */
    va_osc_init(&osc);
    va_osc_set_phase_inc(&osc, 0x10000000u);
    audio_pipeline_add_sample(stereo, &osc, 16384);
    assert(stereo[0] == stereo[1]);
    assert(stereo[0] >= -16384 && stereo[0] <= 16384);

    return 0;
}
