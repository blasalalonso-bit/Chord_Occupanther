/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther — Modern Dark Hardware Synth RGB565 theme. */
#pragma once

#include <stdint.h>

#ifndef RGB
#define RGB(r, g, b) ((uint16_t)((((r) >> 3) << 11) | (((g) >> 2) << 5) | ((b) >> 3)))
#endif

/* Core surfaces & typography */
#define UI_BG          RGB(10, 13, 18)    /* #0A0D12 deep charcoal */
#define UI_CARD        RGB(21, 26, 35)    /* #151A23 dark surface card */
#define UI_CARD_ACT    RGB(24, 42, 58)    /* #182A3A focused highlight card */
#define UI_RULE        RGB(38, 46, 60)    /* #262E3C subtle divider/border */
#define UI_TEXT        RGB(242, 245, 250) /* primary crisp off-white */
#define UI_TEXT_DIM    RGB(145, 158, 178) /* muted slate secondary label */
#define UI_ACCENT      RGB(56, 224, 248)  /* bright cyan accent */
#define UI_ACCENT_DIM  RGB(34, 154, 182)  /* softer cyan */
#define UI_WARN        RGB(255, 170, 40)  /* amber warning */
#define UI_DANGER      RGB(245, 72, 82)   /* red alert / bypass */
#define UI_OK          RGB(64, 220, 115)  /* green OK / full battery */

/* 4-voice signature colors */
#define UI_VOICE1_COL  RGB(242, 76, 82)   /* V1 Red */
#define UI_VOICE2_COL  RGB(248, 188, 56)  /* V2 Amber */
#define UI_VOICE3_COL  RGB(78, 122, 248)  /* V3 Blue */
#define UI_VOICE4_COL  RGB(178, 92, 246)  /* V4 Purple */

/* Compatibility aliases (re-mapped to unified theme) */
#undef UI_COLOR_BG
#undef UI_COLOR_STATIC
#undef UI_COLOR_CYAN
#undef UI_COLOR_GREEN
#undef UI_COLOR_RED
#define UI_COLOR_BG     UI_BG
#define UI_COLOR_STATIC UI_TEXT
#define UI_COLOR_CYAN   UI_ACCENT
#define UI_COLOR_GREEN  UI_OK
#define UI_COLOR_RED    UI_DANGER
