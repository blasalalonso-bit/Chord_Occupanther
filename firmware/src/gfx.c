/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments */
/* Small-canvas renderer (no full framebuffer). Draw text/lines into
 * an off-screen strip, then blit it in one DMA transfer. Pixels are stored
 * byte-swapped (the panel takes RGB565 big-endian). */
typedef struct {               /* proportional, see tools/gen_font.py */
    uint8_t h;
    uint8_t pad;               /* bitmap starts this many pixels left of the pen */
    uint8_t first, last;
    const uint8_t *adv;        /* advance per glyph */
    const uint8_t *bw;         /* bitmap width per glyph (starts FONT_PAD left of the pen) */
    const uint16_t *off;       /* byte offset of each glyph */
    const uint8_t *data;
} felucca_font_t;
#include "felucca_font.h"
#include "ui_assets.h"
#include "ui_theme.h"

#ifndef CV_MAX
#define CV_MAX (240u * 124u)      /* the graph strip is 240 x 124 */
#endif
static uint16_t cv_px[CV_MAX] __attribute__((section(".pool")));
static uint32_t cv_w, cv_h;
static int32_t cv_oy;            /* y offset for graph drawing */

#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#define C_BLACK 0x0000u
#define C_WHITE 0xFFFFu              /* accent only: what is being touched / where we are */
/* The screen is five steps of one colour, darkest to brightest, plus white.
 * Palettes are picked in the HOME-hold menu (COLOR). */
typedef struct {
    const char *name;
    uint16_t c[5];
} palette_t;
static const palette_t PALETTES[] = {
    {"GREEN", {RGB(0, 40, 12), RGB(0, 84, 30), RGB(16, 140, 54), RGB(56, 200, 92), RGB(120, 255, 146)}},
    {"AMBER", {RGB(60, 26, 0), RGB(110, 50, 0), RGB(170, 82, 0), RGB(225, 120, 8), RGB(255, 166, 40)}},
    {"CYAN", {RGB(0, 30, 50), RGB(0, 62, 96), RGB(16, 112, 160), RGB(56, 172, 222), RGB(140, 222, 255)}},
    {"RED", {RGB(52, 8, 8), RGB(100, 18, 14), RGB(170, 36, 26), RGB(226, 64, 48), RGB(255, 112, 92)}},
    {"MONO", {RGB(40, 40, 40), RGB(80, 80, 80), RGB(130, 130, 130), RGB(186, 186, 186), RGB(226, 226, 226)}},
    {"DX", {RGB(16, 46, 46), RGB(26, 90, 92), RGB(40, 150, 152), RGB(56, 210, 212), RGB(66, 245, 245)}},   /* sloopDX: cyan */
};
#define NPALETTES (sizeof(PALETTES) / sizeof(PALETTES[0]))
static uint16_t pal[5];
#define C_LINE pal[0]                /* 1 rules, separators */
#define C_DIM pal[1]                 /* 2 inactive, empty steps, units */
#define C_GRAY pal[2]                /* 3 labels */
#define C_AMB pal[3]                 /* 4 secondary text */
#define C_HI pal[4]                  /* 5 values, curves */

static void palette_set(uint32_t i)
{
    uint32_t k;
    for (k = 0; k < 5u; k++)
        pal[k] = PALETTES[i % NPALETTES].c[k];
}

static inline uint16_t swap16(uint32_t c) { return (uint16_t)(((c >> 8) & 0xFFu) | ((c & 0xFFu) << 8)); }

/* Fast integer RGB565 alpha blend (a15 in 0..15). Zero float, zero 64-bit div. */
static inline uint16_t cv_blend565(uint16_t bg, uint16_t fg, uint32_t a15)
{
    if (a15 == 0u) return bg;
    if (a15 >= 15u) return fg;
    uint32_t inv = 15u - a15;
    uint32_t r = (((bg >> 11) & 31u) * inv + ((fg >> 11) & 31u) * a15 + 7u) / 15u;
    uint32_t g = (((bg >> 5) & 63u) * inv + ((fg >> 5) & 63u) * a15 + 7u) / 15u;
    uint32_t b = ((bg & 31u) * inv + (fg & 31u) * a15 + 7u) / 15u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static inline uint16_t cv_tint565(uint16_t col, uint32_t shade15)
{
    if (shade15 >= 13u) {
        if (shade15 >= 15u) {
            /* Subtle bright rim tint toward white */
            return cv_blend565(col, 0xFFFFu, 4u);
        }
        return col;
    }
    uint32_t r = (((col >> 11) & 31u) * shade15 + 6u) / 13u;
    uint32_t g = (((col >> 5) & 63u) * shade15 + 6u) / 13u;
    uint32_t b = ((col & 31u) * shade15 + 6u) / 13u;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void cv_begin(uint32_t w, uint32_t h, uint16_t bg)
{
    uint32_t i, n;
    if (w * h > CV_MAX)
        h = CV_MAX / w;
    lcd_sync();                     /* the last blit may still read cv_px */
    cv_w = w;
    cv_h = h;
    n = w * h;
    for (i = 0; i < n; i++)
        cv_px[i] = swap16(bg);
}

static void cv_blit(uint32_t x, uint32_t y) { lcd_blit(x, y, cv_w, cv_h, cv_px); }

/* canvas rows r0 .. cv_h-1 only, to screen row y + r0 */
static void cv_blit_from(uint32_t x, uint32_t y, uint32_t r0)
{
    if (r0 < cv_h)
        lcd_blit(x, y + r0, cv_w, cv_h - r0, cv_px + r0 * cv_w);
}

static inline void cv_pset(int32_t x, int32_t y, uint16_t c)
{
    y += cv_oy;
    if ((uint32_t)x < cv_w && (uint32_t)y < cv_h)
        cv_px[(uint32_t)y * cv_w + (uint32_t)x] = swap16(c);
}

static void cv_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    int32_t x1 = x + w, y1 = y + h + cv_oy, i;
    uint16_t sc = swap16(c);
    y += cv_oy;                             /* clipped once, then filled row by row */
    if (x < 0)
        x = 0;
    if (y < 0)
        y = 0;
    if (x1 > (int32_t)cv_w)
        x1 = (int32_t)cv_w;
    if (y1 > (int32_t)cv_h)
        y1 = (int32_t)cv_h;
    for (; y < y1; y++)
        for (i = x; i < x1; i++)
            cv_px[(uint32_t)y * cv_w + (uint32_t)i] = sc;
}

static void cv_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int32_t dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy, guard = 2000;
    while (guard--) {                       /* bounded: a line is never longer than 480 px */
        int32_t e2 = 2 * err;               /* both tests use the same error value */
        cv_pset(x0, y0, c);
        if (x0 == x1 && y0 == y1)
            break;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* glyph index of a character: lower case folds to upper case when the font
 * has none, anything missing (and C1 controls) draws as '?' */
static uint32_t glyph(const felucca_font_t *f, uint32_t ch)
{
    if (ch >= 'a' && ch <= 'z' && f->last < 'a')
        ch -= 32u;
    if (ch < f->first || ch > f->last || (ch >= 127u && ch < 160u))
        ch = '?';
    return ch - f->first;
}

/* text, true alpha-blended onto existing canvas pixels with colour c; returns the end x */
static int32_t cv_text(int32_t x, int32_t y, const felucca_font_t *f, const char *s, uint16_t c)
{
    for (; *s; s++) {
        uint32_t gi = glyph(f, (uint8_t)*s), gx, gy, w, bpr;
        const uint8_t *gd;
        w = f->bw[gi];
        bpr = (w + 1u) / 2u;
        gd = f->data + f->off[gi];
        for (gy = 0; gy < f->h; gy++) {
            int32_t py = y + (int32_t)gy + cv_oy;
            if ((uint32_t)py >= cv_h) continue;
            for (gx = 0; gx < w; gx++) {
                uint32_t v = gd[gy * bpr + gx / 2u];
                v = (gx & 1u) ? (v & 15u) : (v >> 4);
                if (v) {
                    int32_t px = x - f->pad + (int32_t)gx;
                    if ((uint32_t)px < cv_w) {
                        uint32_t idx = (uint32_t)py * cv_w + (uint32_t)px;
                        if (v >= 15u) {
                            cv_px[idx] = swap16(c);
                        } else {
                            uint16_t bg = swap16(cv_px[idx]);
                            cv_px[idx] = swap16(cv_blend565(bg, c, v));
                        }
                    }
                }
            }
        }
        x += f->adv[gi];
    }
    return x;
}

static void cv_rect_outline(int32_t x, int32_t y, int32_t w, int32_t h, uint16_t c)
{
    if (w <= 0 || h <= 0) return;
    cv_rect(x, y, w, 1, c);
    cv_rect(x, y + h - 1, w, 1, c);
    cv_rect(x, y, 1, h, c);
    cv_rect(x + w - 1, y, 1, h, c);
}

static void cv_round_rect(int32_t x, int32_t y, int32_t w, int32_t h, int32_t r, uint16_t c)
{
    if (w <= 0 || h <= 0) return;
    if (r <= 0) {
        cv_rect(x, y, w, h, c);
        return;
    }
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    /* Straight middle block */
    if (h > 2 * r)
        cv_rect(x, y + r, w, h - 2 * r, c);
    /* Rounded top and bottom corner spans (integer circle inequality) */
    for (int32_t dy = 0; dy < r; dy++) {
        int32_t iy = r - dy;
        int32_t inset = r;
        while (inset > 0 && ((r - inset) * (r - inset) + iy * iy) > (r * r))
            inset--;
        int32_t span_x = x + (r - inset);
        int32_t span_w = w - 2 * (r - inset);
        if (span_w > 0) {
            cv_rect(span_x, y + dy, span_w, 1, c);
            cv_rect(span_x, y + h - 1 - dy, span_w, 1, c);
        }
    }
}

static void cv_thick_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint16_t c)
{
    int32_t dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int32_t dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy, guard = 500;
    while (guard--) {
        int32_t e2 = 2 * err;
        cv_pset(x0, y0, c);
        cv_pset(x0 + 1, y0, c);
        cv_pset(x0 - 1, y0, c);
        cv_pset(x0, y0 + 1, c);
        cv_pset(x0, y0 - 1, c);
        if (x0 == x1 && y0 == y1)
            break;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

/* Unified minimal header bar (Y = 0..39): left-aligned title, divider rule.
 * Right side (x = 176..234) is kept clear for the centralized battery icon. */
static void ui_draw_header(const char *title)
{
    cv_begin(240, 40, UI_BG);
    cv_text(10, 8, &FONT_L, title, UI_ACCENT);
    cv_rect(10, 39, 220, 1, UI_RULE);
    cv_blit(0, 0);
    lcd_sync();
}

/* Unified dark card list row (228 x 28 at x = 6, y) with solid cyan focus bar */
static void ui_draw_list_row(int32_t y, const char *label, const char *val,
                             int is_active, uint16_t val_col)
{
    uint16_t card_bg = is_active ? UI_CARD_ACT : UI_CARD;
    uint16_t lbl_col = is_active ? UI_TEXT : UI_TEXT_DIM;
    cv_begin(240, 28, UI_BG);
    cv_round_rect(6, 0, 228, 28, 4, card_bg);
    if (is_active) {
        cv_round_rect(6, 4, 3, 20, 1, UI_ACCENT);
    }
    cv_text(16, 6, &FONT_S, label, lbl_col);
    cv_text(104, 6, &FONT_S, val, val_col);
    cv_blit(0, (uint32_t)y);
}

/* 4-bit paletted 240x240 boot splash rendered in 4 strips of 60 px (0 B extra RAM) */
static void ui_draw_splash(void)
{
    uint32_t strip, sy, x;
    for (strip = 0; strip < 4u; strip++) {
        uint32_t y0 = strip * 60u;
        cv_begin(240u, 60u, UI_BG);
        for (sy = 0; sy < 60u; sy++) {
            const uint8_t *row = UI_SPLASH_PIXELS + (y0 + sy) * 120u;
            uint16_t *dst = cv_px + sy * 240u;
            for (x = 0; x < 120u; x++) {
                uint8_t b = row[x];
                dst[x * 2u] = swap16(UI_SPLASH_PAL[b >> 4]);
                dst[x * 2u + 1u] = swap16(UI_SPLASH_PAL[b & 0x0Fu]);
            }
        }
        cv_blit(0u, y0);
        lcd_sync();
    }
}

static int32_t text_w(const felucca_font_t *f, const char *s)
{
    int32_t w = 0;
    for (; *s; s++)
        w += f->adv[glyph(f, (uint8_t)*s)];
    return w;
}

/* one-shot: text in a box, cleared to black, blitted */
static void draw_text_box(uint32_t x, uint32_t y, uint32_t w, const felucca_font_t *f, const char *s,
                          uint16_t c, int align)
{
    int32_t tw = text_w(f, s), tx = 0;
    cv_begin(w, f->h, C_BLACK);
    if (align == 1)
        tx = ((int32_t)w - tw) / 2;
    else if (align == 2)
        tx = (int32_t)w - tw;
    cv_text(tx, 0, f, s, c);
    cv_blit(x, y);
    lcd_sync();                     /* one-shots (boot, crash, UBOOT, update) finish here */
}
