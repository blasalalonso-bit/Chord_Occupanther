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
static void poll_attack_adc(void);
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

#include "ui_registry.c"
#include "ui_knob_grid.c"
#include "preset_manager.c"
#include "voice_lfo.c"
#include "macro_engine.h"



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
    uint8_t glide_enabled;
    glide_t glide;
    uint8_t legato_takeover;   /* 1: this voice took over legato, skip crossfade */
    uint32_t last_chord_inc; /* last chord pitch increment for glide continuity */
} voice[NV] = {
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .last_chord_inc = 0},
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .last_chord_inc = 0},
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .last_chord_inc = 0},
    {.note = NOTE_NONE, .pending_note = NOTE_NONE, .last_chord_inc = 0}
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
static voice_lfo_system_t voice_lfos;
static int16_t delay_line_buffer[STEREO_FX_MAX_DELAY_FRAMES * 2] __attribute__((section(".pool")));
static arp_event_t held_arp_event;
static uint32_t held_arp_event_valid;
static uint32_t current_trigger = 255u, mapper_input_note = CHORD_TRIGGER_FIRST;
static uint32_t ui_mapper_page = 1u, ui_edit_page, ui_fx_page, ui_env_page, ui_osc_page, ui_lfo_page, ui_menu_page, ui_menu_page_drawn = ~0u;
static uint32_t selected_voice;

/* UI State Variables for FX, EDIT, SEL, and ENV menus */
static uint8_t ui_fx_subpage = 0;
static uint8_t fx_delay_sel = 0;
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
} set = {0, 0, 5, 100, 0, 100, 0, {2, 2, 2, 2}, {100, 100, 100, 100}, {0}};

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
    lcd_fill(0, 0, 240, 240, C_BLACK);
    home_drawn = edit_drawn = fx_drawn = env_drawn = osc_drawn = lfo_drawn = ui_menu_page_drawn = glo_drawn_hash = ~0u;
    arp_ui_invalidate();
    preset_manager_invalidate();
    seq_ui_invalidate();
}

static uint32_t btn_down_time[18];
static uint8_t btn_long_fired[18];

/* ---- Generic parameter slot and menu page data structures ---- */
typedef struct {
    const char *label;    /* e.g., "Attack", "Pan", "Freq" */
    const char *suffix;   /* e.g., "ms", "%", "Hz", "dB" */
    int16_t *val_ptr;     /* Pointer to the underlying engine variable */
    int16_t min_val;
    int16_t max_val;
} param_slot_t;

typedef struct {
    const char *title;     /* Header text */
    uint16_t theme_color;  /* RGB color based on Voice index */
    param_slot_t slots[4];
} menu_page_t;

/* Menu system state */
uint8_t current_menu = 0;          /* 0=HOME, 1=FX, 2=ENV, 3=SCL, 4=EDIT, 5=GLOBAL, 6=LFO */
uint8_t current_page = 0;          /* page index within the current menu */
int8_t selected_slot = 0;          /* focused slot index 0-3 */
menu_page_t *current_page_data;


/* -------------------------------------------------------------
 *  Envelope‑only sample (after tilt‑EQ, before voice level)
 * ------------------------------------------------------------- */
static inline int32_t audio_voice_env_sample(
                va_osc_t *osc,
                juno_filter_t *filter,
                voice_dc_block_t *dc,
                int32_t amplitude,
                uint32_t voice_index)
{
    (void)voice_index;
    int32_t sample = va_osc_process(osc);
    if (dc)
        sample = voice_dc_process(dc, sample);
    sample = juno_filter_process_sample(filter, (int16_t)audio_q15_saturate(sample));
    sample = (int32_t)(((int64_t)sample * (int64_t)amplitude) >> 15);
    return sample;
}

/* -------------------------------------------------------------
 *  audio_add_voice – updated to split dry and FX paths
 * ------------------------------------------------------------- */
static void audio_add_voice(int32_t *frame, int32_t *fx_input,
                            uint32_t voice_index,
                            va_osc_t *osc,
                            juno_filter_t *filter,
                            voice_dc_block_t *dc,
                            int32_t amplitude)          /* Q15 envelope, passed from the main loop */
{
    /* 1️⃣ Get the envelope‑only sample (FX motor sees this, before voice level) */
    int32_t env_sample = audio_voice_env_sample(osc, filter, dc, amplitude, voice_index);

    /* 2️⃣ Dry path – apply block-cached macro level/pan + LFO 1 VCA modulation */
    int32_t eff_vca_level = smooth_macro_level[voice_index] + voice_lfos.voices[voice_index].smooth_vca_level;
    if (eff_vca_level < 0) eff_vca_level = 0;
    else if (eff_vca_level > 32767) eff_vca_level = 32767;

    int32_t dry_sample = (int32_t)(((int64_t)env_sample * (int64_t)eff_vca_level) >> 15);

    if (dry_sample) {                     /* skip silent voices */
        int32_t eff_pan_l = macro_pan_l_q15[voice_index] - voice_lfos.voices[voice_index].smooth_vca_pan;
        int32_t eff_pan_r = macro_pan_r_q15[voice_index] + voice_lfos.voices[voice_index].smooth_vca_pan;
        if (eff_pan_l < 0) eff_pan_l = 0; else if (eff_pan_l > 32767) eff_pan_l = 32767;
        if (eff_pan_r < 0) eff_pan_r = 0; else if (eff_pan_r > 32767) eff_pan_r = 32767;

        frame[0] += ((int32_t)dry_sample * eff_pan_l) >> 15;
        frame[1] += ((int32_t)dry_sample * eff_pan_r) >> 15;
    }

    /* 3️⃣ FX‑send path – use block-cached macro fx send/pan + LFO 1 FX modulation */
    if (env_sample) {                     /* also skip if completely silent */
        int32_t eff_send = macro_fx_send_q15[voice_index] + voice_lfos.voices[voice_index].smooth_fx_level;
        if (eff_send < 0) eff_send = 0;
        else if (eff_send > 32767) eff_send = 32767;

        if (eff_send > 0) {
            int32_t eff_pan_l = macro_fx_pan_l_q15[voice_index] - voice_lfos.voices[voice_index].smooth_fx_pan;
            int32_t eff_pan_r = macro_fx_pan_r_q15[voice_index] + voice_lfos.voices[voice_index].smooth_fx_pan;
            if (eff_pan_l < 0) eff_pan_l = 0; else if (eff_pan_l > 32767) eff_pan_l = 32767;
            if (eff_pan_r < 0) eff_pan_r = 0; else if (eff_pan_r > 32767) eff_pan_r = 32767;

            int32_t sent = (int32_t)(((int64_t)audio_q15_saturate(env_sample) * (int64_t)eff_send) >> 15);
            fx_input[0] += (int32_t)(((int64_t)sent * (int64_t)eff_pan_l) >> 15);
            fx_input[1] += (int32_t)(((int64_t)sent * (int64_t)eff_pan_r) >> 15);
        }
    }
}


static int16_t audio_update_voice_amplitude(uint32_t voice_index, int32_t gate_flag)
{
    ar_envelope_t *env = &voice[voice_index].env;
    int32_t level;

    if (gate_flag > 0) {
        if (env->state == AR_STATE_IDLE || env->state == AR_STATE_RELEASE)
            ar_envelope_note_on(env);
    } else {
        // UNCONDITIONAL: Always trigger note-off when gate drops to 0
        ar_envelope_note_off(env);
    }
    
    level = ar_envelope_process(env);
#if VOICE_ENV_BYPASS
    voice[voice_index].amp = voice[voice_index].velocity;
#else
    // Scale level by stored velocity rather than a zeroed gate flag
    voice[voice_index].amp = (int32_t)audio_q15_saturate((int32_t)(((int64_t)level * (int64_t)voice[voice_index].velocity) >> 15));
#endif
    return (int16_t)voice[voice_index].amp;
}

static void audio_reset_voice_dsp(uint32_t voice_index)
{
    voice[voice_index].osc.phase = 0;
    voice[voice_index].osc.sub_phase = 0;
    juno_filter_reset(&voice_juno_filter[voice_index]);
    voice_lp_reset(&voice_lp[voice_index]);
    voice_dc_reset(&voice_dc[voice_index]);
}

static uint32_t note_phase_inc(uint32_t note)
{
    return INC_C9[note % 12u] >> (10u - note / 12u);
}

static void audio_install_pending(void)
{
    uint32_t v;
    for (v = 0; v < NV; v++) {
        int8_t new_note = voice[v].pending_note;
        uint32_t new_inc = voice[v].pending_inc;
        int32_t new_gate = voice[v].pending_gate;

        /* Check if new note is sounding */
        if (new_note != NOTE_NONE && new_gate > 0) {
            uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
#if EXPERIMENTAL_SINGLE_VOICE_HANDOFF
            int is_sustain = (voice[v].env.state == AR_STATE_SUSTAIN);
            if (is_sustain && voice[v].glide_enabled && voice[v].note != NOTE_NONE && cur_pitch != 0 && cur_pitch != new_inc) {
                /* Preserved sustain/legato glide behavior intact */
                glide_init(&voice[v].glide, cur_pitch, new_inc, voice[v].env.attack_idx);
                voice[v].inc = cur_pitch;
                /* Continuous phase and filter state during glide: do not reset DSP */
            } else {
                voice[v].glide.active = 0;
                voice[v].inc = new_inc;
                /* Non-legato handoff: only reset DSP when starting from silent idle (level_q16 == 0 and note == NOTE_NONE).
                 * When transitioning with level_q16 > 0, preserve phase and filter continuity to prevent clicks. */
                if (voice[v].note == NOTE_NONE || voice[v].env.level_q16 == 0)
                    audio_reset_voice_dsp(v);
            }
#else
            if (voice[v].glide_enabled && voice[v].note != NOTE_NONE && cur_pitch != 0 && cur_pitch != new_inc) {
                glide_init(&voice[v].glide, cur_pitch, new_inc, voice[v].env.attack_idx);
                voice[v].inc = cur_pitch;
                /* Continuous phase and filter state during glide: do not reset DSP */
            } else {
                voice[v].glide.active = 0;
                voice[v].inc = new_inc;
                /* Only reset DSP when starting from silence; on legato retrigger
                 * keep the phase/filter running to avoid a waveform click. */
                if (voice[v].note == NOTE_NONE)
                    audio_reset_voice_dsp(v);
            }
#endif
            voice[v].note = new_note;
            voice[v].gate = new_gate;
            /* Smooth retrigger: resume the attack from the current envelope level
             * instead of slamming it to zero (which clicks on a mid-release or
             * sustaining voice). Blank voices are forced idle/silent. */
            ar_envelope_note_on(&voice[v].env);
            voice_lfo_note_on(&voice_lfos, (uint8_t)v);
        } else {
            voice[v].glide.active = 0;
            voice[v].note = NOTE_NONE;
            voice[v].gate = 0;
            voice[v].inc = 0;
            voice[v].env.level_q16 = 0;
            voice[v].env.state = AR_STATE_IDLE;
            voice[v].amp = 0;
            audio_reset_voice_dsp(v);
        }
        voice[v].osc.phase_inc =
            (uint32_t)(((uint64_t)voice[v].inc * get_eff_global_bend()) >> 16);
    }
}

static void audio_capture_fading_voices(void)
{
    uint32_t v;
    for (v = 0; v < NV; v++) {
        voice[v].legato_takeover = 0;
#if EXPERIMENTAL_SINGLE_VOICE_HANDOFF
        /* Non-legato handoff: if outgoing voice is in AR_STATE_RELEASE or AR_STATE_IDLE
         * (not sustaining), do not allocate duplicate outgoing voice state in fading_osc.
         * Transition the voice in-place so incoming note begins attack ramp from current level_q16. */
        if (voice[v].env.state == AR_STATE_RELEASE || voice[v].env.state == AR_STATE_IDLE) {
            fading_note[v] = NOTE_NONE;
            fading_amp[v] = 0;
            fading_inc[v] = 0;
            voice[v].legato_takeover = 1; /* Skip fade_in_q15 attenuation if another voice triggered fading */
            continue;
        }
#endif
        uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
        int legato = voice[v].note != NOTE_NONE &&
                     voice[v].pending_note != NOTE_NONE && voice[v].pending_gate > 0 &&
                     cur_pitch != 0;
        if (legato) {
            voice[v].legato_takeover = 1;
            /* Legato takeover: keep the phase running and do not crossfade
             * the old voice out, so glide-off matches glide-on behaviour. */
            fading_note[v] = NOTE_NONE;
            fading_amp[v] = 0;
            fading_inc[v] = 0;
        } else {
            fading_note[v] = voice[v].note;
            fading_amp[v] = voice[v].amp;
            fading_inc[v] = voice[v].inc;
            fading_osc[v].phase = voice[v].osc.phase;
            fading_osc[v].sub_phase = voice[v].osc.sub_phase;
            fading_osc[v].phase_inc = voice[v].osc.phase_inc;
            
            fading_osc[v].type = voice[v].osc.type;
            fading_osc[v].drift = voice[v].osc.drift;
            fading_osc[v].pwm_sub = voice[v].osc.pwm_sub;
            fading_osc[v].pulse_edge = voice[v].osc.pulse_edge;
            fading_osc[v].pwm_scale_hi = voice[v].osc.pwm_scale_hi;
            fading_osc[v].pwm_scale_lo = voice[v].osc.pwm_scale_lo;
            fading_osc[v].drift_offset_q15 = voice[v].osc.drift_offset_q15;
            fading_juno_filter[v] = voice_juno_filter[v];
            fading_lp[v] = voice_lp[v];
            fading_dc[v] = voice_dc[v];
            fading_step[v] = (uint32_t)(((uint64_t)fading_inc[v] * get_eff_global_bend()) >> 16);
        }
    }
}

#define AUDIO_BLOCK_SIZE 32u
static void app_audio(int32_t *out, uint32_t n)
{
    uint32_t chunk, i, v;
    int32_t block_dry[AUDIO_BLOCK_SIZE * 2];
    int32_t block_fx[AUDIO_BLOCK_SIZE * 2];

    for (chunk = 0; chunk < n; chunk += AUDIO_BLOCK_SIZE) {
        uint32_t block_frames = (n - chunk < AUDIO_BLOCK_SIZE) ? (n - chunk) : AUDIO_BLOCK_SIZE;
        for (i = 0; i < block_frames * 2; i++) {
            block_dry[i] = 0;
            block_fx[i] = 0;
        }


        /* Advance and evaluate per-voice LFOs once per audio block */
        voice_lfo_process_block(&voice_lfos, block_frames);

        /* Process stereo FX tape flutter modulation once per audio block */
        stereo_fx_process_block(&stereo_fx, block_frames);
        /* Macro modulation evaluation for block-rate parameters */
        {
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_DELAY_TIME)) {
                int32_t eff_dly = macro_eval_effective(&macro_sys, MACRO_DEST_DELAY_TIME, g_midi_cc.cc_values, (int16_t)stereo_fx.delay_ms);
                stereo_fx_set_delay_ms(&stereo_fx, eff_dly);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_DELAY_FEEDBACK)) {
                int32_t eff_fbk = macro_eval_effective(&macro_sys, MACRO_DEST_DELAY_FEEDBACK, g_midi_cc.cc_values, (int16_t)fx_feedback_pct);
                stereo_fx_set_feedback(&stereo_fx, (uint32_t)eff_fbk * 127u / 99u);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_DELAY_FLUTTER)) {
                int32_t eff_flut = macro_eval_effective(&macro_sys, MACRO_DEST_DELAY_FLUTTER, g_midi_cc.cc_values, (int16_t)fx_flutter_amt);
                stereo_fx_set_flutter(&stereo_fx, eff_flut);
            }
                        /* LFO 1 Rate (Macro + Aftertouch) */
            {
                int32_t eff_l1r = (int32_t)lfo1_rate_hz10;
                bool l1_mod = false;
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_LFO1_RATE)) {
                    eff_l1r = macro_eval_effective(&macro_sys, MACRO_DEST_LFO1_RATE, g_midi_cc.cc_values, (int16_t)lfo1_rate_hz10);
                    l1_mod = true;
                }
                if (set.aft_depths[16] != 0) {
                    int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[16]) / 100;
                    eff_l1r += (aft_mod * 250) / 32767;
                    l1_mod = true;
                }
                if (l1_mod) {
                    if (eff_l1r < 1) eff_l1r = 1;
                    if (eff_l1r > 250) eff_l1r = 250;
                    uint32_t rate_q15 = (uint32_t)eff_l1r * 32767u / 250u;
                    uint32_t vk;
                    for (vk = 0; vk < NV; vk++) voice_lfo_set_rate(&voice_lfos, (uint8_t)vk, 0, rate_q15);
                }
            }
            /* LFO 2 Rate (Macro + Aftertouch) */
            {
                int32_t eff_l2r = (int32_t)lfo2_rate_hz10;
                bool l2_mod = false;
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_LFO2_RATE)) {
                    eff_l2r = macro_eval_effective(&macro_sys, MACRO_DEST_LFO2_RATE, g_midi_cc.cc_values, (int16_t)lfo2_rate_hz10);
                    l2_mod = true;
                }
                if (set.aft_depths[17] != 0) {
                    int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[17]) / 100;
                    eff_l2r += (aft_mod * 250) / 32767;
                    l2_mod = true;
                }
                if (l2_mod) {
                    if (eff_l2r < 1) eff_l2r = 1;
                    if (eff_l2r > 250) eff_l2r = 250;
                    uint32_t rate_q15 = (uint32_t)eff_l2r * 32767u / 250u;
                    uint32_t vk;
                    for (vk = 0; vk < NV; vk++) voice_lfo_set_rate(&voice_lfos, (uint8_t)vk, 1, rate_q15);
                }
            }
        }


        /* discrete aftertouch bus removed */
        int32_t total_bend = (int32_t)wheel_bend_bd + (int32_t)g_pitch_bend.bend_value;
        if (total_bend < -8192) total_bend = -8192;
        if (total_bend > 8191) total_bend = 8191;

        for (v = 0; v < NV; v++) {
            if (voice[v].glide.active) {
                glide_tick(&voice[v].glide);
                voice[v].inc = (uint32_t)voice[v].glide.cur_inc;
            }
            uint32_t voice_bend = 65536;
            if (set.bend_mode == 0u) {
                int8_t st_range = set.bend_depths[v];
                if (st_range != 0 && total_bend != 0) {
                    int32_t semitones_q8 = (total_bend * (int32_t)st_range) >> 5;
                    if (semitones_q8 < -3072) semitones_q8 = -3072;
                    if (semitones_q8 > 3072) semitones_q8 = 3072;
                    int32_t idx_q8 = semitones_q8 + (12 << 8);
                    int32_t integer_st = idx_q8 >> 8;
                    int32_t frac = idx_q8 & 0xFF;
                    if (integer_st >= 24) {
                        voice_bend = SEMITONE_Q16[24];
                    } else if (integer_st < 0) {
                        voice_bend = SEMITONE_Q16[0];
                    } else {
                        uint32_t s0 = SEMITONE_Q16[integer_st];
                        uint32_t s1 = SEMITONE_Q16[integer_st + 1];
                        voice_bend = s0 + (((int32_t)(s1 - s0) * frac) >> 8);
                    }
                }
            } else {
                int8_t c_range = set.bend_cents[v];
                if (c_range != 0 && total_bend != 0) {
                    int32_t semitones_q8 = (total_bend * (int32_t)c_range) / 3200;
                    if (semitones_q8 < -256) semitones_q8 = -256;
                    if (semitones_q8 > 256) semitones_q8 = 256;
                    int32_t idx_q8 = semitones_q8 + (12 << 8);
                    int32_t integer_st = idx_q8 >> 8;
                    int32_t frac = idx_q8 & 0xFF;
                    if (integer_st >= 24) {
                        voice_bend = SEMITONE_Q16[24];
                    } else if (integer_st < 0) {
                        voice_bend = SEMITONE_Q16[0];
                    } else {
                        uint32_t s0 = SEMITONE_Q16[integer_st];
                        uint32_t s1 = SEMITONE_Q16[integer_st + 1];
                        voice_bend = s0 + (((int32_t)(s1 - s0) * frac) >> 8);
                    }
                }
            }
            uint32_t step = (uint32_t)(((uint64_t)voice[v].inc * voice_bend) >> 16);
            if (voice_lfos.voices[v].mod_pitch_ratio_q15) {
                int32_t delta = (int32_t)(((int64_t)step * voice_lfos.voices[v].mod_pitch_ratio_q15) >> 15);
                int32_t eff_step = (int32_t)step + delta;
                if (eff_step < 0) eff_step = 0;
                step = (uint32_t)eff_step;
            }
            va_osc_set_phase_inc(&voice[v].osc, step);

            int32_t base_spw = (int32_t)osc_spw[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_SPW + v)) {
                base_spw = macro_eval_effective(&macro_sys, MACRO_DEST_V1_SPW + v, g_midi_cc.cc_values, (int16_t)osc_spw[v]);
            }
            if (set.aft_depths[4 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[4 + v]) / 100;
                base_spw += (aft_mod * 48) / 32767;
            }
            if (base_spw < 0) base_spw = 0;
            else if (base_spw > 48) base_spw = 48;

            int32_t eff_pwm = (base_spw * 32767) / 48 + voice_lfos.voices[v].mod_pwm_sub_q15;
            if (eff_pwm < 0) eff_pwm = 0;
            else if (eff_pwm > VA_OSC_Q15_MAX) eff_pwm = VA_OSC_Q15_MAX;
            if ((uint16_t)eff_pwm != voice[v].osc.pwm_sub) {
                va_osc_set_pwm_sub(&voice[v].osc, eff_pwm);
            }

            /* Combine UI cutoff, Macro modulation, LFO modulation, and AR envelope level modulation */
            int32_t env_cutoff_mod = (int32_t)(voice[v].env.level_q16 >> 16);  /* Q15 level 0-32767 */
            /* Get the per-voice modulation depth (from UI edit or default) */
            uint8_t mod_depth = edit_env_mod[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_FMOD + v)) {
                mod_depth = (uint8_t)macro_eval_effective(&macro_sys, MACRO_DEST_V1_FMOD + v, g_midi_cc.cc_values, (int16_t)edit_env_mod[v]);
            }
            int32_t base_cut = (int32_t)edit_cutoff[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_CUTOFF + v)) {
                base_cut = macro_eval_effective(&macro_sys, MACRO_DEST_V1_CUTOFF + v, g_midi_cc.cc_values, (int16_t)edit_cutoff[v]);
            }
            if (set.aft_depths[12 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[12 + v]) / 100;
                base_cut += (aft_mod * (JUNO_CUTOFF_STEPS - 1)) / 32767;
            }
            if (base_cut < 0) base_cut = 0;
            else if (base_cut >= JUNO_CUTOFF_STEPS) base_cut = JUNO_CUTOFF_STEPS - 1;
            /* Map envelope level to cutoff steps using configurable depth:
             * - Full level (bright) -> add up to 'mod_depth' steps
             * - No level (dark) -> add 0 steps
             * Ratio: env_level_q15 * mod_depth / 32768 */
            int32_t env_mod = (env_cutoff_mod * mod_depth) >> 15;  /* 0 to mod_depth */
            int32_t eff_cut = base_cut + env_mod + voice_lfos.voices[v].mod_cutoff_q15;
            if (eff_cut < 0) eff_cut = 0;
            else if (eff_cut >= (int32_t)JUNO_CUTOFF_STEPS) eff_cut = (int32_t)JUNO_CUTOFF_STEPS - 1;
            /* 1. Shift target 0..63 integer cutoff into Q16.16 fixed point format */
            int32_t target_q16 = eff_cut << 16;
            /* 2. Apply 1-pole IIR smoothing */
            smoothed_cutoff_idx[v] += (target_q16 - smoothed_cutoff_idx[v]) >> CUTOFF_SMOOTH_SHIFT;
            /* 3. Extract integer cutoff index for juno_filter_set_cutoff() */
            uint16_t cut_smoothed = (uint16_t)(smoothed_cutoff_idx[v] >> 16);
            juno_filter_set_cutoff(&voice_juno_filter[v], cut_smoothed);

            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_HPF + v)) {
                int32_t eff_hpf = macro_eval_effective(&macro_sys, MACRO_DEST_V1_HPF + v, g_midi_cc.cc_values, (int16_t)edit_hpf[v]);
                juno_filter_set_hpf_mode(&voice_juno_filter[v], eff_hpf);
            }
            int32_t eff_drf = (int32_t)osc_drf[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_DRIFT + v)) {
                eff_drf = macro_eval_effective(&macro_sys, MACRO_DEST_V1_DRIFT + v, g_midi_cc.cc_values, (int16_t)osc_drf[v]);
            }
            if (set.aft_depths[8 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[8 + v]) / 100;
                eff_drf += (aft_mod * 48) / 32767;
            }
            if (eff_drf < 0) eff_drf = 0;
            else if (eff_drf > 48) eff_drf = 48;
            int32_t target_drift = (int32_t)(((uint32_t)eff_drf * 32767u) / 48u);
            if ((uint16_t)target_drift != voice[v].osc.drift) {
                va_osc_set_drift(&voice[v].osc, target_drift);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_ATTACK + v)) {
                int32_t eff_att = macro_eval_effective(&macro_sys, MACRO_DEST_V1_ATTACK + v, g_midi_cc.cc_values, (int16_t)voice[v].env.attack_idx);
                ar_envelope_set_attack_ms(&voice[v].env, ATTACK_STEP_TABLE[eff_att]);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_RELEASE + v)) {
                int32_t eff_rel = macro_eval_effective(&macro_sys, MACRO_DEST_V1_RELEASE + v, g_midi_cc.cc_values, (int16_t)voice[v].env.release_idx);
                ar_envelope_set_release_ms(&voice[v].env, ATTACK_STEP_TABLE[eff_rel]);
            }
            int32_t eff_wav = (int32_t)osc_wav[v];
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_WAVE + v)) {
                eff_wav = macro_eval_effective(&macro_sys, MACRO_DEST_V1_WAVE + v, g_midi_cc.cc_values, (int16_t)osc_wav[v]);
            }
            if (set.aft_depths[0 + v] != 0 && g_midi_cc.pressure_q15 != 0) {
                int32_t aft_mod = ((int32_t)g_midi_cc.pressure_q15 * (int32_t)set.aft_depths[0 + v]) / 100;
                eff_wav += (aft_mod * 48) / 32767;
            }
            if (eff_wav < 0) eff_wav = 0;
            else if (eff_wav > 48) eff_wav = 48;
            int32_t target_type = (int32_t)(((uint32_t)eff_wav * 32767u) / 48u);
            if ((uint16_t)target_type != voice[v].osc.type) {
                va_osc_set_type(&voice[v].osc, target_type);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO1_DST + v)) {
                int32_t eff_dst = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO1_DST + v, g_midi_cc.cc_values, (int16_t)lfo1_dst[v]);
                voice_lfo1_set_dest(&voice_lfos, (uint8_t)v, (uint8_t)eff_dst);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO1_LVL + v)) {
                int32_t eff_lvl = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO1_LVL + v, g_midi_cc.cc_values, (int16_t)lfo1_lvl[v]);
                voice_lfo1_set_level_depth(&voice_lfos, (uint8_t)v, (eff_lvl * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO1_PAN + v)) {
                int32_t eff_pan = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO1_PAN + v, g_midi_cc.cc_values, (int16_t)lfo1_pan[v]);
                voice_lfo1_set_pan_depth(&voice_lfos, (uint8_t)v, (eff_pan * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO2_TUN + v)) {
                int32_t eff_tun = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO2_TUN + v, g_midi_cc.cc_values, (int16_t)lfo2_tun[v]);
                voice_lfo2_set_tune_depth(&voice_lfos, (uint8_t)v, (eff_tun * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO2_PWM + v)) {
                int32_t eff_pwm = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO2_PWM + v, g_midi_cc.cc_values, (int16_t)lfo2_pwm[v]);
                voice_lfo2_set_sub_pwm_depth(&voice_lfos, (uint8_t)v, (eff_pwm * 32767) / 48);
            }
            if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LFO2_CUT + v)) {
                int32_t eff_cut = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LFO2_CUT + v, g_midi_cc.cc_values, (int16_t)lfo2_cut[v]);
                voice_lfo2_set_cutoff_depth(&voice_lfos, (uint8_t)v, (eff_cut * 32767) / 48);
            }
            va_osc_update_drift(&voice[v].osc);

            /* ---- Cache macro-modulated parameters once per block per voice ----
             * Replaces per-sample macro_eval_effective() calls in audio_add_voice().
             * Level is smoothed to suppress zipper noise on CC sweeps.
             * Pan changes at block rate (~1.38 kHz) are already imperceptible. */
            {
                /* Level: voice_mixer level or macro-evaluated level */
                int32_t base_lvl = (int32_t)voice_mixer.level_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_LEVEL + v)) {
                    int32_t eff_lvl_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_LEVEL + v, g_midi_cc.cc_values, (int16_t)edit_lvl[v]);
                    base_lvl = (eff_lvl_step * 32767) / 48;
                }
                macro_level_q15[v] = base_lvl;
                smooth_macro_level[v] += (base_lvl - smooth_macro_level[v]) >> MACRO_SMOOTH_SHIFT;

                /* Pan: voice_mixer pan or macro-evaluated pan */
                int32_t base_pan_l = (int32_t)voice_mixer.left_q15[v];
                int32_t base_pan_r = (int32_t)voice_mixer.right_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_PAN + v)) {
                    int32_t eff_pan_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_PAN + v, g_midi_cc.cc_values, (int16_t)edit_pan[v]);
                    base_pan_l = ((48 - eff_pan_step) * 32767) / 48;
                    base_pan_r = (eff_pan_step * 32767) / 48;
                }
                macro_pan_l_q15[v] = base_pan_l;
                macro_pan_r_q15[v] = base_pan_r;

                /* FX Send: stereo_fx send or macro-evaluated send */
                int32_t base_send = (int32_t)stereo_fx.send_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_FX_SEND + v)) {
                    int32_t eff_snd_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_FX_SEND + v, g_midi_cc.cc_values, (int16_t)fx_send_lvl[v]);
                    base_send = fx_send_step_to_q15(eff_snd_step);
                }
                macro_fx_send_q15[v] = base_send;

                /* FX Pan: stereo_fx pan or macro-evaluated pan */
                int32_t base_fpan_l = (int32_t)stereo_fx.pan_left_q15[v];
                int32_t base_fpan_r = (int32_t)stereo_fx.pan_right_q15[v];
                if (macro_is_dest_active(&macro_sys, MACRO_DEST_V1_FX_PAN + v)) {
                    int32_t eff_fpan_step = macro_eval_effective(&macro_sys, MACRO_DEST_V1_FX_PAN + v, g_midi_cc.cc_values, (int16_t)fx_send_pan[v]);
                    base_fpan_l = ((48 - eff_fpan_step) * 32767) / 48;
                    base_fpan_r = (eff_fpan_step * 32767) / 48;
                }
                macro_fx_pan_l_q15[v] = base_fpan_l;
                macro_fx_pan_r_q15[v] = base_fpan_r;
            }
        }

        if (!fading_chord && audio_generation != chord_generation) {
            uint32_t active = 0;
            audio_generation = chord_generation;
            for (v = 0; v < NV; v++)
                if (voice[v].note != NOTE_NONE && voice[v].amp > 0)
                    active = 1;
            if (active) {
                audio_capture_fading_voices();
                audio_install_pending();
#if EXPERIMENTAL_SINGLE_VOICE_HANDOFF
                /* If all voices were handled via non-legato handoff or legato takeover,
                 * no voice needs crossfading: keep fading_chord = 0 to avoid 8-voice render. */
                uint32_t need_fade = 0;
                for (v = 0; v < NV; v++) {
                    if (fading_note[v] != NOTE_NONE && fading_amp[v] > 0)
                        need_fade = 1;
                }
                if (need_fade) {
                    fade_out_q15 = AUDIO_Q15_MAX;
                    fade_in_q15 = 0;
                    fading_chord = 1;
                } else {
                    fading_chord = 0;
                }
#else
                fade_out_q15 = AUDIO_Q15_MAX;
                fade_in_q15 = 0;
                fading_chord = 1;
#endif
            } else {
                audio_install_pending();
            }
        }

        if (fading_chord) {
            for (v = 0; v < NV; v++) {
                if (fading_note[v] != NOTE_NONE && fading_amp[v] > 0 && voice_mixer.level_q15[v]) {
                    int32_t amp = audio_q15_mul((int16_t)fading_amp[v], (int16_t)fade_out_q15);
                    fading_step[v] = (uint32_t)(((uint64_t)fading_inc[v] * get_eff_global_bend()) >> 16);
                    va_osc_set_phase_inc(&fading_osc[v], fading_step[v]);
                    va_osc_update_drift(&fading_osc[v]);
                    for (i = 0; i < block_frames; i++) {
                        audio_add_voice(&block_dry[2u * i], &block_fx[2u * i], v, &fading_osc[v], &fading_juno_filter[v], &fading_dc[v], amp);
                    }
                }
                if (voice[v].note != NOTE_NONE) {
                    int32_t gate = voice[v].gate;
                    if (!gate) voice[v].glide.active = 0;
                    for (i = 0; i < block_frames; i++) {
                        int16_t current_amp = audio_update_voice_amplitude(v, gate);
                        if (voice[v].env.state == AR_STATE_IDLE && !gate) {
                            voice[v].note = NOTE_NONE;
                            voice[v].glide.active = 0;
                            break;
                        }
                        if (!current_amp || !voice_mixer.level_q15[v]) continue;
                        int32_t amp = (voice[v].glide.active || voice[v].legato_takeover) ? (int32_t)current_amp : audio_q15_mul(current_amp, (int16_t)fade_in_q15);
                        audio_add_voice(&block_dry[2u * i], &block_fx[2u * i], v, &voice[v].osc, &voice_juno_filter[v], &voice_dc[v], amp);
                    }
                }
            }
            if (fade_out_q15 <= 25u * block_frames) {
                fade_out_q15 = 0;
                fade_in_q15 = AUDIO_Q15_MAX;
                fading_chord = 0;
            } else {
                fade_out_q15 -= 25u * block_frames;
                if (fade_in_q15 < AUDIO_Q15_MAX - 25u * block_frames)
                    fade_in_q15 += 25u * block_frames;
                else
                    fade_in_q15 = AUDIO_Q15_MAX;
            }
        } else {
            for (v = 0; v < NV; v++) {
                if (voice[v].note == NOTE_NONE) continue;
                int32_t gate = voice[v].gate;
                if (!gate) voice[v].glide.active = 0;
                for (i = 0; i < block_frames; i++) {
                    int16_t current_amp = audio_update_voice_amplitude(v, gate);
                    if (voice[v].env.state == AR_STATE_IDLE && !gate) {
                        voice[v].note = NOTE_NONE;
                        voice[v].glide.active = 0;
                        break;
                    }
                    if (!current_amp || !voice_mixer.level_q15[v]) continue;
                    audio_add_voice(&block_dry[2u * i], &block_fx[2u * i], v, &voice[v].osc, &voice_juno_filter[v], &voice_dc[v], current_amp);
                }
            }
        }

        for (i = 0; i < block_frames; i++) {
            int32_t fx_in[2] = {block_fx[2u * i], block_fx[2u * i + 1]};
            int32_t wet_left, wet_right;
            stereo_fx_process(&stereo_fx, fx_in, &wet_left, &wet_right);
            int32_t dry_in[2] = {block_dry[2u * i], block_dry[2u * i + 1]};
            voice_mixer_finish_master(dry_in, fx_bypassed ? 0 : stereo_fx.wet_q15, (int32_t[]){wet_left, wet_right});
            out[(chunk + i) * 2] = dry_in[0];
            out[(chunk + i) * 2 + 1] = dry_in[1];
        }
    }
}
/* ---- note assignment and arpeggiator events (main loop) */
static uint32_t last_note = 255, arp_velocity = 100;

static void queue_voice_transition(const int8_t notes[CHORD_VOICE_COUNT], uint32_t vel)
{
    uint32_t v;
    for (v = 0; v < NV; v++) {
        voice[v].pending_note = notes[v];
        voice[v].pending_inc = notes[v] == NOTE_NONE ? 0u : note_phase_inc((uint8_t)notes[v]);
        voice[v].pending_gate = notes[v] == NOTE_NONE ? 0 : (int32_t)(vel * 90u);
        voice[v].velocity = voice[v].pending_gate;
    }
    chord_generation++;
}

static void arp_apply_event(const arp_event_t *event)
{
    if (event->release_voice >= 0 && event->release_voice < (int8_t)NV) {
        uint32_t rv = (uint8_t)event->release_voice;
        voice[rv].gate = 0;
        voice[rv].velocity = 0;
        voice[rv].glide.active = 0;
    }
    if (event->gate && event->voice >= 0 && event->voice < (int8_t)NV) {
        uint32_t v = (uint8_t)event->voice;
        uint32_t new_inc = note_phase_inc((uint8_t)event->note);
        uint32_t cur_pitch = voice[v].glide.active ? (uint32_t)voice[v].glide.cur_inc : voice[v].inc;
        /* Use last_chord_inc as the starting point for glide when:
         * - glide_enabled is set, AND
         * - the voice had a previous chord pitch (last_chord_inc != 0), AND
         * - we're not starting from completely silent (note != NOTE_NONE or we have stored pitch)
         * This allows glide continuity even after silent transitions or NOTE_NONE states */
        if (voice[v].glide_enabled && voice[v].last_chord_inc != 0 && cur_pitch != 0 && cur_pitch != new_inc) {
            glide_init(&voice[v].glide, voice[v].last_chord_inc, new_inc, voice[v].env.attack_idx);
            voice[v].inc = voice[v].last_chord_inc;
        } else if (voice[v].glide_enabled && voice[v].note != NOTE_NONE && cur_pitch != 0 && cur_pitch != new_inc) {
            /* Legacy glide from current pitch (for backwards compatibility) */
            glide_init(&voice[v].glide, cur_pitch, new_inc, voice[v].env.attack_idx);
            voice[v].inc = cur_pitch;
        } else {
            voice[v].glide.active = 0;
            voice[v].inc = new_inc;
            /* Only reset DSP when starting from silence; on legato retrigger
             * keep the phase/filter running to avoid a waveform click. */
            if (voice[v].note == NOTE_NONE)
                audio_reset_voice_dsp(v);
        }
        voice[v].note = event->note;
        /* Preserve the chord pitch for future glide continuity */
        if (voice[v].glide_enabled) {
            voice[v].last_chord_inc = cur_pitch;
        }
        voice[v].gate = (int32_t)(arp_velocity * 90u);
        voice[v].velocity = voice[v].gate;
        voice_lfo_note_on(&voice_lfos, (uint8_t)v);
        voice[v].osc.phase_inc =
            (uint32_t)(((uint64_t)voice[v].inc * get_eff_global_bend()) >> 16);
    }
}

static void arp_apply_events(void)
{
    arp_event_t event;
    if (held_arp_event_valid && !fading_chord && audio_generation == chord_generation) {
        arp_apply_event(&held_arp_event);
        held_arp_event_valid = 0;
    }
    while (arp_take_event(&arpeggiator, &event)) {
        if (fading_chord || audio_generation != chord_generation) {
            held_arp_event = event;
            held_arp_event_valid = 1;
        } else {
            arp_apply_event(&event);
        }
    }
}

static void play(uint32_t note, uint32_t vel)
{
    int8_t notes[CHORD_VOICE_COUNT];
    int8_t silent[CHORD_VOICE_COUNT] = {NOTE_NONE, NOTE_NONE, NOTE_NONE, NOTE_NONE};

    if (note > 127u || !vel)
        return;
    held_arp_event_valid = 0;
    current_trigger = note;
    if (note >= 60u && note <= 72u)   /* C4-C5: 13 notes */
        mapper_input_note = note;
    last_note = note;
    arp_velocity = vel;
    chord_mapper_get(&chord_mapper, note, notes);
    if (arpeggiator.mode != ARP_OFF) {
        queue_voice_transition(silent, vel);
        arp_trigger(&arpeggiator, note, notes);
    } else {
        queue_voice_transition(notes, vel);
    }
}

static void stop(uint32_t note)
{
    uint32_t v;
    if (note != current_trigger)
        return;
    if (arpeggiator.mode != ARP_OFF)
        arp_release(&arpeggiator, note);
    if (fading_chord || audio_generation != chord_generation) {
        int8_t silent[CHORD_VOICE_COUNT] = {NOTE_NONE, NOTE_NONE, NOTE_NONE, NOTE_NONE};
        queue_voice_transition(silent, 0);
    }
    for (v = 0; v < NV; v++)
        voice[v].gate = 0;
    arp_apply_events();
    current_trigger = 255u;
}

static void seq_apply_events(void)
{
    seq_event_t event;
    while (seq_take_event(&sequencer, &event)) {
        if (event.gate && event.note != NOTE_NONE) {
            play((uint32_t)event.note, event.vel ? event.vel : 100u);
        } else {
            stop(current_trigger);
        }
    }
}

static int quiet(void)                          /* nothing sounds, not even a release */
{
    uint32_t v;
    if (audio_generation != chord_generation || fading_chord)
        return 0;
    for (v = 0; v < NV; v++)
        if (voice[v].gate || voice[v].amp) return 0;
    return 1;
}

/* ---- HOME, EDIT and FX screens */
#define C_ACC RGB(180, 140, 255)                /* lilac, as the logo */
#define C_KEY RGB(210, 210, 210)
#define C_OFF RGB(90, 90, 90)

/* ---- Color-by-Voice RGB565 macros (per specification) ---- */
#define C_VOICE1 RGB(255, 75, 75)    /* Voice 1: Red / Coral */
#define C_VOICE2 RGB(255, 200, 75)  /* Voice 2: Amber / Gold */
#define C_VOICE3 RGB(75, 75, 255)   /* Voice 3: Royal Blue */
#define C_VOICE4 RGB(200, 75, 255)  /* Voice 4: Violet / Magenta */
#define C_SYSTEM RGB(210, 210, 210) /* System / Global: Off-White / Gray */
#define KEY0 53u                                /* key 0 = F3 */
static char current_patch_name[16] = "INIT PATCH";
static const uint16_t VOICE_COLOUR[CHORD_VOICE_COUNT] = {
    C_VOICE1, C_VOICE2, C_VOICE3, C_VOICE4
};

/* ENV Menu pages (4 pages for V1-V4) */
static menu_page_t env_pages[4] = {
    {
        .title = "ENV",
        .theme_color = C_VOICE1,
        .slots = {
            { .label = "Attack", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Release", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Glide", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    },
    {
        .title = "ENV",
        .theme_color = C_VOICE2,
        .slots = {
            { .label = "Attack", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Release", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Glide", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    },
    {
        .title = "ENV",
        .theme_color = C_VOICE3,
        .slots = {
            { .label = "Attack", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Release", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Glide", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    },
    {
        .title = "ENV",
        .theme_color = C_VOICE4,
        .slots = {
            { .label = "Attack", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Release", .suffix = "ms", .val_ptr = NULL, .min_val = 0, .max_val = 2000 },
            { .label = "Glide", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    }
};

/* EDIT Menu pages (4 pages for V1-V4) */
static menu_page_t edit_pages[4] = {
    {
        .title = "EDIT",
        .theme_color = C_VOICE1,
        .slots = {
            { .label = "Level", .suffix = "%", .val_ptr = NULL, .min_val = 0, .max_val = 100 },
            { .label = "Pan", .suffix = "-24/+24", .val_ptr = NULL, .min_val = -24, .max_val = 24 }
        }
    },
    {
        .title = "EDIT",
        .theme_color = C_VOICE2,
        .slots = {
            { .label = "Cut", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
            { .label = "HPF", .suffix = "Hz", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
            { .label = "Fmod", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    },
    {
        .title = "EDIT",
        .theme_color = C_VOICE3,
        .slots = {
            { .label = "Cut", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
            { .label = "HPF", .suffix = "Hz", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
            { .label = "Fmod", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    },
    {
        .title = "EDIT",
        .theme_color = C_VOICE4,
        .slots = {
            { .label = "Cut", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
            { .label = "HPF", .suffix = "Hz", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
            { .label = "Fmod", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    }
};


/* GLOBAL Menu page (1 page) */
static menu_page_t global_page = {
    .title = "MIDI",
    .theme_color = C_SYSTEM,
    .slots = {
        { .label = "Midi Ch", .suffix = "all/1..16", .val_ptr = &global_val_ch, .min_val = 0, .max_val = 16 },


        { .label = "-", .suffix = "", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
    }
};

/* HOME Menu page (1 page) */
static menu_page_t home_page = {
    .title = "IN (chromatic note)",
    .theme_color = C_SYSTEM,
    .slots = {
        { .label = "V1", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
        { .label = "V2", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
        { .label = "V3", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 },
        { .label = "V4", .suffix = "-", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
    }
};

/* LFO Menu pages (3 pages for LFO 1, LFO 2, LFO SETTINGS) */
static int16_t lfo_slot_vals[16] = {0};
static menu_page_t lfo_pages[4] = {
    {
        .title = "LFO 1",
        .theme_color = C_VOICE1,
        .slots = {
            { .label = "Dst", .suffix = "VCA/FX", .val_ptr = &lfo_slot_vals[0], .min_val = 0, .max_val = 1 },
            { .label = "Lvl", .suffix = "", .val_ptr = &lfo_slot_vals[1], .min_val = 0, .max_val = 48 },
            { .label = "Pan", .suffix = "", .val_ptr = &lfo_slot_vals[2], .min_val = 0, .max_val = 48 },
            { .label = "-", .suffix = "", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    },
    {
        .title = "LFO 2",
        .theme_color = C_VOICE2,
        .slots = {
            { .label = "Tun", .suffix = "", .val_ptr = &lfo_slot_vals[4], .min_val = 0, .max_val = 48 },
            { .label = "PWM", .suffix = "", .val_ptr = &lfo_slot_vals[5], .min_val = 0, .max_val = 48 },
            { .label = "Cut", .suffix = "", .val_ptr = &lfo_slot_vals[6], .min_val = 0, .max_val = 48 },
            { .label = "-", .suffix = "", .val_ptr = NULL, .min_val = 0, .max_val = 0 }
        }
    },
    {
        .title = "LFO 1 GLOBAL",
        .theme_color = C_SYSTEM,
        .slots = {
            { .label = "L1 Shape", .suffix = "Sine/Tri/Saw/Sqr/Nos", .val_ptr = &lfo_slot_vals[8], .min_val = 0, .max_val = 4 },
            { .label = "L1 Rate", .suffix = "Hz", .val_ptr = &lfo_slot_vals[9], .min_val = 1, .max_val = 250 },
            { .label = "L1 Trig", .suffix = "FREE/RETRIG", .val_ptr = &lfo_slot_vals[10], .min_val = 0, .max_val = 1 },
            { .label = "L1 Delay", .suffix = "", .val_ptr = &lfo_slot_vals[11], .min_val = 0, .max_val = 48 }
        }
    },
    {
        .title = "LFO 2 GLOBAL",
        .theme_color = C_SYSTEM,
        .slots = {
            { .label = "L2 Shape", .suffix = "Sine/Tri/Saw/Sqr/Nos", .val_ptr = &lfo_slot_vals[12], .min_val = 0, .max_val = 4 },
            { .label = "L2 Rate", .suffix = "Hz", .val_ptr = &lfo_slot_vals[13], .min_val = 1, .max_val = 250 },
            { .label = "L2 Trig", .suffix = "FREE/RETRIG", .val_ptr = &lfo_slot_vals[14], .min_val = 0, .max_val = 1 },
            { .label = "L2 Delay", .suffix = "", .val_ptr = &lfo_slot_vals[15], .min_val = 0, .max_val = 48 }
        }
    }
};
static int black(uint32_t note) { return (0x54Au >> (note % 12u)) & 1u; }

static void draw_keys_at(uint32_t lit, uint32_t y,
                         const int8_t assignments[CHORD_VOICE_COUNT])
{
    uint32_t k, w = 0;
    cv_begin(240, 56, C_BLACK);
    for (k = 0; k < 27u; k++)                   /* 16 white keys of 14 px from x = 8 */
        if (!black(KEY0 + k)) {
            cv_rect(8 + (int32_t)w * 14, 0, 13, 56, lit >> k & 1u ? C_ACC : C_KEY);
            w++;
        }
    for (k = 0, w = 0; k < 27u; k++)            /* the black ones on the line between two white */
        if (black(KEY0 + k))
            cv_rect(8 + (int32_t)w * 14 - 5, 0, 9, 34, lit >> k & 1u ? C_ACC : C_BLACK);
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
                    cv_rect((int32_t)x0, 0, (int32_t)(x1 - x0), 56,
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
                    cv_rect((int32_t)x0, 0, (int32_t)(x1 - x0), 34,
                            VOICE_COLOUR[voice]);
                    index++;
                }
        }
    }
    cv_blit(0, (int32_t)y);
}

static int32_t batt_avg = -1;
static uint32_t last_batt_pct = 999u;

/* Battery ADC full-scale reference. The battery is read through a divider
 * (fm1_adc.h: PB1 = battery divider), so a full cell (~4.2 V) never reaches
 * the ADC's raw 1023. Map the real full-charge ADC reading to 100%.
 *
 * NOTE: BATT_ADC_FULL must be measured on hardware at full charge. 624 is the
 * value implied by the reported "full charge reads 61%" symptom
 * (624 * 100 / 1023 = 60.99). Confirm against the actual divider before ship. */
#define BATT_ADC_FULL 624u
#define BATT_ADC_EMPTY 0u

static void draw_battery_indicator(void)
{
    int32_t raw = fm1_adc_read(FM1_ADC_BATT);
    if (raw >= 0) {
        if (batt_avg < 0) {
            batt_avg = raw * 16;
        } else {
            batt_avg += (raw * 16 - batt_avg) / 8; /* smoothing filter */
        }
    }
    uint32_t smooth_raw = (batt_avg >= 0) ? (uint32_t)(batt_avg / 16) : BATT_ADC_FULL;
    uint32_t pct;
    if (smooth_raw >= BATT_ADC_FULL) {
        pct = 100u;                    /* full charge */
    } else if (smooth_raw <= BATT_ADC_EMPTY) {
        pct = 0u;                      /* empty */
    } else {
        pct = ((smooth_raw - BATT_ADC_EMPTY) * 100u) /
              (BATT_ADC_FULL - BATT_ADC_EMPTY);  /* integer only: all args <= 1023 */
    }

    if (pct != last_batt_pct) {
        last_batt_pct = pct;
        home_drawn = ~0u;
        edit_drawn = ~0u;
        fx_drawn = ~0u;
        env_drawn = ~0u;
        osc_drawn = ~0u;
        lfo_drawn = ~0u;
        glo_drawn_hash = ~0u;
        ui_menu_page_drawn = ~0u;
    }

    uint16_t color = RGB(0, 255, 0);    /* Green >75% */
    if (pct <= 25u) {
        color = RGB(255, 0, 0);        /* Red <=25% */
    } else if (pct <= 50u) {
        color = RGB(255, 125, 0);      /* Orange >25% <=50% */
    } else if (pct <= 75u) {
        color = RGB(255, 255, 0);      /* Yellow >50% <=75% */
    }

    char bat_str[8];
    bat_str[0] = 'B';
    bat_str[1] = ':';
    int pos = 2;
    if (pct >= 100u) {
        bat_str[pos++] = '1';
        bat_str[pos++] = '0';
        bat_str[pos++] = '0';
    } else if (pct >= 10u) {
        bat_str[pos++] = (char)('0' + (pct / 10u) % 10u);
        bat_str[pos++] = (char)('0' + (pct % 10u));
    } else {
        bat_str[pos++] = (char)('0' + (pct % 10u));
    }
    bat_str[pos++] = '%';
    bat_str[pos++] = '\0';

    cv_begin(58, 16, C_BLACK);
    cv_text(0, 0, &FONT_S, bat_str, color);
    cv_blit(5, 225);
}

static void draw_home(uint32_t lit)
{
    char incoming[5], chord[24], voice_note[5];
    int8_t notes[CHORD_VOICE_COUNT];
    uint32_t v;
    uint32_t input_note = last_note < 128u ? last_note : mapper_input_note;

    lcd_fill(0, 0, 240, 240, C_BLACK);
    midi_note_name(input_note, incoming);
    chord_mapper_get(&chord_mapper, input_note, notes);
    chord_name(notes, chord);
    
    uint16_t box_color = C_WHITE;
    if (last_note == 255u) {
        box_color = ((fm1_ms / 400u) & 1u) ? C_BLACK : UI_COLOR_CYAN;
    }
    
    draw_text_box(10, 10, 110, &FONT_L, incoming, box_color, 0);
    draw_text_box(120, 16, 110, &FONT_S, chord, C_WHITE, 2);
    cv_begin(220, 1, C_BLACK);
    cv_rect(0, 0, 220, 1, C_OFF);
    cv_blit(10, 58);
    for (v = 0; v < CHORD_VOICE_COUNT; v++) {
        midi_note_name(notes[v] < 0 ? 128u : (uint8_t)notes[v], voice_note);
        draw_text_box((int32_t)(10u + v * 55u), 104, 50, &FONT_L,
                      voice_note, VOICE_COLOUR[v], 1);
    }
    draw_keys_at(lit, 140u, notes);
    /* Patch name: append "*" when the active preset differs from the saved one. */
    {
        char name_disp[18];
        uint32_t n = 0;
        while (n < 15u && current_patch_name[n]) {
            name_disp[n] = current_patch_name[n];
            n++;
        }
        if (patch_is_modified() && n < 16u) {
            name_disp[n++] = '*';
        }
        name_disp[n] = '\0';
        draw_text_box(10, 212, 220, &FONT_S, name_disp, C_WHITE, 1);
    }
    draw_battery_indicator();
}

static void draw_edit_screen(uint32_t blink_on)
{
    if (ui_edit_subpage == 0) {
        ui_draw_edit_voice_page(edit_lvl, edit_pan, edit_voice_row, blink_on, &edit_drawn);
    } else {
        ui_draw_edit_filter_page(edit_cutoff, edit_hpf, edit_env_mod, edit_filter_row, blink_on, &edit_drawn);
    }
    draw_battery_indicator();
}

static void draw_env_screen(uint32_t blink_on)
{
    uint8_t att[4], rel[4], gld[4];
    uint32_t i;
    for (i = 0; i < 4u; i++) {
        att[i] = voice[i].env.attack_idx;
        rel[i] = voice[i].env.release_idx;
        gld[i] = edit_glide[i];
    }
    ui_draw_env_page(att, rel, gld, env_row, blink_on, &env_drawn);
    draw_battery_indicator();
}

/* ---- UI Placeholders for unimplemented menus ---- */
static void draw_placeholder_screen(const char *title)
{
    lcd_fill(0, 0, 240, 240, C_BLACK);
    draw_text_box(0, 108, 240, &FONT_S, title, C_WHITE, 1);
    draw_text_box(0, 124, 240, &FONT_S, "Under Construction", C_WHITE, 1);
    draw_battery_indicator();
}

static void draw_lfo_screen(uint32_t blink_on)
{
    if (ui_lfo_subpage == 0) {
        ui_draw_lfo1_page(lfo1_dst, lfo1_lvl, lfo1_pan, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 1) {
        ui_draw_lfo1_pv_page(lfo1_pv_wave, lfo1_pv_rate, lfo1_pv_delay, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 2) {
        ui_draw_lfo2_page(lfo2_tun, lfo2_pwm, lfo2_cut, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 3) {
        ui_draw_lfo2_pv_page(lfo2_pv_wave, lfo2_pv_rate, lfo2_pv_delay, lfo_row, blink_on, &lfo_drawn);
    } else if (ui_lfo_subpage == 4) {
        ui_draw_lfo_trigger_page(lfo1_pv_trig, lfo2_pv_trig, lfo_row, blink_on, &lfo_drawn);
    }
    draw_battery_indicator();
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
    macro_slot_t *mslot = &macro_sys.slots[m_idx];

    uint32_t hash = 0xAA000000u | ((uint32_t)ui_glo_subpage << 20) |
                    ((uint32_t)(glo_macro_sel & 7u) << 16) |
                    ((uint32_t)(mslot->cc_source & 127u) << 8) |
                    ((uint32_t)blink_on << 7);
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
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, (m_idx == 0) ? "MACRO 1" : "MACRO 2", UI_COLOR_CYAN, 0);
    }

    /* 1. Source CC Row at Y = 52 */
    {
        uint16_t col_src = (glo_macro_sel == 0) ? (!blink_on ? UI_COLOR_BG : UI_COLOR_CYAN) : UI_COLOR_STATIC;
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

        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Src CC:", UI_COLOR_STATIC);
        cv_text(60, 2, &FONT_S, cc_buf, col_src);
        cv_blit(10, 52);
    }

    /* 2. Group header / page label at Y = 78 */
    {
        uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
        cv_begin(220, 18, UI_COLOR_BG);
        char grp_hdr[24];
        grp_hdr[0] = 'L'; grp_hdr[1] = 'i'; grp_hdr[2] = 'n'; grp_hdr[3] = 'k';
        grp_hdr[4] = 's'; grp_hdr[5] = ' ';
        grp_hdr[6] = (char)('1' + cur_grp * 4);
        grp_hdr[7] = '-';
        grp_hdr[8] = (char)('4' + cur_grp * 4);
        grp_hdr[9] = ' '; grp_hdr[10] = '/'; grp_hdr[11] = '1'; grp_hdr[12] = '2';
        grp_hdr[13] = '\0';
        uint16_t grp_col = (glo_macro_sel > 0) ? (!blink_on ? UI_COLOR_BG : UI_COLOR_CYAN) : UI_COLOR_STATIC;
        cv_text(0, 0, &FONT_S, grp_hdr, grp_col);
        cv_blit(10, 78);
    }

    /* 3. Four link destination slots at Y = 98, 126, 154, 182 */
    {
        uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
        uint32_t s;
        char pct_buf[8];
        for (s = 0; s < 4u; s++) {
            uint32_t link_idx = cur_grp * 4u + s;
            macro_link_t *lnk = &mslot->links[link_idx];
            uint32_t y = 98u + s * 28u;

            cv_begin(220, 22, UI_COLOR_BG);
            char slot_idx_str[4];
            slot_idx_str[0] = (char)('1' + s);
            slot_idx_str[1] = ':';
            slot_idx_str[2] = ' ';
            slot_idx_str[3] = '\0';
            cv_text(0, 2, &FONT_S, slot_idx_str, UI_COLOR_STATIC);

            if (lnk->dest_id != MACRO_DEST_NONE) {
                const char *dname = MACRO_DEST_INFO[lnk->dest_id].name;
                cv_text(24, 2, &FONT_S, dname, UI_COLOR_CYAN);
                fmt_pct_str(pct_buf, lnk->depth_pct);
                cv_text(160, 2, &FONT_S, pct_buf, UI_COLOR_CYAN);
            } else {
                cv_text(24, 2, &FONT_S, "---", C_OFF);
                cv_text(160, 2, &FONT_S, "OFF", C_OFF);
            }
            cv_blit(10, y);
        }
    }

    draw_battery_indicator();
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
    uint32_t hash = 0xBB000000u | ((uint32_t)ui_glo_subpage << 20) |
                    ((uint32_t)(set.bend_mode & 1u) << 16) |
                    ((uint32_t)blink_on << 7);
    if (set.bend_mode == 0u) {
        hash |= ((uint32_t)(set.bend_depths[0] + 100) << 0) |
                ((uint32_t)(set.bend_depths[1] + 100) << 8) |
                ((uint32_t)(set.bend_depths[2] + 100) << 16) |
                ((uint32_t)(set.bend_depths[3] + 100) << 24);
    } else {
        hash |= ((uint32_t)(set.bend_cents[0] + 100) << 0) |
                ((uint32_t)(set.bend_cents[1] + 100) << 8) |
                ((uint32_t)(set.bend_cents[2] + 100) << 16) |
                ((uint32_t)(set.bend_cents[3] + 100) << 24);
    }

    const char *bend_names[4] = {
        "V1 Pitch", "V2 Pitch", "V3 Pitch", "V4 Pitch"
    };

    if (glo_drawn_hash == hash)
        return;

    int full_redraw = (glo_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "BEND", UI_COLOR_CYAN, 0);
    }

    /* 1. Top row at Y = 52 */
    {
        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Pitch Bend", UI_COLOR_CYAN);
        cv_blit(10, 52);
    }

    /* 2. Parameter 0: Mode at Y = 78 (always selected on this page, so blinks) */
    {
        uint16_t col0 = !blink_on ? UI_COLOR_BG : UI_COLOR_CYAN;
        cv_begin(220, 18, UI_COLOR_BG);
        cv_text(0, 0, &FONT_S, "Mode:", UI_COLOR_STATIC);
        const char *m_name = (set.bend_mode == 0u) ? "semitones" : "cents";
        cv_text(60, 0, &FONT_S, m_name, col0);
        cv_blit(10, 78);
    }

    /* 3. Four link destination slots at Y = 98, 126, 154, 182 */
    {
        char st_buf[8];
        for (uint32_t s = 0; s < 4u; s++) {
            uint32_t y = 98u + s * 28u;
            cv_begin(220, 22, UI_COLOR_BG);
            char slot_idx_str[4];
            slot_idx_str[0] = (char)('1' + s);
            slot_idx_str[1] = ':';
            slot_idx_str[2] = ' ';
            slot_idx_str[3] = 0;
            cv_text(0, 2, &FONT_S, slot_idx_str, UI_COLOR_STATIC);
            cv_text(24, 2, &FONT_S, bend_names[s], UI_COLOR_CYAN);
            if (set.bend_mode == 0u) {
                fmt_semitone_str(st_buf, set.bend_depths[s]);
            } else {
                fmt_cents_str(st_buf, set.bend_cents[s]);
            }
            cv_text(160, 2, &FONT_S, st_buf, UI_COLOR_CYAN);
            cv_blit(10, y);
        }
    }

    draw_battery_indicator();
    glo_drawn_hash = hash;
}

static void draw_aftch_page(uint32_t blink_on)
{
    uint8_t cur_grp = (glo_macro_sel > 0) ? (glo_macro_sel - 1) : 0;
    if (cur_grp > 4) cur_grp = 4;

    uint32_t hash = 0xBC000000u | ((uint32_t)ui_glo_subpage << 20) |
                    ((uint32_t)(glo_macro_sel & 7u) << 16) |
                    ((uint32_t)blink_on << 7);
    for (uint32_t li = 0; li < 4u; li++) {
        uint32_t idx = cur_grp * 4u + li;
        if (idx < 20u) hash ^= ((uint32_t)(set.aft_depths[idx] + 100) << (li * 5));
    }

    if (glo_drawn_hash == hash)
        return;

    int full_redraw = (glo_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "AFTCH", UI_COLOR_CYAN, 0);
    }

    /* 1. Top row at Y = 52 */
    {
        uint16_t col_src = (glo_macro_sel == 0) ? (!blink_on ? UI_COLOR_BG : UI_COLOR_CYAN) : UI_COLOR_STATIC;
        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Aftertouch", col_src);
        cv_blit(10, 52);
    }

    /* 2. Group header / page label at Y = 78 */
    {
        cv_begin(220, 18, UI_COLOR_BG);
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
        uint16_t grp_col = (glo_macro_sel > 0) ? (!blink_on ? UI_COLOR_BG : UI_COLOR_CYAN) : UI_COLOR_STATIC;
        cv_text(0, 0, &FONT_S, grp_hdr, grp_col);
        cv_blit(10, 78);
    }

    /* 3. Four link destination slots at Y = 98, 126, 154, 182 */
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
            uint32_t y = 98u + s * 28u;

            cv_begin(220, 22, UI_COLOR_BG);
            char slot_idx_str[4];
            slot_idx_str[0] = (char)('1' + s);
            slot_idx_str[1] = ':';
            slot_idx_str[2] = ' ';
            slot_idx_str[3] = 0;
            cv_text(0, 2, &FONT_S, slot_idx_str, UI_COLOR_STATIC);

            if (link_idx < 18u) {
                cv_text(24, 2, &FONT_S, aft_names[link_idx], UI_COLOR_CYAN);
                fmt_pct_str(pct_buf, set.aft_depths[link_idx]);
                cv_text(160, 2, &FONT_S, pct_buf, UI_COLOR_CYAN);
            } else {
                cv_text(24, 2, &FONT_S, "---", C_OFF);
                cv_text(160, 2, &FONT_S, "OFF", C_OFF);
            }
            cv_blit(10, y);
        }
    }

    draw_battery_indicator();
    glo_drawn_hash = hash;
}

static void draw_glo_screen(uint32_t blink_on)
{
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
    uint32_t hash = 0xDD000000u | (uint32_t)(set.ch & 0x1Fu) | ((uint32_t)blink_on << 31);
    if (glo_drawn_hash == hash)
        return;

    int full_redraw = (glo_drawn_hash == ~0u);
    if (full_redraw) {
        lcd_fill(0, 0, 240, 240, UI_COLOR_BG);
        draw_text_box(10, 12, 220, &FONT_L, "MIDI", UI_COLOR_CYAN, 0);
    }

    /* Parameter 0: Midi Ch at Y = 56 */
    {
        uint16_t col0 = !blink_on ? UI_COLOR_BG : UI_COLOR_CYAN;
        char ch_buf[8];
        if (set.ch == 0) {
            ch_buf[0] = 'a'; ch_buf[1] = 'l'; ch_buf[2] = 'l'; ch_buf[3] = 0;
        } else {
            int pos = 0;
            if (set.ch >= 10) ch_buf[pos++] = (char)('0' + set.ch / 10);
            ch_buf[pos++] = (char)('0' + set.ch % 10);
            ch_buf[pos] = 0;
        }
        cv_begin(220, 22, UI_COLOR_BG);
        cv_text(0, 2, &FONT_S, "Midi Ch:", UI_COLOR_STATIC);
        cv_text(80, 2, &FONT_S, ch_buf, col0);
        cv_blit(10, 56);
    }

    draw_battery_indicator();
    glo_drawn_hash = hash;
}
static void draw_toast_overlay(void)
{
    if (toast_start_ms && (fm1_ms - toast_start_ms < toast_duration_ms)) {
        int32_t bh = 24;
        int32_t by = (240 - bh) / 2;  /* Center vertically */
        /* Draw full black background (4th arg is height, not bottom Y). */
        lcd_fill(0, by, 240, bh, C_BLACK);
        int32_t tw = text_w(toast_font, toast_msg);
        if (tw > 0) {
            uint16_t fg = (toast_type == 1) ? UI_COLOR_GREEN :
                          (toast_type == 2) ? UI_COLOR_RED :
                          (toast_type == 3) ? UI_COLOR_CYAN : UI_COLOR_STATIC;
            cv_begin((uint32_t)tw + 4u, (uint32_t)toast_font->h, C_BLACK);
            cv_text(2, 0, toast_font, toast_msg, fg);
            cv_blit(10, by + 4);
        }
    } else if (toast_start_ms && (fm1_ms - toast_start_ms >= toast_duration_ms)) {
        toast_start_ms = 0;
        glo_drawn_hash = ~0u;
        home_drawn = edit_drawn = fx_drawn = env_drawn = osc_drawn = lfo_drawn = ui_menu_page_drawn = ~0u;
        preset_manager_invalidate();
    }
}


/* Unified collision-free 38-word synth parameter layout:
 * params[0..3]   : (osc_wav[k] & 0x7F) | ((edit_glide[k] & 1) << 7) | ((edit_env_mod[k] & 0x3F) << 8)
 * params[4..7]   : osc_spw[k] (0..48)
 * params[8..11]  : osc_drf[k] (0..48)
 * params[12..15] : edit_lvl[k] (0..48)
 * params[16..19] : edit_pan[k] (0..48)
 * params[20..23] : voice[k].env.attack_idx (0..48)
 * params[24..27] : voice[k].env.release_idx (0..48)
 * params[28]     : stereo_fx.delay_ms (20..750)
 * params[29]     : (fx_feedback_pct & 0xFF) | ((fx_flutter_amt & 0x7F) << 8)
 * params[30]     : V1 (low byte) & V2 (high byte) of (cutoff & 0x3F) | ((hpf & 3) << 6)
 * params[31]     : V3 (low byte) & V4 (high byte) of (cutoff & 0x3F) | ((hpf & 3) << 6)
 * params[32]     : (fx_send_lvl[0] & 0x3F) | ((fx_send_lvl[1] & 0x3F) << 6) | ((fx_bypassed ? 1 : 0) << 12)
 * params[33]     : (fx_send_lvl[2] & 0x3F) | ((fx_send_lvl[3] & 0x3F) << 6)
 * params[34]     : (lfo1_shape & 7) | ((lfo1_retrigger & 1) << 3) | ((lfo2_shape & 7) << 4) | ((lfo2_retrigger & 1) << 7)
 * params[35]     : (lfo1_rate_hz10 & 0xFF) | ((lfo2_rate_hz10 & 0xFF) << 8)
 * params[36]     : (lfo1_delay_idx & 0xFF) | ((lfo2_delay_idx & 0xFF) << 8)
 * params[37]     : (set.ch & 0x1F) | ((set.pitch_bend_dest & 0x07) << 13)
 */
static void synth_capture_preset_params(int16_t params[38])
{
    uint32_t k;
    for (k = 0; k < 4u; k++) {
        params[0 + k] = (int16_t)((osc_wav[k] & 0x7Fu) | ((edit_glide[k] & 1u) << 7) | (((uint16_t)edit_env_mod[k] & 0x3Fu) << 8));
        params[4 + k] = (int16_t)osc_spw[k];
        params[8 + k] = (int16_t)osc_drf[k];
        params[12 + k] = (int16_t)edit_lvl[k];
        params[16 + k] = (int16_t)edit_pan[k];
        params[20 + k] = (int16_t)voice[k].env.attack_idx;
        params[24 + k] = (int16_t)voice[k].env.release_idx;
    }
    params[28] = (int16_t)stereo_fx.delay_ms;
    params[29] = (int16_t)(((uint16_t)fx_feedback_pct & 0xFFu) | (((uint16_t)fx_flutter_amt & 0x7Fu) << 8));
    params[30] = (int16_t)(((uint16_t)edit_cutoff[0] & 0x3Fu) | (((uint16_t)edit_hpf[0] & 0x03u) << 6) |
                          ((((uint16_t)edit_cutoff[1] & 0x3Fu) | (((uint16_t)edit_hpf[1] & 0x03u) << 6)) << 8));
    params[31] = (int16_t)(((uint16_t)edit_cutoff[2] & 0x3Fu) | (((uint16_t)edit_hpf[2] & 0x03u) << 6) |
                          ((((uint16_t)edit_cutoff[3] & 0x3Fu) | (((uint16_t)edit_hpf[3] & 0x03u) << 6)) << 8));
    params[32] = (int16_t)(((uint16_t)fx_send_lvl[0] & 0x3Fu) | (((uint16_t)fx_send_lvl[1] & 0x3Fu) << 6) |
                          (((uint16_t)(fx_bypassed ? 1u : 0u)) << 12));
    params[33] = (int16_t)(((uint16_t)fx_send_lvl[2] & 0x3Fu) | (((uint16_t)fx_send_lvl[3] & 0x3Fu) << 6));
    params[34] = (int16_t)(((uint16_t)lfo1_shape & 7u) | (((uint16_t)lfo1_retrigger & 1u) << 3) |
                          (((uint16_t)lfo2_shape & 7u) << 4) | (((uint16_t)lfo2_retrigger & 1u) << 7));
    params[35] = (int16_t)(((uint16_t)lfo1_rate_hz10 & 0xFFu) | (((uint16_t)lfo2_rate_hz10 & 0xFFu) << 8));
    params[36] = (int16_t)(((uint16_t)lfo1_delay_idx & 0xFFu) | (((uint16_t)lfo2_delay_idx & 0xFFu) << 8));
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
    if (set.ch > 16) set.ch = 16;
    set.pitch_bend_dest = (uint8_t)(((uint16_t)params[37] >> 13) & 0x07u);
    if (set.pitch_bend_dest > 5) set.pitch_bend_dest = 5;

    for (k = 0; k < 4u; k++) {
        osc_wav[k] = (uint8_t)((uint16_t)params[0 + k] & 0x7Fu);
        if (osc_wav[k] > 48u) osc_wav[k] = 48u;
        edit_glide[k] = (uint8_t)(((uint16_t)params[0 + k] >> 7) & 1u);
        voice[k].glide_enabled = edit_glide[k];
        edit_env_mod[k] = (uint8_t)(((uint16_t)params[0 + k] >> 8) & 0x3Fu);
        if (edit_env_mod[k] > 48u) edit_env_mod[k] = 48u;
        va_osc_set_type(&voice[k].osc, (int32_t)(((uint32_t)osc_wav[k] * 32767u) / 48u));

        osc_spw[k] = (uint8_t)(params[4 + k] > 48 ? 48 : params[4 + k] < 0 ? 0 : params[4 + k]);
        va_osc_set_pwm_sub(&voice[k].osc, (uint32_t)osc_spw[k] * 32767u / 48u);

        osc_drf[k] = (uint8_t)(params[8 + k] > 48 ? 48 : params[8 + k] < 0 ? 0 : params[8 + k]);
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

    uint16_t dms = (uint16_t)(params[28] > (int16_t)STEREO_FX_MAX_DELAY_MS ? (int16_t)STEREO_FX_MAX_DELAY_MS :
                              params[28] < (int16_t)STEREO_FX_MIN_DELAY_MS ? (int16_t)STEREO_FX_MIN_DELAY_MS : params[28]);
    stereo_fx_set_delay_ms(&stereo_fx, dms);

    uint8_t fbp = (uint8_t)((uint16_t)params[29] & 0xFFu);
    if (fbp > 99u) fbp = 99u;
    fx_feedback_pct = fbp;
    stereo_fx_set_feedback(&stereo_fx, (uint32_t)fbp * 127u / 99u);

    uint8_t flt = (uint8_t)(((uint16_t)params[29] >> 8) & 0x7Fu);
    if (flt > 127u) flt = 127u;
    fx_flutter_amt = flt;
    stereo_fx_set_flutter(&stereo_fx, flt);

    /* FX sends and bypass */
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

    /* LFO 1 & 2 shape, retrigger, rate, delay */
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
        lfo1_pv_trig[k] = lfo1_retrigger;
        lfo2_pv_wave[k] = lfo2_shape;
        lfo2_pv_rate[k] = lfo2_rate_hz10;
        lfo2_pv_delay[k] = lfo2_delay_idx;
        lfo2_pv_trig[k] = lfo2_retrigger;
        voice_lfo_set_wave(&voice_lfos, (uint8_t)k, 0, (voice_lfo_wave_t)lfo1_shape);
        voice_lfo_set_rate(&voice_lfos, (uint8_t)k, 0, (uint32_t)lfo1_rate_hz10 * 32767u / 250u);
        voice_lfo_set_delay(&voice_lfos, (uint8_t)k, 0, ATTACK_STEP_TABLE[lfo1_delay_idx]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)k, 0, lfo1_retrigger);
        voice_lfo_set_wave(&voice_lfos, (uint8_t)k, 1, (voice_lfo_wave_t)lfo2_shape);
        voice_lfo_set_rate(&voice_lfos, (uint8_t)k, 1, (uint32_t)lfo2_rate_hz10 * 32767u / 250u);
        voice_lfo_set_delay(&voice_lfos, (uint8_t)k, 1, ATTACK_STEP_TABLE[lfo2_delay_idx]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)k, 1, lfo2_retrigger);
    }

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
    lcd_fill(0, 108, 240, 24, C_BLACK);
    draw_text_box(10, 112, 220, &FONT_S, "SYSEX SAVING...", UI_COLOR_CYAN, 1);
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
                preset->params[0 + k] = (int16_t)lfo1_dst[k];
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
                edit_glide[k] = (uint8_t)(preset->params[8 + k] & 1);
                voice[k].glide_enabled = edit_glide[k];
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
                lfo1_dst[k] = (uint8_t)(preset->params[0 + k] & 1);
                voice_lfo1_set_dest(&voice_lfos, (uint8_t)k, lfo1_dst[k]);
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
            break;
        }
        default:
            break;
    }
}

static void draw_save_screen(uint32_t blink_on)
{
    preset_manager_render(blink_on);
}
static void draw_fx_screen(uint32_t blink_on)
{
    if (ui_fx_subpage == 0) {
        ui_draw_fx_delay_page(stereo_fx.delay_ms, fx_feedback_pct, fx_flutter_amt, fx_delay_sel, blink_on, &fx_drawn);
    } else {
        ui_draw_fx_send_page(fx_send_lvl, fx_send_pan, fx_send_row, blink_on, &fx_drawn);
    }
    draw_battery_indicator();
}

static void draw_osc_screen(uint32_t blink_on)
{
    ui_draw_osc_page(osc_wav, osc_spw, osc_drf, osc_row, blink_on, &osc_drawn);
    draw_battery_indicator();
}

static void ui_reset_fx_page(void)
{
    if (ui_fx_subpage == 0) {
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
            edit_glide[i] = 0;
            voice[i].glide_enabled = 0;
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
        voice_lfo_set_delay(&voice_lfos, (uint8_t)i, 0, ATTACK_STEP_TABLE[lfo1_pv_delay[i]]);
        voice_lfo_set_delay(&voice_lfos, (uint8_t)i, 1, ATTACK_STEP_TABLE[lfo2_pv_delay[i]]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)i, 0, lfo1_pv_trig[i]);
        voice_lfo_set_retrigger(&voice_lfos, (uint8_t)i, 1, lfo2_pv_trig[i]);
    }
}


/* GLOBAL screen is already partially implemented, will keep or update if needed */

/* ---- UI Template Renderer ---- */
static void draw_menu_page(const menu_page_t *page)
{
    char val_str[8];
    int16_t val;
    int k;
    int pos;

    /* ---- Header Region (Y: 0 to 55 px) ---- */
    /* Clear full screen on page entry, otherwise clear header */
    if (ui_menu_page_drawn == ~0u)
        lcd_fill(0, 0, 240, 240, C_BLACK);
    else
        lcd_fill(0, 0, 240, 55, C_BLACK);
    /* Title text: centered at Y=30, using the page's theme_color */
    draw_text_box(10, 12, 220, &FONT_L, page->title, page->theme_color, 1);

    /* ---- Parameter Slot Area (Y: 60 to 220 px) ---- */
    /* Exactly 4 horizontal parameter slots */
    for (k = 0; k < 4; k++) {
        int slot_y = 65 + (k * 38);
        const param_slot_t *slot = &page->slots[k];
        const char *label = slot->label;
        const char *suffix = slot->suffix;
        int16_t *val_ptr = slot->val_ptr;
        int16_t min_val = slot->min_val;
        int16_t max_val = slot->max_val;

        /* Clamp val_ptr if valid */
        if (val_ptr) {
            if (*val_ptr < min_val) *val_ptr = min_val;
            if (*val_ptr > max_val) *val_ptr = max_val;
            val = *val_ptr;
        } else {
            val = 0;
        }

        /* Format value to string using integer math only */
        uint16_t uval;
        if (val < 0) {
            uval = (uint16_t)(-val);
            val_str[0] = '-';
            pos = 1;
        } else {
            uval = (uint16_t)val;
            pos = 0;
        }
        /* Convert uval to decimal string */
        if (uval == 0) {
            val_str[pos++] = '0';
        } else {
            int8_t i = 0;
            uint16_t tmp = uval;
            while (tmp > 0) {
                i++;
                tmp /= 10u;
            }
            val_str[pos + i] = '\0';
            pos += i;
            while (uval > 0) {
                val_str[pos - i] = (char)('0' + (uval % 10u));
                uval /= 10u;
                i--;
            }
        }
        /* Append suffix if present */
        if (suffix) {
            val_str[pos++] = '\0'; /* null terminate */
            /* Copy suffix after value */
            uint8_t s = 0;
            while (suffix[s]) {
                val_str[pos + s] = suffix[s];
                s++;
            }
            val_str[pos + s] = '\0';
        } else {
            val_str[pos] = '\0';
        }

        /* Left-aligned label at X = 15 px */
        draw_text_box(10, (int32_t)slot_y, 48, &FONT_S, label,
                      C_VOICE1, 0); /* using C_VOICE1 as default text color */

        /* Right-aligned value and suffix at X = 225 px */
        /* Simple: draw from X=225 backwards */
        draw_text_box(225 - 40, (int32_t)slot_y, 40, &FONT_S, val_str, C_VOICE1, 2);
    }

    /* ---- Footer Region (Y: 225 to 240 px) ---- */
    /* Page indicators in FONT_SMALL using System Gray */
    lcd_fill(0, 225, 240, 240, C_BLACK);
    /* Example: "PAGE 1/3" - we'll use the current page index */
    /* Since this function draws one page, we indicate the page number */
    /* For now, draw static footer - in full implementation this would */
    /* be driven by the global page state */
    draw_text_box(10, 228, 220, &FONT_S, "PAGE ACTIVE", C_SYSTEM, 1);
    draw_battery_indicator();
}

/* ---- MIDI in: from the main loop, and from app_idle while the screen draws (idle_ok) */
static uint32_t idle_ok, clk_n, clk_t0, clk_bpm, clk_run, clk_beat_ms;
static uint8_t midi_in_active; /* re-entry guard: set when midi_in() is running */
static uint8_t midi_suppress_same_note = 1u; /* toggleable: 1 = suppress duplicate Note-On for current_trigger */

static void midi_in(void)
{
    if (midi_in_active) return; /* prevent nested re-entry */
    midi_in_active = 1;
    uint8_t st, d1, d2;
    int src;
    while ((src = midi_get(&st, &d1, &d2)) != 0) {   /* 1 USB, 2 the TRS jack */
        uint32_t ty = st & 0xF0u;
        if (st == 0xF8u) {                      /* clock: 24 a quarter note */
            arp_external_clock(&arpeggiator, fm1_ms);
            seq_external_clock(&sequencer, fm1_ms);
            if (clk_n % 24u == 0u) {
                if (clk_n) {
                    uint32_t ms = fm1_ms - clk_t0;   /* a quarter's length */
                    clk_bpm = ms ? (60000u + ms / 2u) / ms : 0;
                }
                clk_t0 = fm1_ms;
                clk_beat_ms = fm1_ms;
            }
            clk_n++;
            continue;
        }
        if (st == 0xFAu) {
            clk_run = 1;
            clk_n = 0;
            arpeggiator.external_clock_count = 0;
            arpeggiator.internal_clock_count = 0;
            arpeggiator.phase_units = 0;
            seq_start(&sequencer);
            continue;
        }
        if (st == 0xFBu) { clk_run = 1; seq_start(&sequencer); continue; }              /* CONTINUE */
        if (st == 0xFCu) { clk_run = 0; seq_stop(&sequencer); continue; }              /* STOP */
        if (set.ch && (st & 15u) != set.ch - 1u) continue;      /* not our channel */
        if (ty == 0x90u && d2) {
            /* Same-note Note-On suppression:
             * When enabled and note matches current active trigger, suppress duplicate
             * play() and seq_record_note() so leaning on foot pedal does not re-trigger. */
            if (midi_suppress_same_note && (uint32_t)d1 == current_trigger) {
                /* Suppress duplicate trigger */
            } else {
                if (seq_is_recording(&sequencer)) {
                    seq_record_note(&sequencer, d1, d2);
                }
                play(d1, d2);
            }
        }
        else if (ty == 0x80u || ty == 0x90u) stop(d1);
        else if (ty == 0xB0u) {
            dinghy_handle_cc(d1, d2);
        }
        else if (ty == 0xD0u) {
            dinghy_handle_channel_pressure(d1);
        }
        else if (ty == 0xE0u) {
            dinghy_handle_pitch_bend(d1, d2);
        }
    }
    midi_in_active = 0; /* allow next call to drain remaining packets */
}
static void app_idle(void)
{
    if (idle_ok) midi_in();
}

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
            /* Row 2: Glide toggle 0-1 */
            int32_t val = (int32_t)edit_glide[k] + e;
            if (val < 0) val = 0;
            if (val > 1) val = 1;
            edit_glide[k] = (uint8_t)val;
            voice[k].glide_enabled = edit_glide[k];
        }
    } else if (ui_lfo_page) {
        if (ui_lfo_subpage == 0) {
            if (lfo_row == 0) {
                int32_t val = (int32_t)lfo1_dst[k] + e;
                if (val < 0) val = 0;
                if (val > 1) val = 1;
                lfo1_dst[k] = (uint8_t)val;
                voice_lfo1_set_dest(&voice_lfos, k, (uint8_t)val);
                lfo_slot_vals[0] = (int16_t)val;
                ui_check_macro_bind(MACRO_DEST_V1_LFO1_DST + k, (int16_t)val);
            } else if (lfo_row == 1) {
                int32_t val = (int32_t)lfo1_lvl[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo1_lvl[k] = (uint8_t)val;
                voice_lfo1_set_level_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                lfo_slot_vals[1] = (int16_t)val;
                ui_check_macro_bind(MACRO_DEST_V1_LFO1_LVL + k, (int16_t)val);
            } else {
                int32_t val = (int32_t)lfo1_pan[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo1_pan[k] = (uint8_t)val;
                voice_lfo1_set_pan_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                lfo_slot_vals[2] = (int16_t)val;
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
                int32_t val = (int32_t)lfo1_pv_rate[k] + e;
                if (val < 1) val = 1;
                if (val > 250) val = 250;
                lfo1_pv_rate[k] = (uint16_t)val;
                voice_lfo_set_rate(&voice_lfos, k, 0, (uint32_t)lfo1_pv_rate[k] * 32767u / 250u);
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
                lfo_slot_vals[4] = (int16_t)val;
                ui_check_macro_bind(MACRO_DEST_V1_LFO2_TUN + k, (int16_t)val);
            } else if (lfo_row == 1) {
                int32_t val = (int32_t)lfo2_pwm[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo2_pwm[k] = (uint8_t)val;
                voice_lfo2_set_sub_pwm_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                lfo_slot_vals[5] = (int16_t)val;
                ui_check_macro_bind(MACRO_DEST_V1_LFO2_PWM + k, (int16_t)val);
            } else {
                int32_t val = (int32_t)lfo2_cut[k] + e;
                if (val < 0) val = 0;
                if (val > 48) val = 48;
                lfo2_cut[k] = (uint8_t)val;
                voice_lfo2_set_cutoff_depth(&voice_lfos, k, (int32_t)val * 32767 / 48);
                lfo_slot_vals[6] = (int16_t)val;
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
                int32_t val = (int32_t)lfo2_pv_rate[k] + e;
                if (val < 1) val = 1;
                if (val > 250) val = 250;
                lfo2_pv_rate[k] = (uint16_t)val;
                voice_lfo_set_rate(&voice_lfos, k, 1, (uint32_t)lfo2_pv_rate[k] * 32767u / 250u);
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
                if (val > 1) val = 1;
                lfo1_pv_trig[k] = (uint8_t)val;
                voice_lfo_set_retrigger(&voice_lfos, k, 0, lfo1_pv_trig[k]);
            } else if (lfo_row == 1) {
                int32_t val = (int32_t)lfo2_pv_trig[k] + e;
                if (val < 0) val = 0;
                if (val > 1) val = 1;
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
                r %= 3;
                if (r < 0) r += 3;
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

    /* 2a. Global page: DELAY (FX Page 1) */
    if (ui_fx_page && ui_fx_subpage == 0) {
        e = fm1_enc_take(ENC_ALGORITHM);
        if (e) {
            if (fx_delay_sel == 0) {
                int32_t val = (int32_t)stereo_fx.delay_ms + (e * 10);
                if (val < 20) val = 20;
                if (val > 750) val = 750;
                stereo_fx.delay_ms = (uint16_t)val;
                stereo_fx_set_delay_ms(&stereo_fx, val);
                ui_check_macro_bind(MACRO_DEST_DELAY_TIME, (int16_t)val);
            } else if (fx_delay_sel == 1) {
                int32_t val = (int32_t)fx_feedback_pct + e;
                if (val < 0) val = 0;
                if (val > 99) val = 99;
                fx_feedback_pct = (uint8_t)val;
                stereo_fx_set_feedback(&stereo_fx, (uint32_t)val * 127u / 99u);
                ui_check_macro_bind(MACRO_DEST_DELAY_FEEDBACK, (int16_t)val);
            } else {
                int32_t val = (int32_t)fx_flutter_amt + e;
                if (val < 0) val = 0;
                if (val > 127) val = 127;
                fx_flutter_amt = (uint8_t)val;
                stereo_fx_set_flutter(&stereo_fx, val);
                ui_check_macro_bind(MACRO_DEST_DELAY_FLUTTER, (int16_t)val);
            }
        }
        for (k = 0; k < 4u; k++) fm1_enc_take(ENC_KNOB1 + k);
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

static void app_main(void)
{
    uint32_t prev = 0, k, t_change = 0, dirty = 0;

    current_page_data = (menu_page_t *)&home_page;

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
        voice[k].glide_enabled = 0;
        voice[k].glide.active = 0;
    }
    if (settings_load(&set, sizeof set) || (int8_t)set.oct < -2 || (int8_t)set.oct > 2 || set.ch > 16u)
        set.oct = 0, set.ch = 0;

    /* Apply the factory INIT PATCH from flash preset slot 0 so the running
     * engine state matches the stored preset (rather than hardcoded C defaults
     * that may drift). preset_manager_init() already guarantees slot 0 holds a
     * valid factory INIT PATCH. */
    execute_preset_load(0);

    lcd_fill(0, 0, 240, 240, C_BLACK);
    patch_capture_ref();   /* applied "INIT PATCH": clean baseline for modification detection */
    draw_home(0u);

    for (;;) {
        uint32_t keys, down, up, rel, b, lit = 0;
        uint32_t out_ch = set.ch ? set.ch - 1u : 0u, st;
        int32_t oct = (int8_t)set.oct, e;
        uint32_t base = (uint32_t)((int32_t)KEY0 + 12 * oct);
        platform_poll();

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
                held[k] = (uint8_t)(base + k);
                if (seq_is_recording(&sequencer)) {
                    seq_record_note(&sequencer, held[k], vel);
                }
                play(held[k], vel);
                midi_send(0x90u | out_ch, held[k], vel);
            }
            if (up >> k & 1u) { stop(held[k]); midi_send(0x80u | out_ch, held[k], 0); }
        }
#if BOARD_SMK37
        while ((e = smk_extkey_take()) >= 0) {  /* the keys left and right of the FM-1's 27: key << 8 | velocity */
            uint32_t key = (uint32_t)e >> 8, vel = (uint32_t)e & 0x7Fu;
            if (key >= FM1_NKEY) continue;
            if (vel) {
                ext_note[key] = (uint8_t)(base + key - SMK_KEY_F3);
                if (seq_is_recording(&sequencer)) {
                    seq_record_note(&sequencer, ext_note[key], vel);
                }
                play(ext_note[key], vel);
                midi_send(0x90u | out_ch, ext_note[key], vel);
            }
            else if (ext_note[key]) { stop(ext_note[key]); midi_send(0x80u | out_ch, ext_note[key], 0); ext_note[key] = 0; }
        }
        while ((e = smk_pad_take()) >= 0) {     /* a pad: hardware pad << 8 | velocity (0 = let go) */
            uint32_t pad = ((uint32_t)e >> 8) & 15u, vel = (uint32_t)e & 0x7Fu;
            uint32_t w = pad < 8u ? pad + 8u : pad - 8u;   /* bottom row = white keys 1-8, top row 9-16 */
            if (vel) {
                pad_note[pad] = (uint8_t)(base + WHITE[w]);
                if (seq_is_recording(&sequencer)) {
                    seq_record_note(&sequencer, pad_note[pad], vel);
                }
                play(pad_note[pad], vel);
                midi_send(0x90u | out_ch, pad_note[pad], vel);
            }
            else if (pad_note[pad]) { stop(pad_note[pad]); midi_send(0x80u | out_ch, pad_note[pad], 0); pad_note[pad] = 0; }
        }
        {
            int32_t bd = smk_pw_bend(&wheel, fm1_in.wheel[0], fm1_ms);   /* 1/4096 semitone */
            wheel_bend_bd = bd;
            bend_q16 = (uint32_t)(65536 + (bd * 3785 >> 12) + (((bd * bd) >> 12) * 109 >> 12));   /* ~2^(s/12) */
        }
#endif

        b = fm1_input_edges(&rel);              /* buttons pressed since the last call (bit = button id) */

        if (arp_ui_is_active() && (b & ((1u << BTN_HOME) | (1u << BTN_EDIT) | (1u << BTN_FX) |
                               (1u << BTN_ENV)  | (1u << BTN_SEL)  | (1u << BTN_LFO) |
                               (1u << BTN_SEQ)  | (1u << BTN_GLO)  | (1u << BTN_SAVE)))) {
            arp_ui_close();
            ui_clear_screen_on_switch();
        }
        else if (arp_ui_is_active() && fm1_enc_take(ENC_PRESETS) != 0) {
            arp_ui_close();
            ui_clear_screen_on_switch();
            preset_manager_open();
            current_menu = 7;
            current_page_data = NULL;
        }

        if (seq_ui_is_active() && (b & ((1u << BTN_HOME) | (1u << BTN_EDIT) | (1u << BTN_FX) |
                               (1u << BTN_ENV)  | (1u << BTN_SEL)  | (1u << BTN_LFO) |
                               (1u << BTN_ARP)  | (1u << BTN_GLO)  | (1u << BTN_SAVE)))) {
            seq_ui_close();
            ui_clear_screen_on_switch();
        }
        else if (seq_ui_is_active() && fm1_enc_take(ENC_PRESETS) != 0) {
            seq_ui_close();
            ui_clear_screen_on_switch();
            preset_manager_open();
            current_menu = 7;
            current_page_data = NULL;
        }


        /* Button hold tracking for long-press reset / bypass (Section 4.1) */
        static const uint32_t BTN_WATCH[8] = { BTN_FX, BTN_EDIT, BTN_SEL, BTN_ENV, BTN_LFO, BTN_ARP, BTN_REC, BTN_GLO };
        for (k = 0; k < 8u; k++) {
            uint32_t btn_id = BTN_WATCH[k];
            if (b & (1u << btn_id)) {
                btn_down_time[btn_id] = fm1_ms;
                btn_long_fired[btn_id] = 0;
            }
            if ((fm1_in.buttons & (1u << btn_id)) && !btn_long_fired[btn_id]) {
                if (fm1_ms - btn_down_time[btn_id] >= 600u) {
                    btn_long_fired[btn_id] = 1;
                    if (btn_id == BTN_FX) {
                        fx_bypassed = !fx_bypassed;
                        fx_drawn = ~0u;
                    } else if (btn_id == BTN_EDIT) {
                        ui_reset_edit_page();
                        edit_drawn = ~0u;
                    } else if (btn_id == BTN_SEL) {
                        ui_reset_osc_page();
                        osc_drawn = ~0u;
                    } else if (btn_id == BTN_ENV) {
                        ui_reset_env_page();
                        env_drawn = ~0u;
                    } else if (btn_id == BTN_LFO) {
                        ui_reset_lfo_page();
                        lfo_drawn = ~0u;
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
                                /* Page4 (MIDI): Set Midi Ch to "All/omni" */
                                set.ch = 0;
                                glo_drawn_hash = ~0u;
                                dirty = 1;
                                t_change = fm1_ms;
                            }
                        } else {
                            /* Page cycling when not in GLOBAL menu */
                            ui_glo_subpage = (ui_glo_subpage + 1u) % 5u;
                            glo_macro_sel = (ui_glo_subpage == 1) ? 1u : 0u;
                            glo_drawn_hash = ~0u;
                            ui_clear_screen_on_switch();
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
            current_page_data = (menu_page_t *)&home_page;
            ui_clear_screen_on_switch();
        }
        if (b & (1u << BTN_EDIT)) {
            if (ui_edit_page) {
                ui_edit_subpage = 1u - ui_edit_subpage;
            } else {
                ui_edit_page = 1u;
                ui_edit_subpage = 0u;
                ui_menu_page = 0;
                ui_mapper_page = 0;
                ui_fx_page = 0;
                ui_env_page = 0;
                ui_osc_page = 0;
                ui_lfo_page = 0;
            }
            current_menu = 4;
            current_page = ui_edit_subpage;
            ui_clear_screen_on_switch();
        }
        if (b & (1u << BTN_FX)) {
            if (ui_fx_page) {
                ui_fx_subpage = 1u - ui_fx_subpage;
            } else {
                ui_fx_page = 1u;
                ui_fx_subpage = 0u;
                ui_menu_page = 0;
                ui_mapper_page = 0;
                ui_edit_page = 0;
                ui_env_page = 0;
                ui_osc_page = 0;
                ui_lfo_page = 0;
            }
            current_menu = 1;
            current_page = ui_fx_subpage;
            ui_clear_screen_on_switch();
        }
        if (b & (1u << BTN_ENV)) {
            ui_env_page = 1u;
            ui_menu_page = 0;
            ui_mapper_page = 0;
            ui_edit_page = 0;
            ui_fx_page = 0;
            ui_osc_page = 0;
            ui_lfo_page = 0;
            current_menu = 2;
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
        /* LFO, SCL, GLO, SAVE handlers */
        if (b & (1u << BTN_LFO)) {
            if (ui_lfo_page) {
                ui_lfo_subpage = (ui_lfo_subpage + 1u) % 5u;
            } else {
                ui_lfo_page = 1u;
                ui_lfo_subpage = 0u;
                ui_menu_page = 0;
                ui_osc_page = 0;
                ui_fx_page = 0;
                ui_edit_page = 0;
                ui_env_page = 0;
                ui_mapper_page = 0;
            }
            current_menu = 6;
            current_page = ui_lfo_subpage;
            current_page_data = (menu_page_t *)&lfo_pages[current_page];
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
            current_menu = 4;
            current_page = 0;
            current_page_data = NULL;
            ui_clear_screen_on_switch();
        }
        if ((rel & (1u << BTN_GLO)) && !btn_long_fired[BTN_GLO]) {
            if (ui_menu_page && current_menu == 5) {
                ui_glo_subpage = (ui_glo_subpage + 1u) % 5u;
                glo_macro_sel = (ui_glo_subpage == 1) ? 1u : 0u;
                glo_drawn_hash = ~0u;
                ui_clear_screen_on_switch();
            } else {
                ui_menu_page = 1;
                ui_glo_subpage = 0;
                glo_macro_sel = 0;
                ui_osc_page = 0;
                ui_fx_page = 0;
                ui_edit_page = 0;
                ui_env_page = 0;
                ui_lfo_page = 0;
                ui_mapper_page = 0;
                current_menu = 5;
                current_page_data = NULL;
                glo_drawn_hash = ~0u;
                ui_clear_screen_on_switch();
            }
        }
        if (preset_manager_is_active()) {
            if (b & ((1u << BTN_HOME) | (1u << BTN_EDIT) | (1u << BTN_FX) |
                     (1u << BTN_ENV)  | (1u << BTN_SEL)  | (1u << BTN_LFO) |
                     (1u << BTN_SEQ)  | (1u << BTN_GLO)  | (1u << BTN_ARP))) {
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
                current_page_data = NULL;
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
                    current_page_data = NULL;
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
                if (set.ch < 16) set.ch++; else set.ch = 0;
                dirty = 1;
                t_change = fm1_ms;
                glo_drawn_hash = ~0u;
            }
            if (b & (1u << BTN_OCT_DOWN)) {
                if (set.ch > 0) set.ch--; else set.ch = 16;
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
                /* Subpage 4: MIDI */
                for (k = 0; k < 4u; k++) {
                    (void)fm1_enc_take(ENC_KNOB1 + k);
                }
                (void)fm1_enc_take(ENC_SELECT);
                e = fm1_enc_take(ENC_ALGORITHM);
                if (e) {
                    int32_t c = (int32_t)set.ch + e;
                    if (c < 0) c = 0;
                    if (c > 16) c = 16;
                    set.ch = (uint8_t)c;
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
        poll_attack_adc();
        if (clk_bpm && fm1_ms - clk_t0 > 2000u) clk_bpm = 0, clk_run = 0;   /* the clock has stopped coming */
        arp_poll(&arpeggiator, fm1_ms);
        seq_poll(&sequencer, fm1_ms);
        arp_ui_run();
        seq_ui_run();
        arp_apply_events();
        seq_apply_events();

        oct = (int8_t)set.oct;
        base = (uint32_t)((int32_t)KEY0 + 12 * oct);
        for (k = 0; k < NV; k++)                /* what sounds, on the keys of this octave */
            if (voice[k].gate && voice[k].note >= 0 &&
                (uint32_t)voice[k].note >= base && (uint32_t)voice[k].note < base + 27u)
                lit |= 1u << (voice[k].note - base);
        for (k = 0; k < 27u; k++)
            fm1_led_key(KEY_LED(k), lit >> k & 1u);
        fm1_led_key(BTN_OCT_DOWN, 0);
        fm1_led_key(BTN_OCT_UP, 0);
        /* ---- Menu button backlight: ON when menu active, blink when this menu selected ---- */
        if (ui_menu_page) {
            uint32_t blink = (fm1_ms / 400u) & 1u;
            fm1_led_key(BTN_FX, (current_menu == 1) ? blink : 1);
            fm1_led_key(BTN_ENV, (current_menu == 2) ? blink : 1);
            fm1_led_key(BTN_SEL, (current_menu == 3) ? blink : 1);
            fm1_led_key(BTN_GLO, (current_menu == 5) ? blink : 1);
            fm1_led_key(BTN_EDIT, (current_menu == 4) ? blink : 1);
            fm1_led_key(BTN_HOME, (current_menu == 0) ? blink : 1);
            fm1_led_key(BTN_SAVE, (current_menu == 7) ? blink : 1);
            fm1_led_key(BTN_LFO, (current_menu == 6) ? blink : 1);
            fm1_led_key(BTN_ARP, (current_menu == 9) ? blink : 1);
            fm1_led_key(BTN_SEQ, (current_menu == 4) ? blink : 1);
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
        for (k = 0; k < 16u; k++) {             /* a pad glows lilac while its key sounds */
            uint32_t w = k < 8u ? k + 8u : k - 8u, on = lit >> WHITE[w] & 1u;
            padled_set(k, on ? 90 : 4, on ? 60 : 2, on ? 128 : 8);
        }
        padled_flush();                         /* (sends only what changed) */
#endif

        idle_ok = 1;                            /* the drawing below may read MIDI meanwhile (LCD_IDLE) */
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
            draw_battery_indicator();
        } else {
            int8_t notes[CHORD_VOICE_COUNT];
            uint32_t display_input = last_note < 128u ? last_note : mapper_input_note;
            chord_mapper_get(&chord_mapper, display_input, notes);
            st = mapper_input_note ^ (last_note << 8) ^ lit;
            if (last_note == 255u) {
                st ^= (((fm1_ms / 400u) & 1u) << 24);
            }
            for (k = 0; k < CHORD_VOICE_COUNT; k++)
                st = st * 33u ^ (uint8_t)notes[k];
            if (patch_is_modified()) st ^= 0x40000000u;   /* redraw HOME when modified state toggles */
            if (st != home_drawn) {
                draw_home(lit);
                home_drawn = st;
            }
        }
        draw_toast_overlay();

        idle_ok = 0;

        if (dirty && quiet() && fm1_ms - t_change > 2000u) {   /* 2 s after the change, when silent (an erase stalls the sound) */
            settings_save(&set, sizeof set);
            dirty = 0;
        }
    }
}

/* ---- ADC Mapping for Attack Time ---- */
static int32_t attack_knob_avg = 512 * 16;
static uint32_t current_attack_ms = 5;

/* Maps 0..1023 to 5..2000 with a pseudo-logarithmic curve using integer math */
static uint32_t adc_to_attack_ms(uint16_t adc_val)
{
    /* Simple mapping: val is 0-1023. 
       We want 5ms at 0, 2000ms at 1023.
       Curve: ms = 5 + ((val * val) / 524) approx */
    uint32_t ms = 5 + ((uint32_t)adc_val * adc_val) / 524;
    return (ms > 2000) ? 2000 : ms;
}

static void poll_attack_adc(void)
{
    int32_t a = fm1_adc_read(FM1_ADC_MASTER); /* Reusing Master channel for testing or change if needed */
    if (a >= 0) {
        attack_knob_avg += (a * 16 - attack_knob_avg) / 16; /* Hysteresis/Smoothing */
        uint32_t k10 = (uint32_t)(attack_knob_avg / 16);
        uint32_t new_attack = adc_to_attack_ms((uint16_t)k10);
        
        if (new_attack != current_attack_ms) {
            current_attack_ms = new_attack;
            for (uint32_t k = 0; k < NV; k++) {
                ar_envelope_set_attack_ms(&voice[k].env, current_attack_ms);
            }
        }
    }
}
