# Chord Occupanther — Current State V1.3 Technical Reference

Concise reference of the implemented V1.3 firmware (`fm1`, Dinghy/Felucca framework), verified against the full source tree.
Intended as a baseline; V1.4 refinement notes are kept separate in Section 5.

## 1. DSP & Audio Engine

### Sample rate & block size

* `FS` / `AUDIO_SAMPLE_RATE` = 44100 Hz

* `AUDIO_BLOCK_SIZE` = 32 frames; I2S DMA ISR (`fm1_alnk0_irq`) renders in `HALF_FRAMES` = 256-frame halves (\~5.8 ms budget)

* Optional USB Audio Class (`FELUCCA_UAC = 1`) taps 32-frame blocks post-master gain (`master_q12` = 2048 default) and soft-clipping into a 512-frame ring (`ua_ring`), with optional 48 kHz FIR resampling (`FELUCCA_UAC_48K`)

### Oscillator (`va_osc.c`, `va_osc.h`)

* 32-bit phase accumulator (`phase`) and sub-oscillator phase accumulator (`sub_phase`, `-1` octave via `phase_inc >> 1`)

* Wavetables: sine, triangle, saw, square (512-entry `int16_t` Q15 tables in `va_osc_tables.h`)

* Linear interpolation between table entries using 15-bit fractional phase (`va_osc_lookup_linear`)

* 3-zone morph controlled by Q15 `type` (`0` = Sine, `10923` = Tri, `21845` = Saw, `32767` = Square):

  * Zone 0: Sine → Triangle

  * Zone 1: Triangle → Saw

  * Zone 2: Saw → Square (context-aware PWM phase warping via `pulse_edge`, `pwm_scale_hi`, `pwm_scale_lo`)

* Sub-oscillator mix (`pwm_sub` Q15): direct mix in zones 0–1; faded out across zone 2 as PWM takes over

* Analog drift: independent per-voice PRNG + 1-pole LPF + leaky random walk, Q15 `drift_offset_q15`, max ±15 cents (`VA_OSC_MAX_DRIFT_CENTS_Q15` = 285)

* `va_osc_set_phase_inc` clamps at `VA_OSC_PHASE_NYQUIST` (`0x80000000u`)

* `audio_pipeline.h` provides PolyBLEP anti-aliasing and Q15 saturation helpers (`audio_q15_saturate`, `q15_add_saturate`, `audio_q15_mul`)

### Filter & Glide (`juno_filter.h`, `voice_filter.h`, `glide.h`)

* Juno-106 style 4-pole TPT/ZDF low-pass (`juno_filter_t`); Q15 coefficients `g` and `k`

* Precomputed `JUNO_TAN_LUT[64]` (Q15, \~20 Hz–18 kHz); `JUNO_CUTOFF_STEPS` = 64, `JUNO_RES_STEPS` = 32

* 4-mode HPF pre-stage: flat / bass-boost / \~100 Hz / \~250 Hz (`JUNO_HPF_MODES` = 4)

* Post-oscillator chain: 1-pole LP (`voice_lp_filter_t`, alpha Q15 ≈ 23000) → DC blocker (`voice_dc_block_t`, R Q15 = 32604 ≈ 0.995)

* Per-voice block-rate portamento (`glide_t`, `GLIDE_BLOCK_SIZE` = 32 frames): linear phase-increment interpolation over duration indexed by `env.attack_idx` (`ATTACK_STEP_TABLE`), skipped on legato takeover (`legato_takeover`)

* Chord transition crossfade (`fading_chord`): captures active voices (`fading_osc`, `fading_juno_filter`, `fading_lp`, `fading_dc`) and crossfades via `fade_out_q15` / `fade_in_q15`

### Envelope (`ar_envelope.c`, `ar_envelope.h`, `glide.h`)

* AR (attack/release) state machine: `AR_STATE_IDLE` → `AR_STATE_ATTACK` → `AR_STATE_SUSTAIN` → `AR_STATE_RELEASE`

* **Internal level: Q16** (`level_q16`, max `Q16_MAX` = `0x7FFF0000`); `ar_envelope_process` returns `int16_t` = `level_q16 >> 16`

* Attack and release indices (`0..48`) both index the shared `ATTACK_STEP_TABLE[49]` (`5 ms–2000 ms`, with upper entries clamped to `2000 ms`), easing chord/note transitions and aligning with `glide_init()` timing without requiring voice overlap

* Increment = `Q16_MAX / samples` (Q16 per sample); 64-bit addition on attack headroom

* Attack resumes from current level on retrigger (anti-click); release to 0 → `AR_STATE_IDLE`

* Unified defaults on both `ar_envelope_init` and `ui_reset_env_page`: `AR_DEFAULT_ATTACK_IDX = 0` (5 ms) and `AR_DEFAULT_RELEASE_IDX = 10` (25 ms) via `ATTACK_STEP_TABLE`; `ar_envelope_set_attack_ms` clamps 5–5000 ms, `ar_envelope_set_release_ms` clamps 5–2000 ms

### FX & Mixer (`stereo_fx.h`, `voice_mixer.h`)

* Stereo delay line: `STEREO_FX_MAX_DELAY_FRAMES` = 32940 (\~747 ms @ 44.1 kHz), interleaved L/R buffer `delay_line_buffer` placed in `.pool`

* Per-channel delay frames, 1-pole feedback damping (`damping_q15`), feedback gain Q15 (max `STEREO_FX_FEEDBACK_MAX_Q15` = 31129)

* Tape flutter: sine LFO modulates delay time (±24 frames scaled by flutter depth Q15), updated per block

* Per-voice FX send Q15 and stereo pan Q15; send sum headroom `STEREO_FX_SEND_HEADROOM_Q15` = 4096

* Mixer: discrete level steps (`VOICE_MIXER_LEVEL_STEPS` = 9), pan steps (`VOICE_MIXER_PAN_STEPS` = 5), FX send steps (`VOICE_MIXER_FX_STEPS` = 6), and smooth Q15 per-voice level/pan

* Master: `voice_mixer_finish_master` sums voices `>> 3` (8-voice headroom), adds wet `>> 3`, soft-clips (`audio_q15_soft_clip`, knee at 24576)

### LFO & Macro Modulation (`voice_lfo.c`, `voice_lfo.h`, `macro_engine.h`)

* 2 LFOs per voice × 4 voices = 8 LFOs total (`voice_lfo_system_t`); block-rate evaluation (once per 32-frame block)

* 32-bit phase accumulator; rate Q15 mapped \~0.05–25.0 Hz (`LFO_INC_MIN_PER_SAMPLE` = 4870, span `2429930u`)

* Waveforms: `LFO_WAVE_SINE`, `LFO_WAVE_TRI`, `LFO_WAVE_SAW`, `LFO_WAVE_SQUARE`, `LFO_WAVE_NOISE` (sample-and-hold on phase wrap)

* Per-LFO trigger mode (`LFO_MODE_FREE` = 0, `LFO_MODE_RETRIGGER` = 1) and onset delay (`delay_samples = delay_ms * 44u`)

* Per-LFO 1-pole smoothing (`LFO_SMOOTH_SHIFT` = 3, \~6 ms time constant) on VCA level/pan, FX level/pan, and PWM/sub (`LFO_PWM_SMOOTH_ENABLED`)

* LFO1 destinations: `LFO_DEST_VCA` (level + pan) or `LFO_DEST_FX` (send level + pan)

* LFO2 destinations: pitch vibrato (`mod_pitch_ratio_q15`), PWM/sub (`mod_pwm_sub_q15`), filter cutoff (`mod_cutoff_q15`, ±32 steps)

* Macro Engine (`macro_engine.h`): 2 macro slots (`MACRO_SLOT_COUNT` = 2) × 12 links per slot (`MACRO_LINKS_PER_SLOT` = 12), targeting 69 destinations (`MACRO_DEST_NONE` .. `MACRO_DEST_COUNT`), smoothed at block rate (`MACRO_SMOOTH_SHIFT` = 3)

## 2. UI & Hardware Controls

### Button & Encoder Mapping (`platform.c`, `dinghy.c`)

* **FM-1 (`BOARD_SMK37 == 0`):**

  * Buttons (14): `BTN_OCT_DOWN=0`, `BTN_OCT_UP=1`, `BTN_FX=2`, `BTN_SEL=3`, `BTN_ENV=4`, `BTN_LFO=5`, `BTN_EDIT=6`, `BTN_GLO=7`, `BTN_HOME=8`, `BTN_SAVE=9`, `BTN_ARP=10`, `BTN_SEQ=11`, `BTN_PLAY=12`, `BTN_REC=13`

  * Encoders (7): `ENC_SELECT=0`, `ENC_ALGORITHM=1`, `ENC_KNOB1=2`, `ENC_KNOB2=3`, `ENC_KNOB3=4`, `ENC_KNOB4=5`, `ENC_PRESETS=6`

  * Key LEDs: `KEY_LED(k) = 14u + k` (with dim glow layer `fm1_led_key_glow`)

* **SMK-37 (`BOARD_SMK37 == 1`):**

  * Buttons (18): `BTN_KNOB_BANK=0`, `BTN_FADER_BANK=1`, `BTN_LEFT=2`, `BTN_RIGHT=3`, `BTN_OCT_DOWN=4`, `BTN_OCT_UP=5`, `BTN_ARP=6`, `BTN_LFO=7`, `BTN_SEL=8`, `BTN_ENV=9`, `BTN_GLO=10`, `BTN_SAVE=11`, `BTN_HOME=12`, `BTN_EDIT=13`, `BTN_FX=14`, `BTN_SEQ=15`, `BTN_PLAY=16`, `BTN_REC=17`

  * Encoders (8): `ENC_MASTER=0`, `ENC_SELECT=1`, `ENC_ALGORITHM=2`, `ENC_PRESETS=3`, `ENC_KNOB1=4`, `ENC_KNOB2=5`, `ENC_KNOB3=6`, `ENC_KNOB4=7`

  * Additional hardware: velocity-sensitive keys (`fm1_in.key_vel`), extended keys (`smk_extkey_take`), 16 velocity pads (`smk_pad_take`), and auto-centering pitch wheel (`smk_pw_bend`)

### Menu Pages Implemented

| Menu | Button | Subpages / State | Type | Notes | 
| ----- | ----- | ----- | ----- | ----- | 
| HOME / CHORD MAPPER | `BTN_HOME` | 1 (`ui_mapper_page = 1`) | Custom | Chord recognition, 2-octave keyboard graphic, patch name + `*` dirty indicator | 
| SETTINGS / GLOBAL | `BTN_GLO` | 5 (`ui_glo_subpage`: BEND, AFTCH, Macro 1, Macro 2, MIDI) | Global / Voice | Triggered on button release (`rel`) if not long-pressed | 
| OSCILLATOR | `BTN_SEL` | 1 (`ui_osc_page = 1`, `current_menu = 8`) | All (4-voice) | Wav (Sn/Tri/Saw/Sqr), S/Pw (0–48), Drf (0–48) | 
| ENVELOPES | `BTN_ENV` | 1 (`ui_env_page = 1`, `current_menu = 2`) | All (4-voice) | Att (0–48), Rel (0–48), Glide (off/on) | 
| EDIT | `BTN_EDIT` | 2 (`ui_edit_subpage`: VOICE, FILTER) | All (4-voice) | VOICE: Lvl/Pan; FILTER: Cut (0–63), HPF (0–3), Fmod (0–48) | 
| FX | `BTN_FX` | 2 (`ui_fx_subpage`: DELAY, FX SEND) | Global → All | DELAY: Time (20–750 ms), Feedback (0–99%), Flutter (0–127); FX SEND: Lvl/Pan | 
| LFO | `BTN_LFO` | 5 (`ui_lfo_subpage` `0..4`) | All (4-voice) | 0: L1 Dst/Lvl/Pan; 1: L1 Wav/Rate/Dly; 2: L2 Tun/PWM/Cut; 3: L2 Wav/Rate/Dly; 4: L1/L2 Trig | 
| ARPEGGIATOR | `BTN_ARP` | 1 (`arp_menu_active`, `current_menu = 9`) | Global | Mode, Order, Rate, Swing (50–75%), Tempo (30–300 BPM) | 
| SEQUENCER | `BTN_SEQ` | 1 (`seq_menu_active`, `current_menu = 8`) | Global | State (STOP/PLAY/REC), TimeSig (4/4, 3/4, 5/4), Bars (1–4), Subdiv (16th/8th) | 
| SAVE / PRESET | `BTN_SAVE` / `ENC_PRESETS` | 5 UI states (`preset_ui_state_t`) | Custom | 64 Patch slots, 16 Chord slots, 6×8 Module Snapshots, SysEx dump/import | 

### General Encoder & Display Behavior

* **Voice Colors (RGB565):** V1 Red (`RGB(255,75,75)`), V2 Amber (`RGB(255,200,75)`), V3 Blue (`RGB(75,75,255)`), V4 Purple (`RGB(200,75,255)`), System Off-White (`RGB(210,210,210)`)

* **Dirty-hash selective redraw:** Each screen tracks a drawn state hash (`~0u` invalidated) and blinks selected parameters at a 400 ms period

* **`ENC_PRESETS` (Strict Preset Navigation Only):** Dedicated exclusively to launching the context-aware Preset Manager (`preset_manager_open_category(cat)` from active menus, `preset_manager_open()` from ARP/SEQ) and scrolling target slots in `UI_STATE_PRESET_BROWSE`; never modifies synth parameters

* **"All" (4-voice) pages (`ui_handle_page_encoders`):**

  * `ENC_SELECT` cycles active row (`osc_row`, `env_row`, `edit_row`, `fx_row`, `lfo_row`)

  * `ENC_KNOB1–4` adjust voices 1–4 independently on the active row

  * `ENC_ALGORITHM` applies the same delta to all 4 voices simultaneously on the active row via `ui_adjust_active_voice_param` (when not consumed by a global subpage)

### Long-Press Behaviors (≥600 ms, `btn_down_time` / `btn_long_fired` in `dinghy.c`)

* `BTN_FX`: Toggle global FX bypass (`fx_bypassed`)

* `BTN_EDIT` / `BTN_SEL` / `BTN_ENV` / `BTN_LFO`: Reset that menu's parameters to defaults (`ui_reset_*_page`)

* `BTN_ARP`: Reset arpeggiator (`arp_ui_reset()` → `ARP_STRUM`, `1/16`, `120 BPM`, `50%`, `1-2-3-4`)

* `BTN_GLO`: Reset current global subpage (`BEND`, `AFTCH`, `Macro 1`, `Macro 2`, or `MIDI` globals)

* `BTN_REC`: Erase current sequencer step (`seq_ui_erase_current_step()`) when stopped

## 3. MIDI, SysEx & Storage

### MIDI Transport (`usb.c`, `midi_uart.c`, `midi_kmi.h`)

* **USB-MIDI:** Full-speed device (VID `0x1209`, PID `0x0001`), polled at 2 kHz from `fm1_timer5_irq` (cable 0)

* **TRS UART MIDI IN (`FELUCCA_UART`):** FM-1 only (`!BOARD_SMK37`), 31250 baud DMA ring (`UM_RING` = 128 bytes), polled at 2 kHz (cable 1)

* **Shared Queue:** 64-packet 32-bit USB-MIDI ring (`midi_in_q`, `midi_out_q`)

* **Clock & Transport:** `0xF8` (24 PPQN clock), `0xFA` (Start), `0xFB` (Continue), `0xFC` (Stop) drive both `arpeggiator` and `sequencer`

* **Channel Filtering:** Incoming channel voice messages filtered by `set.ch` (`0` = OMNI, `1–16` = MIDI channel 1–16)

* **Modulation:**

  * CC values (`0–127`) stored in `g_midi_cc.cc_values[128]` and scaled to Q15 (`×258`) in `cc_q15[128]`; fed into `macro_sys`

  * Channel pressure (`0xD0`) and polyphonic aftertouch (`dinghy_handle_poly_pressure`) update `g_midi_cc.pressure_q15`

  * Pitch bend (`0xE0` + SMK-37 wheel) uses quadratic Taylor approximation `65536 + (bd·3785 >> 12) + (((bd·bd) >> 12)·109 >> 12)` in `bend_q16`, combined with `g_pitch_bend.bend_q16` via `get_eff_global_bend()`

* **MIDI Out:** USB-MIDI out (`midi_send`) transmits Note On/Off, Clock, and Transport

### Preset & Snapshot Serialization (`preset_manager.c`, `preset_manager.h`, `store.h`, `sysex.c`)

* **Flash Layout (`store.h`):** `NBLOB = 8` (4 KiB sectors), `NSLOT = 8` (`SLOT_SECT = 4` sectors each)

  * **Patch Bank:** 64 patches (`TOTAL_PATCH_PRESETS = 64`), packed 8 per flash slot (`PRESETS_PER_SLOT = 8`), 16-char name (`PRESET_NAME_LEN = 16`), `int16_t synth_parameters[38]`, `chord_mapper_t` (100 B), `macro_system_t`, and `uint16_t` rotate-left XOR checksum (seed `0x5A3Cu`)

  * **Chord Bank:** 16 chord presets (`TOTAL_CHORD_PRESETS = 16`), stored in flash slot 1 (`slot_save(1, ...)`)

  * **Snapshot Bank:** 6 categories (`EDIT`, `FX`, `OSC`, `ENV`, `LFO`, `GLOBAL`) × 8 slots (`TOTAL_SNAPSHOT_PRESETS = 8`), `int16_t params[16]`, stored in flash blob 0 (`blob_save(0, ...)`)

* **SysEx (`sysex.c`, `sysex.h`):** 7-bit packed SysEx (`F0 7D 43 4F ... F7`) supporting Patch (`0x10`) and Chord (`0x11`) export/import, plus OTA firmware frames (`FELUCCA_OTA = 1`)

* **Safe Flash Write:** Deferred until all voices are silent (`quiet()`) and 2 s after last parameter change (`t_change`) to prevent audio dropouts during \~50 ms sector erase

## 4. Known Code Quirks & Remaining Cleanup Items

* **Duplicate / legacy UI layers:** `ui_manager.c` (`ui_render_menu_page` stub) and the `current_page_data` (`menu_page_t`) navigation branch in `dinghy.c` remain alongside the active page-flag UI (`ui_mapper_page`, `ui_edit_page`, `ui_fx_page`, `ui_env_page`, `ui_osc_page`, `ui_lfo_page`, `ui_menu_page`).

* **`current_menu` ID overlap:** Both `BTN_SEL` (Oscillator) and `BTN_SEQ` (Sequencer) assign `current_menu = 8` (differentiated by `ui_osc_page` vs. `seq_menu_active`).

* **LFO snapshot delay overwrite in `dinghy.c`:** `synth_capture_snapshot` (`PRESET_CAT_LFO`) writes `lfo1_shape`/`lfo1_rate_hz10` into `params[12..13]` and immediately overwrites them with `lfo1_delay_idx`/`lfo2_delay_idx` due to the 16-slot snapshot limit.

* **Redundant encoder drain in `ui_handle_page_encoders`:** On `ui_fx_page && ui_fx_subpage == 0`, `ENC_KNOB1..4` are drained in a loop and then polled again in the common fallthrough loop.

* **Audio loop optimization candidates:** `juno_filter_update_coeffs` runs in the main loop rather than once per audio block; envelope amplitude (`voice[v].amp`) and filter cutoff modulation (`edit_env_mod` + LFO2 + macros) apply per-sample without extra linear slew.

## 5. V1.4 Backlog (Planned / Unverified)

* Fix `PRESET_CAT_LFO` snapshot slot packing in `synth_capture_snapshot()`

* Remove unused `ui_manager.c` / `menu_page_t` dead branches

* Per-voice portamento time control

* Tempo-synced LFO rates (MIDI clock / tap tempo divisions)

* Delay time sync to host tempo over MIDI

* OLED contrast adjustment via hardware register

## 6. UI Workflow — Detailed BTN and ENC Actions Per Menu (V1.3)

### 6.1 HOME / CHORD MAPPER Menu (`BTN_HOME`)

**Pages:** 1 (`ui_mapper_page = 1`, `current_menu = 0`)
**Type:** Custom

**Button Actions:**

* **Short press (`BTN_HOME`):** Returns to HOME / Chord Mapper screen (`ui_mapper_page = 1`, clears other page flags)

* **Long press (≥600 ms):** None

**Encoder Actions:**

* **`ENC_SELECT` / `ENC_ALGORITHM`:** Steps `mapper_input_note` across the 25 trigger notes (`CHORD_TRIGGER_FIRST` .. `CHORD_TRIGGER_LAST`) for auditioning/editing (`ENC_SELECT` takes priority if both move simultaneously)

* **`ENC_KNOB1–4`:** Adjusts individual voice notes (Voices 1–4) for the active trigger note (`last_note = 255u` marks encoder edit mode, blinking the active note at 400 ms)

* **`ENC_PRESETS`:** Opens context-aware Chord Snapshot browser (`PRESET_CAT_CHORD`)

**Display Elements:**

* **Top Status Row:** Left = incoming/selected trigger note (e.g., `"C"`); Right = recognized chord name (`chord_recognizer.h`)

* **Voice Note Labels:** Note + octave for Voices 1–4 in `VOICE_COLOUR[0..3]`

* **Keyboard Graphic:** 2-octave piano keybed (`KEY0 = 53`, F3); active voice keys filled with `VOICE_COLOUR[0..3]`

* **Bottom Footer:** Centered `current_patch_name` (up to 16 chars), appending `*` when `patch_is_modified()` is true

### 6.2 SETTINGS / GLOBAL Menu (`BTN_GLO`)

**Pages:** 5 subpages (`ui_glo_subpage` `0..4`, `ui_menu_page = 1`, `current_menu = 5`)
**Type:** Global / Voice

**Button Actions:**

* **Short press (`BTN_GLO`, on release `rel`):** Opens GLOBAL menu; subsequent presses cycle `ui_glo_subpage`:
  `0: BEND` → `1: AFTCH` → `2: Macro 1` → `3: Macro 2` → `4: MIDI`

* **Long press (≥600 ms):** Resets parameters on the active global subpage to defaults

* **`BTN_OCT_UP` / `BTN_OCT_DOWN`:** On subpage 4 (`MIDI`), increments/decrements MIDI channel `set.ch` (`0` = all, `1–16`)

**Encoder Actions:**

* **`ENC_PRESETS`:** Opens context-aware Global Snapshot browser (`PRESET_CAT_GLOBAL`)

* **Subpage 0 (`BEND`):**

  * `ENC_SELECT`: Consumed (no-op)

  * `ENC_ALGORITHM`: Toggles `set.bend_mode` (`0` = semitones, `1` = cents)

  * `ENC_KNOB1–4`: Adjusts per-voice bend range in semitones (`set.bend_depths[0..3]`) or cents (`set.bend_cents[0..3]`)

* **Subpage 1 (`AFTCH`):**

  * `ENC_SELECT`: Toggles focus between header (`0`) and link groups (`1..5`)

  * `ENC_ALGORITHM`: Cycles aftertouch routing link groups (`set.aft_depths[0..19]`, 5 groups × 4 links)

  * `ENC_KNOB1–4`: Adjusts per-voice aftertouch modulation depth for the active group

* **Subpages 2 & 3 (`Macro 1` & `Macro 2`):**

  * `ENC_SELECT`: Toggles focus between Source CC (`0`) and Link groups (`1..3`)

  * `ENC_ALGORITHM`: Edits source CC (`1–16`) when `glo_macro_sel == 0`, or cycles link groups (`0..3`)

  * `ENC_KNOB1–4`: Edits modulation depth (`-100%..+100%`) for the 4 links in the active group

* **Subpage 4 (`MIDI`):**

  * `ENC_ALGORITHM`: Adjusts MIDI receive channel `set.ch` (`0` = all, `1–16`)

### 6.3 OSCILLATOR Menu (`BTN_SEL`)

**Pages:** 1 (`ui_osc_page = 1`, `current_menu = 8`)
**Type:** All (4-voice)

**Button Actions:**

* **Short press (`BTN_SEL`):** Opens OSCILLATOR menu

* **Long press (≥600 ms):** `ui_reset_osc_page()` (resets Wav, S/Pw, and Drf to `0` on all 4 voices)

**Encoder Actions:**

* **`ENC_SELECT`:** Cycles active row (`osc_row` `0..2`: `Wav` → `S/Pw` → `Drf`)

* **`ENC_KNOB1–4`:** Adjusts active row per voice (Voices 1–4):

  * Row 0 (`Wav`): Waveform morph (`0–48`, displayed as `Sn`, `Tri`, `Saw`, `Sqr`)

  * Row 1 (`S/Pw`): Sub-oscillator mix (zones 0–1) or Pulse Width (zone 2), `0–48`

  * Row 2 (`Drf`): Analog pitch drift depth, `0–48` (±15 cents max)

* **`ENC_ALGORITHM`:** Applies same delta to all 4 voices simultaneously on the active row

* **`ENC_PRESETS`:** Opens context-aware Oscillator Snapshot browser (`PRESET_CAT_OSC`)

### 6.4 ENVELOPES Menu (`BTN_ENV`)

**Pages:** 1 (`ui_env_page = 1`, `current_menu = 2`)
**Type:** All (4-voice)

**Button Actions:**

* **Short press (`BTN_ENV`):** Opens ENVELOPES menu

* **Long press (≥600 ms):** `ui_reset_env_page()` (resets `attack_idx = AR_DEFAULT_ATTACK_IDX (0)`, `release_idx = AR_DEFAULT_RELEASE_IDX (10)` on all 4 voices)

**Encoder Actions:**

* **`ENC_SELECT`:** Cycles active row (`env_row` `0..2`: `Att` → `Rel` → `Glide`)

* **`ENC_KNOB1–4`:** Adjusts active row per voice (Voices 1–4):

  * Row 0 (`Att`): Attack time index `0–48` (`ATTACK_STEP_TABLE`, 5 ms–2000 ms)

  * Row 1 (`Rel`): Release time index `0–48` (`ATTACK_STEP_TABLE`, 5 ms–2000 ms)

  * Row 2 (`Glide`): Per-voice portamento toggle (`0` = off, `1` = on)

* **`ENC_ALGORITHM`:** Applies same delta to all 4 voices simultaneously on the active row

* **`ENC_PRESETS`:** Opens context-aware Envelope Snapshot browser (`PRESET_CAT_ENV`)

### 6.5 EDIT Menu (`BTN_EDIT`)

**Pages:** 2 subpages (`ui_edit_subpage`: `0` = VOICE, `1` = FILTER; `ui_edit_page = 1`, `current_menu = 4`)
**Type:** All (4-voice)

**Button Actions:**

* **Short press (`BTN_EDIT`):** Opens EDIT menu; subsequent presses toggle `ui_edit_subpage` between VOICE (`0`) and FILTER (`1`)

* **Long press (≥600 ms):** `ui_reset_edit_page()` (resets VOICE or FILTER parameters to defaults)

**Encoder Actions:**

* **`ENC_SELECT`:** Cycles active row within the current subpage (`edit_voice_row` / `edit_filter_row`)

* **`ENC_KNOB1–4`:** Adjusts active row per voice (Voices 1–4):

  * **Subpage 0 (`VOICE`):**

    * Row 0 (`Lvl`): Voice output level `0–48`

    * Row 1 (`Pan`): Voice stereo pan `0–48` (`24` = center)

  * **Subpage 1 (`FILTER`):**

    * Row 0 (`Cut`): Filter cutoff step `0–63` (`JUNO_CUTOFF_STEPS`)

    * Row 1 (`HPF`): Pre-filter HPF mode `0–3` (`Flat`, `Bass`, `100H`, `250H`)

    * Row 2 (`Fmod`): Envelope-to-cutoff modulation depth `0–48`

* **`ENC_ALGORITHM`:** Applies same delta to all 4 voices simultaneously on the active row

* **`ENC_PRESETS`:** Opens context-aware Edit Snapshot browser (`PRESET_CAT_EDIT`)

### 6.6 FX Menu (`BTN_FX`)

**Pages:** 2 subpages (`ui_fx_subpage`: `0` = DELAY, `1` = FX SEND; `ui_fx_page = 1`, `current_menu = 1`)
**Type:** Global → All

**Button Actions:**

* **Short press (`BTN_FX`):** Opens FX menu; subsequent presses toggle `ui_fx_subpage` between DELAY (`0`) and FX SEND (`1`)

* **Long press (≥600 ms):** Toggles global FX bypass (`fx_bypassed`)

**Encoder Actions:**

* **`ENC_PRESETS`:** Opens context-aware FX Snapshot browser (`PRESET_CAT_FX`)

* **Subpage 0 (`DELAY` — Global):**

  * `ENC_SELECT`: Cycles parameter (`0` = Delay Time, `1` = Feedback, `2` = Flutter)

  * `ENC_ALGORITHM`: Adjusts selected delay parameter (`Time`: 20–750 ms; `Feedback`: 0–99%; `Flutter`: 0–127)

* **Subpage 1 (`FX SEND` — All 4-voice):**

  * `ENC_SELECT`: Cycles row (`0` = `Lvl`, `1` = `Pan`)

  * `ENC_KNOB1–4`: Adjusts per-voice FX send level (`0–48`) or FX send pan (`0–48`, `24` = center)

  * `ENC_ALGORITHM`: Applies same delta to all 4 voices simultaneously

### 6.7 LFO Menu (`BTN_LFO`)

**Pages:** 5 subpages (`ui_lfo_subpage` `0..4`, `ui_lfo_page = 1`, `current_menu = 6`)
**Type:** All (4-voice)

**Button Actions:**

* **Short press (`BTN_LFO`):** Opens LFO menu; subsequent presses cycle `ui_lfo_subpage = (ui_lfo_subpage + 1) % 5`

* **Long press (≥600 ms):** `ui_reset_lfo_page()` (resets LFO parameters on all 4 voices to defaults)

**Encoder Actions:**

* **`ENC_SELECT`:** Cycles active row (`lfo_row`) on the current subpage

* **`ENC_KNOB1–4`:** Adjusts active row per voice (Voices 1–4) across the 5 subpages:

  * **Subpage 0 (LFO 1 Dest/Depth):** Row 0 = `Dst` (`0`: VCA, `1`: FX), Row 1 = `Lvl` (`0–48`), Row 2 = `Pan` (`0–48`)

  * **Subpage 1 (LFO 1 Wave/Rate/Delay):** Row 0 = `Wav` (`0..4`: Sin/Tri/Saw/Sqr/Nos), Row 1 = `Rate` (`1–250` → `0.1–25.0 Hz`), Row 2 = `Dly` (`0–48`, `ATTACK_STEP_TABLE`)

  * **Subpage 2 (LFO 2 Dest/Depth):** Row 0 = `Tun` (`0–48`), Row 1 = `PWM` (`0–48`), Row 2 = `Cut` (`0–48`)

  * **Subpage 3 (LFO 2 Wave/Rate/Delay):** Row 0 = `Wav` (`0..4`: Sin/Tri/Saw/Sqr/Nos), Row 1 = `Rate` (`1–250` → `0.1–25.0 Hz`), Row 2 = `Dly` (`0–48`, `ATTACK_STEP_TABLE`)

  * **Subpage 4 (LFO Trigger Mode):** Row 0 = LFO1 `Trig` (`0`: FREE, `1`: RETRIG), Row 1 = LFO2 `Trig` (`0`: FREE, `1`: RETRIG)

* **`ENC_ALGORITHM`:** Applies same delta to all 4 voices simultaneously on the active row

* **`ENC_PRESETS`:** Opens context-aware LFO Snapshot browser (`PRESET_CAT_LFO`)

### 6.8 ARPEGGIATOR Menu (`BTN_ARP`)

**Pages:** 1 (`arp_menu_active`, `current_menu = 9`)
**Type:** Global

**Button Actions:**

* **Short press (`BTN_ARP`):** Toggles arpeggiator menu open/closed (`arp_ui_button_arp()`; closing commits UI values to `arpeggiator`)

* **Long press (≥600 ms):** `arp_ui_reset()` (resets to `STRUM`, `1/16`, `120 BPM`, `50%`, `1-2-3-4`)

* **`BTN_PLAY`:** Toggles arpeggiator playback when active

**Encoder Actions (`arp_ui.c`):**

* **`ENC_PRESETS`:** Closes ARP menu and opens full Patch Preset browser (`preset_manager_open()`)

* **`ENC_SELECT`:** Cycles `arp_menu_param_sel` across 5 parameters:
  `0 = Mode` → `1 = Order` → `2 = Rate` → `3 = Swing` → `4 = Tempo`

* **`ENC_ALGORITHM`:** Adjusts selected parameter:

  * `Mode`: `UP`, `DOWN`, `UP/DOWN`, `RANDOM`, `STRUM`, `OFF`

  * `Order`: `1-2-3-4`, `1-3-2-4`, `1-4-2-3`

  * `Rate`: `1/4`, `1/4D`, `1/4T`, `1/8`, `1/8D`, `1/8T`, `1/16`, `1/16D`, `1/16T`, `1/32`, `1/32T` (11 divisions)

  * `Swing`: `50–75%`

  * `Tempo`: `30–300 BPM`

### 6.9 SEQUENCER Menu (`BTN_SEQ`)

**Pages:** 1 (`seq_menu_active`, `current_menu = 8`)
**Type:** Global

**Button Actions:**

* **Short press (`BTN_SEQ`):** Toggles sequencer menu open/closed (`seq_ui_button_seq()`)

* **Long press (`BTN_REC`, ≥600 ms):** Erases note at current step (`seq_ui_erase_current_step()`) when stopped

* **`BTN_PLAY` / `BTN_REC`:** Controls transport (`SEQ_STATE_STOP`, `SEQ_STATE_PLAY`, `SEQ_STATE_REC`) and step navigation (`seq_ui_step_next` / `seq_ui_step_prev`)

**Encoder Actions (`seq_ui.c`):**

* **`ENC_PRESETS`:** Closes SEQ menu and opens full Patch Preset browser (`preset_manager_open()`)

* **`ENC_SELECT`:** Cycles `seq_menu_param_sel` across 4 parameters:
  `0 = State` → `1 = TimeSig` → `2 = Bars` → `3 = Subdiv`

* **`ENC_ALGORITHM`:** Adjusts selected parameter:

  * `State`: `STOP`, `PLAY`, `REC`

  * `TimeSig`: `4/4`, `3/4`, `5/4` (3 options)

  * `Bars`: `1–4` bars (up to `SEQ_MAX_STEPS = 64` steps)

  * `Subdiv`: `16th`, `8th`

### 6.10 SAVE / PRESET & SYSEX Menu (`BTN_SAVE` / `ENC_PRESETS`)

**Pages:** 1 overlay with 5 UI states (`UI_STATE_PRESET_BROWSE`, `UI_STATE_SAVE_NAME`, `UI_STATE_SAVE_CONFIRM`, `UI_STATE_CLEAR_ALL_CONFIRM`, `UI_STATE_SYSEX_DUMP`)
**Type:** Custom

**Button Actions (`preset_manager_handle_buttons`):**

* **`BTN_SAVE` (short press):** Opens full Patch Preset Manager (`PRESET_CAT_PATCH`) when closed; inside `UI_STATE_PRESET_BROWSE`, opens `UI_STATE_SYSEX_DUMP`; inside save/confirm/SysEx dialogs, cancels and closes

* **`BTN_OCT_UP`:** Confirms/executes action (opens `SAVE_NAME` from `PRESET_BROWSE`, commits flash save in `SAVE_NAME`, executes factory clear in `CLEAR_ALL_CONFIRM`, or executes SysEx transfer in `SYSEX_DUMP`)

* **`BTN_OCT_DOWN`:** Loads selected slot and closes in `PRESET_BROWSE`, or cancels/closes in `SAVE_NAME`, `CLEAR_ALL_CONFIRM`, and `SYSEX_DUMP`

* **`BTN_REC`:** Enters `UI_STATE_CLEAR_ALL_CONFIRM` from `SAVE_NAME` / `SAVE_CONFIRM`

**Encoder Actions (`preset_manager_handle_encoders`):**

* **In `UI_STATE_PRESET_BROWSE`:**

  * `ENC_PRESETS`: Scrolls `g_current_slot` (`0..63` for patches, `0..15` for chords, `0..7` for module snapshots)

* **In `UI_STATE_SAVE_NAME` (16-character name editor):**

  * `ENC_SELECT`: Moves character cursor `g_cursor_pos` (`0..15`)

  * `ENC_KNOB1`: Cycles uppercase letters (`A–Z`) at cursor

  * `ENC_KNOB2`: Cycles lowercase letters (`a–z`) at cursor

  * `ENC_KNOB3`: Cycles symbols/punctuation (`CHARSET_SPECIAL`) at cursor

  * `ENC_KNOB4`: Cycles digits (`0–9`) at cursor

* **In `UI_STATE_SYSEX_DUMP`:**

  * `ENC_SELECT`: Cycles `g_sysex_param_sel` (`0` = Mode `EXPORT`/`IMPORT`, `1` = Bank `PATCH`/`CHORD`, `2` = Slot `-1..N-1`)

  * `ENC_ALGORITHM`: Edits selected SysEx parameter

**Flash Persistence Rules:**

* Patch saves pack 8 presets per 4-sector flash slot (`PATCH_SLOT_OF(slot)`), writing the slot header last so interrupted saves fail validation

* Background auto-save of `set` globals only triggers when all voices are silent (`quiet()`) and at least `2000 ms` have elapsed since the last edit (`t_change`)