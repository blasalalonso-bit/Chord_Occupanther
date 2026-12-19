#pragma once
#include <stdint.h>
#include "audio_pipeline.h"
#include "ui_theme.h"

static const uint16_t UI_VOICE_COLOR[4] = {
    UI_VOICE1_COL,  /* Voice 1: Red */
    UI_VOICE2_COL,  /* Voice 2: Amber */
    UI_VOICE3_COL,  /* Voice 3: Blue */
    UI_VOICE4_COL   /* Voice 4: Purple */
};

/* ---- Section 3.2: Virtual Knob Pointer Geometry ----
 * 300° total sweep divided into 48 steps (49 positions: 0..48).
 * Step 0 (min) = 240° (bottom-left, ~7 o'clock)
 * Step 24 (mid) = 90° (top / 12 o'clock)
 * Step 48 (max) = 300° (bottom-right, ~5 o'clock)
 * Precomputed (dx, dy) for inner pointer radius R = 14 px (stays inside bezel rim). */
static const int8_t UI_KNOB_DX[49] = {
     -7,  -8,  -9, -10, -11, -12, -13, -13, -14, -14,
    -14, -14, -13, -13, -12, -11, -11, -10,  -8,  -7,
     -6,  -4,  -3,  -2,   0,   2,   3,   4,   6,   7,
      8,  10,  11,  11,  12,  13,  13,  14,  14,  14,
     14,  13,  13,  12,  11,  10,   9,   8,   7
};

static const int8_t UI_KNOB_DY[49] = {
     12,  11,  10,   9,   8,   7,   6,   4,   3,   1,
     -1,  -2,  -4,  -5,  -6,  -8,  -9, -10, -11, -12,
    -13, -13, -14, -14, -14, -14, -14, -13, -13, -12,
    -11, -10,  -9,  -8,  -6,  -5,  -4,  -2,  -1,   1,
      3,   4,   6,   7,   8,   9,  10,  11,  12
};

/* Knob horizontal centers on 240-wide panel: 45 px pitch */
static const int32_t UI_KNOB_CX[4] = { 76, 121, 166, 211 };

/* Anti-aliased solid voice-colored knob cap rasterizer (39x39 XIP Flash mask) */
static inline void ui_draw_knob_circle(int32_t cx, int32_t cy, uint16_t fill_color)
{
    int32_t half = (int32_t)(UI_KNOB_MASK_SIZE / 2u);
    uint32_t my, mx;
    for (my = 0; my < UI_KNOB_MASK_SIZE; my++) {
        int32_t py = cy - half + (int32_t)my + cv_oy;
        if ((uint32_t)py >= cv_h) continue;
        const uint8_t *mrow = UI_KNOB_MASK + my * UI_KNOB_MASK_SIZE;
        for (mx = 0; mx < UI_KNOB_MASK_SIZE; mx++) {
            uint8_t m = mrow[mx];
            uint32_t alpha = m & 0x0Fu;
            if (!alpha) continue;
            int32_t px = cx - half + (int32_t)mx;
            if ((uint32_t)px >= cv_w) continue;
            uint32_t shade = m >> 4;
            uint16_t fg = cv_tint565(fill_color, shade);
            uint32_t idx = (uint32_t)py * cv_w + (uint32_t)px;
            if (alpha >= 15u) {
                cv_px[idx] = swap16(fg);
            } else {
                uint16_t bg = swap16(cv_px[idx]);
                cv_px[idx] = swap16(cv_blend565(bg, fg, alpha));
            }
        }
    }
}

/* Draw one virtual knob into current canvas strip:
 * cx, cy: knob center within canvas
 * step: current value step
 * max_steps: maximum steps for this parameter
 * voice_idx: 0..3 */
static inline void ui_draw_knob(int32_t cx, int32_t cy, int32_t step, int32_t max_steps, uint8_t voice_idx)
{
    /* Map step to 0..48 for pointer angle */
    int32_t p_step = 0;
    if (max_steps > 0) {
        if (step < 0) step = 0;
        if (step > max_steps) step = max_steps;
        p_step = (step * 48) / max_steps;
    }
    if (p_step < 0) p_step = 0;
    if (p_step > 48) p_step = 48;

    /* 1. Anti-aliased solid voice-colored cap with subtle bezel groove & rim */
    ui_draw_knob_circle(cx, cy, UI_VOICE_COLOR[voice_idx % 4u]);

    /* 2. Thick crisp white pointer bar from center toward rim */
    cv_thick_line(cx, cy, cx + UI_KNOB_DX[p_step], cy + UI_KNOB_DY[p_step], UI_TEXT);
}

/* Helper to format two-digit integer string (00..99 or negatives) */
static inline void ui_fmt_2d(char *buf, int16_t v)
{
    if (v < 0) {
        buf[0] = '-';
        v = -v;
        buf[1] = (char)('0' + (v % 10));
        buf[2] = '\0';
    } else {
        buf[0] = (char)('0' + (v / 10) % 10);
        buf[1] = (char)('0' + (v % 10));
        buf[2] = '\0';
    }
}

void ui_draw_lfo1_pv_page(const uint8_t wave[4], const uint16_t rate_hz10[4], const uint8_t delay_idx[4], const uint8_t trig[4], const uint8_t div[4], uint8_t active_row, uint32_t blink_on, uint32_t *p_drawn_hash);
void ui_draw_lfo2_pv_page(const uint8_t wave[4], const uint16_t rate_hz10[4], const uint8_t delay_idx[4], const uint8_t trig[4], const uint8_t div[4], uint8_t active_row, uint32_t blink_on, uint32_t *p_drawn_hash);
void ui_draw_lfo_trigger_page(const uint8_t l1_trig[4], const uint8_t l2_trig[4], uint8_t active_row, uint32_t blink_on, uint32_t *p_drawn_hash);
