/* SPDX-License-Identifier: GPL-3.0-only */
#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "juno_filter.h"

int main(void)
{
    juno_filter_t filter;

    juno_filter_init(&filter);
    assert(filter.cutoff_index == 48);
    assert(filter.resonance == 0);
    assert(filter.hpf_mode == JUNO_HPF_MODE_FLAT);

    juno_filter_set_cutoff(&filter, 32);
    assert(filter.cutoff_index == 32);

    juno_filter_set_resonance(&filter, 16384);
    assert(filter.resonance == 16384);

    juno_filter_set_hpf_mode(&filter, JUNO_HPF_MODE_BASS_BOOST);
    assert(filter.hpf_mode == JUNO_HPF_MODE_BASS_BOOST);

    juno_filter_reset(&filter);
    assert(filter.state.s1 == 0);
    assert(filter.state.s2 == 0);
    assert(filter.state.s3 == 0);
    assert(filter.state.s4 == 0);

    /* Process test signal and ensure no overflow */
    int16_t input = 16384;
    for (int i = 0; i < 512; i++) {
        int16_t out = juno_filter_process_sample(&filter, input);
        assert(out >= -32768 && out <= 32767);
        input = -input;
    }

    /* Process full-scale square wave (+32767 / -32767) - ensure no saturation latch */
    juno_filter_set_cutoff(&filter, 48);
    juno_filter_reset(&filter);
    int32_t sqr_abs_sum = 0;
    for (int i = 0; i < 512; i++) {
        int16_t sqr_in = (i & 32) ? 32767 : -32767;
        int16_t out = juno_filter_process_sample(&filter, sqr_in);
        assert(out >= -32768 && out <= 32767);
        if (i > 100) {
            sqr_abs_sum += (out < 0 ? -out : out);
        }
    }
    assert(sqr_abs_sum / 412 > 10000); /* Must emit strong, oscillating sound */

    /* Process full-scale saw wave - ensure no saturation latch on flyback */
    juno_filter_reset(&filter);
    int32_t saw_abs_sum = 0;
    int16_t saw_in = -32767;
    for (int i = 0; i < 512; i++) {
        int16_t out = juno_filter_process_sample(&filter, saw_in);
        assert(out >= -32768 && out <= 32767);
        saw_in += 1024;
        if (saw_in > 32700) saw_in = -32767; /* sharp flyback edge */
        if (i > 100) {
            saw_abs_sum += (out < 0 ? -out : out);
        }
    }
    printf("saw_abs_sum=%d, val=%d\n", (int)saw_abs_sum, (int)(saw_abs_sum / 412));
    assert(saw_abs_sum / 412 > 9000); /* Must emit strong, oscillating sound */

    return 0;
}
