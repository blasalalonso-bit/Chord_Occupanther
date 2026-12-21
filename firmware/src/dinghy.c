/* SPDX-License-Identifier: GPL-3.0-only */
/* Dinghy: the smallest FM-1 firmware to build your own on. A VA oscillator on the keys, and that is all.
 * This is the file to change. Everything below it (platform.c) is done: updates, the USB rescue,
 * MIDI (USB, the TRS jack), USB audio, keys, knobs, LEDs, the screen, flash storage; the FM-1 and the SMK-37.
 *
 *   keys       play four VA voices; the notes go out over USB-MIDI too, on the MIDI channel
 *   OCT- OCT+  the octave on the main screen; page navigation in menus
 *   PRESETS    the MIDI channel: OMNI (in: all, out: 1) or 1..16 (kept in flash)
 *   MASTER     the volume (platform.c)
 *   MIDI in    notes from USB or the TRS jack play the oscillators, with their velocity; a MIDI clock shows its tempo
 *              and blinks PLAY on the beat, START / STOP light it
 *   SMK-37     the keys with velocity, the outer keys too, the pads (white keys F3..G5, lit while they sound), the
 *              pitch wheel bends +-2 semitones
 *
 * Rules of the road (the chip has no FPU and no libgcc): integers only, no float, no 64-bit division.
 * tests/host.c runs this file on a computer: the screen as a PNG, the sound as a WAV.
 * What platform.c offers: docs/API.md. The chip's rules: docs/RULES.md. */
static void app_idle(void);
#define LCD_IDLE app_idle                       /* while the screen's DMA runs: MIDI in (platform.c) */
#define APP_NAME "Chord Occupanther"        /* the rescue and the crash screen say this */
#include "platform.c"
#include "audio_pipeline.h"
#include "va_osc.c"
#include "chord_mapper.h"
#include "arpeggiator.h"
#include "arp_ui.c"
#include "sequencer.h"
#include "seq_ui.c"
#include "note_names.h"
#include "chord_recognizer.h"
#include "voice_mixer.h"
#include "clock_engine.h"
#include "stereo_fx.h"
#include <stddef.h> /* Define NULL */
#include "ar_envelope.h"
#include "attack_table.h"
#include "glide.h"
#include "voice_filter.h"
#include "juno_filter.h"
#if BOARD_SMK37
#include "smk_wheel.h"
#endif
#include "midi_kmi.h"

#include "ui_knob_grid.c"
#include "preset_manager.c"
#include "voice_lfo.c"
#include "macro_engine.h"


/* Modularized Chord Occupanther firmware (single-TU -Os build) */
#include "synth_state.h"
#include "audio_engine.c"
#include "ui_pages.c"
#include "midi_router.c"

static void app_main(void)
{
    uint32_t prev = 0, k, t_change = 0, dirty = 0;

    static const uint32_t VOICE_ENCODERS[CHORD_VOICE_COUNT] = {
        ENC_KNOB1, ENC_KNOB2, ENC_KNOB3, ENC_KNOB4
    };
    uint8_t held[27] = {0};                     /* the note each key plays */
#if BOARD_SMK37
    static const uint8_t WHITE[16] = {0, 2, 4, 6, 7, 9, 11, 12, 14, 16, 18, 19, 21, 23, 24, 26};   /* white key -> key */
    uint8_t pad_note[16] = {0}, ext_note[FM1_NKEY] = {0};
    smk_pw_t wheel = {0};
    smk_pad_events = 1;                         /* the pads as events (smk_pad_take): they play here, lit while they sound */
#endif
    chord_mapper_factory_init(&chord_mapper);
    arp_init(&arpeggiator, fm1_ms);
    arp_ui_init(&arpeggiator);
    seq_init(&sequencer, fm1_ms);
    seq_ui_init(&sequencer);
    dinghy_midi_mod_init();
    macro_system_init(&macro_sys);

    global_val_ch = set.ch;

    preset_manager_init(synth_capture_preset_params, synth_recall_preset_params);
    preset_manager_register_hooks(synth_capture_patch_full, synth_recall_patch_full,
                                  synth_capture_chord_preset, synth_recall_chord_preset,
                                  synth_capture_snapshot, synth_recall_snapshot);
    preset_manager_register_sysex_hooks(sysex_silence_voices, sysex_toast, sysex_get_midi_ch);
    voice_mixer_init(&voice_mixer);
    memset(delay_line_buffer, 0, sizeof(delay_line_buffer));
    stereo_fx_init(&stereo_fx, delay_line_buffer);
    juno_chorus_init(&stereo_fx.chorus, chorus_line_buffer);
    clock_engine_init(&clock_engine, set.tempo_bpm, fm1_ms);
    voice_lfo_system_init(&voice_lfos);
    for (k = 0; k < NV; k++) {
        va_osc_init_voice(&voice[k].osc, k);
        va_osc_init_voice(&fading_osc[k], k);
        juno_filter_init(&voice_juno_filter[k]);
        juno_filter_init(&fading_juno_filter[k]);
        juno_filter_update_coeffs(&voice_juno_filter[k]);
        juno_filter_update_coeffs(&fading_juno_filter[k]);
        ar_envelope_init(&voice[k].env);
        voice_lp_init(&voice_lp[k]);
        voice_dc_init(&voice_dc[k]);
        voice_lp_init(&fading_lp[k]);
        voice_dc_init(&fading_dc[k]);
        voice[k].note = NOTE_NONE;
        voice[k].pending_note = NOTE_NONE;
        voice[k].amp = 0;
        voice[k].gate = 0;
        voice[k].inc = 0;
        voice[k].glide_mode = GLIDE_MODE_OFF;
        voice[k].pending_vel = 100u;
        voice[k].glide.active = 0;
    }
    if (settings_load(&set, sizeof set) || (int8_t)set.oct < -2 || (int8_t)set.oct > 2 || set.ch > 16u)
        set.oct = 0, set.ch = 0;
    if (set.glide_vel_thresh < 1u || set.glide_vel_thresh > 127u)
        set.glide_vel_thresh = GLIDE_DEFAULT_VEL_THRESH;
    if (set.tempo_bpm < CLOCK_BPM_MIN || set.tempo_bpm > CLOCK_BPM_MAX)
        set.tempo_bpm = CLOCK_BPM_DEFAULT;
    clock_engine_set_bpm(&clock_engine, set.tempo_bpm);
    arp_set_tempo(&arpeggiator, set.tempo_bpm);
    seq_set_tempo(&sequencer, set.tempo_bpm);

    /* Apply the factory INIT PATCH from flash preset slot 0 so the running
     * engine state matches the stored preset (rather than hardcoded C defaults
     * that may drift). preset_manager_init() already guarantees slot 0 holds a
     * valid factory INIT PATCH. */
    execute_preset_load(0);

    patch_capture_ref();   /* applied "INIT PATCH": clean baseline for modification detection */
    /* Display non-blocking custom boot splash (~1.5 s, dismissed immediately on input) */
    uint8_t splash_active = 1u;
    uint32_t splash_start_ms = fm1_ms;
    ui_draw_splash();
    midi_note_seen = 0u;

    for (;;) {
        uint32_t keys, down, up, rel, b, lit = 0;
        uint32_t out_ch = set.ch ? set.ch - 1u : 0u, st;
        int32_t oct = (int8_t)set.oct, e;
        uint32_t base = (uint32_t)((int32_t)KEY0 + 12 * oct);
        platform_poll();

        static const uint32_t BTN_WATCH[8] = { BTN_FX, BTN_EDIT, BTN_SEL, BTN_ENV, BTN_LFO, BTN_ARP, BTN_REC, BTN_GLO };
        const ui_menu_subpage_desc_t *held_menu;
        b = fm1_input_edges(&rel);              /* buttons pressed since the last call (bit = button id) */
        for (k = 0; k < 8u; k++) {
            uint32_t btn_id = BTN_WATCH[k];
            if (b & (1u << btn_id)) {
                btn_down_time[btn_id] = fm1_ms;
                btn_long_fired[btn_id] = 0;
                btn_combo_used[btn_id] = 0;
            }
        }
        held_menu = ui_find_held_multi_menu(fm1_in.buttons);

        keys = fm1_in.notes;                    /* bit k: key k (0 = F3 .. 26 = G5) */
        down = keys & ~prev;
        up = prev & ~keys;
        prev = keys;
        for (k = 0; k < 27u; k++) {                 /* (a key stops the note it started: the octave may change meanwhile) */
#if BOARD_SMK37
            uint32_t vel = fm1_in.key_vel[SMK_KEY_F3 + k];   /* the SMK's keys feel the velocity */
#else
            uint32_t vel = 100;
#endif
            if (down >> k & 1u) {
                if (held_menu) {
                    uint32_t sub;
                    for (sub = 0; sub < held_menu->num_subpages && sub < SUBPAGE_MAX_COUNT; sub++) {
                        if (SUBPAGE_BLACK_KEYS[sub] == k) {
                            uint32_t m;
                            for (m = 0; m < UI_MULTI_MENU_COUNT; m++) {
                                if (fm1_in.buttons & (1u << UI_MULTI_MENUS[m].btn_id))
                                    btn_combo_used[UI_MULTI_MENUS[m].btn_id] = 1u;
                            }
                            ui_enter_menu_subpage(held_menu->btn_id, (uint8_t)sub);
                            break;
                        }
                    }
                } else {
                    held[k] = (uint8_t)(base + k);
                    if (seq_is_recording(&sequencer)) {
                        seq_record_note(&sequencer, held[k], vel);
                    }
                    play(held[k], vel);
                    midi_send(0x90u | out_ch, held[k], vel);
                }
            }
            if (up >> k & 1u) {
                if (held[k]) {
                    stop(held[k]);
                    midi_send(0x80u | out_ch, held[k], 0);
                    held[k] = 0;
                }
            }
        }
#if BOARD_SMK37
        while ((e = smk_extkey_take()) >= 0) {  /* the keys left and right of the FM-1's 27: key << 8 | velocity */
            uint32_t key = (uint32_t)e >> 8, vel = (uint32_t)e & 0x7Fu;
            if (key >= FM1_NKEY) continue;
            if (vel) {
                if (!held_menu) {
                    ext_note[key] = (uint8_t)(base + key - SMK_KEY_F3);
                    if (seq_is_recording(&sequencer)) {
                        seq_record_note(&sequencer, ext_note[key], vel);
                    }
                    play(ext_note[key], vel);
                    midi_send(0x90u | out_ch, ext_note[key], vel);
                }
            }
            else if (ext_note[key]) { stop(ext_note[key]); midi_send(0x80u | out_ch, ext_note[key], 0); ext_note[key] = 0; }
        }
        while ((e = smk_pad_take()) >= 0) {     /* a pad: hardware pad << 8 | velocity (0 = let go) */
            uint32_t pad = ((uint32_t)e >> 8) & 15u, vel = (uint32_t)e & 0x7Fu;
            uint32_t w = pad < 8u ? pad + 8u : pad - 8u;   /* bottom row = white keys 1-8, top row 9-16 */
            if (vel) {
                if (!held_menu) {
                    pad_note[pad] = (uint8_t)(base + WHITE[w]);
                    if (seq_is_recording(&sequencer)) {
                        seq_record_note(&sequencer, pad_note[pad], vel);
                    }
                    play(pad_note[pad], vel);
                    midi_send(0x90u | out_ch, pad_note[pad], vel);
                }
            }
            else if (pad_note[pad]) { stop(pad_note[pad]); midi_send(0x80u | out_ch, pad_note[pad], 0); pad_note[pad] = 0; }
        }
        {
            int32_t bd = smk_pw_bend(&wheel, fm1_in.wheel[0], fm1_ms);   /* 1/4096 semitone */
            wheel_bend_bd = bd;
            bend_q16 = (uint32_t)(65536 + (bd * 3785 >> 12) + (((bd * bd) >> 12) * 109 >> 12));   /* ~2^(s/12) */
        }
#endif

        if (arp_ui_is_active() && (b & ((1u << BTN_HOME) |
                               (1u << BTN_ENV)  | (1u << BTN_SEL)  |
                               (1u << BTN_SEQ)  | (1u << BTN_SAVE)))) {
            arp_ui_close();
            ui_clear_screen_on_switch();
        }
        else if (arp_ui_is_active() && fm1_enc_take(ENC_PRESETS) != 0) {
            arp_ui_close();
            ui_clear_screen_on_switch();
            preset_manager_open();
            current_menu = 7;
        }

        if (seq_ui_is_active() && (b & ((1u << BTN_HOME) |
                               (1u << BTN_ENV)  | (1u << BTN_SEL)  |
                               (1u << BTN_ARP)  | (1u << BTN_SAVE)))) {
            seq_ui_close();
            ui_clear_screen_on_switch();
        }
        else if (seq_ui_is_active() && fm1_enc_take(ENC_PRESETS) != 0) {
            seq_ui_close();
            ui_clear_screen_on_switch();
            preset_manager_open();
            current_menu = 7;
        }


        /* Button hold tracking for long-press reset / bypass (Section 4.1) */
        for (k = 0; k < 8u; k++) {
            uint32_t btn_id = BTN_WATCH[k];
            if ((fm1_in.buttons & (1u << btn_id)) && !btn_long_fired[btn_id] && !btn_combo_used[btn_id]) {
                uint32_t thresh = ui_menu_desc_for_btn(btn_id) ? SUBPAGE_LONG_PRESS_MS : SINGLE_PAGE_LONG_PRESS_MS;
                if (fm1_ms - btn_down_time[btn_id] >= thresh) {
                    btn_long_fired[btn_id] = 1;
                    if (btn_id == BTN_FX) {
                        fx_bypassed = !fx_bypassed;
                        fx_drawn = ~0u;
                    } else if (btn_id == BTN_EDIT) {
                        if (ui_edit_page) {
                            ui_reset_edit_page();
                            edit_drawn = ~0u;
                        }
                    } else if (btn_id == BTN_SEL) {
                        ui_reset_osc_page();
                        osc_drawn = ~0u;
                    } else if (btn_id == BTN_ENV) {
                        ui_reset_env_page();
                        env_drawn = ~0u;
                    } else if (btn_id == BTN_LFO) {
                        if (ui_lfo_page) {
                            ui_reset_lfo_page();
                            lfo_drawn = ~0u;
                        }
                    } else if (btn_id == BTN_ARP) {
                        arp_ui_reset();
                    } else if (btn_id == BTN_GLO) {
                        if (ui_menu_page && current_menu == 5) {
                            if (ui_glo_subpage == 2 || ui_glo_subpage == 3) {
                                /* Macro 1 (subpage 2) or Macro 2 (subpage 3): Unlink all macro parameters */
                                uint8_t m_idx = ui_glo_subpage - 2;
                                macro_slot_t *mslot = &macro_sys.slots[m_idx];
                                for (uint32_t i = 0; i < MACRO_LINKS_PER_SLOT; i++) {
                                    mslot->links[i].dest_id = MACRO_DEST_NONE;
                                    mslot->links[i].depth_pct = 0;
                                }
                                glo_drawn_hash = ~0u;
                                dirty = 1;
                                t_change = fm1_ms;
                            } else if (ui_glo_subpage == 0) {
                                /* Page0 (BEND): Reset all pitch values to zero */
                                for (int i = 0; i < 4; i++) {
                                    set.bend_depths[i] = 0;
                                    set.bend_cents[i] = 0;
                                }
                                set.bend_mode = 0u;
                                glo_drawn_hash = ~0u;
                                dirty = 1;
                                t_change = fm1_ms;
                            } else if (ui_glo_subpage == 1) {
                                /* Page1 (AFTCH): Reset modulation depth to zero */
                                /* Set all aftertouch depth parameters to zero */
                                for (int i = 0; i < 20; i++) {
                                    set.aft_depths[i] = 0;
                                }
                                glo_drawn_hash = ~0u;
                                dirty = 1;
                                t_change = fm1_ms;
                            } else if (ui_glo_subpage == 4) {
                                /* Page4 (MIDI): Reset Midi Ch, Glide Thr, and Tempo to defaults */
                                set.ch = 0;
                                set.glide_vel_thresh = GLIDE_DEFAULT_VEL_THRESH;
                                set.tempo_bpm = CLOCK_BPM_DEFAULT;
                                clock_engine_set_bpm(&clock_engine, set.tempo_bpm);
                                arp_set_tempo(&arpeggiator, set.tempo_bpm);
                                seq_set_tempo(&sequencer, set.tempo_bpm);
                                glo_drawn_hash = ~0u;
                                dirty = 1;
                                t_change = fm1_ms;
                            }
                        }
                    } else if (btn_id == BTN_REC) {
                        if (seq_ui_is_active() && sequencer.state == SEQ_STATE_STOP) {
                            seq_ui_erase_current_step();
                        }
                    }
                }
            }
        }

        if (b & (1u << BTN_HOME)) {
            ui_menu_page = 0; /* Exit UI template */
            ui_mapper_page = 1u;
            ui_edit_page = 0;
            ui_fx_page = 0;
            ui_env_page = 0;
            ui_osc_page = 0;
            ui_lfo_page = 0;
            /* Cycle to HOME menu */
            current_menu = 0;
            current_page = 0;
            selected_slot = 0;
            ui_clear_screen_on_switch();
        }
        if (b & (1u << BTN_ENV)) {
            ui_env_page = 1u;
            env_row = 0;
            ui_menu_page = 0;
            ui_mapper_page = 0;
            ui_edit_page = 0;
            ui_fx_page = 0;
            ui_osc_page = 0;
            ui_lfo_page = 0;
            current_menu = MENU_ENV;
            current_page = 0;
            ui_clear_screen_on_switch();
        }
        if (b & (1u << BTN_SEL)) {
            ui_osc_page = 1u;
            ui_menu_page = 0;
            ui_mapper_page = 0;
            ui_edit_page = 0;
            ui_fx_page = 0;
            ui_env_page = 0;
            ui_lfo_page = 0;
            current_menu = 3;
            current_page = 0;
            ui_clear_screen_on_switch();
        }
        if (b & (1u << BTN_SEQ)) {
            seq_ui_button_seq();
            ui_menu_page = 0;
            ui_osc_page = 0;
            ui_fx_page = 0;
            ui_edit_page = 0;
            ui_env_page = 0;
            ui_lfo_page = 0;
            ui_mapper_page = 0;
            current_menu = MENU_SEQ;
            current_page = 0;
            ui_clear_screen_on_switch();
        }
        /* Unified release-edge tap handler for multi-subpage menu buttons */
        for (k = 0; k < UI_MULTI_MENU_COUNT; k++) {
            const ui_menu_subpage_desc_t *m = &UI_MULTI_MENUS[k];
            uint32_t btn_id = m->btn_id;
            if ((rel & (1u << btn_id)) && !btn_long_fired[btn_id] && !btn_combo_used[btn_id]) {
                uint8_t cur_sub = 0;
                if (ui_is_in_menu(btn_id, &cur_sub)) {
                    ui_enter_menu_subpage(btn_id, (uint8_t)((cur_sub + 1u) % m->num_subpages));
                } else {
                    ui_enter_menu_subpage(btn_id, 0u);
                }
            }
        }
        if (preset_manager_is_active()) {
            if (b & ((1u << BTN_HOME) |
                     (1u << BTN_ENV)  | (1u << BTN_SEL)  |
                     (1u << BTN_SEQ)  | (1u << BTN_ARP))) {
                preset_manager_close();
                ui_clear_screen_on_switch();
            } else {
                preset_manager_handle_buttons(b);
                if (!preset_manager_is_active()) {
                    current_menu = 0;
                    ui_menu_page = 0;
                    ui_clear_screen_on_switch();
                }
            }
        } else {
            if (b & (1u << BTN_SAVE)) {
                preset_manager_open();
                ui_menu_page = 1;
                ui_osc_page = 0;
                ui_fx_page = 0;
                ui_edit_page = 0;
                ui_env_page = 0;
                ui_lfo_page = 0;
                ui_mapper_page = 0;
                current_menu = 7;
                ui_clear_screen_on_switch();
            } else {
                int32_t quick_enc = fm1_enc_take(ENC_PRESETS);
                if (quick_enc) {
                    preset_category_t cat = PRESET_CAT_PATCH;
                    if (ui_edit_page) cat = PRESET_CAT_EDIT;
                    else if (ui_fx_page) cat = PRESET_CAT_FX;
                    else if (ui_osc_page) cat = PRESET_CAT_OSC;
                    else if (ui_env_page) cat = PRESET_CAT_ENV;
                    else if (ui_lfo_page) cat = PRESET_CAT_LFO;
                    else if (ui_mapper_page) cat = PRESET_CAT_CHORD;
                    else if (current_menu == 5) cat = PRESET_CAT_GLOBAL;
                    else if (current_menu == 0) cat = PRESET_CAT_CHORD;

                    preset_manager_open_category(cat);
                    ui_menu_page = 1;
                    ui_osc_page = 0;
                    ui_fx_page = 0;
                    ui_edit_page = 0;
                    ui_env_page = 0;
                    ui_lfo_page = 0;
                    ui_mapper_page = 0;
                    current_menu = 7;
                    ui_clear_screen_on_switch();
                }
            }
        }
        if (b & (1u << BTN_ARP)) {
            arp_ui_button_arp();
            /* Clear other screens and reset menu state */
            ui_menu_page = 0;
            ui_edit_page = 0;
            ui_fx_page = 0;
            ui_env_page = 0;
            ui_osc_page = 0;
            ui_lfo_page = 0;
            ui_mapper_page = 0;
            ui_clear_screen_on_switch();
            /* ARP menu: single page, current_menu = 9 */
            current_menu = 9;
            current_page = 0;
        }
        if (seq_ui_is_active()) {
            if (b & (1u << BTN_OCT_UP)) {
                seq_ui_step_next();
            }
            if (b & (1u << BTN_OCT_DOWN)) {
                seq_ui_step_prev();
            }
        }
        if (ui_menu_page && current_menu == 5 && ui_glo_subpage == 4) {
            if (b & (1u << BTN_OCT_UP)) {
                if (glo_midi_sel == 0) {
                    if (set.ch < 16) set.ch++; else set.ch = 0;
                } else if (glo_midi_sel == 1) {
                    if (set.glide_vel_thresh < 127u) set.glide_vel_thresh++;
                } else {
                    if (set.tempo_bpm < CLOCK_BPM_MAX) set.tempo_bpm++;
                    clock_engine_set_bpm(&clock_engine, set.tempo_bpm);
                    arp_set_tempo(&arpeggiator, set.tempo_bpm);
                    seq_set_tempo(&sequencer, set.tempo_bpm);
                }
                dirty = 1;
                t_change = fm1_ms;
                glo_drawn_hash = ~0u;
            }
            if (b & (1u << BTN_OCT_DOWN)) {
                if (glo_midi_sel == 0) {
                    if (set.ch > 0) set.ch--; else set.ch = 16;
                } else if (glo_midi_sel == 1) {
                    if (set.glide_vel_thresh > 1u) set.glide_vel_thresh--;
                } else {
                    if (set.tempo_bpm > CLOCK_BPM_MIN) set.tempo_bpm--;
                    clock_engine_set_bpm(&clock_engine, set.tempo_bpm);
                    arp_set_tempo(&arpeggiator, set.tempo_bpm);
                    seq_set_tempo(&sequencer, set.tempo_bpm);
                }
                dirty = 1;
                t_change = fm1_ms;
                glo_drawn_hash = ~0u;
            }
        }
        if ((b & (1u << BTN_PLAY)) && !preset_manager_is_active()) {
            if (seq_ui_is_active() || sequencer.state != SEQ_STATE_STOP) {
                seq_ui_button_play();
            } else {
                arp_ui_button_play();
            }
        }
        if ((b & (1u << BTN_REC)) && !preset_manager_is_active()) {
            seq_ui_button_rec();
        }
        if (!arp_ui_is_active() && !seq_ui_is_active()) {
        if (preset_manager_is_active()) {
            preset_manager_handle_encoders();
        } else if (ui_fx_page || ui_edit_page || ui_osc_page || ui_env_page || ui_lfo_page) {
            ui_handle_page_encoders();
        }

        if (ui_mapper_page) {
            int32_t sel_e = fm1_enc_take(ENC_SELECT);
            int32_t alg_e = fm1_enc_take(ENC_ALGORITHM);
            e = sel_e ? sel_e : alg_e;
            if (e) {
                int32_t target = (int32_t)mapper_input_note + e;
                if (target < CHORD_TRIGGER_FIRST) target = CHORD_TRIGGER_FIRST;
                if (target > CHORD_TRIGGER_LAST) target = CHORD_TRIGGER_LAST;
                mapper_input_note = (uint32_t)target;
                last_note = 255u; /* Switch to manual edit mode */
            }
        }

        for (k = 0; k < CHORD_VOICE_COUNT; k++) {
            if (!ui_mapper_page)
                continue;
            e = fm1_enc_take(VOICE_ENCODERS[k]);
            if (!e)
                continue;
            
            if (fm1_in.buttons & (1u << BTN_OCT_DOWN)) {
                /* OCT- held: every detent jumps the voice up/down 12 semitones */
                int32_t semitones = 12 * (e < 0 ? -1 : 1);
                for (int32_t step = 0; step < (e < 0 ? -e : e); step++) {
                    chord_mapper_adjust(&chord_mapper, mapper_input_note, k, semitones);
                }
            } else if (fm1_in.buttons & (1u << BTN_OCT_UP)) {
                /* OCT+ held: shortcut helpers */
                for (int32_t step = 0; step < (e < 0 ? -e : e); step++) {
                    int32_t dir = (e > 0) ? 1 : -1;
                    if (k == 0) chord_shortcut_invert_octave(&chord_mapper, mapper_input_note, dir);
                    else if (k == 1) chord_shortcut_set_third_sus(&chord_mapper, mapper_input_note, dir);
                    else if (k == 2) chord_shortcut_set_fifth(&chord_mapper, mapper_input_note, dir);
                    else if (k == 3) chord_shortcut_set_ext(&chord_mapper, mapper_input_note, dir);
                }
            } else {
                chord_mapper_adjust(&chord_mapper, mapper_input_note, k, e);
            }
            
            // Mark state dirty, force UI refresh
            dirty = 1;
            
            // Re-queue / preview if note is active
            if (mapper_input_note == current_trigger && current_trigger >= CHORD_TRIGGER_FIRST && current_trigger <= CHORD_TRIGGER_LAST) {
                int8_t tmp_notes[CHORD_VOICE_COUNT];
                chord_mapper_get(&chord_mapper, current_trigger, tmp_notes);
                if (arpeggiator.mode != ARP_OFF) {
                    arp_trigger(&arpeggiator, current_trigger, tmp_notes);
                } else {
                    queue_voice_transition(tmp_notes, arp_velocity);
                }
            }
        }
        if (ui_menu_page && current_menu == 5) {
            if (ui_glo_subpage == 4) {
                /* Subpage 4: MIDI (0 = Midi Ch, 1 = Glide Thr, 2 = Tempo) */
                for (k = 0; k < 4u; k++) {
                    (void)fm1_enc_take(ENC_KNOB1 + k);
                }
                e = fm1_enc_take(ENC_SELECT);
                if (e) {
                    int32_t s = (int32_t)glo_midi_sel + e;
                    s %= 3;
                    if (s < 0) s += 3;
                    glo_midi_sel = (uint8_t)s;
                    glo_drawn_hash = ~0u;
                }
                e = fm1_enc_take(ENC_ALGORITHM);
                if (e) {
                    if (glo_midi_sel == 0) {
                        int32_t c = (int32_t)set.ch + e;
                        if (c < 0) c = 0;
                        if (c > 16) c = 16;
                        set.ch = (uint8_t)c;
                    } else if (glo_midi_sel == 1) {
                        int32_t t = (int32_t)set.glide_vel_thresh + e;
                        if (t < 1) t = 1;
                        if (t > 127) t = 127;
                        set.glide_vel_thresh = (uint8_t)t;
                    } else {
                        int32_t bpm = (int32_t)set.tempo_bpm + e;
                        if (bpm < (int32_t)CLOCK_BPM_MIN) bpm = (int32_t)CLOCK_BPM_MIN;
                        if (bpm > (int32_t)CLOCK_BPM_MAX) bpm = (int32_t)CLOCK_BPM_MAX;
                        set.tempo_bpm = (uint16_t)bpm;
                        clock_engine_set_bpm(&clock_engine, set.tempo_bpm);
                        arp_set_tempo(&arpeggiator, set.tempo_bpm);
                        seq_set_tempo(&sequencer, set.tempo_bpm);
                    }
                    dirty = 1;
                    t_change = fm1_ms;
                    glo_drawn_hash = ~0u;
                }
            } else if (ui_glo_subpage == 0) {
                /* Subpage 0: BEND */
                (void)fm1_enc_take(ENC_SELECT);
                e = fm1_enc_take(ENC_ALGORITHM);
                if (e) {
                    set.bend_mode ^= 1u;
                    glo_drawn_hash = ~0u;
                    dirty = 1;
                    t_change = fm1_ms;
                }
                for (k = 0; k < 4u; k++) {
                    e = fm1_enc_take(ENC_KNOB1 + k);
                    if (e) {
                        if (set.bend_mode == 0u) {
                            int32_t nd = (int32_t)set.bend_depths[k] + e;
                            if (nd < -12) nd = -12;
                            if (nd > 12) nd = 12;
                            set.bend_depths[k] = (int8_t)nd;
                        } else {
                            set.bend_cents[k] = bend_cents_step(set.bend_cents[k], (int8_t)e);
                        }
                        glo_drawn_hash = ~0u;
                        dirty = 1;
                        t_change = fm1_ms;
                    }
                }
            } else if (ui_glo_subpage == 1) {
                /* Subpage 1: AFTCH */
                e = fm1_enc_take(ENC_SELECT);
                if (e) {
                    glo_macro_sel = (glo_macro_sel == 0) ? 1u : 0u;
                    glo_drawn_hash = ~0u;
                }
                e = fm1_enc_take(ENC_ALGORITHM);
                if (e) {
                    if (glo_macro_sel > 0) {
                        int32_t msel = (int32_t)(glo_macro_sel - 1) + e;
                        msel %= 5;
                        if (msel < 0) msel += 5;
                        glo_macro_sel = (uint8_t)(msel + 1);
                        glo_drawn_hash = ~0u;
                    }
                }
                uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
                for (k = 0; k < 4u; k++) {
                    e = fm1_enc_take(ENC_KNOB1 + k);
                    if (e) {
                        uint32_t link_idx = cur_grp * 4u + k;
                        if (link_idx < 18u) {
                            set.aft_depths[link_idx] = aft_amt_step(set.aft_depths[link_idx], (int8_t)e);
                            glo_drawn_hash = ~0u;
                        }
                    }
                }
            } else {
                /* Macro 1 (ui_glo_subpage == 2) or Macro 2 (ui_glo_subpage == 3) */
                uint8_t m_idx = ui_glo_subpage - 2;
                macro_slot_t *mslot = &macro_sys.slots[m_idx];

                /* ENC_SELECT: toggles between Source CC focus (0) and Links focus (1).
 * Does NOT jump between link groups - that is ENC_ALGORITHM's job. */
                e = fm1_enc_take(ENC_SELECT);
                if (e) {
                    glo_macro_sel = (glo_macro_sel == 0) ? 1u : 0u;
                    glo_drawn_hash = ~0u;
                }

                /* ENC_ALGORITHM: adjusts Source CC number (1..16) when on focus 0,
 * or cycles to next link group when on link focus */
                e = fm1_enc_take(ENC_ALGORITHM);
                if (e) {
                    if (glo_macro_sel == 0) {
                        int32_t ncc = (int32_t)mslot->cc_source + e;
                        if (ncc < 1) ncc = 1;
                        if (ncc > 16) ncc = 16;
                        mslot->cc_source = (uint8_t)ncc;
                        glo_drawn_hash = ~0u;
                    } else {
                        /* Jump to next link group cyclically when on link focus */
                        int32_t msel = (int32_t)glo_macro_sel + e;
                        msel %= 4;
                        if (msel < 0) msel += 4;
                        glo_macro_sel = (uint8_t)msel;
                        glo_drawn_hash = ~0u;
                    }
                }

                /* KNOB1..4: adjust depth amount for each of the 4 slots in the active link group.
 * Works regardless of whether Src_CC or Links are focused.
 * Setting depth to 0% effectively unlinks the parameter from Macro. */
                uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
                for (k = 0; k < 4u; k++) {
                    e = fm1_enc_take(ENC_KNOB1 + k);
                    if (e) {
                        uint32_t link_idx = cur_grp * 4u + k;
                        macro_link_t *lnk = &mslot->links[link_idx];
                        if (lnk->dest_id != MACRO_DEST_NONE) {
                            int32_t nd = (int32_t)lnk->depth_pct + (e * 5);
                            if (nd < -100) nd = -100;
                            if (nd > 100) nd = 100;
                            lnk->depth_pct = (int8_t)nd;
                            glo_drawn_hash = ~0u;
                        }
                    }
                }
            }
        }

        /* Menu system encoder binding: Encoders 1-4 adjust slot values */
        }

        midi_in();
        clock_engine_poll(&clock_engine, fm1_ms);
        if (clk_bpm && fm1_ms - clk_t0 > 2000u) clk_bpm = 0, clk_run = 0;   /* the clock has stopped coming */
        arp_poll(&arpeggiator, fm1_ms);
        seq_poll(&sequencer, fm1_ms);
        const ui_menu_subpage_desc_t *overlay_menu =
            (!splash_active && held_menu && (fm1_ms - btn_down_time[held_menu->btn_id] >= SUBPAGE_HOLD_OVERLAY_MS)) ? held_menu : NULL;
        if (!overlay_menu && subpage_overlay_active) {
            subpage_overlay_active = 0u;
            subpage_overlay_drawn = ~0u;
            ui_clear_screen_on_switch();
        } else if (overlay_menu) {
            subpage_overlay_active = 1u;
        }
        arp_ui_run();
        if (arpeggiator.tempo_bpm != set.tempo_bpm) {
            uint32_t new_bpm = arpeggiator.tempo_bpm;
            if (new_bpm < CLOCK_BPM_MIN) new_bpm = CLOCK_BPM_MIN;
            if (new_bpm > CLOCK_BPM_MAX) new_bpm = CLOCK_BPM_MAX;
            set.tempo_bpm = (uint16_t)new_bpm;
            clock_engine_set_bpm(&clock_engine, new_bpm);
            seq_set_tempo(&sequencer, new_bpm);
            dirty = 1;
            t_change = fm1_ms;
        }
        seq_ui_run();
        arp_apply_events();
        seq_apply_events();

        oct = (int8_t)set.oct;
        base = (uint32_t)((int32_t)KEY0 + 12 * oct);
        for (k = 0; k < NV; k++)                /* what sounds, on the keys of this octave */
            if (voice[k].gate && voice[k].note >= 0 &&
                (uint32_t)voice[k].note >= base && (uint32_t)voice[k].note < base + 27u)
                lit |= 1u << (voice[k].note - base);
        if (held_menu) {
            uint8_t active_sub = 0xFFu;
            uint8_t cur_sub = 0;
            if (ui_is_in_menu(held_menu->btn_id, &cur_sub))
                active_sub = cur_sub;
            for (k = 0; k < 27u; k++) {
                fm1_led_key(KEY_LED(k), 0);
                fm1_led_key_glow(KEY_LED(k), 0);
            }
            for (k = 0; k < held_menu->num_subpages && k < SUBPAGE_MAX_COUNT; k++) {
                uint32_t key_idx = SUBPAGE_BLACK_KEYS[k];
                fm1_led_key_glow(KEY_LED(key_idx), 1);
                if (k == active_sub)
                    fm1_led_key(KEY_LED(key_idx), 1);
            }
        } else {
            for (k = 0; k < 27u; k++) {
                fm1_led_key_glow(KEY_LED(k), 0);
                fm1_led_key(KEY_LED(k), lit >> k & 1u);
            }
        }
        fm1_led_key(BTN_OCT_DOWN, 0);
        fm1_led_key(BTN_OCT_UP, 0);
        /* ---- Menu button backlight: ON when menu active, blink when this menu selected ---- */
        if (ui_menu_page) {
            uint32_t blink = (fm1_ms / 400u) & 1u;
            fm1_led_key(BTN_FX, (current_menu == MENU_FX) ? blink : 1);
            fm1_led_key(BTN_ENV, (current_menu == MENU_ENV) ? blink : 1);
            fm1_led_key(BTN_SEL, (current_menu == MENU_OSC) ? blink : 1);
            fm1_led_key(BTN_GLO, (current_menu == MENU_GLO) ? blink : 1);
            fm1_led_key(BTN_EDIT, (current_menu == MENU_EDIT) ? blink : 1);
            fm1_led_key(BTN_HOME, (current_menu == MENU_HOME) ? blink : 1);
            fm1_led_key(BTN_SAVE, (current_menu == MENU_SAVE) ? blink : 1);
            fm1_led_key(BTN_LFO, (current_menu == MENU_LFO) ? blink : 1);
            fm1_led_key(BTN_ARP, (current_menu == MENU_ARP) ? blink : 1);
            fm1_led_key(BTN_SEQ, (current_menu == MENU_SEQ) ? blink : 1);
        }

        /* ---- BTN_PLAY: tempo-synchronized blink ---- */
        uint32_t play_blink = 0;
        if (clk_bpm) {
            uint32_t beat_interval = 60000000u / clk_bpm;   /* µs per beat at given BPM */
            play_blink = (fm1_ms * 1000u) % beat_interval < beat_interval / 2u;
        } else {
            /* No clock: 1 Hz fallback blink */
            play_blink = (fm1_ms / 500u) & 1u;
        }
        fm1_led_key(BTN_PLAY, play_blink);

/* ---- OCT- / OCT+ backlight linked to LFO rates ---- */
        /* Skip blinking when in patch/snapshot save pages */
        bool in_save_page = (g_ui_state == UI_STATE_SAVE_NAME || g_ui_state == UI_STATE_SAVE_CONFIRM);

        /* OCT- linked to LFO1 rate */
        if (!in_save_page) {
            uint32_t lfo1_rate = lfo1_rate_hz10 ? lfo1_rate_hz10 : 1;
            uint32_t blink_interval = 60000000u / lfo1_rate;   /* µs per Hz×10 */
            uint32_t oct_down_blink = (fm1_ms * 1000u) % blink_interval < blink_interval / 2u;
            fm1_led_key(BTN_OCT_DOWN, oct_down_blink);
        } else {
            fm1_led_key(BTN_OCT_DOWN, 1);   /* solid ON when saving */
        }

        /* OCT+ linked to LFO2 rate */
        if (!in_save_page) {
            uint32_t lfo2_rate = lfo2_rate_hz10 ? lfo2_rate_hz10 : 1;
            uint32_t blink_interval = 60000000u / lfo2_rate;   /* µs per Hz×10 */
            uint32_t oct_up_blink = (fm1_ms * 1000u) % blink_interval < blink_interval / 2u;
            fm1_led_key(BTN_OCT_UP, oct_up_blink);
        } else {
            fm1_led_key(BTN_OCT_UP, 1);   /* solid ON when saving */
        }

#if BOARD_SMK37
        if (held_menu) {
            uint8_t active_sub = 0xFFu;
            uint8_t cur_sub = 0;
            if (ui_is_in_menu(held_menu->btn_id, &cur_sub))
                active_sub = cur_sub;
            for (k = 0; k < 16u; k++) {
                if (k < held_menu->num_subpages) {
                    if (k == active_sub)
                        padled_set(k, 0, 140, 160);
                    else
                        padled_set(k, 0, 28, 36);
                } else {
                    padled_set(k, 0, 0, 0);
                }
            }
        } else {
            for (k = 0; k < 16u; k++) {             /* a pad glows lilac while its key sounds */
                uint32_t w = k < 8u ? k + 8u : k - 8u, on = lit >> WHITE[w] & 1u;
                padled_set(k, on ? 90 : 4, on ? 60 : 2, on ? 128 : 8);
            }
        }
        padled_flush();                         /* (sends only what changed) */
#endif

        idle_ok = 1;                            /* the drawing below may read MIDI meanwhile (LCD_IDLE) */
        if (splash_active) {
            if (down || b || midi_note_seen || (fm1_ms - splash_start_ms >= 1500u)) {
                splash_active = 0u;
                ui_clear_screen_on_switch();
            }
        }
        if (!splash_active) {
            if (ui_edit_page) {
                uint32_t blink_on = (fm1_ms / 400u) & 1u;
                draw_edit_screen(blink_on);
            } else if (ui_env_page) {
                uint32_t blink_on = (fm1_ms / 400u) & 1u;
                draw_env_screen(blink_on);
            } else if (ui_fx_page) {
                uint32_t blink_on = (fm1_ms / 400u) & 1u;
                draw_fx_screen(blink_on);
            } else if (ui_osc_page) {
                uint32_t blink_on = (fm1_ms / 400u) & 1u;
                draw_osc_screen(blink_on);
            } else if (ui_lfo_page) {
                uint32_t blink_on = (fm1_ms / 400u) & 1u;
                draw_lfo_screen(blink_on);
            } else if (ui_menu_page) {
                /* Render the menu page */
                if (current_menu == 7) { /* SAVE */
                    uint32_t blink_on = (fm1_ms / 400u) & 1u;
                    draw_save_screen(blink_on);
                } else if (current_menu == 5) { /* GLO / MIDI */
                    uint32_t blink_on = (fm1_ms / 400u) & 1u;
                    draw_glo_screen(blink_on);
                }
                ui_menu_page_drawn = 1u;
            } else if (arp_ui_is_active() || seq_ui_is_active()) {
                /* ARP / SEQ already rendered in arp_ui_run() / seq_ui_run() */
            } else {
                int8_t notes[CHORD_VOICE_COUNT];
                uint32_t display_input = last_note < 128u ? last_note : mapper_input_note;
                chord_mapper_get(&chord_mapper, display_input, notes);
                st = mapper_input_note ^ (last_note << 8) ^ lit;
                for (k = 0; k < CHORD_VOICE_COUNT; k++)
                    st = st * 33u ^ (uint8_t)notes[k];
                if (patch_is_modified()) st ^= 0x40000000u;   /* redraw HOME when modified state toggles */
                if (st != home_drawn) {
                    draw_home(lit);
                    home_drawn = st;
                }
            }
            draw_battery_indicator();
            draw_toast_overlay();
            if (overlay_menu) {
                draw_subpage_overlay(overlay_menu);
            }
        }

        idle_ok = 0;

        if (dirty && quiet() && fm1_ms - t_change > 2000u) {   /* 2 s after the change, when silent (an erase stalls the sound) */
            settings_save(&set, sizeof set);
            dirty = 0;
        }
    }
}
