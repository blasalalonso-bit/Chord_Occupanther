#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "macro_engine.h"

int main(void)
{
    printf("Testing macro_engine...\n");
    macro_system_t sys;
    macro_system_init(&sys);

    /* 1. Default initialization */
    assert(sys.slots[0].cc_source == 11);
    assert(sys.slots[1].cc_source == 1);
    for (int m = 0; m < MACRO_SLOT_COUNT; m++) {
        for (int i = 0; i < MACRO_LINKS_PER_SLOT; i++) {
            assert(sys.slots[m].links[i].dest_id == MACRO_DEST_NONE);
            assert(sys.slots[m].links[i].depth_pct == 0);
            assert(sys.slots[m].links[i].base_value == 0);
        }
    }

    /* 2. Assign link to Macro 1 */
    int idx = macro_assign_link(&sys, 0, MACRO_DEST_V1_CUTOFF, 32);
    assert(idx == 0);
    assert(sys.slots[0].links[0].dest_id == MACRO_DEST_V1_CUTOFF);
    assert(sys.slots[0].links[0].base_value == 32);
    assert(sys.slots[0].links[0].depth_pct == 0);
    /* depth_pct == 0 means modulation active but no variation */
    assert(macro_is_dest_active(&sys, MACRO_DEST_V1_CUTOFF));
    assert(!macro_is_dest_active(&sys, MACRO_DEST_V2_CUTOFF));

    /* 3. Assigning again updates base_value */
    int idx2 = macro_assign_link(&sys, 0, MACRO_DEST_V1_CUTOFF, 40);
    assert(idx2 == 0);
    assert(sys.slots[0].links[0].base_value == 40);

    /* 4. Evaluate modulation relative to recorded knob position.
     * Min = 0, Max = 63, Range = 63
     * Base = 40 (recorded knob position), Depth = 100%
     *
     * New formula: deviation from base position determines modulation
     *   CC <= base: delta = -(base - cc) * (base - min) / base * depth_pct / 100
     *   CC > base:  delta =  (cc - base) * (max - base) / (127 - base) * depth_pct / 100
     *
     * With base=40, depth_pct=100:
     *   CC=0:  delta = -(40-0) * (40-0) / 40 = -40, effective = 40-40 = 0
     *   CC=127: delta = (127-40) * (63-40) / (127-40) = 23, effective = 40+23 = 63
     *   CC=64:  delta = (64-40) * (63-40) / 87 = 24*23/87 = 6, effective = 40+6 = 46
     */
    sys.slots[0].links[0].depth_pct = 100;
    uint8_t ccs[128] = {0};
    ccs[11] = 0;
    int32_t eff0 = macro_eval_effective(&sys, MACRO_DEST_V1_CUTOFF, ccs, 40);
    assert(eff0 == 0);  /* CC at min, base=40, full depth down → min_v=0 */

    ccs[11] = 127;
    int32_t eff127 = macro_eval_effective(&sys, MACRO_DEST_V1_CUTOFF, ccs, 40);
    assert(eff127 == 63); /* CC at max, base=40, full depth up → max_v=63 */

    ccs[11] = 64;
    int32_t eff_half = macro_eval_effective(&sys, MACRO_DEST_V1_CUTOFF, ccs, 40);
    assert(eff_half == 46); /* CC=64, deviation=24, max_up=23, delta=6 */

    /* Negative depth: Depth = -100%
     * Base = 40
     * CC=127: delta = 23 * (-100)/100 = -23, effective = 40-23 = 17
     * CC=64:  delta = 6 * (-100)/100 = -6, effective = 40-6 = 34
     */
    sys.slots[0].links[0].depth_pct = -100;
    ccs[11] = 127;
    int32_t eff_neg = macro_eval_effective(&sys, MACRO_DEST_V1_CUTOFF, ccs, 40);
    assert(eff_neg == 17);

    ccs[11] = 64;
    int32_t eff_half_neg = macro_eval_effective(&sys, MACRO_DEST_V1_CUTOFF, ccs, 40);
    assert(eff_half_neg == 34);

    /* 5. Shared destinations across Macro 1 and Macro 2 */
    macro_assign_link(&sys, 1, MACRO_DEST_V1_CUTOFF, 40);
    sys.slots[0].links[0].depth_pct = 50;
    sys.slots[1].links[0].depth_pct = 50;
    sys.slots[0].links[0].base_value = 10;
    ccs[11] = 127; /* Macro 1 */
    ccs[1] = 127;  /* Macro 2 */
    int32_t eff_both = macro_eval_effective(&sys, MACRO_DEST_V1_CUTOFF, ccs, 10);
    /* Macro1: base=10, CC=127>10, delta=53*50/100=26. Macro2: base=40, CC=127>40, delta=23*50/100=11.
     * base_accum=10 (from Macro1), mod_accum=26+11=37, effective=47 */
    assert(eff_both == 47);

    /* 6. Unlink */
    macro_unlink(&sys, 0, 0);
    assert(sys.slots[0].links[0].dest_id == MACRO_DEST_NONE);
    assert(sys.slots[0].links[0].depth_pct == 0);

    printf("All macro_engine tests passed!\n");
    return 0;
}
