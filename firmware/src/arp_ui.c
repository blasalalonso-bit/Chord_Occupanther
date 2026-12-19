/* SPDX-License-Identifier: GPL-3.0-only */
#include "arp_ui.h"
#include "ui_framework.h"
#include "ui_knob_grid.h"
#include <stdbool.h>
#include "arpeggiator.h"
#include <stddef.h>

#ifndef C_ACC
#define C_ACC RGB(180, 140, 255)
#endif

/* UI menu state */
#define ARP_MENU_ID 0x01
static bool arp_menu_active = false;
static uint8_t arp_menu_param_sel = 0;   /* 0 = Mode, 1 = Order, 2 = Rate, 3 = Swing, 4 = Tempo */
static uint8_t cur_mode_idx = 4;         /* 0=UP … 4=STRUM … 5=OFF */
static uint8_t cur_rate_idx = ARP_RATE_1_16;
static uint16_t cur_tempo = ARP_INTERNAL_BPM_DEFAULT; /* 30‑300 */
static uint8_t cur_swing_pct = 50;       /* 50‑75 */
static uint8_t cur_order_idx = 0;        /* 0=1-2-3-4, 1=1-3-2-4, 2=1-4-2-3 */
static uint32_t arp_drawn_hash = ~0u;

bool arp_ui_is_active(void) { return arp_menu_active; }

/* Invalidate redraw state to force a full repaint on next frame */
void arp_ui_invalidate(void)
{
    arp_drawn_hash = ~0u;
}

/* Global arpeggiator instance pointer – shared with the audio pipeline */
static arpeggiator_t *g_arp = NULL;
static uint32_t arp_init_ms = 0;

static const char * const mode_names[6] = { "UP", "DOWN", "UP/DOWN", "RANDOM", "STRUM", "OFF" };
static const char * const order_names[ARP_ORDER_COUNT] = { "1-2-3-4", "1-3-2-4", "1-4-2-3" };

static inline arp_mode_t ui_idx_to_mode(uint8_t idx)
{
    static const arp_mode_t map[6] = {
        ARP_UP,
        ARP_DOWN,
        ARP_UP_DOWN,
        ARP_RANDOM,
        ARP_STRUM,
        ARP_OFF
    };
    return (idx < 6) ? map[idx] : ARP_OFF;
}

static inline uint8_t mode_to_ui_idx(arp_mode_t mode)
{
    switch (mode) {
        case ARP_UP:      return 0;
        case ARP_DOWN:    return 1;
        case ARP_UP_DOWN: return 2;
        case ARP_RANDOM:  return 3;
        case ARP_STRUM:   return 4;
        case ARP_OFF:
        default:          return 5;
    }
}

/* Public init – call once from system init */
void arp_ui_init(arpeggiator_t *arp_inst)
{
    g_arp = arp_inst;
    arp_init_ms = fm1_ms;
    if (g_arp) {
        cur_mode_idx = mode_to_ui_idx(g_arp->mode);
        cur_rate_idx = (uint8_t)g_arp->rate;
        cur_tempo = (uint16_t)g_arp->tempo_bpm;
        cur_swing_pct = g_arp->swing_pct;
        cur_order_idx = (g_arp->order < ARP_ORDER_COUNT) ? g_arp->order : 0;
    } else {
        cur_mode_idx = 4; /* STRUM */
        cur_rate_idx = (uint8_t)ARP_RATE_1_16;
        cur_tempo = ARP_INTERNAL_BPM_DEFAULT;
        cur_swing_pct = 50;
        cur_order_idx = 0;
    }
    arp_menu_active = false;
    arp_menu_param_sel = 0;
    arp_drawn_hash = ~0u;
}

/* Reset ARP parameters to default/initial state (Section 4.1 Long Press) */
void arp_ui_reset(void)
{
    cur_mode_idx = 4; /* STRUM */
    cur_rate_idx = (uint8_t)ARP_RATE_1_16;
    cur_tempo = ARP_INTERNAL_BPM_DEFAULT;
    cur_swing_pct = 50;
    cur_order_idx = 0;
    if (g_arp) {
        arp_set_mode(g_arp, ui_idx_to_mode(cur_mode_idx));
        arp_set_rate(g_arp, (arp_rate_t)cur_rate_idx);
        arp_set_tempo(g_arp, cur_tempo);
        arp_set_swing(g_arp, cur_swing_pct);
        arp_set_order(g_arp, (arp_order_t)cur_order_idx);
    }
    arp_drawn_hash = ~0u;
}

/* Close the ARP menu and commit settings */
void arp_ui_close(void)
{
    if (arp_menu_active) {
        if (g_arp) {
            arp_set_mode(g_arp, ui_idx_to_mode(cur_mode_idx));
            arp_set_rate(g_arp, (arp_rate_t)cur_rate_idx);
            arp_set_tempo(g_arp, cur_tempo);
            arp_set_swing(g_arp, cur_swing_pct);
            arp_set_order(g_arp, (arp_order_t)cur_order_idx);
        }
        arp_menu_active = false;
        arp_drawn_hash = ~0u;
    }
}

/* Button – BTN_ARP toggles the menu */
void arp_ui_button_arp(void)
{
    if (arp_menu_active) {
        /* menu is open → commit and close */
        arp_ui_close();
    } else {
        /* menu is closed → open it, highlight Mode first */
        if (g_arp) {
            cur_mode_idx = mode_to_ui_idx(g_arp->mode);
            cur_rate_idx = (uint8_t)g_arp->rate;
            cur_tempo = (uint16_t)g_arp->tempo_bpm;
            cur_swing_pct = g_arp->swing_pct;
            cur_order_idx = (g_arp->order < ARP_ORDER_COUNT) ? g_arp->order : 0;
        }
        arp_menu_param_sel = 0;
        arp_drawn_hash = ~0u;
        arp_menu_active = true;
    }
}

/* Button – BTN_PLAY starts/stops the arpeggiator */
void arp_ui_button_play(void)
{
    if (!g_arp)
        return;
    if (g_arp->mode == ARP_OFF) {
        arp_mode_t m = ui_idx_to_mode(cur_mode_idx);
        if (m == ARP_OFF) {
            cur_mode_idx = 4; /* STRUM */
            m = ARP_STRUM;
        }
        arp_set_mode(g_arp, m);
        arp_set_rate(g_arp, (arp_rate_t)cur_rate_idx);
        arp_set_tempo(g_arp, cur_tempo);
        arp_set_swing(g_arp, cur_swing_pct);
        arp_set_order(g_arp, (arp_order_t)cur_order_idx);
    } else {
        arp_set_mode(g_arp, ARP_OFF);
    }
}

/* Draw the ARP menu according to "Global" type UI rendering guidelines */
static void arp_ui_draw(void)
{
    const uint32_t blink_on = (fm1_ms / 400u) & 1u;

    /* Compute dirty hash */
    uint32_t hash = (uint32_t)(cur_mode_idx & 7u) |
                    ((uint32_t)(cur_rate_idx & 15u) << 3) |
                    ((uint32_t)cur_tempo << 7) |
                    ((uint32_t)cur_swing_pct << 16) |
                    ((uint32_t)(cur_order_idx & 3u) << 23) |
                    ((uint32_t)(arp_menu_param_sel & 7u) << 25) |
                    ((uint32_t)blink_on << 28);

    if (arp_drawn_hash == hash)
        return;

    int full_redraw = (arp_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "ARPEGGIATOR", UI_COLOR_CYAN, 0);
    }

    /* ---- Parameter 0: Mode: at Y = 52 ---- */
    {
        uint16_t col0 = (arp_menu_param_sel == 0 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Mode:", UI_COLOR_STATIC);
        cv_text(80, 2, &FONT_S, mode_names[cur_mode_idx < 6 ? cur_mode_idx : 0], col0);
        cv_blit(10, 52);
    }

    /* ---- Parameter 1: Order: at Y = 86 ---- */
    {
        uint16_t col1 = (arp_menu_param_sel == 1 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Order:", UI_COLOR_STATIC);
        cv_text(80, 2, &FONT_S, order_names[cur_order_idx < ARP_ORDER_COUNT ? cur_order_idx : 0], col1);
        cv_blit(10, 86);
    }

    /* ---- Parameter 2: Rate: at Y = 120 ---- */
    {
        uint16_t col2 = (arp_menu_param_sel == 2 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Rate:", UI_COLOR_STATIC);
        cv_text(80, 2, &FONT_S, ARP_RATE_TABLE[cur_rate_idx < ARP_RATE_COUNT ? cur_rate_idx : 0].name, col2);
        cv_blit(10, 120);
    }

    /* ---- Parameter 3: Swing: at Y = 154 ---- */
    {
        uint16_t col3 = (arp_menu_param_sel == 3 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
        char swing_str[16];
        unsigned int s_val = (unsigned int)cur_swing_pct;
        int spos = 0;
        if (s_val >= 100u) {
            swing_str[spos++] = (char)('0' + (s_val / 100u) % 10u);
        }
        swing_str[spos++] = (char)('0' + (s_val / 10u) % 10u);
        swing_str[spos++] = (char)('0' + s_val % 10u);
        swing_str[spos++] = '%';
        swing_str[spos] = '\0';

        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Swing:", UI_COLOR_STATIC);
        cv_text(80, 2, &FONT_S, swing_str, col3);
        cv_blit(10, 154);
    }

    /* ---- Parameter 4: Tempo: at Y = 188 ---- */
    {
        uint16_t col4 = (arp_menu_param_sel == 4 && !blink_on) ? UI_COLOR_BG : UI_COLOR_CYAN;
        char tempo_str[16];
        unsigned int t_val = (unsigned int)cur_tempo;
        int pos = 0;
        if (t_val >= 100u) {
            tempo_str[pos++] = (char)('0' + (t_val / 100u) % 10u);
        }
        tempo_str[pos++] = (char)('0' + (t_val / 10u) % 10u);
        tempo_str[pos++] = (char)('0' + t_val % 10u);
        tempo_str[pos++] = ' ';
        tempo_str[pos++] = 'B';
        tempo_str[pos++] = 'P';
        tempo_str[pos++] = 'M';
        tempo_str[pos] = '\0';

        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Tempo:", UI_COLOR_STATIC);
        cv_text(80, 2, &FONT_S, tempo_str, col4);
        cv_blit(10, 188);
    }

    arp_drawn_hash = hash;
}

/* Encoder handling when the ARP menu is active */
void arp_ui_handle_encoders(void)
{
    /* SELECT – jump between the parameters */
    int e = fm1_enc_take(ENC_SELECT);
    if (e) {
        int32_t sel = (int32_t)arp_menu_param_sel + e;
        sel %= 5;
        if (sel < 0) sel += 5;
        arp_menu_param_sel = (uint8_t)sel;
    }

    /* ALGORITHM – change the selected parameter */
    e = fm1_enc_take(ENC_ALGORITHM);
    if (e) {
        if (arp_menu_param_sel == 0) {          /* Mode */
            int32_t new_idx = (int32_t)cur_mode_idx + e;
            new_idx %= 6;
            if (new_idx < 0) new_idx += 6;
            cur_mode_idx = (uint8_t)new_idx;
            if (g_arp)
                arp_set_mode(g_arp, ui_idx_to_mode(cur_mode_idx));
        } else if (arp_menu_param_sel == 1) {   /* Order */
            int32_t new_o = (int32_t)cur_order_idx + e;
            new_o %= (int32_t)ARP_ORDER_COUNT;
            if (new_o < 0) new_o += (int32_t)ARP_ORDER_COUNT;
            cur_order_idx = (uint8_t)new_o;
            if (g_arp)
                arp_set_order(g_arp, (arp_order_t)cur_order_idx);
        } else if (arp_menu_param_sel == 2) {   /* Rate */
            int32_t new_r = (int32_t)cur_rate_idx + e;
            new_r %= (int32_t)ARP_RATE_COUNT;
            if (new_r < 0) new_r += ARP_RATE_COUNT;
            cur_rate_idx = (uint8_t)new_r;
            if (g_arp)
                arp_set_rate(g_arp, (arp_rate_t)cur_rate_idx);
        } else if (arp_menu_param_sel == 3) {   /* Swing */
            int16_t new_s = (int16_t)cur_swing_pct + e;
            if (new_s < 50) new_s = 50;
            if (new_s > 75) new_s = 75;
            cur_swing_pct = (uint8_t)new_s;
            if (g_arp)
                arp_set_swing(g_arp, cur_swing_pct);
        } else if (arp_menu_param_sel == 4) {   /* Tempo */
            int16_t new_t = (int16_t)cur_tempo + e;
            if (new_t < 30) new_t = 30;
            if (new_t > 300) new_t = 300;
            cur_tempo = (uint16_t)new_t;
            if (g_arp)
                arp_set_tempo(g_arp, cur_tempo);
        }
    }
}

/* Public "run" function – draws menu & processes encoders each frame */
void arp_ui_run(void)
{
    if (arp_menu_active) {
        arp_ui_draw();
        arp_ui_handle_encoders();
    }
}