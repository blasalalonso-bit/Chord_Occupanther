#pragma once
#include "ui_knob_grid.h"
#include "attack_table.h"

/* Discrete text lookup tables */
static const char *const UI_WAV_NAMES[4] = { "Sn", "Tri", "Saw", "Sqr" };
static const char *const UI_FRQ_NAMES[7] = { "80", "160", "320", "640", "1.2", "2.5", "5.1" };
static const char *const UI_HPF_NAMES[4] = { "Flat", "Bass", "100H", "250H" };
static const char *const UI_SUS_NAMES[2] = { "off", "on" };
static const char *const UI_GLIDE_MODE_NAMES[3] = { "OFF", "ALL", "VEL" };
static const char *const UI_LFO_DEST_NAMES[2] = { "VCA", "FX" };
static const char *const UI_LFO_TRIG_NAMES[2] = { "FREE", "RETRIG" };
static const char *const UI_LFO_SHAPE_NAMES[5] = { "Sine", "Tri", "Saw", "Square", "Noise" };

/* ---- Row Strip Renderer for 'All' Type Pages ----
 * screen_cy: center Y coordinate of the row knobs on screen (e.g. 76, 136, 199)
 * label: row label string (e.g. "Lvl", "Pan", "Frq")
 * is_active: 1 if this parameter row is currently selected, 0 otherwise
 * blink_on: current blink phase (1 = visible, 0 = hidden)
 * steps[4]: parameter step value for each voice (0..max_steps)
 * max_steps: range for pointer scaling (e.g. 48, 6, 3, 1)
 * text_vals[4]: discrete string pointers, or NULL to format steps[v] as 2-digit integer */
static void ui_draw_all_row(int32_t screen_cy, const char *label, int is_active, uint32_t blink_on,
                            const int16_t steps[4], int16_t max_steps,
                            const char *const text_vals[4])
{
    char num_buf[4];
    int v;
    int32_t screen_y = screen_cy - 20;

    /* Row strip height is 56 pixels (from -20 to +36 relative to knob center) */
    cv_begin(240, 56, UI_COLOR_BG);

    /* Row Label on left:
     * If active, alternates between UI_COLOR_CYAN and UI_COLOR_BG on blink.
     * If inactive, static White. */
    uint16_t label_col;
    if (is_active) {
        label_col = blink_on ? UI_COLOR_CYAN : UI_COLOR_BG;
    } else {
        label_col = UI_COLOR_STATIC;
    }
    cv_text(10, 12, &FONT_S, label, label_col);

    /* 4 Virtual Knobs and Value Texts for Voices 1..4 */
    for (v = 0; v < 4; v++) {
        int32_t cx = UI_KNOB_CX[v];
        int16_t s = steps[v];

        /* Draw knob: circle fill, 1px white outline, indicator pointer line */
        ui_draw_knob(cx, 20, s, max_steps, (uint8_t)v);

        /* Value string beneath knob */
        const char *val_str;
        if (text_vals && text_vals[v]) {
            val_str = text_vals[v];
        } else {
            ui_fmt_2d(num_buf, s);
            val_str = num_buf;
        }

        /* Center text horizontally under knob center cx */
        int32_t tw = text_w(&FONT_S, val_str);
        int32_t tx = cx - (tw / 2);

        /* Text color: if row is active, blinks with label */
        uint16_t val_col;
        if (is_active) {
            val_col = blink_on ? UI_COLOR_STATIC : UI_COLOR_BG;
        } else {
            val_col = UI_COLOR_STATIC;
        }
        cv_text(tx, 40, &FONT_S, val_str, val_col);
    }

    /* Single DMA blit for the entire row */
    cv_blit(0, screen_y);
}

/* ---- Global Page: DELAY (FX Page 1) ---- */
static void ui_draw_fx_delay_page(uint16_t delay_ms, uint8_t feedback_pct, uint8_t flutter_amt,
                                  uint8_t active_param, uint32_t blink_on,
                                  uint32_t *p_drawn_hash)
{
    /* Compute dirty hash */
    uint32_t hash = (uint32_t)delay_ms | ((uint32_t)feedback_pct << 10) |
                    ((uint32_t)flutter_amt << 17) |
                    ((uint32_t)active_param << 25) | ((uint32_t)blink_on << 28);

    if (p_drawn_hash && *p_drawn_hash == hash)
        return; /* Nothing changed */

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "DELAY", UI_COLOR_CYAN, 0);
    }

    char buf[16];

    /* Parameter 1: Time: 000ms at Y = 64 */
    buf[0] = (char)('0' + (delay_ms / 100u) % 10u);
    buf[1] = (char)('0' + (delay_ms / 10u) % 10u);
    buf[2] = (char)('0' + delay_ms % 10u);
    buf[3] = 'm';
    buf[4] = 's';
    buf[5] = '\0';

    uint16_t col0 = UI_COLOR_CYAN;
    if (active_param == 0 && !blink_on)
        col0 = UI_COLOR_BG;

    cv_begin(220, 20, UI_COLOR_BG);
    cv_text(0, 2, &FONT_S, "Time:", UI_COLOR_STATIC);
    cv_text(68, 2, &FONT_S, buf, col0);
    cv_blit(10, 64);

    /* Parameter 2: Feedback: 00% at Y = 124 */
    buf[0] = (char)('0' + (feedback_pct / 10u) % 10u);
    buf[1] = (char)('0' + feedback_pct % 10u);
    buf[2] = '%';
    buf[3] = '\0';

    uint16_t col1 = UI_COLOR_CYAN;
    if (active_param == 1 && !blink_on)
        col1 = UI_COLOR_BG;

    cv_begin(220, 20, UI_COLOR_BG);
    cv_text(0, 2, &FONT_S, "Feedback:", UI_COLOR_STATIC);
    cv_text(100, 2, &FONT_S, buf, col1);
    cv_blit(10, 124);

    /* Parameter 3: Flutter: 000 at Y = 184 */
    buf[0] = (char)('0' + (flutter_amt / 100u) % 10u);
    buf[1] = (char)('0' + (flutter_amt / 10u) % 10u);
    buf[2] = (char)('0' + flutter_amt % 10u);
    buf[3] = '\0';

    uint16_t col2 = UI_COLOR_CYAN;
    if (active_param == 2 && !blink_on)
        col2 = UI_COLOR_BG;

    cv_begin(220, 20, UI_COLOR_BG);
    cv_text(0, 2, &FONT_S, "Flutter:", UI_COLOR_STATIC);
    cv_text(100, 2, &FONT_S, buf, col2);
    cv_blit(10, 184);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}


/* ---- All Page: FX SEND (FX Page 2) ---- */
static void ui_draw_fx_send_page(const uint8_t lvl[4], const uint8_t pan[4],
                                 uint8_t active_row, uint32_t blink_on,
                                 uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + lvl[i];
        hash = hash * 31u + pan[i];
    }

    if (p_drawn_hash && *p_drawn_hash == hash)
        return;

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "FX SEND", UI_COLOR_CYAN, 0);
    }

    int16_t s_lvl[4], s_pan[4];
    for (i = 0; i < 4; i++) {
        s_lvl[i] = lvl[i];
        s_pan[i] = pan[i];
    }

    /* Row 0: Lvl (cy = 76) */
    ui_draw_all_row(76, "Lvl", active_row == 0, blink_on, s_lvl, 48, NULL);

    /* Row 1: Pan (cy = 136) */
    ui_draw_all_row(136, "Pan", active_row == 1, blink_on, s_pan, 48, NULL);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}

/* ---- All Page: VOICE (EDIT Page 1) ---- */
static void ui_draw_edit_voice_page(const uint8_t lvl[4], const uint8_t pan[4],
                                    uint8_t active_row, uint32_t blink_on,
                                    uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + lvl[i];
        hash = hash * 31u + pan[i];
    }

    if (p_drawn_hash && *p_drawn_hash == hash)
        return;

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "VOICE", UI_COLOR_CYAN, 0);
    }

    int16_t s_lvl[4], s_pan[4];
    for (i = 0; i < 4; i++) {
        s_lvl[i] = lvl[i];
        s_pan[i] = pan[i];
    }

    /* Row 0: Lvl (cy = 76) */
    ui_draw_all_row(76, "Lvl", active_row == 0, blink_on, s_lvl, 48, NULL);

    /* Row 1: Pan (cy = 136) */
    ui_draw_all_row(136, "Pan", active_row == 1, blink_on, s_pan, 48, NULL);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}

/* ---- All Page: FILTER (EDIT Page 2) ---- */
static void ui_draw_edit_filter_page(const uint8_t cutoff[4], const uint8_t hpf[4],
                                     const uint8_t fmod[4],
                                     uint8_t active_row, uint32_t blink_on,
                                     uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + cutoff[i];
        hash = hash * 31u + hpf[i];
        hash = hash * 31u + fmod[i];
    }

    if (p_drawn_hash && *p_drawn_hash == hash)
        return;

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "FILTER", UI_COLOR_CYAN, 0);
    }

    int16_t s_cut[4], s_hpf[4], s_fmod[4];
    const char *hpf_strs[4];
    for (i = 0; i < 4; i++) {
        s_cut[i] = cutoff[i] < 64 ? cutoff[i] : 63;
        s_hpf[i] = hpf[i] < 4 ? hpf[i] : 3;
        hpf_strs[i] = UI_HPF_NAMES[s_hpf[i]];
        s_fmod[i] = fmod[i];
    }

    /* Row 0: Cut (cy = 76, range 0..63) */
    ui_draw_all_row(76, "Cut", active_row == 0, blink_on, s_cut, 63, NULL);

    /* Row 1: HPF (cy = 136, 4 discrete modes: max_steps = 3) */
    ui_draw_all_row(136, "HPF", active_row == 1, blink_on, s_hpf, 3, hpf_strs);

    /* Row 2: Fmod (cy = 199, range 0..48) */
    ui_draw_all_row(199, "Fmod", active_row == 2, blink_on, s_fmod, 48, NULL);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}

/* ---- All Page: OSC (BTN_SEL Menu) ---- */
static void ui_draw_osc_page(const uint8_t wav[4], const uint8_t spw[4], const uint8_t drf[4],
                             uint8_t active_row, uint32_t blink_on,
                             uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + wav[i];
        hash = hash * 31u + spw[i];
        hash = hash * 31u + drf[i];
    }

    if (p_drawn_hash && *p_drawn_hash == hash)
        return;

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "OSC", UI_COLOR_CYAN, 0);
    }

    int16_t s_wav[4], s_spw[4], s_drf[4];
    const char *wav_strs[4];
    for (i = 0; i < 4; i++) {
        /* Show discrete name based on position in 0-48 range (48 steps):
         * 0-11   -> "Sn" (Sine dominant)
         * 12-23  -> "Tri" (Triangle dominant)
         * 24-35  -> "Saw" (Sawtooth dominant)
         * 36-48  -> "Sqr" (Square dominant) */
        uint8_t wave_idx = wav[i];  /* 0-48 */
        int text_idx;
        if (wave_idx <= 11) text_idx = 0;  /* "Sn" */
        else if (wave_idx <= 23) text_idx = 1;  /* "Tri" */
        else if (wave_idx <= 35) text_idx = 2;  /* "Saw" */
        else text_idx = 3;  /* "Sqr" */
        wav_strs[i] = UI_WAV_NAMES[text_idx];
        s_wav[i] = wave_idx;  /* Pass actual 0..48 step to knob graphic */
        s_spw[i] = spw[i];
        s_drf[i] = drf[i];
    }

    /* Row 0: Wav (cy = 76, 48 continuous steps) */
    ui_draw_all_row(76, "Wav", active_row == 0, blink_on, s_wav, 48, wav_strs);

    /* Row 1: S/Pw (cy = 136, range 0..48) */
    ui_draw_all_row(136, "S/Pw", active_row == 1, blink_on, s_spw, 48, NULL);

    /* Row 2: Drf (cy = 199, range 0..48) */
    ui_draw_all_row(199, "Drf", active_row == 2, blink_on, s_drf, 48, NULL);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}

/* ---- All Page: ENVELOPES (BTN_ENV Subpage 0) ---- */
static void ui_draw_env_page(const uint8_t att[4], const uint8_t rel[4], const uint8_t gld[4],
                             uint8_t active_row, uint32_t blink_on,
                             uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + att[i];
        hash = hash * 31u + rel[i];
        hash = hash * 31u + gld[i];
    }

    if (p_drawn_hash && *p_drawn_hash == hash)
        return;

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "ENV", UI_COLOR_CYAN, 0);
    }

    int16_t s_att[4], s_rel[4], s_gld[4];
    const char *gld_strs[4];
    for (i = 0; i < 4; i++) {
        s_att[i] = att[i];
        s_rel[i] = rel[i];
        s_gld[i] = gld[i] <= 2u ? gld[i] : 2;
        gld_strs[i] = UI_GLIDE_MODE_NAMES[s_gld[i]];
    }

    /* Row 0: Att (cy = 76, range 0..48) */
    ui_draw_all_row(76, "Att", active_row == 0, blink_on, s_att, 48, NULL);

    /* Row 1: Rel (cy = 136, range 0..48) */
    ui_draw_all_row(136, "Rel", active_row == 1, blink_on, s_rel, 48, NULL);

    /* Row 2: Glide mode (cy = 199, 3 discrete states: OFF / ALL / VEL) */
    ui_draw_all_row(199, "Glide", active_row == 2, blink_on, s_gld, 2, gld_strs);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}

/* ---- All Page: LFO 1 (BTN_LFO Subpage 0) ---- */
static void ui_draw_lfo1_page(const uint8_t dst[4], const uint8_t lvl[4], const uint8_t pan[4],
                              uint8_t active_row, uint32_t blink_on,
                              uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + dst[i];
        hash = hash * 31u + lvl[i];
        hash = hash * 31u + pan[i];
    }

    if (p_drawn_hash && *p_drawn_hash == hash)
        return;

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "LFO 1", UI_COLOR_CYAN, 0);
    }

    int16_t s_dst[4], s_lvl[4], s_pan[4];
    const char *dst_strs[4];
    for (i = 0; i < 4; i++) {
        s_dst[i] = dst[i] ? 1 : 0;
        dst_strs[i] = UI_LFO_DEST_NAMES[s_dst[i]];
        s_lvl[i] = lvl[i];
        s_pan[i] = pan[i];
    }

    /* Row 0: Dst (cy = 76, 2 discrete states: max_steps = 1) */
    ui_draw_all_row(76, "Dst", active_row == 0, blink_on, s_dst, 1, dst_strs);

    /* Row 1: Lvl (cy = 136, range 0..48) */
    ui_draw_all_row(136, "Lvl", active_row == 1, blink_on, s_lvl, 48, NULL);

    /* Row 2: Pan (cy = 199, range 0..48) */
    ui_draw_all_row(199, "Pan", active_row == 2, blink_on, s_pan, 48, NULL);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}

/* ---- All Page: LFO 2 (BTN_LFO Subpage 1) ---- */
static void ui_draw_lfo2_page(const uint8_t tun[4], const uint8_t pwm[4], const uint8_t cut[4],
                              uint8_t active_row, uint32_t blink_on,
                              uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + tun[i];
        hash = hash * 31u + pwm[i];
        hash = hash * 31u + cut[i];
    }

    if (p_drawn_hash && *p_drawn_hash == hash)
        return;

    int full_redraw = (p_drawn_hash == NULL || *p_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "LFO 2", UI_COLOR_CYAN, 0);
    }

    int16_t s_tun[4], s_pwm[4], s_cut[4];
    for (i = 0; i < 4; i++) {
        s_tun[i] = tun[i];
        s_pwm[i] = pwm[i];
        s_cut[i] = cut[i];
    }

    /* Row 0: Tun (cy = 76, range 0..48) */
    ui_draw_all_row(76, "Tun", active_row == 0, blink_on, s_tun, 48, NULL);

    /* Row 1: PWM (cy = 136, range 0..48) */
    ui_draw_all_row(136, "PWM", active_row == 1, blink_on, s_pwm, 48, NULL);

    /* Row 2: Cut (cy = 199, range 0..48) */
    ui_draw_all_row(199, "Cut", active_row == 2, blink_on, s_cut, 48, NULL);

    if (p_drawn_hash)
        *p_drawn_hash = hash;
}

/* Format Hz with tenths: e.g. 20 -> "2.0 Hz" */
static inline void ui_fmt_hz(char *buf, uint16_t hz10)
{
    uint16_t whole = hz10 / 10u;
    uint16_t frac = hz10 % 10u;
    int pos = 0;
    if (whole >= 10u) {
        buf[pos++] = (char)('0' + (whole / 10u) % 10u);
    }
    buf[pos++] = (char)('0' + (whole % 10u));
    buf[pos++] = '.';
    buf[pos++] = (char)('0' + frac);
    
    buf[pos] = '\0';
}

static const char *const UI_LFO_WAVE_SHORT_NAMES[5] = { "Sin", "Tri", "Saw", "Sqr", "Nos" };

/* ---- PV Page: LFO 1 PV (BTN_LFO Subpage 1) ---- */
void ui_draw_lfo1_pv_page(const uint8_t wave[4], const uint16_t rate_hz10[4], const uint8_t delay_idx[4],
                          uint8_t active_row, uint32_t blink_on, uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + wave[i];
        hash = hash * 31u + rate_hz10[i];
        hash = hash * 31u + delay_idx[i];
    }
    if (p_drawn_hash && *p_drawn_hash == hash) return;

    if (p_drawn_hash == NULL || *p_drawn_hash == ~0u) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "LFO 1 PV", UI_COLOR_CYAN, 0);
    }

    int16_t s_wave[4], s_rate[4], s_delay[4];
    const char *wave_strs[4];
    const char *rate_strs[4];
    char rate_bufs[4][8];
    const char *dly_strs[4];
    char dly_bufs[4][8];

    for (i = 0; i < 4; i++) {
        s_wave[i] = wave[i] < 5 ? wave[i] : 0;
        wave_strs[i] = UI_LFO_WAVE_SHORT_NAMES[s_wave[i]];

        s_rate[i] = rate_hz10[i];
        ui_fmt_hz(rate_bufs[i], rate_hz10[i]);
        rate_strs[i] = rate_bufs[i];

        s_delay[i] = delay_idx[i];
        uint16_t delay_ms = ATTACK_STEP_TABLE[delay_idx[i]];
        if (delay_ms < 1000) {
            dly_bufs[i][0] = (char)('0' + (delay_ms / 100u) % 10u);
            dly_bufs[i][1] = (char)('0' + (delay_ms / 10u) % 10u);
            dly_bufs[i][2] = (char)('0' + delay_ms % 10u);
            dly_bufs[i][3] = '\0';
        } else {
            uint16_t delay_ds = delay_ms / 100;
            dly_bufs[i][0] = (char)('0' + delay_ds / 10u);
            dly_bufs[i][1] = '.';
            dly_bufs[i][2] = (char)('0' + delay_ds % 10u);
            dly_bufs[i][3] = '\0';
        }
        dly_strs[i] = dly_bufs[i];
    }

    ui_draw_all_row(76, "Wav", active_row == 0, blink_on, s_wave, 4, wave_strs);
    ui_draw_all_row(136, "Rat", active_row == 1, blink_on, s_rate, 250, rate_strs);
    ui_draw_all_row(199, "Dly", active_row == 2, blink_on, s_delay, 48, dly_strs);

    if (p_drawn_hash) *p_drawn_hash = hash;
}

/* ---- PV Page: LFO 2 PV (BTN_LFO Subpage 3) ---- */
void ui_draw_lfo2_pv_page(const uint8_t wave[4], const uint16_t rate_hz10[4], const uint8_t delay_idx[4],
                          uint8_t active_row, uint32_t blink_on, uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + wave[i];
        hash = hash * 31u + rate_hz10[i];
        hash = hash * 31u + delay_idx[i];
    }
    if (p_drawn_hash && *p_drawn_hash == hash) return;

    if (p_drawn_hash == NULL || *p_drawn_hash == ~0u) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "LFO 2 PV", UI_COLOR_CYAN, 0);
    }

    int16_t s_wave[4], s_rate[4], s_delay[4];
    const char *wave_strs[4];
    const char *rate_strs[4];
    char rate_bufs[4][8];
    const char *dly_strs[4];
    char dly_bufs[4][8];

    for (i = 0; i < 4; i++) {
        s_wave[i] = wave[i] < 5 ? wave[i] : 0;
        wave_strs[i] = UI_LFO_WAVE_SHORT_NAMES[s_wave[i]];

        s_rate[i] = rate_hz10[i];
        ui_fmt_hz(rate_bufs[i], rate_hz10[i]);
        rate_strs[i] = rate_bufs[i];

        s_delay[i] = delay_idx[i];
        uint16_t delay_ms = ATTACK_STEP_TABLE[delay_idx[i]];
        if (delay_ms < 1000) {
            dly_bufs[i][0] = (char)('0' + (delay_ms / 100u) % 10u);
            dly_bufs[i][1] = (char)('0' + (delay_ms / 10u) % 10u);
            dly_bufs[i][2] = (char)('0' + delay_ms % 10u);
            dly_bufs[i][3] = '\0';
        } else {
            uint16_t delay_ds = delay_ms / 100;
            dly_bufs[i][0] = (char)('0' + delay_ds / 10u);
            dly_bufs[i][1] = '.';
            dly_bufs[i][2] = (char)('0' + delay_ds % 10u);
            dly_bufs[i][3] = '\0';
        }
        dly_strs[i] = dly_bufs[i];
    }

    ui_draw_all_row(76, "Wav", active_row == 0, blink_on, s_wave, 4, wave_strs);
    ui_draw_all_row(136, "Rat", active_row == 1, blink_on, s_rate, 250, rate_strs);
    ui_draw_all_row(199, "Dly", active_row == 2, blink_on, s_delay, 48, dly_strs);

    if (p_drawn_hash) *p_drawn_hash = hash;
}

/* ---- Trigger Page (BTN_LFO Subpage 4) ---- */
void ui_draw_lfo_trigger_page(const uint8_t l1_trig[4], const uint8_t l2_trig[4],
                              uint8_t active_row, uint32_t blink_on, uint32_t *p_drawn_hash)
{
    uint32_t hash = (uint32_t)active_row | (blink_on << 2);
    int i;
    for (i = 0; i < 4; i++) {
        hash = hash * 31u + l1_trig[i];
        hash = hash * 31u + l2_trig[i];
    }
    if (p_drawn_hash && *p_drawn_hash == hash) return;

    if (p_drawn_hash == NULL || *p_drawn_hash == ~0u) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "LFO TRIG", UI_COLOR_CYAN, 0);
    }

    int16_t s_l1t[4], s_l2t[4];
    const char *l1t_strs[4];
    const char *l2t_strs[4];

    for (i = 0; i < 4; i++) {
        s_l1t[i] = l1_trig[i] ? 1 : 0;
        l1t_strs[i] = UI_LFO_TRIG_NAMES[s_l1t[i]];
        s_l2t[i] = l2_trig[i] ? 1 : 0;
        l2t_strs[i] = UI_LFO_TRIG_NAMES[s_l2t[i]];
    }

    ui_draw_all_row(76, "L1T", active_row == 0, blink_on, s_l1t, 1, l1t_strs);
    ui_draw_all_row(136, "L2T", active_row == 1, blink_on, s_l2t, 1, l2t_strs);

    if (p_drawn_hash) *p_drawn_hash = hash;
}
