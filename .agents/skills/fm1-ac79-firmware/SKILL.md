---
name: fm1-ac79-firmware
description: >-
  Guides development, debugging, testing, and releasing of custom firmware for the
  M-VAVE FM-1 and SMK-37 synthesizers on the JieLi AC791N (pi32v2) chip using the
  Dinghy/Felucca platform. Use when writing DSP code, UI screens, MIDI/SysEx logic,
  flash persistence, HAL helpers, build scripts, or diagnosing crashes and audio
  dropouts in this repository.
---

# FM-1 / JieLi AC791N Firmware Skill

Actionable workflow for safely building, modifying, and debugging **Chord Occupanther** (and any Dinghy/Felucca-based firmware) on the **M-VAVE FM-1** and **SMK-37** (Pro / Elite / MKE-P37).

## Pre-Flight Rules Checklist (Always Verify)

Before editing any file under `firmware/src/` or `firmware/loader/`:

1. **Integers only — no FPU, no libgcc.** Never use `float`, `double`, or 64-bit division/modulo (`int64_t /` or `uint64_t %`). Use Q15/Q16 fixed-point, shifts, or 32-bit division (guarding divisors against 0 — divide-by-zero does not trap).
2. **Keep compiler optimization at `-Os`.** Do not switch `CFLAGS` to `-O2`; with `-O2` in the unity build, USB-MIDI IN can babble on FM-1 hardware.
3. **Never touch hardware registers outside `firmware/hal/`.** No raw MMIO literals, no `volatile` pointer casts (except `*(volatile T *)&sym`), no inline asm (except `RING_PUBLISH()`), and no HAL register macros in `src/` or `loader/`. Put helpers in `firmware/hal/` instead.
4. **Watch for ROM address constants (`0xFFC00000..0xFFCFFFFF`).** Even accidental negative shifts like `-32767 << 7` (`0xFFC00080`) fail `tools/build.py`'s disassembly check.
5. **`.ram_text` makes zero calls.** Flash-busy code in `.ram_text` must never call into XIP functions.
6. **Respect the audio ISR budget.** `app_audio()` runs every `5.8 ms` (`256` frames @ `44.1 kHz`). Target **`< 2.9 ms`** measured with `fm1_ticks() / FM1_TICKS_PER_US`. No flash, no LCD, no `platform_poll()`, no blocking waits inside `app_audio()`.
7. **Place large buffers in `.pool`, not `.bss`.** `.data + .bss` is capped at `96 KiB`, while `.pool` has `336 KiB`.
8. **Use lock-free single-writer `volatile` handoff.** Write pitch/parameters before gate/generation counters.

## Core Workflows

### 1. Edit → Simulate → Build → Flash Loop

1. Make minimal, modular changes under `firmware/src/` (keep `platform.c` and `firmware/hal/` intact unless adding a clean HAL helper).
2. Simulate and test on host first (no hardware needed):
   - Default simulator (WAV + PNGs in `build/host/`): `sh tests/run_host.sh`
   - Scripted UI/MIDI test: `sh tests/run_host.sh tests/scripts/<name>.txt`
   - Full suite (unit, flash map, OTA, loader, installer): `sh tests/run_tests.sh`
3. Build firmware packages (runs all anti-brick checks automatically):
   - FM-1: `./build.sh`
   - SMK-37: `./build.sh --board smk37` (or `--model elite` / `--model mke`)
   - Release: `./build.sh --release X.Y`
4. Flash over USB and inspect identity:
   - `python3 tools/fm1_install.py --info`
   - `python3 tools/fm1_install.py build/Chord_Occupanther.fwsc`

See [build_test_debug.md](./references/build_test_debug.md) for toolchain setup, SDK SHA-256 hashes, and every build check.

### 2. Adding or Modifying DSP Modules

- Follow fixed-point conventions: Q15 (`[-32768..32767]`), Q12 gains (`4096 = 1.0`), Q16 envelopes/pitch ratios (`65536 = 1.0`), 32-bit wrapping phase accumulators (`inc = f * 2^32 / 44100`).
- Update envelopes, filter coefficients, LFOs, macros, and glide at **block rate (`32` frames)** rather than per sample.
- Precompute trig/tan/rate lookup tables as `const` arrays (stored in XIP Flash at 0 bytes RAM cost).
- Keep large delay/reverb/wavetable RAM buffers in `__attribute__((section(".pool")))`.
- Add a standalone host unit test in `tests/<module>_test.c` and wire it into `tests/run_tests.sh`.

See [hardware_and_memory.md](./references/hardware_and_memory.md) for exact memory map and ISR timing budgets.

### 3. Adding or Modifying UI Screens

- Use dirty-hash selective redraws (`~0u` to force redraw): a full 240×240 RGB565 frame is `115 KB` over SPI.
- Draw into the off-screen canvas strip (`cv_begin`, `cv_rect`, `cv_line`, `cv_text`, `cv_blit`) for flicker-free DMA transfers.
- Guard `LCD_IDLE` re-entrancy with a flag so `midi_in()` continues pumping MIDI while DMA strips transmit.
- Reserve `ENC_PRESETS` strictly for preset browsing/context snapshots unless explicitly redesigning navigation.
- Support both `BOARD_SMK37 == 0` (FM-1) and `BOARD_SMK37 == 1` (SMK-37) button/encoder IDs.
- Verify visual layout via host PNG outputs (`tests/run_host.sh tests/scripts/...`).

See [api_and_controls.md](./references/api_and_controls.md) for all API signatures, control IDs, and display specs.

### 4. Flash Persistence & SysEx Changes

- Verify `store.h` allow-list (`FL_RANGE_OK`) and `_Static_assert` bounds before touching any flash layout.
- Current Chord Occupanther FM-1 layout:
  - `settings` sector (`0xFC000`): globals (auto-saved when `quiet()` and `2000 ms` idle).
  - `blob 0` (`0xF4000`): 6×8 module snapshots (`2,688 B ≤ 4,084 B`). Blobs `1..7` are free.
  - `slots 0..3` (`0x97000..0xA6FFF`): 64 full patches (schema v3, 16 per slot, `5,568 B ≤ 16,372 B`).
  - `slot 4` (`0xA7000..0xAAFFF`): 32 chord banks (schema v3, `5,632 B ≤ 16,372 B`). Slots `5..7` are free.
- Never write flash inside `app_audio()` or a tight loop (sector erase stalls interrupts ~50 ms and flash wears out at ~100k cycles).
- Bump `PRESET_SCHEMA_VERSION` when changing persisted struct fields, and keep checksums valid.

### 5. Crash & Recovery Runbook

1. **Red crash screen:** Record the 3 hex values (`vector`, `PC`, `return addr`). Look up `PC` in `build/Chord_Occupanther.dis`.
2. **Double boot crash / unresponsive device:** Hold **OCT-** while switching power on to enter **USB rescue mode**, then flash a known-good `.fwsc` with `tools/fm1_install.py`.
3. **Updater unreachable (early boot failure):** Use `FM-1-transporter` via the AC79 boot ROM over USB.

## References

- [Hardware, Chip Rules & Memory Map](./references/hardware_and_memory.md)
- [Platform API, Controls, Display, MIDI & Storage](./references/api_and_controls.md)
- [Build System, Host Tests, Flashing & Debugging](./references/build_test_debug.md)
