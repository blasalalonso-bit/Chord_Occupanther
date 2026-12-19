# AGENTS.md — Chord Occupanther

Always-on engineering rules for AI coding agents working in this repository (M-VAVE FM-1 / SMK-37 firmware on JieLi AC791N / `pi32v2`).

> For detailed procedures, memory maps, API signatures, and crash debugging, load the workspace skill:
> **[.agents/skills/fm1-ac79-firmware/SKILL.md](.agents/skills/fm1-ac79-firmware/SKILL.md)**

## Non-Negotiable Hardware Rules

1. **No `float`, no `double`, no 64-bit division/modulo.** The AC791N has no FPU and no `libgcc`. Use Q15/Q16 fixed-point, shifts, or guarded 32-bit division.
2. **Never touch MMIO registers outside `firmware/hal/`.** No raw register literals, `volatile` pointer casts (except `*(volatile T *)&obj`), inline asm (except `RING_PUBLISH()`), or HAL register macros in `firmware/src/` or `firmware/loader/`.
3. **Avoid constants in `0xFFC00000..0xFFCFFFFF` (chip ROM window)** and keep `.ram_text` free of `call` instructions.
4. **Keep `-Os` optimization** in `tools/build.py` (never `-O2`: breaks USB-MIDI IN on FM-1 hardware).
5. **Respect audio ISR budget:** `app_audio()` runs `256` frames @ `44.1 kHz` (`5.8 ms` hard limit, `< 2.9 ms` target). No flash, LCD, `platform_poll()`, or waiting inside it.
6. **Memory discipline:** `.data + .bss` is capped at `96 KiB`; place large buffers in `__attribute__((section(".pool")))` (`336 KiB`). Keep `const` tables in XIP Flash.
7. **Flash layout safety:** Patches occupy slots `0..3` (16/slot), chords occupy slot `4` (`CHORD_FLASH_SLOT`), snapshots occupy `blob 0`, globals occupy `settings`. Never write flash in a loop or while voices are active.

## Repo & Verification Hygiene

- Run `tools/build.py`'s `mmio_check()` (and full `./build.sh` + `sh tests/run_tests.sh` when toolchain/gcc are available) before finishing firmware changes.
- Preserve GPL-3.0 SPDX headers and upstream credits in `LICENSING.md`.
- Do not leave temporary patch scripts (`fix_*.py`, `patch_*.py`), `*.diff`, `*.orig`, `*.rej`, or `*.bak` files in the repo.
- Keep commits small, modular, and scoped to one change.
