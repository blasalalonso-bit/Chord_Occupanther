# Chord Occupanther V2.0 — Architecture & Orchestration Blueprint

Software Architecture specification for **V2.0** development, covering all selected tracks:
- **Track 1 (4.A):** Foundation, Memory Headroom, Fork Identity, Modularization & CI
- **Track 2 (4.E1):** Velocity-Triggered Per-Voice Glide
- **Track 3 (4.B):** Tempo-Synced DSP (LFOs + Delay) & Expanded Stereo FX
- **Track 4 (4.E2):** Custom Graphics GUI Overhaul

> **Baseline:** Clean `main` branch starting from `v1.3` (`912e7c2`) + critical storage/snapshot fixes (`378e65b`).

---

## Architecture & Dependency Overview

```mermaid
flowchart LR
    T1["Track 1: Foundation\n(.pool RAM, Identity, Modularize, CI)"]
    T2["Track 2: Velocity-Triggered Glide\n(glide_mode, vel thresh, time LUT)"]
    T3["Track 3: Tempo-Synced DSP & FX\n(clock_engine, sync LFO/Delay, Chorus/Drive)"]
    T4["Track 4: Custom Graphics GUI\n(gen_assets.py, sprites, dials, theme)"]
    T5["Integration & Release V2.0\n(Schema V3, Host PNG/WAV, Hardware QA)"]

    T1 --> T2
    T1 --> T3
    T1 --> T4
    T2 --> T5
    T3 --> T5
    T4 --> T5
```

Track 1 lands **first** so Tracks 2, 3, and 4 can execute in **parallel** across disjoint files with minimal merge conflict risk.

---

## Track 1 — Foundation, Memory Headroom, Identity & CI

**Goal:** Eliminate architectural debt, reclaim ~43 KB of `.bss` RAM, give Chord Occupanther its own unique FM-1 ecosystem identity, and split the 3,801-line `dinghy.c` into clean single-TU modules.

### 1.1 Reclaim ~43 KB RAM via `.pool`
- Move the three preset banks in `firmware/src/preset_manager.c` from `.bss` to `.pool`:
  - `g_patch_bank[64]` (`35,328 B`)
  - `g_chord_bank[16]` (`6,080 B`)
  - `g_snapshot_bank[6][8]` (`2,688 B`)
- **Impact:** `.data + .bss` drops from **68.1 KB (69.3%) → ~24 KB (~25%)**. `.pool` increases from **163 KB (47.4%) → ~207 KB (60%)**, leaving **~129 KB free** for V2.0 FX/reverb/canvas upgrades.
- Note: `.pool` is zero-initialized at boot (`crt0.S`) just like `.bss`; double-check `tests/preset_manager_test.c` defines `.pool` as a no-op section on host builds (`#if defined(DINGHY_HOST)`).

### 1.2 Unique Fork Identity & CI Release Pipeline
- `firmware/src/store.h`: change `STORE_MAGIC` from `0x59474E44u` (`"DNGY"`) to a unique Chord Occupanther magic (e.g., `0x50434F43u` / `"COCP"`). *(Note: first boot after upgrading starts from clean defaults — document backup via SysEx first.)*
- `tools/build.py`:
  - Pick an unused `BOARD_PREFIX` (`FM-1_9XX` — verify against the [FM-1 Firmware Hub](https://thefirmwarehub.com) list before public release; avoid `900`, `91N`, `93N`, `97N`, `98N`, `99N`).
  - Change `DATA_FAMILY` from `"DINGHY"` to `"CHOC"` (1..7 of `A-Z0-9`).
  - Customize `SCREEN_NAME` / `SCREEN_COLOUR` for the update loader screen.
- `.github/workflows/release.yml`: replace all `dinghy*.fwsc` artifact/release paths with `Chord_Occupanther*.fwsc`.

### 1.3 Modularize `dinghy.c` (Preserve Single-TU `-Os` Build)
Split `firmware/src/dinghy.c` into clean `#include`d files so compilation stays single-TU with `-Os`:
- `firmware/src/synth_state.h` — voice struct, settings struct, UI page enum (`enum ui_page_id`, resolving the `current_menu = 8` collision between OSC and SEQ)
- `firmware/src/audio_engine.c` — `app_audio()`, `audio_install_pending()`, `audio_capture_fading_voices()`, block-rate modulation loop (move `juno_filter_update_coeffs()` to block rate)
- `firmware/src/midi_router.c` — USB/TRS MIDI parsing, CC/aftertouch/pitch-bend scaling, `app_idle()` hook
- `firmware/src/ui_pages.c` — per-menu draw & encoder/button handlers (removing the dead `menu_page_t` branch and redundant FX subpage encoder drain)
- `firmware/src/dinghy.c` — thin entry point (`APP_NAME`, `LCD_IDLE`, `#include "platform.c"`, `#include` modules, `app_main()`)

### 1.4 Verification Gate
- `./build.sh` + `./build.sh --board smk37` pass all checks (`mmio_check`, no ROM literals, no `.ram_text` calls).
- RAM `.data+.bss` < `30 KiB`.
- `sh tests/run_tests.sh` passes 100%.

---

## Track 2 — Velocity-Triggered Per-Voice Glide

**Goal:** Give each of the 4 voices expressive, velocity-gated portamento with independent glide time.

### 2.1 Data Model (`firmware/src/glide.h` & `synth_state.h`)
Add per-voice fields:
```c
typedef enum {
    GLIDE_MODE_OFF      = 0,  /* Never glide */
    GLIDE_MODE_ALWAYS   = 1,  /* Always glide when active/legato */
    GLIDE_MODE_VEL_HIGH = 2,  /* Glide when note velocity >= glide_vel_thresh */
    GLIDE_MODE_VEL_LOW  = 3,  /* Glide when note velocity <= glide_vel_thresh */
} glide_mode_t;
```
Per voice (`v = 0..3`):
- `uint8_t glide_mode` (`0..3`, default `GLIDE_MODE_OFF`)
- `uint8_t glide_vel_thresh` (`1..127`, default `96`)
- `uint8_t glide_time_idx` (`0..48`, indexing `ATTACK_STEP_TABLE`, decoupled from `env.attack_idx`; default `12`)

### 2.2 Trigger Logic & ISR Handoff
- Add `volatile uint8_t pending_vel;` to each voice struct alongside `pending_note` / `pending_inc` / `pending_gate`. Write `pending_vel` *before* `chord_generation++`.
- **Velocity source:**
  - MIDI Note-On (USB / TRS): raw velocity `1..127`.
  - SMK-37 keybed: `fm1_in.key_vel[SMK_KEY_F3 + k]` (`1..127`).
  - FM-1 onboard keys (no velocity hardware): fixed `100` (configurable global default in `GLOBAL` menu if desired, so `VEL_HIGH`/`VEL_LOW` remain predictable from hardware keys).
- Helper `glide_should_trigger(mode, thresh, vel)`:
  ```c
  static inline uint8_t glide_should_trigger(uint8_t mode, uint8_t thresh, uint8_t vel) {
      if (mode == GLIDE_MODE_ALWAYS)   return 1u;
      if (mode == GLIDE_MODE_VEL_HIGH) return vel >= thresh;
      if (mode == GLIDE_MODE_VEL_LOW)  return vel <= thresh;
      return 0u;
  }
  ```
- When triggered and `cur_pitch != 0 && cur_pitch != new_inc`: call `glide_init(&voice[v].glide, cur_pitch, new_inc, voice[v].glide_time_idx)` and preserve oscillator phase + filter state (no click).
- **UI (ENV page):** Expand `BTN_ENV` to 2 subpages:
  - Subpage 0 (`ENV`): `Att`, `Rel`, `GMode` (`OFF` / `ALL` / `HI` / `LO`)
  - Subpage 1 (`GLIDE`): `Time` (`0..48` ms readout), `VThr` (`1..127`)
- **Macros:** Add `MACRO_DEST_V{1..4}_GLIDE_TIME` and `MACRO_DEST_V{1..4}_GLIDE_THRESH`.

### 2.3 Verification Gate
- Extend `tests/glide_test.c` and `tests/glide_voice_integration_test.c` covering all 4 modes, boundary velocities (`thresh - 1`, `thresh`, `thresh + 1`), and decoupled `glide_time_idx`.
- Audition MIDI script in `tests/run_host.sh` with mixed soft/hard velocities confirming audible glide only on gated notes.

---

## Track 3 — Tempo-Synced DSP & Expanded Stereo FX

**Goal:** Unify clock timing across Arp, Sequencer, LFOs, and Stereo Delay, and enrich the FX bus without blowing the `2.9 ms` audio ISR target or `.pool`.

### 3.1 Unified Clock Engine (`firmware/src/clock_engine.h`)
- Extract clock tracking from `arpeggiator.h` / `sequencer.h` into a shared fixed-point engine:
  - Sources: external MIDI `0xF8` (24 PPQN) with `2000 ms` fallback to internal BPM (`30..300`).
  - Exposes smoothed `period_us_per_quarter` (32-bit, guarded against 0) and `beat_pulse` / `start_epoch` counters.
  - Precompute division LUTs (`1/1`, `1/2`, `1/2D`, `1/2T`, `1/4`, `1/4D`, `1/4T`, `1/8`, `1/8D`, `1/8T`, `1/16`, `1/16D`, `1/16T`, `1/32`, `1/32T`) as **exact integer ratios** (`num`, `den`) so all rate math uses **32-bit multiply/divide only** (zero 64-bit division!).

### 3.2 Tempo-Synced LFOs (`voice_lfo.c` / `.h`)
- Add per-LFO `sync_mode` (`FREE` / `SYNC`), `sync_div_idx` (`0..14`), and `phase_reset_on_start` (`0`/`1`).
- At block rate when `sync_mode == SYNC`, compute `inc_per_block` from `clock_engine` quarter-note period × division ratio.
- UI: add sync toggle & division readout to LFO subpages 1 & 3 (or subpage 4).

### 3.3 Tempo-Synced Delay & Expanded Stereo FX (`stereo_fx.h`)
- **Delay sync:** Add `delay_sync_mode` (`MS` / `SYNC`) and `delay_div_idx`; compute target frames from `clock_engine`, clamped to `STEREO_FX_MAX_DELAY_FRAMES` (`32,940` ≈ `747 ms`). Slew delay-time changes to prevent clicks.
- **Tape drive (pre/post feedback):** Lightweight integer soft-saturation curve (`x - x^3/3` in Q15 or piecewise knee LUT) with `drive_amt` (`0..127`). Near-zero CPU cost.
- **Juno-style stereo chorus (dual-tap BBD):**
  - Allocate short interleaved delay line in `.pool` (`2 × 512` frames = **`4,096 B`** — tiny!).
  - Fixed-point quadrature triangle/sine LFO modulating read taps (±2–6 ms), 3 modes (`OFF` / `I` / `II` / `I+II`).
- **Light stereo reverb (stretch goal, gated by ISR profiling):**
  - Only add a compact Schroeder/Dattorro-lite tank (`~24–32 KB` in `.pool`) if `fm1_ticks()` profiling shows total `app_audio()` stays comfortably **`< 2.5 ms`** with 4 active voices + chorus + delay + drive.

### 3.4 Verification Gate
- New `tests/clock_engine_test.c` verifying BPM ↔ LFO inc ↔ delay frames across `30..300 BPM` with zero 64-bit division and strict clamp at 747 ms.
- Extend `tests/stereo_fx_test.c` for chorus modulation, drive saturation bounds, and sync clamping.
- Profile worst-case 4-voice block on real FM-1 hardware (`fm1_ticks()`) and record peak µs in `reports/`.

---

## Track 4 — Custom Graphics GUI Overhaul

**Goal:** Replace text-heavy screens with crisp, cohesive, custom-designed vector/pixel graphics aligned with `FM1.ai` and `assets/UI templates/`, while maintaining fast flicker-free SPI DMA updates and `LCD_IDLE` MIDI responsiveness.

### 4.1 Build-Time Asset Pipeline (`tools/gen_assets.py` → `firmware/gen/ui_assets.h`)
- Python script using **Pillow** (already a build dependency) to convert PNG/SVG-exported artwork in `assets/` into `const` C arrays stored in **XIP Flash (0 bytes RAM)**:
  - **Custom logo / splash screen** (replacing Dinghy's proprietary `assets/logo.svg` and `assets/logo.png`).
  - **1-bit masked icons** (`12×12`, `16×16`): oscillator waveforms (Sine/Tri/Saw/Sqr), LFO shapes (including S&H), MIDI jack/USB icon, lock/dirty badge, sync/clock icon, FX bypass, Arp/Seq transport icons.
  - **4-bit paletted sprites** (optional headers/badges) with palette mapping for voice colors (`V1..V4`).

### 4.2 Extended Graphics Primitives (`firmware/src/gfx.c`)
- Keep `cv_px[]` in `.pool` (optionally raise `CV_MAX` from `240×64` to `240×120` = `57.6 KB` since Track 1 frees 43 KB `.bss` and ~129 KB `.pool` remains).
- Add compact, integer-only drawing helpers:
  - `cv_icon_1bpp(x, y, icon, fg)` — fast alpha-masked bitmap blit
  - `cv_sprite_4bpp(x, y, sprite, lut16)` — 16-color sprite blit
  - `cv_round_rect(x, y, w, h, r, c)` / `cv_rect_outline(x, y, w, h, c)`
  - `cv_bar_h(x, y, w, h, val, max, fg, bg)` — smooth segmented parameter bar
  - `cv_dial_arc(cx, cy, r, val, max, fg, bg)` — LUT-based rotary knob indicator (no `float` / no trig at runtime!)
  - `cv_draw_env_curve(x, y, w, h, att_idx, rel_idx, glide_on, col)` — live AR + glide visualization
  - `cv_draw_filter_curve(x, y, w, h, cutoff, hpf, col)` — live HPF + LPF shape preview

### 4.3 Cohesive Theme System (`firmware/src/ui_theme.h`)
- Unified RGB565 palette built from `FM1.ai` / `assets/UI templates/`:
  - Background, surface card, subtle rule, dim label, bright value, accent colors, and `VOICE_COLOUR[0..3]` (V1 Red, V2 Amber, V3 Blue, V4 Purple).
- Consistent top status bar across all screens (page badge + icon, MIDI activity/clock BPM dot, patch name + `*` dirty dot, battery/FX bypass indicator).
- Dirty-hash partial strip redraws so animations (blinking cursor, live LFO/envelope indicators, piano keys) never stall MIDI or audio.

### 4.4 Verification Gate
- Host-mode PNG snapshot scripts (`tests/scripts/*.txt`) regenerated and visually inspected for every screen (`HOME`, `OSC`, `ENV/GLIDE`, `EDIT/FILTER`, `FX`, `LFO`, `ARP`, `SEQ`, `GLOBAL`, `PRESET/SYSEX`, splash).
- Verify XIP flash budget stays well under `568 KiB` (current V1.3 is only `114 KiB` — over `450 KiB` available for graphics!).

---

## Preset Schema V3 Migration Plan

- Bump `PRESET_SCHEMA_VERSION` from `2` to `3` in `firmware/src/preset_manager.h`.
- Use `_Static_assert`s to guarantee:
  - `16 * sizeof(patch_preset_t) <= SLOT_MAX` (if `patch_preset_t` grows past `1,023 B`, switch to `8` per slot only if needed, or pack new V2.0 fields densely as bitfields inside `synth_parameters` / dedicated packed struct).
- Add a clean V2 → V3 migration helper in `preset_manager_init()` so existing V1.3 patches load safely with sensible V2.0 defaults (`GLIDE_MODE_OFF`, `FREE` LFO/delay sync, chorus `OFF`, drive `0`).

---

## Parallel Orchestration Playbook (For Execution)

When implementing V2.0, assign workstreams to disjoint file owners:

| Phase | Agent / Workstream | Owned Files | Deliverable |
| --- | --- | --- | --- |
| **Phase 1** | Foundation Lead | `preset_manager.c`, `store.h`, `tools/build.py`, `.github/workflows/release.yml`, `dinghy.c` split | `.pool` migration, unique ID, modularized tree, green CI |
| **Phase 2A** | Glide Engineer *(parallel)* | `glide.h`, `tests/glide_*.c` | Velocity-triggered glide engine + tests |
| **Phase 2B** | Clock/FX Engineer *(parallel)* | `clock_engine.h`, `voice_lfo.[ch]`, `stereo_fx.h`, `tests/clock_*`, `tests/stereo_fx_*` | Tempo-synced LFO/Delay + chorus + drive + tests |
| **Phase 2C** | Graphics Engineer *(parallel)* | `tools/gen_assets.py`, `assets/`, `firmware/gen/ui_assets.h`, `gfx.c`, `ui_theme.h` | Custom icons, logo, widgets, theme + asset script |
| **Phase 3** | Integration Architect | `audio_engine.c`, `midi_router.c`, `ui_pages.c`, `preset_manager.[ch]`, `tests/run_tests.sh` | Wire Tracks 2A–2C, Schema V3 migration, PNG/WAV checks |
| **Phase 4** | Hardware QA (User + Lead) | Real FM-1 (+ SMK-37 if available) | `fm1_ticks()` ISR profiling, MIDI/audio soak test, `v2.0` release tag |

### Hardware Acceptance Checklist (V2.0)
- [ ] Worst-case 4-voice + Juno filter + 8 LFOs + chorus + drive + delay ISR `< 2.9 ms` (`fm1_ticks()`).
- [ ] Patches across slots `0..3` and Chords in slot `4` persist cleanly across power cycles with zero cross-slot corruption.
- [ ] Velocity-gated glide triggers accurately on `VEL_HIGH`/`VEL_LOW` without clicks or phase jumps.
- [ ] LFOs and Delay stay locked to incoming MIDI clock (`60–180 BPM`) and fall back cleanly when clock stops.
- [ ] Screen redraws leave USB-MIDI chord playback and USB Audio streaming glitch-free.
- [ ] **OCT-** USB rescue and OTA updater still work reliably on the `v2.0` `.fwsc` package.
