/* SPDX-License-Identifier: GPL-3.0-only */
#include <assert.h>
#include <stdint.h>
#include "voice_filter.h"

int main(void)
{
    voice_lp_filter_t lp;
    voice_dc_block_t dc;
    int32_t out;
    uint32_t i;

    /* LP: init/reset, step response converges, bounded */
    voice_lp_init(&lp);
    assert(lp.history == 0 && lp.alpha_q15 == VOICE_LP_ALPHA_Q15);
    out = voice_lp_process(&lp, 32767);
    assert(out > 0 && out < 32767);             /* first step is partial */
    for (i = 0; i < 2000u; i++)
        out = voice_lp_process(&lp, 32767);
    assert(out == 32767);                       /* converges to DC input */
    voice_lp_reset(&lp);
    assert(lp.history == 0);
    out = voice_lp_process(&lp, -32768);
    assert(out < 0 && out > -32768);
    for (i = 0; i < 2000u; i++)
        out = voice_lp_process(&lp, -32768);
    assert(out == -32768);

    /* DC blocker: strips DC bias, passes transients, bounded */
    voice_dc_init(&dc);
    assert(dc.x1 == 0 && dc.y1 == 0);
    out = voice_dc_process(&dc, 20000);         /* leading edge passes */
    assert(out > 0);
    for (i = 0; i < 4000u; i++)
        out = voice_dc_process(&dc, 20000);     /* sustained DC decays to ~0 */
    assert(out >= -64 && out <= 64);
    voice_dc_reset(&dc);
    assert(dc.x1 == 0 && dc.y1 == 0);
    for (i = 0; i < 4000u; i++)
        out = voice_dc_process(&dc, -32768);    /* never overflows */
    assert(out >= -32768 && out <= 32767);

    /* combined chain stays bounded on a full-scale square edge */
    voice_lp_init(&lp);
    voice_dc_init(&dc);
    for (i = 0; i < 4000u; i++) {
        int32_t in = (i & 32u) ? 32767 : -32768;
        int32_t s = voice_lp_process(&lp, in);
        s = voice_dc_process(&dc, s);
        assert(s >= -32768 && s <= 32767);
    }
    return 0;
}
