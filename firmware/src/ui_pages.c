/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther — UI screen renderers, preset hooks, resets, and encoder handlers. */

/* ---- Color-by-Voice RGB565 macros (unified ui_theme.h palette) ---- */
#undef C_ACC
#define C_ACC UI_ACCENT
#define C_KEY UI_TEXT
#define C_OFF UI_RULE
#define C_VOICE1 UI_VOICE1_COL
#define C_VOICE2 UI_VOICE2_COL
#define C_VOICE3 UI_VOICE3_COL
#define C_VOICE4 UI_VOICE4_COL
#define C_SYSTEM UI_TEXT_DIM
#define KEY0 53u                                /* key 0 = F3 */
static char current_patch_name[16] = "INIT PATCH";
static const uint16_t VOICE_COLOUR[CHORD_VOICE_COUNT] = {
    C_VOICE1, C_VOICE2, C_VOICE3, C_VOICE4
};


static int black(uint32_t note) { return (0x54Au >> (note % 12u)) & 1u; }

static void draw_keys_at(uint32_t lit, uint32_t y,
                         const int8_t assignments[CHORD_VOICE_COUNT])
{
    uint32_t k, w = 0;
    cv_begin(240, 64, UI_BG);
    cv_round_rect(4, 0, 232, 64, 5, UI_CARD);
    for (k = 0; k < 27u; k++)                   /* 16 white keys of 14 px from x = 8 */
        if (!black(KEY0 + k)) {
            cv_rect(8 + (int32_t)w * 14, 4, 13, 56, lit >> k & 1u ? C_ACC : C_KEY);
            w++;
        }
    for (k = 0, w = 0; k < 27u; k++)            /* the black ones on the line between two white */
        if (black(KEY0 + k))
            cv_rect(8 + (int32_t)w * 14 - 5, 4, 9, 34, lit >> k & 1u ? C_ACC : UI_BG);
        else
            w++;
    if (assignments) {
        for (k = 0, w = 0; k < 27u; k++) {
            uint32_t x, width = 13u, voice, count = 0, index = 0;
            if (black(KEY0 + k))
                continue;
            x = 8u + w * 14u;
            w++;
            for (voice = 0; voice < CHORD_VOICE_COUNT; voice++)
                if (assignments[voice] == (int8_t)(KEY0 + k))
                    count++;
            for (voice = 0; count && voice < CHORD_VOICE_COUNT; voice++)
                if (assignments[voice] == (int8_t)(KEY0 + k)) {
                    uint32_t x0 = x + width * index / count;
                    uint32_t x1 = x + width * (index + 1u) / count;
                    cv_rect((int32_t)x0, 4, (int32_t)(x1 - x0), 56,
                            VOICE_COLOUR[voice]);
                    index++;
                }
        }
        for (k = 0, w = 0; k < 27u; k++) {
            uint32_t x, width = 9u, voice, count = 0, index = 0;
            if (black(KEY0 + k)) {
                x = 8u + w * 14u - 5u;
            } else {
                w++;
                continue;
            }
            for (voice = 0; voice < CHORD_VOICE_COUNT; voice++)
                if (assignments[voice] == (int8_t)(KEY0 + k))
                    count++;
            for (voice = 0; count && voice < CHORD_VOICE_COUNT; voice++)
                if (assignments[voice] == (int8_t)(KEY0 + k)) {
                    uint32_t x0 = x + width * index / count;
                    uint32_t x1 = x + width * (index + 1u) / count;
                    cv_rect((int32_t)x0, 4, (int32_t)(x1 - x0), 34,
                            VOICE_COLOUR[voice]);
                    index++;
                }
        }
    }
    cv_blit(0, (int32_t)y);
}

static int32_t batt_avg = -1;
static uint32_t last_batt_pct = 999u;
static uint32_t batt_last_ms = 0u;

/* Battery ADC full-scale reference (PB1 divider). */
#define BATT_ADC_FULL 624u
#define BATT_ADC_EMPTY 0u

static void draw_battery_indicator(void)
{
    uint32_t pct_changed = 0u;

    /* Sample once per 1000 ms (or immediately on first draw) */
    if (batt_avg < 0 || (fm1_ms - batt_last_ms >= 1000u)) {
        batt_last_ms = fm1_ms;
        int32_t raw = fm1_adc_read(FM1_ADC_BATT);
        if (raw >= 0) {
            if (batt_avg < 0) {
                batt_avg = raw * 16;
            } else {
                batt_avg += (raw * 16 - batt_avg) / 8; /* slow smoothing */
            }
        }
        uint32_t smooth_raw = (batt_avg >= 0) ? (uint32_t)(batt_avg / 16) : BATT_ADC_FULL;
        uint32_t pct;
        if (smooth_raw >= BATT_ADC_FULL) {
            pct = 100u;
        } else if (smooth_raw <= BATT_ADC_EMPTY) {
            pct = 0u;
        } else {
            pct = ((smooth_raw - BATT_ADC_EMPTY) * 100u) /
                  (BATT_ADC_FULL - BATT_ADC_EMPTY);
        }

        /* +-2% hysteresis (always accept first sample or exact 0/100 endpoints) */
        int32_t diff = (int32_t)pct - (int32_t)last_batt_pct;
        if (diff < 0) diff = -diff;
        if (last_batt_pct > 100u ||
            pct == 0u || pct == 100u ||
            diff >= 2) {
            if (pct != last_batt_pct) {
                last_batt_pct = pct;
                pct_changed = 1u;
            }
        }
    }

    /* Only blit the small 58x16 header box when pct changes or after a screen switch */
    if (!pct_changed && !batt_dirty)
        return;

    uint32_t disp_pct = (last_batt_pct <= 100u) ? last_batt_pct : 100u;
    uint16_t color = UI_OK;            /* Green >75% */
    if (disp_pct <= 25u) {
        color = UI_DANGER;             /* Red <=25% */
    } else if (disp_pct <= 50u) {
        color = UI_WARN;               /* Amber >25% <=50% */
    } else if (disp_pct <= 75u) {
        color = RGB(240, 220, 60);     /* Yellow >50% <=75% */
    }

    char bat_str[8];
    int pos = 0;
    if (disp_pct >= 100u) {
        bat_str[pos++] = '1'; bat_str[pos++] = '0'; bat_str[pos++] = '0';
    } else if (disp_pct >= 10u) {
        bat_str[pos++] = (char)('0' + (disp_pct / 10u) % 10u);
        bat_str[pos++] = (char)('0' + (disp_pct % 10u));
        bat_str[pos++] = '%';
    } else {
        bat_str[pos++] = (char)('0' + (disp_pct % 10u));
        bat_str[pos++] = '%';
    }
    bat_str[pos] = '\0';

    cv_begin(58, 16, UI_BG);
    /* Compact graphical battery icon (19x10 body + 2x4 terminal nub) */
    cv_rect_outline(0, 3, 19, 10, UI_TEXT_DIM);
    cv_rect(19, 6, 2, 4, UI_TEXT_DIM);
    uint32_t fill_w = (disp_pct * 15u + 50u) / 100u;
    if (fill_w > 15u) fill_w = 15u;
    if (fill_w > 0u) cv_rect(2, 5, (int32_t)fill_w, 6, color);
    cv_text(24, 1, &FONT_XS, bat_str, UI_TEXT_DIM);
    cv_blit(176, 14);
    batt_dirty = 0u;
}

static void draw_home(uint32_t lit)
{
    char incoming[5], chord[24], voice_note[5];
    int8_t notes[CHORD_VOICE_COUNT];
    uint32_t v;
    uint32_t input_note = last_note < 128u ? last_note : mapper_input_note;

    lcd_fill(0, 0, 240, 240, UI_BG);
    batt_dirty = 1u;
    subpage_overlay_drawn = ~0u;

    midi_note_name(input_note, incoming);
    chord_mapper_get(&chord_mapper, input_note, notes);
    chord_name(notes, chord);

    /* Top bar: incoming note + chord symbol (leaves x=176..234 clear for battery) */
    cv_begin(240, 40, UI_BG);
    cv_text(10, 8, &FONT_L, incoming, (last_note == 255u) ? UI_ACCENT : UI_TEXT);
    cv_text(64, 13, &FONT_S, chord, UI_TEXT_DIM);
    cv_rect(10, 39, 220, 1, UI_RULE);
    cv_blit(0, 0);

    /* 4 voice note tiles with voice-colored top bars (Y = 50..94) */
    cv_begin(240, 46, UI_BG);
    for (v = 0; v < CHORD_VOICE_COUNT; v++) {
        int32_t tx = 8 + (int32_t)v * 58;
        cv_round_rect(tx, 0, 52, 44, 5, UI_CARD);
        cv_round_rect(tx, 0, 52, 4, 2, VOICE_COLOUR[v]);
        midi_note_name(notes[v] < 0 ? 128u : (uint8_t)notes[v], voice_note);
        int32_t nw = text_w(&FONT_L, voice_note);
        cv_text(tx + (52 - nw) / 2, 12, &FONT_L, voice_note, VOICE_COLOUR[v]);
    }
    cv_blit(0, 50);

    /* Framed 27-key mini-piano (Y = 108..172) */
    draw_keys_at(lit, 108u, notes);

    /* Bottom patch name pill (Y = 188..220) */
    {
        char name_disp[18];
        uint32_t n = 0;
        while (n < 15u && current_patch_name[n]) {
            name_disp[n] = current_patch_name[n];
            n++;
        }
        while (n > 0u && name_disp[n - 1u] == ' ')
            n--;
        bool mod = patch_is_modified();
        if (mod && n < 16u) {
            name_disp[n++] = '*';
        }
        name_disp[n] = '\0';
        cv_begin(240, 34, UI_BG);
        cv_round_rect(10, 0, 220, 32, 6, UI_CARD);
        cv_rect_outline(10, 0, 220, 32, mod ? UI_ACCENT_DIM : UI_RULE);
        int32_t pw = text_w(&FONT_S, name_disp);
        cv_text(10 + (220 - pw) / 2, 8, &FONT_S, name_disp, mod ? UI_ACCENT : UI_TEXT);
        cv_blit(0, 188);
    }
}

static void draw_edit_screen(uint32_t blink_on)
{
    if (edit_drawn == ~0u) batt_dirty = 1u;
    if (ui_edit_subpage == 0) {
        ui_draw_edit_voice_page(edit_lvl, edit_pan, edit_voice_row, blink_on, &edit_drawn);
    } else {
        ui_draw_edit_filter_page(edit_cutoff, edit_hpf, edit_env_mod, edit_filter_row, blink_on, &edit_drawn);
    }
}

static void draw_env_screen(uint32_t blink_on)
{
    uint8_t att[4], rel[4], gld[4];
    uint32_t i;
    if (env_drawn == ~0u) batt_dirty = 1u;
    for (i = 0; i < 4u; i++) {
        att[i] = voice[i].env.attack_idx;
        rel[i] = voice[i].env.release_idx;
        gld[i] = edit_glide[i];
    }
    ui_draw_env_page(att, rel, gld, env_row, blink_on, &env_drawn);
}

/* ---- UI Placeholders for unimplemented menus ---- */
static void draw_placeholder_screen(const char *title)
{
    lcd_fill(0, 0, 240, 240, UI_BG);
    ui_draw_header(title);
    batt_dirty = 1u;
    draw_text_box(0, 118, 240, &FONT_S, "Under Construction", UI_TEXT_DIM, 1);
}

static void draw_lfo_screen(uint32_t blink_on)
{
    if (lfo_drawn == ~0u) batt_dirty = 1u;
    if (ui_lfo_subpage == 0) {
        ui_draw_lfo1_page(lfo1_dst, lfo1_lvl, lfo1_pan, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 1) {
        ui_draw_lfo1_pv_page(lfo1_pv_wave, lfo1_pv_rate, lfo1_pv_delay, lfo1_pv_trig, lfo1_pv_div, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 2) {
        ui_draw_lfo2_page(lfo2_tun, lfo2_pwm, lfo2_cut, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 3) {
        ui_draw_lfo2_pv_page(lfo2_pv_wave, lfo2_pv_rate, lfo2_pv_delay, lfo2_pv_trig, lfo2_pv_div, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 4) {
        ui_draw_lfo_trigger_page(lfo1_pv_trig, lfo2_pv_trig, lfo_row, blink_on, &lfo_drawn);
    }
}


static inline void fmt_pct_str(char out[8], int8_t pct)
{
    int pos = 0;
    if (pct < 0) {
        out[pos++] = '-';
        pct = (int8_t)(-pct);
    } else {
        out[pos++] = '+';
    }
    if (pct >= 100) {
        out[pos++] = '1';
        out[pos++] = '0';
        out[pos++] = '0';
    } else {
        if (pct >= 10)
            out[pos++] = (char)('0' + pct / 10);
        out[pos++] = (char)('0' + pct % 10);
    }
    out[pos++] = '%';
    out[pos] = '\0';
}

static void draw_glo_macro_page(uint8_t m_idx, uint32_t blink_on)
{
    (void)blink_on;
    macro_slot_t *mslot = &macro_sys.slots[m_idx];

    uint32_t hash = 0xAA000000u | ((uint32_t)ui_glo_subpage << 20) |
                    ((uint32_t)(glo_macro_sel & 7u) << 16) |
                    ((uint32_t)(mslot->cc_source & 127u) << 8);
    uint32_t li;
    for (li = 0; li < 4u; li++) {
        uint32_t actual_idx = (glo_macro_sel > 0 ? (glo_macro_sel - 1) * 4u : 0) + li;
        if (actual_idx < MACRO_LINKS_PER_SLOT) {
            hash ^= ((uint32_t)mslot->links[actual_idx].dest_id << (li * 4));
            hash ^= ((uint32_t)(mslot->links[actual_idx].depth_pct + 100) << (li * 5));
        }
    }

    if (glo_drawn_hash == hash)
        return;

    int full_redraw = (glo_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_BG);
        ui_draw_header((m_idx == 0) ? "MACRO 1" : "MACRO 2");
        batt_dirty = 1u;
    }

    /* 1. Source CC Row at Y = 48 */
    {
        char cc_buf[16];
        int pos = 0;
        cc_buf[pos++] = 'C'; cc_buf[pos++] = 'C'; cc_buf[pos++] = '#';
        uint8_t cc = mslot->cc_source;
        if (cc >= 100) cc_buf[pos++] = (char)('0' + cc / 100);
        if (cc >= 10) cc_buf[pos++] = (char)('0' + (cc / 10) % 10);
        cc_buf[pos++] = (char)('0' + cc % 10);
        if (cc == 1) { cc_buf[pos++] = ' '; cc_buf[pos++] = '('; cc_buf[pos++] = 'M'; cc_buf[pos++] = 'W'; cc_buf[pos++] = ')'; }
        else if (cc == 11) { cc_buf[pos++] = ' '; cc_buf[pos++] = '('; cc_buf[pos++] = 'E'; cc_buf[pos++] = 'x'; cc_buf[pos++] = 'p'; cc_buf[pos++] = ')'; }
        cc_buf[pos] = '\0';
        ui_draw_list_row(48, "Src CC", cc_buf, glo_macro_sel == 0,
                         (glo_macro_sel == 0) ? UI_ACCENT : UI_TEXT);
    }

    /* 2. Group header / page label at Y = 80 */
    {
        uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
        char grp_hdr[24];
        grp_hdr[0] = 'L'; grp_hdr[1] = 'i'; grp_hdr[2] = 'n'; grp_hdr[3] = 'k';
        grp_hdr[4] = 's'; grp_hdr[5] = ' ';
        grp_hdr[6] = (char)('1' + cur_grp * 4);
        grp_hdr[7] = '-';
        grp_hdr[8] = (char)('4' + cur_grp * 4);
        grp_hdr[9] = ' '; grp_hdr[10] = '/'; grp_hdr[11] = '1'; grp_hdr[12] = '2';
        grp_hdr[13] = '\0';
        cv_begin(240, 20, UI_BG);
        cv_text(12, 2, &FONT_XS, grp_hdr, (glo_macro_sel > 0) ? UI_ACCENT : UI_TEXT_DIM);
        cv_blit(0, 80);
    }

    /* 3. Four link destination slots at Y = 102, 134, 166, 198 */
    {
        uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
        uint32_t s;
        char pct_buf[8];
        for (s = 0; s < 4u; s++) {
            uint32_t link_idx = cur_grp * 4u + s;
            macro_link_t *lnk = &mslot->links[link_idx];
            uint32_t y = 102u + s * 32u;

            cv_begin(240, 28, UI_BG);
            cv_round_rect(6, 0, 228, 28, 4, (glo_macro_sel > 0) ? UI_CARD_ACT : UI_CARD);
            if (glo_macro_sel > 0) cv_round_rect(6, 4, 3, 20, 1, UI_ACCENT);
            char slot_idx_str[4];
            slot_idx_str[0] = (char)('1' + s);
            slot_idx_str[1] = ':';
            slot_idx_str[2] = '\0';
            cv_text(14, 6, &FONT_S, slot_idx_str, UI_TEXT_DIM);

            if (lnk->dest_id != MACRO_DEST_NONE) {
                const char *dname = MACRO_DEST_INFO[lnk->dest_id].name;
                cv_text(34, 6, &FONT_S, dname, UI_TEXT);
                fmt_pct_str(pct_buf, lnk->depth_pct);
                int32_t vw = text_w(&FONT_S, pct_buf);
                cv_text(224 - vw, 6, &FONT_S, pct_buf, UI_ACCENT);
            } else {
                cv_text(34, 6, &FONT_S, "---", UI_TEXT_DIM);
                int32_t vw = text_w(&FONT_S, "OFF");
                cv_text(224 - vw, 6, &FONT_S, "OFF", UI_TEXT_DIM);
            }
            cv_blit(0, y);
        }
    }

    glo_drawn_hash = hash;
}


static void fmt_semitone_str(char buf[8], int8_t st)
{
    int pos = 0;
    if (st > 0) {
        buf[pos++] = '+';
        if (st >= 10) buf[pos++] = (char)('0' + st / 10);
        buf[pos++] = (char)('0' + st % 10);
    } else if (st < 0) {
        buf[pos++] = '-';
        int8_t n = -st;
        if (n >= 10) buf[pos++] = (char)('0' + n / 10);
        buf[pos++] = (char)('0' + n % 10);
    } else {
        buf[pos++] = '0';
    }
    buf[pos++] = ' ';
    buf[pos++] = 's';
    buf[pos++] = 't';
    buf[pos] = 0;
}

/* Pitch-bend cents curve: fine steps near zero, coarser towards ±100 cents.
 * 33 entries from -100 to +100 cents. */
static const int8_t bend_cents_curve[33] = {
    -100, -90, -80, -70, -60, -50, -40, -30, -20, -15, -10, -5, -4, -3, -2, -1,
    0,
    1, 2, 3, 4, 5, 10, 15, 20, 30, 40, 50, 60, 70, 80, 90, 100
};

static int8_t bend_cents_step(int8_t cur, int8_t e)
{
    int8_t best = 0;
    int16_t best_dist = 32767;
    uint8_t i;
    for (i = 0; i < (uint8_t)(sizeof(bend_cents_curve) / sizeof(bend_cents_curve[0])); i++) {
        int16_t d = (int16_t)cur - (int16_t)bend_cents_curve[i];
        if (d < 0) d = (int16_t)(-d);
        if (d < best_dist) {
            best_dist = d;
            best = (int8_t)i;
        }
    }
    int idx = (int)best + (int)e;
    if (idx < 0) idx = 0;
    if (idx >= (int)(sizeof(bend_cents_curve) / sizeof(bend_cents_curve[0])))
        idx = (int)(sizeof(bend_cents_curve) / sizeof(bend_cents_curve[0])) - 1;
    return bend_cents_curve[(uint8_t)idx];
}

static void fmt_cents_str(char buf[8], int8_t ct)
{
    int pos = 0;
    if (ct > 0) {
        buf[pos++] = '+';
        if (ct >= 100) buf[pos++] = (char)('0' + ct / 100);
        if (ct >= 10) buf[pos++] = (char)('0' + (ct / 10) % 10);
        buf[pos++] = (char)('0' + ct % 10);
    } else if (ct < 0) {
        buf[pos++] = '-';
        int8_t n = (int8_t)(-ct);
        if (n >= 100) buf[pos++] = (char)('0' + n / 100);
        if (n >= 10) buf[pos++] = (char)('0' + (n / 10) % 10);
        buf[pos++] = (char)('0' + n % 10);
    } else {
        buf[pos++] = '0';
    }
    buf[pos++] = ' ';
    buf[pos++] = 'c';
    buf[pos++] = 't';
    buf[pos] = 0;
}

static void draw_bend_page(uint32_t blink_on)
{
    (void)blink_on;
    uint32_t hash = 0xBB000000u | ((uint32_t)ui_glo_subpage << 20) |
                    ((uint32_t)(set.bend_mode & 1u) << 16);
    if (set.bend_mode == 0u) {
        hash = hash * 31u + (uint32_t)(set.bend_depths[0] + 100);
        hash = hash * 31u + (uint32_t)(set.bend_depths[1] + 100);
        hash = hash * 31u + (uint32_t)(set.bend_depths[2] + 100);
        hash = hash * 31u + (uint32_t)(set.bend_depths[3] + 100);
    } else {
        hash = hash * 31u + (uint32_t)(set.bend_cents[0] + 100);
        hash = hash * 31u + (uint32_t)(set.bend_cents[1] + 100);
        hash = hash * 31u + (uint32_t)(set.bend_cents[2] + 100);
        hash = hash * 31u + (uint32_t)(set.bend_cents[3] + 100);
    }

    const char *bend_names[4] = {
        "V1 Pitch", "V2 Pitch", "V3 Pitch", "V4 Pitch"
    };

    if (glo_drawn_hash == hash)
        return;

    int full_redraw = (glo_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_BG);
        ui_draw_header("BEND");
        batt_dirty = 1u;
    }

    /* Mode row at Y = 48 */
    ui_draw_list_row(48, "Mode", (set.bend_mode == 0u) ? "semitones" : "cents", 1, UI_ACCENT);

    /* Four voice pitch-bend rows at Y = 88, 122, 156, 190 */
    {
        char st_buf[8];
        for (uint32_t s = 0; s < 4u; s++) {
            uint32_t y = 88u + s * 34u;
            cv_begin(240, 28, UI_BG);
            cv_round_rect(6, 0, 228, 28, 4, UI_CARD);
            cv_round_rect(6, 4, 3, 20, 1, VOICE_COLOUR[s]);
            cv_text(16, 6, &FONT_S, bend_names[s], UI_TEXT);
            if (set.bend_mode == 0u) {
                fmt_semitone_str(st_buf, set.bend_depths[s]);
            } else {
                fmt_cents_str(st_buf, set.bend_cents[s]);
            }
            int32_t vw = text_w(&FONT_S, st_buf);
            cv_text(224 - vw, 6, &FONT_S, st_buf, UI_ACCENT);
            cv_blit(0, y);
        }
    }

    glo_drawn_hash = hash;
}

static void draw_aftch_page(uint32_t blink_on)
{
    (void)blink_on;
    uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
    if (cur_grp > 4) cur_grp = 4;

    uint32_t hash = 0xBC000000u | ((uint32_t)ui_glo_subpage << 20) |
                    ((uint32_t)(glo_macro_sel & 7u) << 16);
    for (uint32_t li = 0; li < 4u; li++) {
        uint32_t idx = cur_grp * 4u + li;
        if (idx < 20u) hash ^= ((uint32_t)(set.aft_depths[idx] + 100) << (li * 5));
    }

    if (glo_drawn_hash == hash)
        return;

    int full_redraw = (glo_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_BG);
        ui_draw_header("AFTCH");
        batt_dirty = 1u;
    }

    /* Group header at Y = 50 */
    {
        char grp_hdr[24];
        grp_hdr[0] = 'L'; grp_hdr[1] = 'i'; grp_hdr[2] = 'n'; grp_hdr[3] = 'k';
        grp_hdr[4] = 's'; grp_hdr[5] = ' ';
        int start_link = cur_grp * 4 + 1;
        int end_link = start_link + 3;
        int pos = 6;
        if (start_link >= 10) grp_hdr[pos++] = (char)('0' + start_link / 10);
        grp_hdr[pos++] = (char)('0' + start_link % 10);
        grp_hdr[pos++] = '-';
        if (end_link >= 10) grp_hdr[pos++] = (char)('0' + end_link / 10);
        grp_hdr[pos++] = (char)('0' + end_link % 10);
        grp_hdr[pos++] = ' '; grp_hdr[pos++] = '/'; grp_hdr[pos++] = ' ';
        grp_hdr[pos++] = '2'; grp_hdr[pos++] = '0';
        grp_hdr[pos] = 0;
        cv_begin(240, 22, UI_BG);
        cv_text(12, 3, &FONT_XS, grp_hdr, (glo_macro_sel > 0) ? UI_ACCENT : UI_TEXT_DIM);
        cv_blit(0, 50);
    }

    /* Four link destination slots at Y = 78, 112, 146, 180 */
    {
        const char *aft_names[20] = {
            "Wav 1", "Wav 2", "Wav 3", "Wav 4",
            "S/Pw1", "S/Pw2", "S/Pw3", "S/Pw4",
            "Drft1", "Drft2", "Drft3", "Drft4",
            "Cutt1", "Cutt2", "Cutt3", "Cutt4",
            "LFO1 r", "LFO2 r", "---", "---"
        };
        char pct_buf[8];
        for (uint32_t s = 0; s < 4u; s++) {
            uint32_t link_idx = cur_grp * 4u + s;
            uint32_t y = 78u + s * 34u;

            cv_begin(240, 28, UI_BG);
            cv_round_rect(6, 0, 228, 28, 4, (glo_macro_sel > 0) ? UI_CARD_ACT : UI_CARD);
            if (glo_macro_sel > 0) cv_round_rect(6, 4, 3, 20, 1, UI_ACCENT);
            char slot_idx_str[4];
            slot_idx_str[0] = (char)('1' + s);
            slot_idx_str[1] = ':';
            slot_idx_str[2] = 0;
            cv_text(14, 6, &FONT_S, slot_idx_str, UI_TEXT_DIM);

            if (link_idx < 18u) {
                cv_text(34, 6, &FONT_S, aft_names[link_idx], UI_TEXT);
                fmt_pct_str(pct_buf, set.aft_depths[link_idx]);
                int32_t vw = text_w(&FONT_S, pct_buf);
                cv_text(224 - vw, 6, &FONT_S, pct_buf, UI_ACCENT);
            } else {
                cv_text(34, 6, &FONT_S, "---", UI_TEXT_DIM);
                int32_t vw = text_w(&FONT_S, "OFF");
                cv_text(224 - vw, 6, &FONT_S, "OFF", UI_TEXT_DIM);
            }
            cv_blit(0, y);
        }
    }

    glo_drawn_hash = hash;
}

static void draw_glo_screen(uint32_t blink_on)
{
    (void)blink_on;
    if (ui_glo_subpage == 0) {
        draw_bend_page(blink_on);
        return;
    } else if (ui_glo_subpage == 1) {
        draw_aftch_page(blink_on);
        return;
    } else if (ui_glo_subpage == 2 || ui_glo_subpage == 3) {
        draw_glo_macro_page(ui_glo_subpage - 2, blink_on);
        return;
    }

    /* Subpage 4: MIDI */
    uint8_t thr = set.glide_vel_thresh;
    if (thr < 1u || thr > 127u) thr = GLIDE_DEFAULT_VEL_THRESH;
    uint16_t disp_bpm = clock_engine.ext_locked ? clock_engine_get_bpm(&clock_engine) : set.tempo_bpm;
    uint8_t ext_clk = clock_engine.ext_locked;
    uint32_t hash = 0xDD000000u;
    hash = hash * 31u + (uint32_t)(set.ch & 0x1Fu);
    hash = hash * 31u + (uint32_t)thr;
    hash = hash * 31u + (uint32_t)disp_bpm;
    hash = hash * 31u + (uint32_t)ext_clk;
    hash = hash * 31u + (uint32_t)(glo_midi_sel & 3u);
    if (glo_drawn_hash == hash)
        return;

    int full_redraw = (glo_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_BG);
        ui_draw_header("MIDI");
        batt_dirty = 1u;
    }

    /* Parameter 0: Midi Ch at Y = 54 */
    {
        char ch_buf[8];
        if (set.ch == 0) {
            ch_buf[0] = 'a'; ch_buf[1] = 'l'; ch_buf[2] = 'l'; ch_buf[3] = 0;
        } else {
            int pos = 0;
            if (set.ch >= 10) ch_buf[pos++] = (char)('0' + set.ch / 10);
            ch_buf[pos++] = (char)('0' + set.ch % 10);
            ch_buf[pos] = 0;
        }
        ui_draw_list_row(54, "Midi Ch", ch_buf, glo_midi_sel == 0,
                         (glo_midi_sel == 0) ? UI_ACCENT : UI_TEXT);
    }

    /* Parameter 1: Global Glide Velocity Threshold at Y = 90 */
    {
        char thr_buf[8];
        int pos = 0;
        if (thr >= 100u) thr_buf[pos++] = (char)('0' + (thr / 100u));
        if (thr >= 10u) thr_buf[pos++] = (char)('0' + ((thr / 10u) % 10u));
        thr_buf[pos++] = (char)('0' + (thr % 10u));
        thr_buf[pos] = 0;
        ui_draw_list_row(90, "Glide Thr", thr_buf, glo_midi_sel == 1,
                         (glo_midi_sel == 1) ? UI_ACCENT : UI_TEXT);
    }

    /* Parameter 2: Global Tempo at Y = 126 */
    {
        char bpm_buf[12];
        int pos = 0;
        if (ext_clk) {
            bpm_buf[pos++] = 'E'; bpm_buf[pos++] = 'X'; bpm_buf[pos++] = 'T'; bpm_buf[pos++] = ' ';
        }
        if (disp_bpm >= 100u) bpm_buf[pos++] = (char)('0' + (disp_bpm / 100u) % 10u);
        if (disp_bpm >= 10u) bpm_buf[pos++] = (char)('0' + (disp_bpm / 10u) % 10u);
        bpm_buf[pos++] = (char)('0' + (disp_bpm % 10u));
        if (!ext_clk) {
            bpm_buf[pos++] = ' '; bpm_buf[pos++] = 'B'; bpm_buf[pos++] = 'P'; bpm_buf[pos++] = 'M';
        }
        bpm_buf[pos] = 0;
        ui_draw_list_row(126, "Tempo", bpm_buf, glo_midi_sel == 2,
                         (glo_midi_sel == 2) ? UI_ACCENT : UI_TEXT);
    }

    glo_drawn_hash = hash;
}
static void draw_toast_overlay(void)
{
    if (toast_start_ms && (fm1_ms - toast_start_ms < toast_duration_ms)) {
        uint16_t fg = (toast_type == 1) ? UI_OK : (toast_type == 2) ? UI_DANGER : UI_ACCENT;
        int32_t tw = text_w(&FONT_S, toast_msg);
        int32_t pw = tw + 28;
        if (pw > 224) pw = 224;
        if (pw < 80) pw = 80;
        cv_begin(240, 34, UI_BG);
        int32_t px = (240 - pw) / 2;
        cv_round_rect(px, 0, pw, 32, 6, UI_CARD);
        cv_rect_outline(px, 0, pw, 32, fg);
        cv_text(px + (pw - tw) / 2, 8, &FONT_S, toast_msg, fg);
        cv_blit(0, 104);
    } else if (toast_start_ms && (fm1_ms - toast_start_ms >= toast_duration_ms)) {
        toast_start_ms = 0;
        glo_drawn_hash = ~0u;
        home_drawn = edit_drawn = fx_drawn = env_drawn = osc_drawn = lfo_drawn = ui_menu_page_drawn = ~0u;
        batt_dirty = 1u;
        preset_manager_invalidate();
    }
}

static const ui_menu_subpage_desc_t *ui_menu_desc_for_btn(uint32_t btn_id)
{
    uint32_t i;
    for (i = 0; i < UI_MULTI_MENU_COUNT; i++) {
        if (UI_MULTI_MENUS[i].btn_id == btn_id)
            return &UI_MULTI_MENUS[i];
    }
    return NULL;
}

static const ui_menu_subpage_desc_t *ui_find_held_multi_menu(uint32_t buttons)
{
    uint32_t i;
    for (i = 0; i < UI_MULTI_MENU_COUNT; i++) {
        if (buttons & (1u << UI_MULTI_MENUS[i].btn_id))
            return &UI_MULTI_MENUS[i];
    }
    return NULL;
}

static int ui_is_in_menu(uint32_t btn_id, uint8_t *out_subpage)
{
    if (btn_id == BTN_GLO && ui_menu_page && current_menu == MENU_GLO) {
        if (out_subpage) *out_subpage = ui_glo_subpage;
        return 1;
    }
    if (btn_id == BTN_LFO && ui_lfo_page) {
        if (out_subpage) *out_subpage = ui_lfo_subpage;
        return 1;
    }
    if (btn_id == BTN_EDIT && ui_edit_page) {
        if (out_subpage) *out_subpage = ui_edit_subpage;
        return 1;
    }
    if (btn_id == BTN_FX && ui_fx_page) {
        if (out_subpage) *out_subpage = ui_fx_subpage;
        return 1;
    }
    return 0;
}

static void ui_enter_menu_subpage(uint32_t btn_id, uint8_t subpage)
{
    const ui_menu_subpage_desc_t *desc = ui_menu_desc_for_btn(btn_id);
    if (!desc) return;
    if (subpage >= desc->num_subpages) subpage = 0u;

    if (arp_ui_is_active()) arp_ui_close();
    if (seq_ui_is_active()) seq_ui_close();
    if (preset_manager_is_active()) preset_manager_close();

    ui_menu_page = 0;
    ui_mapper_page = 0;
    ui_edit_page = 0;
    ui_fx_page = 0;
    ui_env_page = 0;
    ui_osc_page = 0;
    ui_lfo_page = 0;

    if (btn_id == BTN_GLO) {
        ui_menu_page = 1u;
        ui_glo_subpage = subpage;
        glo_macro_sel = (subpage == 1u) ? 1u : 0u;
        if (subpage == 4u) glo_midi_sel = 0u;
        current_menu = MENU_GLO;
        current_page = subpage;
        glo_drawn_hash = ~0u;
    } else if (btn_id == BTN_LFO) {
        ui_lfo_page = 1u;
        ui_lfo_subpage = subpage;
        current_menu = MENU_LFO;
        current_page = subpage;
    } else if (btn_id == BTN_EDIT) {
        ui_edit_page = 1u;
        ui_edit_subpage = subpage;
        current_menu = MENU_EDIT;
        current_page = subpage;
    } else if (btn_id == BTN_FX) {
        ui_fx_page = 1u;
        ui_fx_subpage = subpage;
        current_menu = MENU_FX;
        current_page = subpage;
    }
    ui_clear_screen_on_switch();
}

static void draw_subpage_overlay(const ui_menu_subpage_desc_t *menu)
{
    uint8_t active_sub = 0xFFu;
    uint8_t cur = 0;
    uint32_t hash, i;
    if (!menu || menu->num_subpages == 0u) return;
    if (ui_is_in_menu(menu->btn_id, &cur)) active_sub = cur;

    hash = 0x5A000000u | ((uint32_t)menu->btn_id << 16) | ((uint32_t)active_sub << 8);
    if (hash == subpage_overlay_drawn) return;
    subpage_overlay_drawn = hash;

    cv_begin(240u, 40u, UI_BG);
    cv_rect(0, 0, 240, 1, UI_ACCENT_DIM);
    for (i = 0; i < menu->num_subpages && i < SUBPAGE_MAX_COUNT; i++) {
        int32_t x0 = (int32_t)((240u * i) / menu->num_subpages);
        int32_t x1 = (int32_t)((240u * (i + 1u)) / menu->num_subpages);
        int32_t cw = x1 - x0;
        int is_active = ((uint8_t)i == active_sub);
        const char *kname = SUBPAGE_KEY_NAMES[i];
        const char *lbl = menu->labels[i] ? menu->labels[i] : "";
        int32_t kw = text_w(&FONT_XS, kname);
        int32_t lw = text_w(&FONT_XS, lbl);

        cv_round_rect(x0 + 2, 4, cw - 4, 34, 4, is_active ? UI_CARD_ACT : UI_CARD);
        if (is_active) {
            cv_rect_outline(x0 + 2, 4, cw - 4, 34, UI_ACCENT);
            cv_rect(x0 + 5, 4, cw - 10, 2, UI_ACCENT);
        }

        cv_text(x0 + (cw - kw) / 2, 7, &FONT_XS, kname, is_active ? UI_ACCENT : UI_TEXT_DIM);
        cv_text(x0 + (cw - lw) / 2, 21, &FONT_XS, lbl, is_active ? UI_TEXT : RGB(200, 210, 224));
    }
    cv_blit(0u, 200u);
}


/* Unified collision-free V2.0 38-word synth parameter layout:
 * params[0..3]   : (osc_wav[k] & 0x7F) | ((edit_glide[k] & 3) << 7) | ((edit_env_mod[k] & 0x3F) << 9)
 * params[4..7]   : (osc_spw[k] & 0x3F) | ((lfo1_pv_div[k] & 0x0F) << 8) | ((lfo1_pv_trig[k] & 3) << 12) | (1 << 14)
 * params[8..11]  : (osc_drf[k] & 0x3F) | ((lfo2_pv_div[k] & 0x0F) << 8) | ((lfo2_pv_trig[k] & 3) << 12) | (1 << 14)
 * params[12..15] : edit_lvl[k] (0..48)
 * params[16..19] : edit_pan[k] (0..48)
 * params[20..23] : voice[k].env.attack_idx (0..48)
 * params[24..27] : voice[k].env.release_idx (0..48)
 * params[28]     : (stereo_fx.delay_ms & 0x3FF) | ((fx_delay_sync ? 1 : 0) << 10) | ((fx_delay_div & 0x0F) << 11)
 * params[29]     : (fx_feedback_pct & 0xFF) | ((fx_flutter_amt & 0x7F) << 8)
 * params[30]     : V1 (low byte) & V2 (high byte) of (cutoff & 0x3F) | ((hpf & 3) << 6)
 * params[31]     : V3 (low byte) & V4 (high byte) of (cutoff & 0x3F) | ((hpf & 3) << 6)
 * params[32]     : (fx_send_lvl[0] & 0x3F) | ((fx_send_lvl[1] & 0x3F) << 6) | ((fx_bypassed ? 1 : 0) << 12)
 * params[33]     : (fx_send_lvl[2] & 0x3F) | ((fx_send_lvl[3] & 0x3F) << 6) | ((fx_chorus_mode & 3) << 12)
 * params[34]     : (lfo1_shape & 7) | ((lfo1_retrigger & 1) << 3) | ((lfo2_shape & 7) << 4) | ((lfo2_retrigger & 1) << 7)
 * params[35]     : (lfo1_rate_hz10 & 0xFF) | ((lfo2_rate_hz10 & 0xFF) << 8)
 * params[36]     : (lfo1_delay_idx & 0xFF) | ((lfo2_delay_idx & 0xFF) << 8)
 * params[37]     : (set.ch & 0x1F) | ((set.pitch_bend_dest & 0x07) << 13)
 */
static void synth_capture_preset_params(int16_t params[38])
{
    uint32_t k;
    for (k = 0; k < 4u; k++) {
        params[0 + k] = (int16_t)((uint16_t)(osc_wav[k] & 0x7Fu) |
                                    (((uint16_t)edit_glide[k] & 0x03u) << 7) |
                                    (((uint16_t)edit_env_mod[k] & 0x3Fu) << 9));
        params[4 + k] = (int16_t)((uint16_t)(osc_spw[k] & 0x3Fu) |
                                    (((uint16_t)lfo1_pv_div[k] & 0x0Fu) << 8) |
                                    (((uint16_t)lfo1_pv_trig[k] & 0x03u) << 12) |
                                    (1u << 14));
        params[8 + k] = (int16_t)((uint16_t)(osc_drf[k] & 0x3Fu) |
                                    (((uint16_t)lfo2_pv_div[k] & 0x0Fu) << 8) |
                                    (((uint16_t)lfo2_pv_trig[k] & 0x03u) << 12) |
                                    (1u << 14));
        params[12 + k] = (int16_t)edit_lvl[k];
        params[16 + k] = (int16_t)edit_pan[k];
        params[20 + k] = (int16_t)voice[k].env.attack_idx;
        params[24 + k] = (int16_t)voice[k].env.release_idx;
    }
    params[28] = (int16_t)((uint16_t)(stereo_fx.delay_ms & 0x3FFu) |
                           ((uint16_t)(fx_delay_sync ? 1u : 0u) << 10) |
                           (((uint16_t)fx_delay_div & 0x0Fu) << 11));
    params[29] = (int16_t)(((uint16_t)fx_feedback_pct & 0xFFu) | (((uint16_t)fx_flutter_amt & 0x7Fu) << 8));
    params[30] = (int16_t)(((uint16_t)edit_cutoff[0] & 0x3Fu) | (((uint16_t)edit_hpf[0] & 0x03u) << 6) |
                          ((((uint16_t)edit_cutoff[1] & 0x3Fu) | (((uint16_t)edit_hpf[1] & 0x03u) << 6)) << 8));
    params[31] = (int16_t)(((uint16_t)edit_cutoff[2] & 0x3Fu) | (((uint16_t)edit_hpf[2] & 0x03u) << 6) |
                          ((((uint16_t)edit_cutoff[3] & 0x3Fu) | (((uint16_t)edit_hpf[3] & 0x03u) << 6)) << 8));
    params[32] = (int16_t)(((uint16_t)fx_send_lvl[0] & 0x3Fu) |
                           (((uint16_t)fx_send_lvl[1] & 0x3Fu) << 6) |
                           (((uint16_t)(fx_bypassed ? 1u : 0u)) << 12));
    params[33] = (int16_t)(((uint16_t)fx_send_lvl[2] & 0x3Fu) |
                           (((uint16_t)fx_send_lvl[3] & 0x3Fu) << 6) |
                           (((uint16_t)fx_chorus_mode & 0x03u) << 12));
    params[34] = (int16_t)(((uint16_t)lfo1_shape & 7u) |
                           (((uint16_t)lfo1_retrigger & 1u) << 3) |
                           (((uint16_t)lfo2_shape & 7u) << 4) |
                           (((uint16_t)lfo2_retrigger & 1u) << 7));
    params[35] = (int16_t)(((uint16_t)lfo1_rate_hz10 & 0xFFu) |
                           (((uint16_t)lfo2_rate_hz10 & 0xFFu) << 8));
    params[36] = (int16_t)(((uint16_t)lfo1_delay_idx & 0xFFu) |
                           (((uint16_t)lfo2_delay_idx & 0xFFu) << 8));
    params[37] = (int16_t)(((uint16_t)set.ch & 0x1Fu) | (((uint16_t)set.pitch_bend_dest & 0x07u) << 13));
}

/* Snapshot the live engine state as the "clean" reference for the active patch.
 * Called at startup, on preset load and on preset save so a subsequent edit is
 * detectable as a modification. */
static void patch_capture_ref(void)
{
    uint32_t i;
    synth_capture_preset_params(patch_ref_params);
    i = 0;
    while (i < 15u && current_patch_name[i]) {
        patch_ref_name[i] = current_patch_name[i];
        i++;
    }
    patch_ref_name[i] = '\0';
}

/* Compare the live engine state against the saved reference. Non-zero means the
 * active patch has been modified since the last load/save. */
static bool patch_is_modified(void)
{
    int16_t cur[38];
    uint32_t k;

    synth_capture_preset_params(cur);
    for (k = 0; k < 38u; k++) {
        if (cur[k] != patch_ref_params[k]) return true;
    }
    /* Name compare (modifying the patch name also counts as a modification). */
    k = 0;
    while (k < 15u && current_patch_name[k] && patch_ref_name[k]) {
        if (current_patch_name[k] != patch_ref_name[k]) return true;
        k++;
    }
    if (current_patch_name[k] != patch_ref_name[k]) return true;
    return false;
}

static void synth_recall_preset_params(const int16_t params[38], const char *name)
{
    uint32_t k;
    set.ch = (uint8_t)((uint16_t)params[37] & 0x1Fu);
    if (set.ch > 16u) set.ch = 16u;
    set.pitch_bend_dest = (uint8_t)(((uint16_t)params[37] >> 13) & 0x07u);
    if (set.pitch_bend_dest > 5u) set.pitch_bend_dest = 5u;

    /* Unpack global LFO 1 & 2 shape, retrigger, rate, delay FIRST so per-voice
     * sync/trig fields in params[4+k]/params[8+k] (bit 14 set) take precedence. */
    uint16_t p34 = (uint16_t)params[34];
    uint16_t p35 = (uint16_t)params[35];
    uint16_t p36 = (uint16_t)params[36];
    lfo1_shape = (uint8_t)(p34 & 7u);
    if (lfo1_shape >= 5u) lfo1_shape = 1u;
    lfo1_retrigger = (uint8_t)((p34 >> 3) & 1u);
    lfo2_shape = (uint8_t)((p34 >> 4) & 7u);
    if (lfo2_shape >= 5u) lfo2_shape = 1u;
    lfo2_retrigger = (uint8_t)((p34 >> 7) & 1u);

    lfo1_rate_hz10 = (uint16_t)(p35 & 0xFFu);
    if (lfo1_rate_hz10 == 0u) lfo1_rate_hz10 = 20u;
    if (lfo1_rate_hz10 > 250u) lfo1_rate_hz10 = 250u;
    lfo2_rate_hz10 = (uint16_t)((p35 >> 8) & 0xFFu);
    if (lfo2_rate_hz10 == 0u) lfo2_rate_hz10 = 40u;
    if (lfo2_rate_hz10 > 250u) lfo2_rate_hz10 = 250u;

    lfo1_delay_idx = (uint8_t)(p36 & 0xFFu);
    if (lfo1_delay_idx > 48u) lfo1_delay_idx = 48u;
    lfo2_delay_idx = (uint8_t)((p36 >> 8) & 0xFFu);
    if (lfo2_delay_idx > 48u) lfo2_delay_idx = 48u;

    for (k = 0; k < NV; k++) {
        lfo1_pv_wave[k] = lfo1_shape;
        lfo1_pv_rate[k] = lfo1_rate_hz10;
        lfo1_pv_delay[k] = lfo1_delay_idx;
        lfo2_pv_wave[k] = lfo2_shape;
        lfo2_pv_rate[k] = lfo2_rate_hz10;
        lfo2_pv_delay[k] = lfo2_delay_idx;
        voice_lfo_set_wave(&voice_lfos, (uint8_t)k, 0, (voice_lfo_wave_t)lfo1_shape);
        voice_lfo_set_rate(&voice_lfos, (uint8_t)k, 0, (uint32_t)lfo1_rate_hz10 * 32767u / 250u);
        voice_lfo_set_delay(&voice_lfos, (uint8_t)k, 0, ATTACK_STEP_TABLE[lfo1_delay_idx]);
        voice_lfo_set_wave(&voice_lfos, (uint8_t)k, 1, (voice_lfo_wave_t)lfo2_shape);
        voice_lfo_set_rate(&voice_lfos, (uint8_t)k, 1, (uint32_t)lfo2_rate_hz10 * 32767u / 250u);
        voice_lfo_set_delay(&voice_lfos, (uint8_t)k, 1, ATTACK_STEP_TABLE[lfo2_delay_idx]);
    }

    for (k = 0; k < 4u; k++) {
        uint16_t w0 = (uint16_t)params[0 + k];
        osc_wav[k] = (uint8_t)(w0 & 0x7Fu);
        if (osc_wav[k] > 48u) osc_wav[k] = 48u;
        edit_glide[k] = (uint8_t)((w0 >> 7) & 0x03u);
        if (edit_glide[k] >= GLIDE_MODE_COUNT) edit_glide[k] = GLIDE_MODE_VEL_LOW;
        voice[k].glide_mode = edit_glide[k];
        edit_env_mod[k] = (uint8_t)((w0 >> 9) & 0x3Fu);
        if (edit_env_mod[k] > 48u) edit_env_mod[k] = 48u;
        va_osc_set_type(&voice[k].osc, (int32_t)(((uint32_t)osc_wav[k] * 32767u) / 48u));

        uint16_t w4 = (uint16_t)params[4 + k];
        if (w4 & (1u << 14)) {
            uint8_t spw = (uint8_t)(w4 & 0x3Fu);
            if (spw > 48u) spw = 48u;
            osc_spw[k] = spw;
            lfo1_pv_div[k] = (uint8_t)((w4 >> 8) & 0x0Fu);
            lfo1_pv_trig[k] = (uint8_t)((w4 >> 12) & 0x03u);
        } else {
            osc_spw[k] = (uint8_t)(params[4 + k] > 48 ? 48 : params[4 + k] < 0 ? 0 : params[4 + k]);
            lfo1_pv_div[k] = CLOCK_DIV_1_4;
            lfo1_pv_trig[k] = lfo1_retrigger;
        }
        voice_lfo_set_sync_div(&voice_lfos, (uint8_t)k, 0, lfo1_pv_div[k]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)k, 0, lfo1_pv_trig[k]);
        va_osc_set_pwm_sub(&voice[k].osc, (uint32_t)osc_spw[k] * 32767u / 48u);

        uint16_t w8 = (uint16_t)params[8 + k];
        if (w8 & (1u << 14)) {
            uint8_t drf = (uint8_t)(w8 & 0x3Fu);
            if (drf > 48u) drf = 48u;
            osc_drf[k] = drf;
            lfo2_pv_div[k] = (uint8_t)((w8 >> 8) & 0x0Fu);
            lfo2_pv_trig[k] = (uint8_t)((w8 >> 12) & 0x03u);
        } else {
            osc_drf[k] = (uint8_t)(params[8 + k] > 48 ? 48 : params[8 + k] < 0 ? 0 : params[8 + k]);
            lfo2_pv_div[k] = CLOCK_DIV_1_4;
            lfo2_pv_trig[k] = lfo2_retrigger;
        }
        voice_lfo_set_sync_div(&voice_lfos, (uint8_t)k, 1, lfo2_pv_div[k]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)k, 1, lfo2_pv_trig[k]);
        va_osc_set_drift(&voice[k].osc, (uint32_t)osc_drf[k] * 32767u / 48u);

        edit_lvl[k] = (uint8_t)(params[12 + k] > 48 ? 48 : params[12 + k] < 0 ? 0 : params[12 + k]);
        voice_mixer.level_q15[k] = (int16_t)(((int32_t)edit_lvl[k] * 32767) / 48);
        voice_mixer.level[k] = (uint8_t)(edit_lvl[k] * 8u / 48u);

        edit_pan[k] = (uint8_t)(params[16 + k] > 48 ? 48 : params[16 + k] < 0 ? 0 : params[16 + k]);
        voice_mixer.left_q15[k] = (int16_t)(((48 - edit_pan[k]) * 32767) / 48);
        voice_mixer.right_q15[k] = (int16_t)((edit_pan[k] * 32767) / 48);
        voice_mixer.pan[k] = (uint8_t)(edit_pan[k] * 4u / 48u);
        voice_mixer_sync_pan_to_fx(&voice_mixer, &stereo_fx, k);

        uint8_t att = (uint8_t)(params[20 + k] > 48 ? 48 : params[20 + k] < 0 ? 0 : params[20 + k]);
        voice[k].env.attack_idx = att;
        ar_envelope_set_attack_ms(&voice[k].env, ATTACK_STEP_TABLE[att]);

        uint8_t rel = (uint8_t)(params[24 + k] > 48 ? 48 : params[24 + k] < 0 ? 0 : params[24 + k]);
        voice[k].env.release_idx = rel;
        ar_envelope_set_release_ms(&voice[k].env, ATTACK_STEP_TABLE[rel]);

        uint16_t p30 = (uint16_t)params[30];
        uint16_t p31 = (uint16_t)params[31];
        uint8_t cut = 48, hpf = 0;
        if (k == 0) { cut = p30 & 0x3Fu; hpf = (p30 >> 6) & 0x03u; }
        else if (k == 1) { cut = (p30 >> 8) & 0x3Fu; hpf = (p30 >> 14) & 0x03u; }
        else if (k == 2) { cut = p31 & 0x3Fu; hpf = (p31 >> 6) & 0x03u; }
        else if (k == 3) { cut = (p31 >> 8) & 0x3Fu; hpf = (p31 >> 14) & 0x03u; }
        if (cut >= JUNO_CUTOFF_STEPS) cut = JUNO_CUTOFF_STEPS - 1;
        if (hpf >= JUNO_HPF_MODES) hpf = JUNO_HPF_MODES - 1;
        edit_cutoff[k] = cut;
        edit_hpf[k] = hpf;
        juno_filter_set_cutoff(&voice_juno_filter[k], cut);
        juno_filter_set_hpf_mode(&voice_juno_filter[k], hpf);
    }

    if (params[28] >= 0) {
        uint16_t w28 = (uint16_t)params[28];
        uint16_t dms = w28 & 0x3FFu;
        if (dms > 750u) dms = 750u;
        if (dms < 20u) dms = 20u;
        fx_delay_sync = (uint8_t)((w28 >> 10) & 1u);
        uint8_t ddiv = (uint8_t)((w28 >> 11) & 0x0Fu);
        if (ddiv < CLOCK_DELAY_DIV_MIN || ddiv > CLOCK_DELAY_DIV_MAX) ddiv = CLOCK_DIV_1_8;
        fx_delay_div = ddiv;
        stereo_fx.delay_ms = dms;
        stereo_fx_set_delay_ms(&stereo_fx, dms);
        stereo_fx_set_sync_mode(&stereo_fx, fx_delay_sync);
        stereo_fx_set_sync_div(&stereo_fx, fx_delay_div);
    } else {
        fx_delay_sync = 0u;
        fx_delay_div = CLOCK_DIV_1_8;
        stereo_fx.delay_ms = 20u;
        stereo_fx_set_delay_ms(&stereo_fx, 20);
        stereo_fx_set_sync_mode(&stereo_fx, 0u);
        stereo_fx_set_sync_div(&stereo_fx, fx_delay_div);
    }

    uint16_t p32 = (uint16_t)params[32];
    uint16_t p33 = (uint16_t)params[33];
    fx_send_lvl[0] = (uint8_t)(p32 & 0x3Fu);
    fx_send_lvl[1] = (uint8_t)((p32 >> 6) & 0x3Fu);
    fx_bypassed = (uint8_t)((p32 >> 12) & 1u);
    fx_send_lvl[2] = (uint8_t)(p33 & 0x3Fu);
    fx_send_lvl[3] = (uint8_t)((p33 >> 6) & 0x3Fu);
    for (k = 0; k < 4u; k++) {
        if (fx_send_lvl[k] > 48u) fx_send_lvl[k] = 48u;
        stereo_fx_set_send_step(&stereo_fx, k, fx_send_lvl[k]);
    }

    uint8_t chm = (uint8_t)((p33 >> 12) & 0x03u);
    fx_chorus_mode = chm;
    juno_chorus_set_mode(&stereo_fx.chorus, fx_chorus_mode);

    uint8_t fbp = (uint8_t)((uint16_t)params[29] & 0xFFu);
    if (fbp > 99u) fbp = 99u;
    fx_feedback_pct = fbp;
    stereo_fx_set_feedback(&stereo_fx, (uint32_t)fbp * 127u / 99u);

    uint8_t flt = (uint8_t)(((uint16_t)params[29] >> 8) & 0x7Fu);
    if (flt > 127u) flt = 127u;
    fx_flutter_amt = flt;
    stereo_fx_set_flutter(&stereo_fx, flt);

    if (name) {
        uint32_t i = 0;
        while (i < 15u && name[i] != '\0') {
            current_patch_name[i] = name[i];
            i++;
        }
        current_patch_name[i] = '\0';
    }
    home_drawn = edit_drawn = fx_drawn = env_drawn = osc_drawn = lfo_drawn = ~0u;
}


static void synth_capture_patch_full(patch_preset_t *preset)
{
    int16_t params[38];
    synth_capture_preset_params(params);
    memcpy(preset->synth_parameters, params, sizeof(params));
    memcpy(&preset->chord_map, &chord_mapper, sizeof(chord_mapper_t));
    memcpy(&preset->macros, &macro_sys, sizeof(macro_system_t));
    patch_capture_ref();   /* preset just written to flash: it is now the clean baseline */
}

static void synth_recall_patch_full(const patch_preset_t *preset)
{
    int16_t params[38];
    memcpy(params, preset->synth_parameters, sizeof(params));
    synth_recall_preset_params(params, preset->name);
    memcpy(&chord_mapper, &preset->chord_map, sizeof(chord_mapper_t));
    memcpy(&macro_sys, &preset->macros, sizeof(macro_system_t));
    patch_capture_ref();   /* preset loaded from flash: it is now the clean baseline */
    home_drawn = ~0u;
}

static void synth_capture_chord_preset(chord_preset_t *preset)
{
    memcpy(&preset->chord_map, &chord_mapper, sizeof(chord_mapper_t));
}

static void synth_recall_chord_preset(const chord_preset_t *preset)
{
    memcpy(&chord_mapper, &preset->chord_map, sizeof(chord_mapper_t));
    home_drawn = ~0u;
}

static void sysex_silence_voices(void)
{
    uint32_t k;
    int32_t tw, pw, px;
    const char *msg = "SYSEX SAVING...";
    stop(current_trigger);
    fading_chord = 0;
    for (k = 0; k < NV; k++) {
        voice[k].pending_gate = 0;
        voice[k].pending_note = NOTE_NONE;
        voice[k].gate = 0;
        voice[k].amp = 0;
        fading_amp[k] = 0;
    }
    chord_generation++;
    audio_generation = chord_generation;
    tw = text_w(&FONT_S, msg);
    pw = tw + 28;
    if (pw > 224) pw = 224;
    if (pw < 80) pw = 80;
    px = (240 - pw) / 2;
    cv_begin(240, 34, UI_BG);
    cv_round_rect(px, 0, pw, 32, 6, UI_CARD);
    cv_rect_outline(px, 0, pw, 32, UI_ACCENT);
    cv_text(px + (pw - tw) / 2, 8, &FONT_S, msg, UI_ACCENT);
    cv_blit(0, 104);
    lcd_sync();
}

static void sysex_toast(const char *msg, uint8_t is_err)
{
    toast_type = is_err ? 2u : 1u;
    toast_font = &FONT_S;
    toast_duration_ms = 1600u;
    show_toast(msg);
}

static uint8_t sysex_get_midi_ch(void)
{
    return set.ch;
}

static void synth_capture_snapshot(preset_category_t cat, snapshot_preset_t *preset)
{
    uint32_t k;
    memset(preset->params, 0, sizeof(preset->params));
    switch (cat) {
        case PRESET_CAT_EDIT:
            for (k = 0; k < 4u; k++) {
                preset->params[0 + k] = (int16_t)edit_lvl[k];
                preset->params[4 + k] = (int16_t)edit_pan[k];
                preset->params[8 + k] = (int16_t)edit_cutoff[k];
                preset->params[12 + k] = (int16_t)(((uint16_t)edit_hpf[k] & 3) | (((uint16_t)edit_env_mod[k] & 0x3F) << 2));
            }
            break;
        case PRESET_CAT_FX:
            preset->params[0] = (int16_t)stereo_fx.delay_ms;
            preset->params[1] = (int16_t)fx_feedback_pct;
            preset->params[2] = (int16_t)fx_flutter_amt;
            preset->params[3] = (int16_t)(fx_bypassed ? 1 : 0);
            for (k = 0; k < 4u; k++) {
                preset->params[4 + k] = (int16_t)fx_send_lvl[k];
                preset->params[8 + k] = (int16_t)fx_send_pan[k];
            }
            preset->params[12] = (int16_t)(fx_delay_sync ? 1 : 0);
            preset->params[13] = (int16_t)fx_delay_div;
            preset->params[14] = (int16_t)fx_chorus_mode;
            break;
        case PRESET_CAT_OSC:
            for (k = 0; k < 4u; k++) {
                preset->params[0 + k] = (int16_t)osc_wav[k];
                preset->params[4 + k] = (int16_t)osc_spw[k];
                preset->params[8 + k] = (int16_t)osc_drf[k];
            }
            break;
        case PRESET_CAT_ENV:
            for (k = 0; k < 4u; k++) {
                preset->params[0 + k] = (int16_t)voice[k].env.attack_idx;
                preset->params[4 + k] = (int16_t)voice[k].env.release_idx;
                preset->params[8 + k] = (int16_t)edit_glide[k];
            }
            break;
        case PRESET_CAT_LFO:
            for (k = 0; k < 4u; k++) {
                preset->params[0 + k] = (int16_t)((uint16_t)(lfo1_dst[k] & 1u) |
                                                  (((uint16_t)lfo1_pv_trig[k] & 0x03u) << 1) |
                                                  (((uint16_t)lfo1_pv_div[k] & 0x0Fu) << 3) |
                                                  (((uint16_t)lfo2_pv_trig[k] & 0x03u) << 7) |
                                                  (((uint16_t)lfo2_pv_div[k] & 0x0Fu) << 9) |
                                                  (1u << 13));
                preset->params[4 + k] = (int16_t)lfo1_lvl[k];
                preset->params[8 + k] = (int16_t)lfo1_pan[k];
            }
            /* Pack lfo1_shape (0-4) and lfo1_rate_hz10 (1-250) into params[12]
             * shape uses bits 0-2, raw rate_hz10 fits directly in bits 3-10 */
            preset->params[12] = (int16_t)((lfo1_shape & 7u) | (((uint16_t)lfo1_rate_hz10 & 0xFFu) << 3));
            /* Pack lfo1_delay_idx (0-48) and lfo2_delay_idx (0-48) into params[13]
             * lfo1_delay_idx in bits 0-5, lfo2_delay_idx in bits 6-11 */
            preset->params[13] = (int16_t)((lfo1_delay_idx & 0x3F) | ((lfo2_delay_idx & 0x3F) << 6));
            /* lfo2_shape goes to params[14] */
            preset->params[14] = (int16_t)lfo2_shape;
            /* lfo2_rate_hz10 goes to params[15] */
            preset->params[15] = (int16_t)lfo2_rate_hz10;
            break;
        case PRESET_CAT_GLOBAL:
            preset->params[0] = (int16_t)set.ch;
            preset->params[1] = 0;
            preset->params[2] = 0;
            preset->params[3] = (int16_t)set.aftertouch_dest;
            preset->params[4] = (int16_t)set.aftertouch_amt_pct;
            preset->params[5] = (int16_t)set.pitch_bend_dest;
            preset->params[6] = (int16_t)set.pitch_bend_amt_pct;
            preset->params[7] = (int16_t)set.glide_vel_thresh;
            preset->params[8] = (int16_t)set.tempo_bpm;
            break;
        default:
            break;
    }
}

static void synth_recall_snapshot(preset_category_t cat, const snapshot_preset_t *preset)
{
    uint32_t k;
    switch (cat) {
        case PRESET_CAT_EDIT: {
            for (k = 0; k < 4u; k++) {
                uint8_t lvl = (uint8_t)(preset->params[0 + k] > 48 ? 48 : preset->params[0 + k] < 0 ? 0 : preset->params[0 + k]);
                edit_lvl[k] = lvl;
                voice_mixer.level_q15[k] = (int16_t)(((int32_t)lvl * 32767) / 48);
                voice_mixer.level[k] = (uint8_t)(lvl * 8u / 48u);

                uint8_t pan = (uint8_t)(preset->params[4 + k] > 48 ? 48 : preset->params[4 + k] < 0 ? 0 : preset->params[4 + k]);
                edit_pan[k] = pan;
                voice_mixer_sync_pan_to_fx(&voice_mixer, &stereo_fx, k);

                uint8_t cut = (uint8_t)(preset->params[8 + k] >= JUNO_CUTOFF_STEPS ? JUNO_CUTOFF_STEPS - 1 : preset->params[8 + k] < 0 ? 0 : preset->params[8 + k]);
                edit_cutoff[k] = cut;
                juno_filter_set_cutoff(&voice_juno_filter[k], cut);

                uint8_t hpf = (uint8_t)(preset->params[12 + k] & 3);
                if (hpf >= JUNO_HPF_MODES) hpf = JUNO_HPF_MODES - 1;
                edit_hpf[k] = hpf;
                juno_filter_set_hpf_mode(&voice_juno_filter[k], hpf);

                uint8_t fmod = (uint8_t)((preset->params[12 + k] >> 2) & 0x3F);
                if (fmod > 48) fmod = 48;
                edit_env_mod[k] = fmod;
            }
            break;
        }
        case PRESET_CAT_FX: {
            uint16_t dms = (uint16_t)(preset->params[0] > 750 ? 750 : preset->params[0] < 20 ? 20 : preset->params[0]);
            stereo_fx.delay_ms = dms;
            stereo_fx_set_delay_ms(&stereo_fx, dms);
            uint8_t fbp = (uint8_t)(preset->params[1] > 99 ? 99 : preset->params[1] < 0 ? 0 : preset->params[1]);
            fx_feedback_pct = fbp;
            stereo_fx_set_feedback(&stereo_fx, (uint32_t)fbp * 127u / 99u);
            uint8_t flt = (uint8_t)(preset->params[2] > 127 ? 127 : preset->params[2] < 0 ? 0 : preset->params[2]);
            fx_flutter_amt = flt;
            stereo_fx_set_flutter(&stereo_fx, flt);
            fx_bypassed = preset->params[3] ? 1 : 0;
            for (k = 0; k < 4u; k++) {
                uint8_t lvl = (uint8_t)(preset->params[4 + k] > 48 ? 48 : preset->params[4 + k] < 0 ? 0 : preset->params[4 + k]);
                fx_send_lvl[k] = lvl;
                stereo_fx_set_send_step(&stereo_fx, k, lvl);
                uint8_t pan = (uint8_t)(preset->params[8 + k] > 48 ? 48 : preset->params[8 + k] < 0 ? 0 : preset->params[8 + k]);
                fx_send_pan[k] = pan;
                int16_t l = (int16_t)(((48 - pan) * 32767) / 48);
                int16_t r = (int16_t)((pan * 32767) / 48);
                stereo_fx_set_pan(&stereo_fx, k, (uint32_t)pan * 4u / 48u, l, r);
            }
            fx_delay_sync = preset->params[12] ? 1u : 0u;
            fx_delay_div = (uint8_t)preset->params[13];
            if (fx_delay_div < CLOCK_DELAY_DIV_MIN || fx_delay_div > CLOCK_DELAY_DIV_MAX)
                fx_delay_div = CLOCK_DIV_1_8;
            fx_chorus_mode = (uint8_t)(preset->params[14] & 0x03);
            stereo_fx_set_sync_mode(&stereo_fx, fx_delay_sync);
            stereo_fx_set_sync_div(&stereo_fx, fx_delay_div);
            juno_chorus_set_mode(&stereo_fx.chorus, fx_chorus_mode);
            break;
        }
        case PRESET_CAT_OSC: {
            
            for (k = 0; k < 4u; k++) {
                osc_wav[k] = (uint8_t)(preset->params[0 + k] & 0x7F);
                va_osc_set_type(&voice[k].osc, (int32_t)(((uint32_t)osc_wav[k] * 32767u) / 48u));
                osc_spw[k] = (uint8_t)(preset->params[4 + k] > 48 ? 48 : preset->params[4 + k] < 0 ? 0 : preset->params[4 + k]);
                va_osc_set_pwm_sub(&voice[k].osc, (uint32_t)osc_spw[k] * 32767u / 48u);
                osc_drf[k] = (uint8_t)(preset->params[8 + k] > 48 ? 48 : preset->params[8 + k] < 0 ? 0 : preset->params[8 + k]);
                va_osc_set_drift(&voice[k].osc, (uint32_t)osc_drf[k] * 32767u / 48u);
            }
            break;
        }
        case PRESET_CAT_ENV: {
            for (k = 0; k < 4u; k++) {
                uint8_t att = (uint8_t)(preset->params[0 + k] > 48 ? 48 : preset->params[0 + k] < 0 ? 0 : preset->params[0 + k]);
                voice[k].env.attack_idx = att;
                ar_envelope_set_attack_ms(&voice[k].env, ATTACK_STEP_TABLE[att]);
                uint8_t rel = (uint8_t)(preset->params[4 + k] > 48 ? 48 : preset->params[4 + k] < 0 ? 0 : preset->params[4 + k]);
                voice[k].env.release_idx = rel;
                ar_envelope_set_release_ms(&voice[k].env, ATTACK_STEP_TABLE[rel]);
                uint8_t gm = (uint8_t)(preset->params[8 + k] < 0 ? 0 : preset->params[8 + k]);
                if (gm >= GLIDE_MODE_COUNT) gm = GLIDE_MODE_VEL_LOW;
                edit_glide[k] = gm;
                voice[k].glide_mode = edit_glide[k];
            }
            break;
        }
        case PRESET_CAT_LFO: {
            /* Unpack lfo1_shape and lfo1_rate_hz10 from params[12]
             * shape is in bits 0-2, raw rate_hz10 is in bits 3-10 */
            lfo1_shape = (uint8_t)(preset->params[12] & 7u);
            lfo1_rate_hz10 = (uint16_t)(((uint16_t)preset->params[12] >> 3) & 0xFFu);
            /* Clamp rate to valid range */
            if (lfo1_rate_hz10 < 1) lfo1_rate_hz10 = 1;
            if (lfo1_rate_hz10 > 250) lfo1_rate_hz10 = 250;
            /* Unpack lfo1_delay_idx and lfo2_delay_idx from params[13] */
            lfo1_delay_idx = (uint8_t)(preset->params[13] & 0x3F);
            lfo2_delay_idx = (uint8_t)((preset->params[13] >> 6) & 0x3F);
            for (k = 0; k < 4u; k++) {
                uint16_t p0 = (uint16_t)preset->params[0 + k];
                lfo1_dst[k] = (uint8_t)(p0 & 1u);
                voice_lfo1_set_dest(&voice_lfos, (uint8_t)k, lfo1_dst[k]);
                if (p0 & (1u << 13)) {
                    lfo1_pv_trig[k] = (uint8_t)((p0 >> 1) & 0x03u);
                    lfo1_pv_div[k] = (uint8_t)((p0 >> 3) & 0x0Fu);
                    lfo2_pv_trig[k] = (uint8_t)((p0 >> 7) & 0x03u);
                    lfo2_pv_div[k] = (uint8_t)((p0 >> 9) & 0x0Fu);
                    voice_lfo_set_retrigger(&voice_lfos, (uint8_t)k, 0, lfo1_pv_trig[k]);
                    voice_lfo_set_sync_div(&voice_lfos, (uint8_t)k, 0, lfo1_pv_div[k]);
                    voice_lfo_set_retrigger(&voice_lfos, (uint8_t)k, 1, lfo2_pv_trig[k]);
                    voice_lfo_set_sync_div(&voice_lfos, (uint8_t)k, 1, lfo2_pv_div[k]);
                }
                lfo1_lvl[k] = (uint8_t)(preset->params[4 + k] > 48 ? 48 : preset->params[4 + k] < 0 ? 0 : preset->params[4 + k]);
                voice_lfo1_set_level_depth(&voice_lfos, (uint8_t)k, (int32_t)lfo1_lvl[k] * 32767 / 48);
                lfo1_pan[k] = (uint8_t)(preset->params[8 + k] > 48 ? 48 : preset->params[8 + k] < 0 ? 0 : preset->params[8 + k]);
                voice_lfo1_set_pan_depth(&voice_lfos, (uint8_t)k, (int32_t)lfo1_pan[k] * 32767 / 48);
            }
            lfo2_shape = (uint8_t)(preset->params[14] >= 5 ? 1 : preset->params[14]);
            lfo2_rate_hz10 = (uint16_t)(preset->params[15] < 1 ? 1 : preset->params[15] > 250 ? 250 : preset->params[15]);
            for (k = 0; k < NV; k++) {
                voice_lfo_set_wave(&voice_lfos, (uint8_t)k, 0, (voice_lfo_wave_t)lfo1_shape);
                voice_lfo_set_rate(&voice_lfos, (uint8_t)k, 0, (uint32_t)lfo1_rate_hz10 * 32767u / 250u);
                voice_lfo_set_delay(&voice_lfos, (uint8_t)k, 0, ATTACK_STEP_TABLE[lfo1_delay_idx]);
                voice_lfo_set_wave(&voice_lfos, (uint8_t)k, 1, (voice_lfo_wave_t)lfo2_shape);
                voice_lfo_set_rate(&voice_lfos, (uint8_t)k, 1, (uint32_t)lfo2_rate_hz10 * 32767u / 250u);
                voice_lfo_set_delay(&voice_lfos, (uint8_t)k, 1, ATTACK_STEP_TABLE[lfo2_delay_idx]);
            }
            break;
        }
        case PRESET_CAT_GLOBAL: {
            set.ch = (uint8_t)(preset->params[0] > 16 ? 16 : preset->params[0] < 0 ? 0 : preset->params[0]);
            set.aftertouch_dest = (uint8_t)(preset->params[3] > 22 ? 22 : preset->params[3] < 0 ? 0 : preset->params[3]);
            set.aftertouch_amt_pct = (int8_t)(preset->params[4] > 100 ? 100 : preset->params[4] < -100 ? -100 : preset->params[4]);
            set.pitch_bend_dest = (uint8_t)(preset->params[5] > 5 ? 5 : preset->params[5] < 0 ? 0 : preset->params[5]);
            set.pitch_bend_amt_pct = (int8_t)(preset->params[6] > 100 ? 100 : preset->params[6] < -100 ? -100 : preset->params[6]);
            if (preset->params[7] >= 1 && preset->params[7] <= 127)
                set.glide_vel_thresh = (uint8_t)preset->params[7];
            else
                set.glide_vel_thresh = GLIDE_DEFAULT_VEL_THRESH;
            if (preset->params[8] >= (int16_t)CLOCK_BPM_MIN && preset->params[8] <= (int16_t)CLOCK_BPM_MAX) {
                set.tempo_bpm = (uint16_t)preset->params[8];
                clock_engine_set_bpm(&clock_engine, set.tempo_bpm);
                arp_set_tempo(&arpeggiator, set.tempo_bpm);
                seq_set_tempo(&sequencer, set.tempo_bpm);
            }
            break;
        }
        default:
            break;
    }
}

static void draw_save_screen(uint32_t blink_on)
{
    static uint32_t last_pm_state = 99u;
    uint32_t cur_state = (uint32_t)preset_manager_get_state();
    if (cur_state != last_pm_state) {
        last_pm_state = cur_state;
        batt_dirty = 1u;
    }
    preset_manager_render(blink_on);
}
static void draw_fx_screen(uint32_t blink_on)
{
    if (fx_drawn == ~0u) batt_dirty = 1u;
    if (ui_fx_subpage == 0) {
        ui_draw_fx_delay_page(fx_delay_sync, fx_delay_div, stereo_fx.delay_ms,
                              stereo_fx.delay_clamped, clock_engine.ext_locked,
                              clock_engine_get_bpm(&clock_engine),
                              fx_feedback_pct, fx_flutter_amt, fx_chorus_mode,
                              fx_bypassed, fx_delay_sel, blink_on, &fx_drawn);
    } else {
        ui_draw_fx_send_page(fx_send_lvl, fx_send_pan, fx_send_row, blink_on, &fx_drawn);
    }
}

static void draw_osc_screen(uint32_t blink_on)
{
    if (osc_drawn == ~0u) batt_dirty = 1u;
    ui_draw_osc_page(osc_wav, osc_spw, osc_drf, osc_row, blink_on, &osc_drawn);
}

static void ui_reset_fx_page(void)
{
    if (ui_fx_subpage == 0) {
        fx_delay_sync = 0u;
        fx_delay_div = CLOCK_DIV_1_8;
        fx_chorus_mode = JUNO_CHORUS_OFF;
        stereo_fx_set_sync_mode(&stereo_fx, 0u);
        stereo_fx_set_sync_div(&stereo_fx, fx_delay_div);
        juno_chorus_set_mode(&stereo_fx.chorus, fx_chorus_mode);
        stereo_fx.delay_ms = 250;
        stereo_fx_set_delay_ms(&stereo_fx, 250);
        fx_feedback_pct = 0;
        stereo_fx_set_feedback(&stereo_fx, 0);
        fx_flutter_amt = 0;
        stereo_fx_set_flutter(&stereo_fx, 0);
    } else {
        uint32_t i;
        for (i = 0; i < 4u; i++) {
            fx_send_lvl[i] = 0;
            stereo_fx_set_send_step(&stereo_fx, i, 0);
            fx_send_pan[i] = 24;
            stereo_fx_set_pan(&stereo_fx, i, 2, 23170, 23170);
        }
    }
}

static void ui_reset_edit_page(void)
{
    uint32_t i;
    if (ui_edit_subpage == 0) {
        for (i = 0; i < 4u; i++) {
            edit_lvl[i] = 36;
            voice_mixer.level_q15[i] = (int16_t)(((int32_t)36 * 32767) / 48);
            voice_mixer.level[i] = 6;
            edit_pan[i] = 24;
            voice_mixer.left_q15[i] = 23170;
            voice_mixer.right_q15[i] = 23170;
            voice_mixer.pan[i] = 2;
            voice_mixer_sync_pan_to_fx(&voice_mixer, &stereo_fx, i);
            edit_glide[i] = GLIDE_MODE_OFF;
            voice[i].glide_mode = GLIDE_MODE_OFF;
            voice[i].glide.active = 0;
        }
    } else {
        for (i = 0; i < 4u; i++) {
            edit_cutoff[i] = 48;
            juno_filter_set_cutoff(&voice_juno_filter[i], 48);
            edit_hpf[i] = 0;
            juno_filter_set_hpf_mode(&voice_juno_filter[i], 0);
            edit_env_mod[i] = 0;
        }
    }
}

static void ui_reset_osc_page(void)
{
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        osc_wav[i] = 0;
        va_osc_set_type(&voice[i].osc, 0);
        osc_spw[i] = 0;
        va_osc_set_pwm_sub(&voice[i].osc, 0);
        osc_drf[i] = 0;
        va_osc_set_drift(&voice[i].osc, 0);
    }
}

static void ui_reset_env_page(void)
{
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        ar_envelope_set_attack_index(&voice[i].env, AR_DEFAULT_ATTACK_IDX);
        ar_envelope_set_release_index(&voice[i].env, AR_DEFAULT_RELEASE_IDX);
        voice[i].env.sustain_enabled = 1;
        edit_glide[i] = GLIDE_MODE_OFF;
        voice[i].glide_mode = GLIDE_MODE_OFF;
        voice[i].glide.active = 0;
    }
}
static void ui_reset_lfo_page(void)
{
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        lfo1_dst[i] = 0;
        lfo1_lvl[i] = 0;
        lfo1_pan[i] = 0;
        lfo2_tun[i] = 0;
        lfo2_pwm[i] = 0;
        lfo2_cut[i] = 0;
        
        lfo1_pv_wave[i] = 1;
        lfo1_pv_rate[i] = 20;
        lfo1_pv_delay[i] = 0;
        lfo2_pv_wave[i] = 1;
        lfo2_pv_rate[i] = 40;
        lfo2_pv_delay[i] = 0;
        lfo1_pv_trig[i] = 0;
        lfo2_pv_trig[i] = 0;
        lfo1_pv_div[i] = CLOCK_DIV_1_4;
        lfo2_pv_div[i] = CLOCK_DIV_1_8;
        
        voice_lfo1_set_dest(&voice_lfos, (uint8_t)i, 0);
        voice_lfo1_set_level_depth(&voice_lfos, (uint8_t)i, 0);
        voice_lfo1_set_pan_depth(&voice_lfos, (uint8_t)i, 0);
        voice_lfo2_set_tune_depth(&voice_lfos, (uint8_t)i, 0);
        voice_lfo2_set_sub_pwm_depth(&voice_lfos, (uint8_t)i, 0);
        voice_lfo2_set_cutoff_depth(&voice_lfos, (uint8_t)i, 0);
        
        voice_lfo_set_wave(&voice_lfos, (uint8_t)i, 0, (voice_lfo_wave_t)lfo1_pv_wave[i]);
        voice_lfo_set_wave(&voice_lfos, (uint8_t)i, 1, (voice_lfo_wave_t)lfo2_pv_wave[i]);
        voice_lfo_set_rate(&voice_lfos, (uint8_t)i, 0, (uint32_t)lfo1_pv_rate[i] * 32767u / 250u);
        voice_lfo_set_rate(&voice_lfos, (uint8_t)i, 1, (uint32_t)lfo2_pv_rate[i] * 32767u / 250u);
        voice_lfo_set_sync_div(&voice_lfos, (uint8_t)i, 0, lfo1_pv_div[i]);
        voice_lfo_set_sync_div(&voice_lfos, (uint8_t)i, 1, lfo2_pv_div[i]);
        voice_lfo_set_delay(&voice_lfos, (uint8_t)i, 0, ATTACK_STEP_TABLE[lfo1_pv_delay[i]]);
        voice_lfo_set_delay(&voice_lfos, (uint8_t)i, 1, ATTACK_STEP_TABLE[lfo2_pv_delay[i]]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)i, 0, lfo1_pv_trig[i]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)i, 1, lfo2_pv_trig[i]);
    }
}


/* GLOBAL screen is already partially implemented, will keep or update if needed */


static void ui_check_macro_bind(uint8_t dest_id, int16_t current_val)
{
    uint8_t m_idx;
    uint8_t li;
    macro_link_t *link;
    uint32_t _len;

    /* Determine which macro based on which OCT button was pressed */
    if (fm1_in.buttons & (1u << BTN_OCT_DOWN)) {
        m_idx = 0; /* Macro 1 */
    } else if (fm1_in.buttons & (1u << BTN_OCT_UP)) {
        m_idx = 1; /* Macro 2 */
    } else {
        return;
    }

    /* Check if dest_id is already assigned to this macro */
    link = NULL;
    for (li = 0; li < MACRO_LINKS_PER_SLOT; li++) {
        if (macro_sys.slots[m_idx].links[li].dest_id == dest_id) {
            link = &macro_sys.slots[m_idx].links[li];
            break;
        }
    }

    if (link != NULL) {
        /* Link already exists - unassign it */
        macro_unlink(&macro_sys, m_idx, (uint8_t)(link - &macro_sys.slots[m_idx].links[0]));
        toast_msg[0] = '\0';
        _len = 0;
        while ("MACRO CLEAR! "[_len] && _len < sizeof(toast_msg) - 1u) {
            toast_msg[_len] = "MACRO CLEAR! "[_len];
            _len++;
        }
        toast_msg[_len] = (char)('0' + m_idx + 1);
        /* Set styling for CLEAR message */
        toast_type = 2;  /* CLEAR = red */
        toast_font = &FONT_L;
        toast_duration_ms = 2400;
        show_toast(toast_msg);
    } else {
        /* No link exists - assign it */
        macro_assign_link(&macro_sys, m_idx, dest_id, current_val);
        toast_msg[0] = '\0';
        _len = 0;
        while ("MACRO OK! "[_len] && _len < sizeof(toast_msg) - 1u) {
            toast_msg[_len] = "MACRO OK! "[_len];
            _len++;
        }
        toast_msg[_len] = (char)('0' + m_idx + 1);
        /* Set styling for OK message */
        toast_type = 1;  /* OK = green */
        toast_font = &FONT_L;
        toast_duration_ms = 2400;
        show_toast(toast_msg);
    }
}

static void ui_adjust_active_voice_param(uint8_t k, int32_t e)
{
    if (ui_fx_page && ui_fx_subpage == 1) {
        if (fx_send_row == 0) {
            int32_t val = (int32_t)fx_send_lvl[k] + e;
            if (val < 0) val = 0;
            if (val > 48) val = 48;
            fx_send_lvl[k] = (uint8_t)val;
            stereo_fx_set_send_step(&stereo_fx, k, val);
            ui_check_macro_bind(MACRO_DEST_V1_FX_SEND + k, (int16_t)val);
        } else {
            int32_t val = (int32_t)fx_send_pan[k] + e;
            if (val < 0) val = 0;
            if (val > 48) val = 48;
            fx_send_pan[k] = (uint8_t)val;
            int16_t l = (int16_t)(((48 - val) * 32767) / 48);
            int16_t r = (int16_t)((val * 32767) / 48);
            stereo_fx_set_pan(&stereo_fx, k, (uint32_t)val * 4u / 48u, l, r);
            ui_check_macro_bind(MACRO_DEST_V1_FX_PAN + k, (int16_t)val);
        }
    } else if (ui_edit_page) {
        if (ui_edit_subpage == 0) {
            if (edit_voice_row == 0) {
                int32_t val = (int32_t)edit_lvl[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                edit_lvl[k] = (uint8_t)val;
                voice_mixer.level_q15[k] = (int16_t)(((int32_t)val * 32767) / 48);
                voice_mixer.level[k] = (uint8_t)(val * 8u / 48u);
                ui_check_macro_bind(MACRO_DEST_V1_LEVEL + k, (int16_t)val);
            } else {
                int32_t val = (int32_t)edit_pan[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                edit_pan[k] = (uint8_t)val;
                voice_mixer.left_q15[k] = (int16_t)(((48 - val) * 32767) / 48);
                voice_mixer.right_q15[k] = (int16_t)((val * 32767) / 48);
                voice_mixer.pan[k] = (uint8_t)(val * 4u / 48u);
                voice_mixer_sync_pan_to_fx(&voice_mixer, &stereo_fx, k);
                ui_check_macro_bind(MACRO_DEST_V1_PAN + k, (int16_t)val);
            }
        } else {
            if (edit_filter_row == 0) {
                int32_t val = (int32_t)edit_cutoff[k] + e;
                if (val < 0) val = 0;
                if (val >= (int32_t)JUNO_CUTOFF_STEPS) val = (int32_t)JUNO_CUTOFF_STEPS - 1;
                edit_cutoff[k] = (uint8_t)val;
                juno_filter_set_cutoff(&voice_juno_filter[k], val);
                ui_check_macro_bind(MACRO_DEST_V1_CUTOFF + k, (int16_t)val);
            } else if (edit_filter_row == 1) {
                int32_t val = (int32_t)edit_hpf[k] + e;
                if (val < 0) val = 0;
                if (val >= (int32_t)JUNO_HPF_MODES) val = (int32_t)JUNO_HPF_MODES - 1;
                edit_hpf[k] = (uint8_t)val;
                juno_filter_set_hpf_mode(&voice_juno_filter[k], val);
                ui_check_macro_bind(MACRO_DEST_V1_HPF + k, (int16_t)val);
            } else {
                /* Row 2: Fmod (edit_env_mod) 0-48 */
                int32_t val = (int32_t)edit_env_mod[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                edit_env_mod[k] = (uint8_t)val;
                ui_check_macro_bind(MACRO_DEST_V1_FMOD + k, (int16_t)val);
            }
        }
    } else if (ui_osc_page) {
        if (osc_row == 0) {
            int32_t val = (int32_t)osc_wav[k] + e;
            if (val < 0) val = 0;
            if (val > 48) val = 48;
            if (val != (int32_t)osc_wav[k]) {
            }
            osc_wav[k] = (uint8_t)val;
            /* Map to continuous Q15 type: 0 -> Sine, 48 -> Square */
            uint32_t type = ((uint32_t)val * 32767u) / 48u;
            va_osc_set_type(&voice[k].osc, (int32_t)type);
            ui_check_macro_bind(MACRO_DEST_V1_WAVE + k, (int16_t)val);
        } else if (osc_row == 1) {
            int32_t val = (int32_t)osc_spw[k] + e;
            if (val < 0) val = 0;
            if (val > 48) val = 48;
            osc_spw[k] = (uint8_t)val;
            va_osc_set_pwm_sub(&voice[k].osc, (int32_t)val * 32767 / 48);
            ui_check_macro_bind(MACRO_DEST_V1_SPW + k, (int16_t)val);
        } else {
            int32_t val = (int32_t)osc_drf[k] + e;
            if (val < 0) val = 0;
            if (val > 48) val = 48;
            osc_drf[k] = (uint8_t)val;
            va_osc_set_drift(&voice[k].osc, (int32_t)val * 32767 / 48);
            ui_check_macro_bind(MACRO_DEST_V1_DRIFT + k, (int16_t)val);
        }
    } else if (ui_env_page) {
        if (env_row == 0) {
            int32_t val = (int32_t)voice[k].env.attack_idx + e;
            if (val < 0) val = 0;
            if (val > 48) val = 48;
            voice[k].env.attack_idx = (uint8_t)val;
            ar_envelope_set_attack_ms(&voice[k].env, ATTACK_STEP_TABLE[val]);
            ui_check_macro_bind(MACRO_DEST_V1_ATTACK + k, (int16_t)val);
        } else if (env_row == 1) {
            int32_t val = (int32_t)voice[k].env.release_idx + e;
            if (val < 0) val = 0;
            if (val > 48) val = 48;
            voice[k].env.release_idx = (uint8_t)val;
            ar_envelope_set_release_ms(&voice[k].env, ATTACK_STEP_TABLE[val]);
            ui_check_macro_bind(MACRO_DEST_V1_RELEASE + k, (int16_t)val);
        } else {
            /* Row 2: Glide mode 0=OFF, 1=ALL, 2=VEL */
            int32_t val = (int32_t)edit_glide[k] + e;
            if (val < 0) val = 0;
            if (val >= (int32_t)GLIDE_MODE_COUNT) val = (int32_t)GLIDE_MODE_COUNT - 1;
            edit_glide[k] = (uint8_t)val;
            voice[k].glide_mode = edit_glide[k];
        }
    } else if (ui_lfo_page) {
        if (ui_lfo_subpage == 0) {
            if (lfo_row == 0) {
                int32_t val = (int32_t)lfo1_dst[k] + e;
                if (val < 0) val = 0;
                if (val > 1) val = 1;
                lfo1_dst[k] = (uint8_t)val;
                voice_lfo1_set_dest(&voice_lfos, k, (uint8_t)val);
                ui_check_macro_bind(MACRO_DEST_V1_LFO1_DST + k, (int16_t)val);
            } else if (lfo_row == 1) {
                int32_t val = (int32_t)lfo1_lvl[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo1_lvl[k] = (uint8_t)val;
                voice_lfo1_set_level_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                ui_check_macro_bind(MACRO_DEST_V1_LFO1_LVL + k, (int16_t)val);
            } else {
                int32_t val = (int32_t)lfo1_pan[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo1_pan[k] = (uint8_t)val;
                voice_lfo1_set_pan_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                ui_check_macro_bind(MACRO_DEST_V1_LFO1_PAN + k, (int16_t)val);
            }
        } else if (ui_lfo_subpage == 1) {
            if (lfo_row == 0) {
                int32_t val = (int32_t)lfo1_pv_wave[k] + e;
                val %= 5;
                if (val < 0) val += 5;
                lfo1_pv_wave[k] = (uint8_t)val;
                voice_lfo_set_wave(&voice_lfos, k, 0, (voice_lfo_wave_t)lfo1_pv_wave[k]);
            } else if (lfo_row == 1) {
                if (lfo1_pv_trig[k] & 2u) {
                    int32_t val = (int32_t)lfo1_pv_div[k] + e;
                    if (val < 0) val = 0;
                    if (val >= (int32_t)CLOCK_DIV_COUNT) val = (int32_t)CLOCK_DIV_COUNT - 1;
                    lfo1_pv_div[k] = (uint8_t)val;
                    voice_lfo_set_sync_div(&voice_lfos, k, 0, lfo1_pv_div[k]);
                } else {
                    int32_t val = (int32_t)lfo1_pv_rate[k] + e;
                    if (val < 1) val = 1;
                    if (val > 250) val = 250;
                    lfo1_pv_rate[k] = (uint16_t)val;
                    voice_lfo_set_rate(&voice_lfos, k, 0, (uint32_t)lfo1_pv_rate[k] * 32767u / 250u);
                }
            } else {
                int32_t val = (int32_t)lfo1_pv_delay[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo1_pv_delay[k] = (uint8_t)val;
                voice_lfo_set_delay(&voice_lfos, k, 0, ATTACK_STEP_TABLE[lfo1_pv_delay[k]]);
            }
        } else if (ui_lfo_subpage == 2) {
            if (lfo_row == 0) {
                int32_t val = (int32_t)lfo2_tun[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo2_tun[k] = (uint8_t)val;
                voice_lfo2_set_tune_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                ui_check_macro_bind(MACRO_DEST_V1_LFO2_TUN + k, (int16_t)val);
            } else if (lfo_row == 1) {
                int32_t val = (int32_t)lfo2_pwm[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo2_pwm[k] = (uint8_t)val;
                voice_lfo2_set_sub_pwm_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                ui_check_macro_bind(MACRO_DEST_V1_LFO2_PWM + k, (int16_t)val);
            } else {
                int32_t val = (int32_t)lfo2_cut[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo2_cut[k] = (uint8_t)val;
                voice_lfo2_set_cutoff_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                ui_check_macro_bind(MACRO_DEST_V1_LFO2_CUT + k, (int16_t)val);
            }
        } else if (ui_lfo_subpage == 3) {
            if (lfo_row == 0) {
                int32_t val = (int32_t)lfo2_pv_wave[k] + e;
                val %= 5;
                if (val < 0) val += 5;
                lfo2_pv_wave[k] = (uint8_t)val;
                voice_lfo_set_wave(&voice_lfos, k, 1, (voice_lfo_wave_t)lfo2_pv_wave[k]);
            } else if (lfo_row == 1) {
                if (lfo2_pv_trig[k] & 2u) {
                    int32_t val = (int32_t)lfo2_pv_div[k] + e;
                    if (val < 0) val = 0;
                    if (val >= (int32_t)CLOCK_DIV_COUNT) val = (int32_t)CLOCK_DIV_COUNT - 1;
                    lfo2_pv_div[k] = (uint8_t)val;
                    voice_lfo_set_sync_div(&voice_lfos, k, 1, lfo2_pv_div[k]);
                } else {
                    int32_t val = (int32_t)lfo2_pv_rate[k] + e;
                    if (val < 1) val = 1;
                    if (val > 250) val = 250;
                    lfo2_pv_rate[k] = (uint16_t)val;
                    voice_lfo_set_rate(&voice_lfos, k, 1, (uint32_t)lfo2_pv_rate[k] * 32767u / 250u);
                }
            } else {
                int32_t val = (int32_t)lfo2_pv_delay[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo2_pv_delay[k] = (uint8_t)val;
                voice_lfo_set_delay(&voice_lfos, k, 1, ATTACK_STEP_TABLE[lfo2_pv_delay[k]]);
            }
        } else if (ui_lfo_subpage == 4) {
            if (lfo_row == 0) {
                int32_t val = (int32_t)lfo1_pv_trig[k] + e;
                if (val < 0) val = 0;
                if (val >= (int32_t)LFO_MODE_COUNT) val = (int32_t)LFO_MODE_COUNT - 1;
                lfo1_pv_trig[k] = (uint8_t)val;
                voice_lfo_set_retrigger(&voice_lfos, k, 0, lfo1_pv_trig[k]);
            } else if (lfo_row == 1) {
                int32_t val = (int32_t)lfo2_pv_trig[k] + e;
                if (val < 0) val = 0;
                if (val >= (int32_t)LFO_MODE_COUNT) val = (int32_t)LFO_MODE_COUNT - 1;
                lfo2_pv_trig[k] = (uint8_t)val;
                voice_lfo_set_retrigger(&voice_lfos, k, 1, lfo2_pv_trig[k]);
            }
        }
    }
}


static void ui_handle_page_encoders(void)
{
    int32_t e;
    uint32_t k;

    /* 1. ENC_SELECT: cycles active row (or active param on DELAY) */
    e = fm1_enc_take(ENC_SELECT);
    if (e) {
        if (ui_fx_page) {
            if (ui_fx_subpage == 0) {
                int32_t r = (int32_t)fx_delay_sel + e;
                r %= 5;
                if (r < 0) r += 5;
                fx_delay_sel = (uint8_t)r;
            } else {
                fx_send_row = (uint8_t)(fx_send_row ^ 1u);
            }
        } else if (ui_edit_page) {
            if (ui_edit_subpage == 0) {
                int32_t r = (int32_t)edit_voice_row + e;
                r %= 2;
                if (r < 0) r += 2;
                edit_voice_row = (uint8_t)r;
            } else {
                int32_t r = (int32_t)edit_filter_row + e;
                r %= 3;
                if (r < 0) r += 3;
                edit_filter_row = (uint8_t)r;
            }
        } else if (ui_osc_page) {
            int32_t r = (int32_t)osc_row + e;
            r %= 3;
            if (r < 0) r += 3;
            osc_row = (uint8_t)r;
        } else if (ui_env_page) {
            int32_t r = (int32_t)env_row + e;
            r %= 3;
            if (r < 0) r += 3;
            env_row = (uint8_t)r;
        } else if (ui_lfo_page) {
            if (ui_lfo_subpage == 4) {
                int32_t r = (int32_t)lfo_row + e;
                r %= 2;
                if (r < 0) r += 2;
                lfo_row = (uint8_t)r;
            } else {
                int32_t r = (int32_t)lfo_row + e;
                r %= 3;
                if (r < 0) r += 3;
                lfo_row = (uint8_t)r;
            }
        }
    }

    /* 2a. Global page: DELAY / CHORUS (FX Page 1) */
    if (ui_fx_page && ui_fx_subpage == 0) {
        e = fm1_enc_take(ENC_ALGORITHM);
        if (e) {
            if (fx_delay_sel == 0) {
                fx_delay_sync = fx_delay_sync ? 0u : 1u;
                stereo_fx_set_sync_mode(&stereo_fx, fx_delay_sync);
            } else if (fx_delay_sel == 1) {
                if (fx_delay_sync) {
                    int32_t val = (int32_t)fx_delay_div + e;
                    if (val < (int32_t)CLOCK_DELAY_DIV_MIN) val = (int32_t)CLOCK_DELAY_DIV_MIN;
                    if (val > (int32_t)CLOCK_DELAY_DIV_MAX) val = (int32_t)CLOCK_DELAY_DIV_MAX;
                    fx_delay_div = (uint8_t)val;
                    stereo_fx_set_sync_div(&stereo_fx, fx_delay_div);
                } else {
                    int32_t val = (int32_t)stereo_fx.delay_ms + (e * 10);
                    if (val < 20) val = 20;
                    if (val > 750) val = 750;
                    stereo_fx.delay_ms = (uint16_t)val;
                    stereo_fx_set_delay_ms(&stereo_fx, val);
                    ui_check_macro_bind(MACRO_DEST_DELAY_TIME, (int16_t)val);
                }
            } else if (fx_delay_sel == 2) {
                int32_t val = (int32_t)fx_feedback_pct + e;
                if (val < 0) val = 0;
                if (val > 99) val = 99;
                fx_feedback_pct = (uint8_t)val;
                stereo_fx_set_feedback(&stereo_fx, (uint32_t)val * 127u / 99u);
                ui_check_macro_bind(MACRO_DEST_DELAY_FEEDBACK, (int16_t)val);
            } else if (fx_delay_sel == 3) {
                int32_t val = (int32_t)fx_flutter_amt + e;
                if (val < 0) val = 0;
                if (val > 127) val = 127;
                fx_flutter_amt = (uint8_t)val;
                stereo_fx_set_flutter(&stereo_fx, val);
                ui_check_macro_bind(MACRO_DEST_DELAY_FLUTTER, (int16_t)val);
            } else {
                int32_t val = (int32_t)fx_chorus_mode + e;
                if (val < 0) val = 0;
                if (val >= (int32_t)JUNO_CHORUS_COUNT) val = (int32_t)JUNO_CHORUS_COUNT - 1;
                fx_chorus_mode = (uint8_t)val;
                juno_chorus_set_mode(&stereo_fx.chorus, fx_chorus_mode);
            }
        }
        for (k = 0; k < 4u; k++) fm1_enc_take(ENC_KNOB1 + k);
        return;
    }
    
    /* 2b. Global page: LFO GLOBAL (LFO Page 3) */
    /* 3. All "All" Type Pages (FX SEND, VOICE, FILTER, OSC, ENVELOPES, LFO 1, LFO 2):
     * - ENC_KNOB1..4 adjust individual voices 1..4 on active row
     * - ENC_PRESETS (and ENC_ALGORITHM) adjusts all 4 voice parameters at the same time on active row
     */
    for (k = 0; k < 4u; k++) {
        e = fm1_enc_take(ENC_KNOB1 + k);
        if (e) {
            ui_adjust_active_voice_param((uint8_t)k, e);
        }
    }

    e = fm1_enc_take(ENC_PRESETS);
    if (!e) e = fm1_enc_take(ENC_ALGORITHM);
    if (e) {
        for (k = 0; k < 4u; k++) {
            ui_adjust_active_voice_param((uint8_t)k, e);
        }
    }
}

