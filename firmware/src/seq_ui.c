/* SPDX-License-Identifier: GPL-3.0-only */
#include "seq_ui.h"
#include "ui_framework.h"
#include "ui_knob_grid.h"
#include <stdbool.h>
#include <stddef.h>

static bool seq_menu_active = false;
static uint8_t seq_menu_param_sel = 0;   /* 0 = State, 1 = TimeSig, 2 = Bars, 3 = Subdiv */
static uint8_t cur_state = SEQ_STATE_STOP;
static uint8_t cur_time_sig = SEQ_TIME_SIG_4_4;
static uint8_t cur_bars = 1u;
static uint8_t cur_subdiv = SEQ_SUBDIV_16TH;
static uint32_t seq_drawn_hash = ~0u;

static sequencer_t *g_seq = NULL;

bool seq_ui_is_active(void) { return seq_menu_active; }

void seq_ui_invalidate(void)
{
    seq_drawn_hash = ~0u;
}

void seq_ui_init(sequencer_t *seq_inst)
{
    g_seq = seq_inst;
    if (g_seq) {
        cur_state = (uint8_t)g_seq->state;
        cur_time_sig = (uint8_t)g_seq->time_sig;
        cur_bars = g_seq->bars;
        cur_subdiv = (uint8_t)g_seq->subdiv;
    } else {
        cur_state = SEQ_STATE_STOP;
        cur_time_sig = SEQ_TIME_SIG_4_4;
        cur_bars = 1u;
        cur_subdiv = SEQ_SUBDIV_16TH;
    }
    seq_menu_active = false;
    seq_menu_param_sel = 0;
    seq_drawn_hash = ~0u;
}

void seq_ui_reset(void)
{
    cur_state = SEQ_STATE_STOP;
    cur_time_sig = SEQ_TIME_SIG_4_4;
    cur_bars = 1u;
    cur_subdiv = SEQ_SUBDIV_16TH;
    if (g_seq) {
        seq_set_state(g_seq, SEQ_STATE_STOP);
        seq_set_time_sig(g_seq, SEQ_TIME_SIG_4_4);
        seq_set_bars(g_seq, 1u);
        seq_set_subdiv(g_seq, SEQ_SUBDIV_16TH);
    }
    seq_drawn_hash = ~0u;
}

void seq_ui_close(void)
{
    if (seq_menu_active) {
        if (g_seq) {
            seq_set_state(g_seq, (seq_state_t)cur_state);
            seq_set_time_sig(g_seq, (seq_time_sig_t)cur_time_sig);
            seq_set_bars(g_seq, cur_bars);
            seq_set_subdiv(g_seq, (seq_subdiv_t)cur_subdiv);
        }
        seq_menu_active = false;
        seq_drawn_hash = ~0u;
    }
}

void seq_ui_button_seq(void)
{
    if (seq_menu_active) {
        seq_ui_close();
    } else {
        if (g_seq) {
            cur_state = (uint8_t)g_seq->state;
            cur_time_sig = (uint8_t)g_seq->time_sig;
            cur_bars = g_seq->bars;
            cur_subdiv = (uint8_t)g_seq->subdiv;
        }
        seq_menu_param_sel = 0;
        seq_drawn_hash = ~0u;
        seq_menu_active = true;
    }
}

void seq_ui_button_play(void)
{
    if (!g_seq) return;
    if (g_seq->state == SEQ_STATE_PLAY) {
        seq_set_state(g_seq, SEQ_STATE_STOP);
    } else {
        seq_set_state(g_seq, SEQ_STATE_PLAY);
    }
    cur_state = (uint8_t)g_seq->state;
    seq_drawn_hash = ~0u;
}

void seq_ui_button_rec(void)
{
    if (!g_seq) return;
    if (g_seq->state == SEQ_STATE_REC) {
        seq_set_state(g_seq, SEQ_STATE_STOP);
    } else {
        seq_set_state(g_seq, SEQ_STATE_REC);
    }
    cur_state = (uint8_t)g_seq->state;
    seq_drawn_hash = ~0u;
}

void seq_ui_step_next(void)
{
    if (!g_seq) return;
    seq_step_next(g_seq);
    seq_drawn_hash = ~0u;
}

void seq_ui_step_prev(void)
{
    if (!g_seq) return;
    seq_step_prev(g_seq);
    seq_drawn_hash = ~0u;
}

void seq_ui_erase_current_step(void)
{
    if (!g_seq) return;
    seq_erase_current_step(g_seq);
    seq_drawn_hash = ~0u;
}


static void seq_ui_draw(void)
{
    if (g_seq) {
        cur_state = (uint8_t)g_seq->state;
    }

    uint8_t cur_step = g_seq ? g_seq->current_step : 0u;
    uint8_t total_steps = g_seq ? seq_get_total_steps(g_seq) : 16u;

    uint32_t hash = (uint32_t)(cur_state & 3u) |
                    ((uint32_t)(cur_time_sig & 3u) << 2) |
                    ((uint32_t)(cur_bars & 7u) << 4) |
                    ((uint32_t)(cur_subdiv & 3u) << 7) |
                    ((uint32_t)(seq_menu_param_sel & 3u) << 9) |
                    ((uint32_t)(cur_step & 63u) << 11) |
                    ((uint32_t)(total_steps & 63u) << 17);

    if (seq_drawn_hash == hash)
        return;

    int full_redraw = (seq_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_BG);
        ui_draw_header("SEQUENCER");
    }

    /* Row 0: State at Y = 54 */
    {
        uint16_t st_col = (cur_state == SEQ_STATE_REC) ? UI_DANGER :
                          (cur_state == SEQ_STATE_PLAY) ? UI_OK :
                          (seq_menu_param_sel == 0) ? UI_ACCENT : UI_TEXT;
        ui_draw_list_row(54, "State", SEQ_STATE_NAMES[cur_state < 3 ? cur_state : 0],
                         seq_menu_param_sel == 0, st_col);
    }

    /* Row 1: Time Signature at Y = 90 */
    ui_draw_list_row(90, "TimeSig", SEQ_TIME_SIG_NAMES[cur_time_sig < SEQ_TIME_SIG_COUNT ? cur_time_sig : 0],
                     seq_menu_param_sel == 1,
                     (seq_menu_param_sel == 1) ? UI_ACCENT : UI_TEXT);

    /* Row 2: Bars at Y = 126 */
    {
        char bars_str[8];
        bars_str[0] = (char)('0' + (cur_bars % 10u));
        bars_str[1] = '\0';
        ui_draw_list_row(126, "Bars", bars_str, seq_menu_param_sel == 2,
                         (seq_menu_param_sel == 2) ? UI_ACCENT : UI_TEXT);
    }

    /* Row 3: Subdivision at Y = 162 */
    ui_draw_list_row(162, "Subdiv", SEQ_SUBDIV_NAMES[cur_subdiv < SEQ_SUBDIV_COUNT ? cur_subdiv : 0],
                     seq_menu_param_sel == 3,
                     (seq_menu_param_sel == 3) ? UI_ACCENT : UI_TEXT);

    /* Step Counter badge [00|16] at bottom right */
    {
        char step_buf[16];
        step_buf[0] = '[';
        step_buf[1] = (char)('0' + ((cur_step / 10u) % 10u));
        step_buf[2] = (char)('0' + (cur_step % 10u));
        step_buf[3] = '|';
        step_buf[4] = (char)('0' + ((total_steps / 10u) % 10u));
        step_buf[5] = (char)('0' + (total_steps % 10u));
        step_buf[6] = ']';
        step_buf[7] = '\0';

        cv_begin(74, 24, UI_BG);
        cv_round_rect(0, 0, 70, 22, 4, UI_CARD);
        cv_rect_outline(0, 0, 70, 22, UI_DANGER);
        int32_t sw = text_w(&FONT_S, step_buf);
        cv_text((70 - sw) / 2, 3, &FONT_S, step_buf, UI_DANGER);
        cv_blit(160, 204);
    }

    seq_drawn_hash = hash;
}

void seq_ui_handle_encoders(void)
{
    /* SELECT – jump between the parameters */
    int e = fm1_enc_take(ENC_SELECT);
    if (e) {
        int32_t sel = (int32_t)seq_menu_param_sel + e;
        sel %= 4;
        if (sel < 0) sel += 4;
        seq_menu_param_sel = (uint8_t)sel;
    }

    /* ALGORITHM – change the selected parameter */
    e = fm1_enc_take(ENC_ALGORITHM);
    if (e) {
        if (seq_menu_param_sel == 0) {          /* State */
            int32_t s = (int32_t)cur_state + e;
            if (s < 0) s = 0;
            if (s > 2) s = 2;
            cur_state = (uint8_t)s;
            if (g_seq)
                seq_set_state(g_seq, (seq_state_t)cur_state);
        } else if (seq_menu_param_sel == 1) {   /* TimeSig */
            int32_t ts = (int32_t)cur_time_sig + e;
            ts %= (int32_t)SEQ_TIME_SIG_COUNT;
            if (ts < 0) ts += SEQ_TIME_SIG_COUNT;
            cur_time_sig = (uint8_t)ts;
            if (g_seq)
                seq_set_time_sig(g_seq, (seq_time_sig_t)cur_time_sig);
        } else if (seq_menu_param_sel == 2) {   /* Bars */
            int16_t b_val = (int16_t)cur_bars + e;
            if (b_val < 1) b_val = 1;
            if (b_val > 4) b_val = 4;
            cur_bars = (uint8_t)b_val;
            if (g_seq)
                seq_set_bars(g_seq, cur_bars);
        } else if (seq_menu_param_sel == 3) {   /* Subdiv */
            int32_t sub = (int32_t)cur_subdiv + e;
            sub %= (int32_t)SEQ_SUBDIV_COUNT;
            if (sub < 0) sub += SEQ_SUBDIV_COUNT;
            cur_subdiv = (uint8_t)sub;
            if (g_seq)
                seq_set_subdiv(g_seq, (seq_subdiv_t)cur_subdiv);
        }
    }
}

void seq_ui_run(void)
{
    if (seq_menu_active) {
        seq_ui_draw();
        seq_ui_handle_encoders();
    }
}
