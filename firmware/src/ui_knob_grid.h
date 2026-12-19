#pragma once
#include <stdint.h>
#include "audio_pipeline.h"

/* ---- Section 2.1 & 2.2: Color Palette (RGB565) ---- */
#define UI_COLOR_BG     0x0000u  /* Black: R0, G0, B0 */
#define UI_COLOR_STATIC 0xFFFFu  /* White: R255, G255, B255 */
#define UI_COLOR_CYAN   0x07FFu  /* Cyan:  R0, G255, B255 */
#define UI_COLOR_GREEN  0x0400u  /* Green: R0, G64, B0   */
#define UI_COLOR_RED    0xF800u  /* Red:   R255, G0,   B0   */

static const uint16_t UI_VOICE_COLOR[4] = {
    RGB(255, 75, 75),   /* Voice 1: Red/Coral */
    RGB(255, 200, 75),  /* Voice 2: Amber/Yellow */
    RGB(75, 75, 255),   /* Voice 3: Blue/Indigo */
    RGB(200, 75, 255)   /* Voice 4: Purple/Magenta */
};

/* ---- Section 3.2: Virtual Knob Pointer Geometry ----
 * 300° total sweep divided into 48 steps (49 positions: 0..48).
 * Step 0 (min) = 240° (bottom-left, ~7 o'clock)
 * Step 24 (mid) = 90° (top / 12 o'clock)
 * Step 48 (max) = 300° (bottom-right, ~5 o'clock)
 * Precomputed (dx, dy) for radius R = 17 px. */
static const int8_t UI_KNOB_DX[49] = {
    -9, -10, -11, -13, -14, -15, -16, -16, -17, -17,
    -17, -17, -16, -16, -15, -14, -13, -12, -10,  -9,
     -7,  -5,  -4,  -2,   0,   2,   4,   5,   7,   9,
     10,  12,  13,  14,  15,  16,  16,  17,  17,  17,
     17,  16,  16,  15,  14,  13,  11,  10,   9
};

static const int8_t UI_KNOB_DY[49] = {
     15,  14,  13,  11,  10,   8,   7,   5,   3,   1,
     -1,  -3,  -4,  -6,  -8,  -9, -11, -12, -13, -15,
    -15, -16, -17, -17, -17, -17, -17, -16, -15, -15,
    -13, -12, -11,  -9,  -8,  -6,  -4,  -3,  -1,   1,
      3,   5,   7,   8,  10,  11,  13,  14,  15
};

/* Knob horizontal centers on 240-wide panel: 45 px pitch */
static const int32_t UI_KNOB_CX[4] = { 76, 121, 166, 211 };

/* Circle outline and fill rasterization helper for radius 19 */
static inline void ui_draw_knob_circle(int32_t cx, int32_t cy, uint16_t fill_color)
{
    /* Midpoint circle algorithm in integer math for R=19 */
    int32_t x = 0, y = 19;
    int32_t d = 3 - 2 * 19;

    /* Fill interior using horizontal spans */
    while (y >= x) {
        cv_rect(cx - x + 1, cy - y, 2 * x - 1, 1, fill_color);
        cv_rect(cx - x + 1, cy + y, 2 * x - 1, 1, fill_color);
        cv_rect(cx - y + 1, cy - x, 2 * y - 1, 1, fill_color);
        cv_rect(cx - y + 1, cy + x, 2 * y - 1, 1, fill_color);
        if (d < 0) {
            d = d + 4 * x + 6;
        } else {
            d = d + 4 * (x - y) + 10;
            y--;
        }
        x++;
    }

    /* 1px White circular outline */
    x = 0;
    y = 19;
    d = 3 - 2 * 19;
    while (y >= x) {
        cv_pset(cx + x, cy + y, UI_COLOR_STATIC);
        cv_pset(cx - x, cy + y, UI_COLOR_STATIC);
        cv_pset(cx + x, cy - y, UI_COLOR_STATIC);
        cv_pset(cx - x, cy - y, UI_COLOR_STATIC);
        cv_pset(cx + y, cy + x, UI_COLOR_STATIC);
        cv_pset(cx - y, cy + x, UI_COLOR_STATIC);
        cv_pset(cx + y, cy - x, UI_COLOR_STATIC);
        cv_pset(cx - y, cy - x, UI_COLOR_STATIC);
        if (d < 0) {
            d = d + 4 * x + 6;
        } else {
            d = d + 4 * (x - y) + 10;
            y--;
        }
        x++;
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

    /* 1. Filled circle with solid voice color & 1px white outline */
    ui_draw_knob_circle(cx, cy, UI_VOICE_COLOR[voice_idx % 4u]);

    /* 2. White pointer line from center to edge */
    cv_line(cx, cy, cx + UI_KNOB_DX[p_step], cy + UI_KNOB_DY[p_step], UI_COLOR_STATIC);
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
