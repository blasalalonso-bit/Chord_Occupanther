/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther — shared synth, voice, DSP, and UI state (included by dinghy.c). */
#pragma once

/* Diagnostic: set to 1 to bypass the envelope-to-sample multiplication while
 * keeping the envelope state machine ticking. Isolates env math vs. env state. */
#ifndef VOICE_ENV_BYPASS
#define VOICE_ENV_BYPASS 0
#endif

/* ---- pitch table: phase steps for MIDI 120..131; lower notes shift right */
static const uint32_t INC_C9[12] = {
    815363807u, 863847862u, 915214929u, 969636441u, 1027294024u, 1088380105u,
    1153098554u, 1221665363u, 1294309365u, 1371273005u, 1452813141u, 1539201906u};

/* ---- the sound (runs in the audio ISR: keep it short, no flash, no screen) */
#define NV 4u                                   /* voices */
static struct {
    volatile uint32_t inc;                      /* phase step per frame: f * 2^32 / 44100 (unbent) */
    volatile int32_t gate;                      /* target level, Q15: 0 = released */
    int32_t velocity; // Persistent note velocity amplitude scalar
    int32_t amp;                                /* envelope level scaled by velocity gate */
    ar_envelope_t env;
    va_osc_t osc;
    volatile int8_t note;
    volatile uint32_t pending_inc;
    volatile int32_t pending_gate;
    volatile int8_t pending_note;
    volatile uint8_t pending_vel; /* raw MIDI velocity 1..127 for velocity-gated glide */
    uint8_t glide_mode;           /* glide_mode_t: 0=OFF, 1=ALL, 2=VEL_LOW */
    glide_t glide;
    uint8_t legato_takeover;   /* 1: this voice took over legato, skip crossfade */
    uint32_t last_chord_inc; /* last chord pitch increment for glide continuity */
} voice[NV] = {
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .pending_vel = 100u, .last_chord_inc = 0},
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .pending_vel = 100u, .last_chord_inc = 0},
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .pending_vel = 100u, .last_chord_inc = 0},
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .pending_vel = 100u, .last_chord_inc = 0}
};
static volatile uint32_t bend_q16 = 65536;      /* the pitch wheel: the steps times this / 65536 */
static volatile int32_t wheel_bend_bd = 0;
static const uint32_t SEMITONE_Q16[25] = {
    32768, 34716, 36781, 38968, 41285, 43740,
    46341, 49097, 52016, 55109, 58386, 61858,
    65536,
    69433, 73562, 77936, 82570, 87480, 92682,
    98193, 104032, 110218, 116772, 123715, 131072
};
static inline uint32_t get_eff_global_bend(void) {
    return (uint32_t)(((uint64_t)bend_q16 * g_pitch_bend.bend_q16) >> 16);
}

static volatile uint32_t chord_generation;
static volatile uint32_t audio_generation, fading_chord;

/* Experimental test flag: Single-voice non-legato envelope handoff (0 = legacy fading_chord, 1 = experimental handoff) */
#ifndef EXPERIMENTAL_SINGLE_VOICE_HANDOFF
#define EXPERIMENTAL_SINGLE_VOICE_HANDOFF 1
#endif

static uint32_t fade_out_q15, fade_in_q15;
static va_osc_t fading_osc[NV];
static int32_t fading_amp[NV];
static uint32_t fading_inc[NV];
static uint32_t fading_step[NV];
static int8_t fading_note[NV];
static juno_filter_t voice_juno_filter[NV];

static juno_filter_t fading_juno_filter[NV];
static voice_lp_filter_t voice_lp[NV];
static voice_dc_block_t voice_dc[NV];
static voice_lp_filter_t fading_lp[NV];
static voice_dc_block_t fading_dc[NV];
static chord_mapper_t chord_mapper;
static arpeggiator_t arpeggiator;
static sequencer_t sequencer;
static voice_mixer_t voice_mixer;
static stereo_fx_t stereo_fx;
static clock_engine_t clock_engine;
static voice_lfo_system_t voice_lfos;
static int16_t delay_line_buffer[STEREO_FX_MAX_DELAY_FRAMES * 2] __attribute__((section(".pool")));
static int16_t chorus_line_buffer[JUNO_CHORUS_BUF_FRAMES * 2] __attribute__((section(".pool")));
static arp_event_t held_arp_event;
static uint32_t held_arp_event_valid;
static uint32_t current_trigger = 255u, mapper_input_note = CHORD_TRIGGER_FIRST;
static uint32_t ui_mapper_page = 1u, ui_edit_page, ui_fx_page, ui_env_page, ui_osc_page, ui_lfo_page, ui_menu_page, ui_menu_page_drawn = ~0u;

/* UI State Variables for FX, EDIT, SEL, and ENV menus */
static uint8_t ui_fx_subpage = 0;
static uint8_t fx_delay_sel = 0;
static uint8_t fx_delay_sync = 0;
static uint8_t fx_delay_div = CLOCK_DIV_1_8;
static uint8_t fx_chorus_mode = JUNO_CHORUS_OFF;
static uint8_t fx_feedback_pct = 0;
static uint8_t fx_flutter_amt = 0;
static uint8_t fx_send_row = 0;
static uint8_t fx_send_lvl[4] = {0, 0, 0, 0};
static uint8_t fx_send_pan[4] = {24, 24, 24, 24};
static uint8_t fx_bypassed = 0;

static uint8_t ui_edit_subpage = 0;
static uint8_t edit_voice_row = 0;
static uint8_t edit_lvl[4] = {36, 36, 36, 36};
static uint8_t edit_pan[4] = {24, 24, 24, 24};
static uint8_t edit_glide[4] = {0, 0, 0, 0};
static uint8_t edit_filter_row = 0;
static uint8_t edit_cutoff[4] = {48, 48, 48, 48};
static uint8_t edit_hpf[4] = {0, 0, 0, 0};
/* Smoothed per-voice filter cutoff index (Q16.16 fixed point, 0..63 integer range)
 * Applied once per audio block to suppress zipper noise on fast modulation. */
static int32_t smoothed_cutoff_idx[4] = {48 << 16, 48 << 16, 48 << 16, 48 << 16};
#define CUTOFF_SMOOTH_SHIFT 3u   /* 1-pole IIR, ~6 ms time constant at block rate */

/* Macro modulation cache: evaluated once per block per voice (not per sample).
 * This keeps the per-sample ISR path free of link-list scans and 32-bit divisions.
 */
#define MACRO_SMOOTH_SHIFT 3u   /* 1-pole IIR, ~6 ms time constant at block rate */
static int32_t macro_level_q15[NV];        /* cached macro level, Q15 */
static int32_t macro_pan_l_q15[NV];        /* cached macro pan left, Q15 */
static int32_t macro_pan_r_q15[NV];        /* cached macro pan right, Q15 */
static int32_t macro_fx_send_q15[NV];      /* cached macro fx send, Q15 */
static int32_t macro_fx_pan_l_q15[NV];     /* cached macro fx pan left, Q15 */
static int32_t macro_fx_pan_r_q15[NV];     /* cached macro fx pan right, Q15 */
static int32_t smooth_macro_level[NV] = {23170, 23170, 23170, 23170}; /* smoothed macro level */
static struct {
    uint8_t oct, ch;
    uint8_t pitch_bend_dest;
    int8_t pitch_bend_amt_pct;
    uint8_t aftertouch_dest;
    int8_t aftertouch_amt_pct;
    uint8_t bend_mode;
    int8_t bend_depths[4];
    int8_t bend_cents[4];
    int8_t aft_depths[20];
    uint8_t glide_vel_thresh; /* global velocity threshold 1..127 for GLIDE_MODE_VEL_LOW */
    uint16_t tempo_bpm;       /* global internal tempo 30..300 BPM */
} set = {0, 0, 5, 100, 0, 100, 0, {2, 2, 2, 2}, {100, 100, 100, 100}, {0}, GLIDE_DEFAULT_VEL_THRESH, CLOCK_BPM_DEFAULT};

/* Aftertouch amount curve: fine steps near zero, coarser towards ±100%.
 * Index 14 is 0 (off); positives 1,2,3,4,5,10,15,20,25,30,40,50,75,100.
 * Symmetric negatives. Integer-only, no float, no 64-bit division. */
static const int8_t aft_amt_curve[29] = {
    -100, -75, -50, -40, -30, -25, -20, -15, -10,
    -5, -4, -3, -2, -1,
    0,
    1, 2, 3, 4, 5, 10, 15, 20, 25, 30, 40, 50, 75, 100
};

/* Step an aftertouch amount by e detents along aft_amt_curve.
 * Snaps cur to the nearest table entry first (in case a preset holds
 * a value not in the table), then walks e entries, clamped to the ends. */
static int8_t aft_amt_step(int8_t cur, int8_t e)
{
    int8_t best = 0;
    int16_t best_dist = 32767;
    uint8_t i;
    for (i = 0; i < (uint8_t)(sizeof(aft_amt_curve) / sizeof(aft_amt_curve[0])); i++) {
        int16_t d = (int16_t)cur - (int16_t)aft_amt_curve[i];
        if (d < 0) d = (int16_t)(-d);
        if (d < best_dist) {
            best_dist = d;
            best = (int8_t)i;
        }
    }
    int idx = (int)best + (int)e;
    if (idx < 0) idx = 0;
    if (idx >= (int)(sizeof(aft_amt_curve) / sizeof(aft_amt_curve[0])))
        idx = (int)(sizeof(aft_amt_curve) / sizeof(aft_amt_curve[0])) - 1;
    return aft_amt_curve[(uint8_t)idx];
}

static int16_t global_val_ch = 0;


static uint8_t osc_row = 0;
static uint8_t osc_wav[4] = {0, 0, 0, 0};
static uint8_t osc_spw[4] = {0, 0, 0, 0};
static uint8_t osc_drf[4] = {0, 0, 0, 0};

static uint8_t env_row = 0;
static uint8_t edit_env_mod[4] = {0, 0, 0, 0};

/* UI State Variables for LFO menu */
static uint8_t ui_lfo_subpage = 0;
static uint8_t lfo_row = 0;
static uint8_t lfo1_pv_wave[4] = {1, 1, 1, 1};
static uint16_t lfo1_pv_rate[4] = {20, 20, 20, 20};
static uint8_t lfo1_pv_delay[4] = {0, 0, 0, 0};
static uint8_t lfo2_pv_wave[4] = {1, 1, 1, 1};
static uint16_t lfo2_pv_rate[4] = {40, 40, 40, 40};
static uint8_t lfo2_pv_delay[4] = {0, 0, 0, 0};
static uint8_t lfo1_pv_trig[4] = {0, 0, 0, 0};
static uint8_t lfo2_pv_trig[4] = {0, 0, 0, 0};
static uint8_t lfo1_pv_div[4] = {CLOCK_DIV_1_4, CLOCK_DIV_1_4, CLOCK_DIV_1_4, CLOCK_DIV_1_4};
static uint8_t lfo2_pv_div[4] = {CLOCK_DIV_1_8, CLOCK_DIV_1_8, CLOCK_DIV_1_8, CLOCK_DIV_1_8};
static uint8_t lfo1_dst[4] = {0, 0, 0, 0};
static uint8_t lfo1_lvl[4] = {0, 0, 0, 0};
static uint8_t lfo1_pan[4] = {0, 0, 0, 0};
static uint8_t lfo2_tun[4] = {0, 0, 0, 0};
static uint8_t lfo2_pwm[4] = {0, 0, 0, 0};
static uint8_t lfo2_cut[4] = {0, 0, 0, 0};
static uint8_t lfo1_shape = 1;         /* 0: Sine, 1: Tri, 2: Saw, 3: Sqr, 4: Noise */
static uint16_t lfo1_rate_hz10 = 20;   /* 2.0 Hz */
static uint8_t lfo1_retrigger = 0;     /* 0: FREE, 1: RETRIG */
static uint8_t lfo2_shape = 1;         /* Tri */
static uint16_t lfo2_rate_hz10 = 40;   /* 4.0 Hz */
static uint8_t lfo2_retrigger = 0;     /* 0: FREE, 1: RETRIG */
static uint8_t lfo1_delay_idx = 0;
static uint8_t lfo2_delay_idx = 0;

static uint32_t fx_drawn = ~0u;
static uint32_t edit_drawn = ~0u;
static uint32_t osc_drawn = ~0u;
static uint32_t env_drawn = ~0u;
static uint32_t lfo_drawn = ~0u;
static uint32_t home_drawn = ~0u;
static uint32_t glo_drawn_hash = ~0u;
static uint32_t subpage_overlay_drawn = ~0u;
static uint8_t subpage_overlay_active = 0u;
static uint8_t batt_dirty = 1u;
static uint8_t midi_note_seen = 0u;

/* "Clean" reference snapshot of the currently active PATCH preset: the synth
 * parameters + name as they were at the last load/save. Any deviation from this
 * baseline means the preset has been modified and the HOME page should show a
 * trailing "*" after the patch name. Captured at startup, on every preset
 * load and on every preset save; edited live state is compared against it on
 * the fly (32-bit int16 only, no float, no 64-bit division). */
static int16_t patch_ref_params[38];
static char    patch_ref_name[16];

static void patch_capture_ref(void);
static bool  patch_is_modified(void);

/* Global Macro UI state */
static uint8_t ui_glo_subpage = 0;   /* 0: BEND, 1: AFTCH, 2: Macro 1, 3: Macro 2, 4: MIDI */
static uint8_t glo_macro_sel = 0;    /* 0: Source CC, 1: Group 0 (links 0..3), 2: Group 1 (links 4..7), 3: Group 2 (links 8..11) */
static uint8_t glo_midi_sel = 0;     /* 0: Midi Ch, 1: Glide Thr, 2: Tempo */
static macro_system_t macro_sys;

/* Transient toast banner for shortcut binding */
static char toast_msg[32] = {0};
static uint32_t toast_start_ms = 0;
static uint8_t toast_type = 0;  /* 0=none, 1=OK(green), 2=CLEAR(red) */
static const felucca_font_t *toast_font = &FONT_L;
static uint16_t toast_duration_ms = 2400;

static inline void show_toast(const char *msg)
{
    uint32_t i = 0;
    while (msg[i] && i < sizeof(toast_msg) - 1u) {
        toast_msg[i] = msg[i];
        i++;
    }
    toast_msg[i] = '\0';
    toast_start_ms = fm1_ms ? fm1_ms : 1u;
}

static inline void ui_clear_screen_on_switch(void)
{
    lcd_fill(0, 0, 240, 240, UI_BG);
    home_drawn = edit_drawn = fx_drawn = env_drawn = osc_drawn = lfo_drawn = ui_menu_page_drawn = glo_drawn_hash = ~0u;
    batt_dirty = 1u;
    subpage_overlay_drawn = ~0u;
    arp_ui_invalidate();
    preset_manager_invalidate();
    seq_ui_invalidate();
}

static uint32_t btn_down_time[18];
static uint8_t btn_long_fired[18];
static uint8_t btn_combo_used[18];

#define SUBPAGE_MAX_COUNT 11u
#define SUBPAGE_HOLD_OVERLAY_MS 150u
#define SUBPAGE_LONG_PRESS_MS 1000u
#define SINGLE_PAGE_LONG_PRESS_MS 600u

static const uint8_t SUBPAGE_BLACK_KEYS[SUBPAGE_MAX_COUNT] = {
    1u, 3u, 5u, 8u, 10u, 13u, 15u, 17u, 20u, 22u, 25u
};
static const char * const SUBPAGE_KEY_NAMES[SUBPAGE_MAX_COUNT] = {
    "F#3", "G#3", "Bb3", "C#4", "D#4", "F#4", "G#4", "Bb4", "C#5", "D#5", "F#5"
};

typedef struct {
    uint8_t btn_id;
    uint8_t num_subpages;
    const char *labels[SUBPAGE_MAX_COUNT];
} ui_menu_subpage_desc_t;

static const ui_menu_subpage_desc_t UI_MULTI_MENUS[] = {
    { BTN_GLO,  5u, { "BEND",  "AFTCH", "MAC1",  "MAC2",  "MIDI" } },
    { BTN_LFO,  5u, { "L1DST", "L1CFG", "L2DST", "L2CFG", "TRIG" } },
    { BTN_EDIT, 2u, { "VOICE", "FILTER" } },
    { BTN_FX,   2u, { "DELAY", "FX SEND" } },
};
#define UI_MULTI_MENU_COUNT (sizeof(UI_MULTI_MENUS) / sizeof(UI_MULTI_MENUS[0]))


/* Menu identifiers (disjoint IDs; resolves V1.3 MENU_SEQ / MENU_EDIT overlap) */
enum ui_menu_id {
    MENU_HOME = 0,
    MENU_FX   = 1,
    MENU_ENV  = 2,
    MENU_OSC  = 3,
    MENU_EDIT = 4,
    MENU_GLO  = 5,
    MENU_LFO  = 6,
    MENU_SAVE = 7,
    MENU_SEQ  = 8,
    MENU_ARP  = 9
};

/* Menu system state */
static uint8_t current_menu = MENU_HOME;
static uint8_t current_page = 0;          /* page index within the current menu */
static int8_t selected_slot = 0;          /* focused slot index 0-3 */

/* Cross-module forward declarations (defined in midi_router.c / audio_engine.c / ui_pages.c) */
static uint32_t idle_ok, clk_n, clk_t0, clk_bpm, clk_run, clk_beat_ms;
static uint8_t midi_in_active;
static uint8_t midi_suppress_same_note = 1u;
static void midi_in(void);
static void app_idle(void);
static void play(uint32_t note, uint32_t vel);
static void stop(uint32_t note);
static int quiet(void);
static void ui_reset_lfo_page(void);
