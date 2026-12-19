# FM-1 / JieLi AC791N Firmware Platform Guide

Complete engineering manual for developing **Chord Occupanther** (and custom Dinghy/Felucca firmware) on the **M-VAVE FM-1** and **M-VAVE SMK-37** (Pro / Elite / MKE-P37) hardware platforms.

---

## 1. System Architecture

The M-VAVE FM-1 runs a **JieLi AC791N** (`pi32v2`) microcontroller with no FPU, `1 MiB` SPI NOR flash (XIP execute-in-place), a `240×240` ST7789-class SPI LCD, a 27-key capacitive/switch keyboard with LEDs, 14 buttons, 7 encoders, MASTER/battery ADCs, TRS MIDI IN (UART 31250 baud), and Full-Speed USB (MIDI + Audio + OTA updater).

```mermaid
flowchart TD
    subgraph HW["Hardware (JieLi AC791N / pi32v2)"]
        I2S["I2S Audio DAC (44.1 kHz DMA)"]
        USB["USB FS (MIDI + UAC + OTA)"]
        UART["TRS MIDI IN (31250 baud)"]
        PANEL["Keys / Buttons / Encoders / LEDs"]
        LCD["ST7789 240x240 LCD (SPI1 DMA)"]
        FLASH["1 MiB SPI NOR Flash (XIP)"]
    end

    subgraph HAL["firmware/hal/ (Only layer touching registers)"]
        HAL_MODS["fm1_audio, fm1_usb, fm1_uart, fm1_input, fm1_lcd_hw, fm1_flash"]
    end

    subgraph PLAT["platform.c (Single-TU Base)"]
        ISR_AUD["Audio ISR (256 frames / 5.8 ms)"]
        ISR_2K["2 kHz Poll (USB + UART MIDI)"]
        ISR_10K["10 kHz Scan (Keys + Encoders + LEDs)"]
        STORE["store.h (settings / blobs / slots)"]
        GFX["lcd.c + gfx.c (cv_px strip canvas)"]
    end

    subgraph APP["Chord Occupanther (dinghy.c + modules)"]
        ENGINE["app_audio(): OSC + Filter + AR + LFO + FX + Mix"]
        MAIN["app_main(): platform_poll(), MIDI, UI, Save"]
    end

    HW <--> HAL <--> PLAT <--> APP
```

### Single Compilation Unit Model
`firmware/src/dinghy.c` defines `LCD_IDLE` and `APP_NAME`, then `#include "platform.c"` and almost all synth/UI modules directly into one translation unit (compiled with `-Os`). `firmware/src/ar_envelope.c` is compiled separately and linked with `crt0.o`, `fm1_vec.o`, and `fm1_isr.o`.

---

## 2. Hard Chip Rules & Automated Guardrails

The AC791N has no FPU and no `libgcc`. Violating these rules causes link errors, silent math bugs, or bricked updates:

1. **Integers only:** Never use `float`, `double`, or 64-bit `/` or `%` (`__udivdi3` does not exist). `int64_t` multiplication followed by bit-shift (`>> 15`, `>> 16`) is fast and supported.
2. **Guard every divisor:** Hardware divide-by-zero does not trap — it silently returns wrong values.
3. **Avoid ROM address literals (`0xFFC00000..0xFFCFFFFF`):** Even constant-folded negative shifts such as `-32767 << 7` (`0xFFC00080`) trigger a build failure.
4. **Always build with `-Os`:** `-O2` in the unity build caused USB-MIDI IN babbling on real FM-1 hardware.
5. **HAL isolation:** All hardware registers, `volatile` pointer casts (other than `*(volatile T *)&x`), and inline assembly (other than `RING_PUBLISH()`) live strictly in `firmware/hal/`. Enforced by `mmio_check()` in `tools/build.py`.
6. **`.ram_text` independence:** Flash-driver routines run while XIP flash is disabled and must contain zero `call` instructions.

---

## 3. Memory & Flash Budgets

### RAM & XIP (`firmware/app.ld`)

| Region | Address | Limit | V1.3 Used (Dec 8 ELF) | Usage Notes |
| --- | --- | ---: | ---: | --- |
| `XIP` | `0x02000120` | `568 KiB` (FM-1) / `605 KiB` (SMK-37) | `114,060 B` (`19.6%`) | Code + `const` wavetables, fonts, UI assets |
| `RAMTEXT` | `0x01C00000` | `24 KiB` | `2,924 B` (`11.9%`) | Flash-busy code |
| `RAM` (`.data`+`.bss`) | `0x01C08000` | `96 KiB` | `68,100 B` (`69.3%`) | Tightest region — move bulk banks to `.pool` in V2.0 |
| `POOL` (`.pool`) | `0x01C20000` | `336 KiB` | `163,020 B` (`47.4%`) | `delay_line_buffer` (`132 KB`) + `cv_px` (`30 KB`) |
| `STACKS` | `0x01C74100` | `24 KiB` user + `~8 KiB` sup | — | Never put large arrays on the stack (`static` instead) |
| `NOINIT` | `0x01C7C000` | `15,696 B` | — | Preserved across resets for boot guard |

### Flash Storage Layout (`firmware/src/store.h`)

| Area | FM-1 Address | SMK-37 Address | Capacity | Chord Occupanther Allocation |
| --- | --- | --- | --- | --- |
| `settings` | `0xFC000` | `0x9D000` | `SECTOR_MAX` = `4,084 B` | Global settings (auto-saved when silent + 2 s idle) |
| `blob 0` | `0xF4000` | `0x9E000` | `SECTOR_MAX` = `4,084 B` | 6×8 module snapshots (`2,688 B`) |
| `blobs 1..7` | `0xF5000`–`0xFBFFF` | `0x9F000`–`0xA5FFF` | `7 × 4 KiB` | Free for V2.0 |
| `slots 0..3` | `0x97000`–`0xA6FFF` | `0xC2000`–`0xD1FFF` | `4 × SLOT_MAX` (`16,372 B`) | 64 full patches (16 × `552 B` = `8,832 B`/slot) |
| `slot 4` | `0xA7000`–`0xAAFFF` | `0xD2000`–`0xD5FFF` | `SLOT_MAX` = `16,372 B` | 16 chord banks (16 × `380 B` = `6,080 B`) |
| `slots 5..7` | `0xAB000`–`0xB6FFF` | `0xD6000`–`0xE1FFF` | `3 × 16 KiB` | Free for V2.0 (e.g., sequences, expansions) |

> **Important API quirk:** `settings_load()` and `blob_load()` preserve the caller buffer on error (`-1`). **`slot_load()` reads directly into the caller buffer**, so on failure it holds garbage and must be cleared immediately.

---

## 4. Fixed-Point DSP & Real-Time Audio ISR

### Conventions
- **Sample rate:** `44,100 Hz` (`FS`)
- **Q15 signals/modulation:** `int16_t`, range `-32768..+32767` (`32767 ≈ +1.0`)
- **Q12 gains:** `4096 = 1.0`
- **Q16 envelopes & pitch ratios:** `65536 = 1.0` (AR envelope uses `0x7FFF0000` max, outputs `level_q16 >> 16`)
- **32-bit phase accumulators:** `phase += phase_inc`, where `phase_inc = freq * 2^32 / 44100`. One octave table (`INC_C9[12]`) covers MIDI 0..131 via right-shift.

### Audio ISR vs Main Loop
- `app_audio(int32_t *out, uint32_t n)` is called with `n = 256` frames (`5.805 ms` deadline).
- Keep execution under **`2.9 ms`** to leave headroom for USB and key-scan interrupts.
- Evaluate slow control math (LFOs, macro engine, glide, filter coefficients, envelope updates) once per `32`-frame block.
- Share data between main loop and ISR via single-writer `volatile` fields. Write parameter values (e.g. `pending_inc`) *before* flags/gates (`pending_gate`, `chord_generation`).

---

## 5. ST7789 240×240 Graphics & Canvas DMA

- Pixels are big-endian RGB565 (`swap16(RGB(r, g, b))`).
- Off-screen strip canvas `cv_px[CV_MAX]` lives in `.pool` (`platform.c` defines `CV_MAX = 240u * 64u`, so `30,720 B` = `0x7800`). Raising `CV_MAX` before `#include "platform.c"` draws taller flicker-free strips at the cost of `.pool` RAM (`2 B` per pixel).
- `lcd_sync()` automatically calls `LCD_IDLE()` (`app_idle()`) while SPI DMA transmits a strip (~3 ms), letting MIDI keep running smoothly during screen redraws. Always guard `app_idle()` with a flag (`idle_ok`).
- **Dirty-hash redraws:** Only redraw regions whose state hash changed; a full 240×240 push is `115 KB` over SPI.

---

## 6. Chord Occupanther Source Map

| File | Responsibility |
| --- | --- |
| `firmware/src/dinghy.c` | App entry (`app_audio`, `app_main`), voice state, MIDI routing, UI pages, macro/snapshot hooks |
| `firmware/src/va_osc.c` / `.h` / `va_osc_tables.h` | 512-entry morphing VA oscillator, sub-osc, PWM, analog drift |
| `firmware/src/juno_filter.h`, `voice_filter.h` | 4-pole TPT/ZDF low-pass + 4-mode HPF + 1-pole LP + DC blocker |
| `firmware/src/ar_envelope.c` / `.h`, `attack_table.h` | Q16 attack/release envelope engine (compiled separately) |
| `firmware/src/glide.h` | Block-rate per-voice portamento engine |
| `firmware/src/voice_lfo.c` / `.h` | 8-LFO dual per-voice modulation system |
| `firmware/src/macro_engine.h` | 2×12 macro modulation matrix (69 destinations) |
| `firmware/src/stereo_fx.h`, `voice_mixer.h` | Stereo delay with tape flutter + per-voice mixer & soft-clipper |
| `firmware/src/chord_mapper.h`, `chord_recognizer.h` | 25-trigger 4-voice chord mapper & pitch-class chord recognizer |
| `firmware/src/arpeggiator.h`, `arp_ui.c` | Clock-synced arpeggiator & UI |
| `firmware/src/sequencer.h`, `seq_ui.c` | 64-step single-track sequencer & UI |
| `firmware/src/preset_manager.c` / `.h` | 64 patches (slots 0..3), 16 chords (slot 4), 6×8 snapshots (blob 0), UI |
| `firmware/src/sysex.c` / `.h` | 7-bit packed Patch/Chord SysEx dump & import |
| `firmware/src/ui_registry.c`, `ui_knob_grid.c` | UI parameter grid & registry helpers |
| `firmware/src/platform.c` | Upstream Dinghy/Felucca boot, USB, MIDI, audio ISR, storage wiring |

---

## 7. Build, Host Test, Flash & Recovery

See [build_test_debug.md](../.agents/skills/fm1-ac79-firmware/references/build_test_debug.md) and [README.md](../README.md) for exact commands, SDK SHA-256 verification, crash PC disassembly lookup, `OCT-` USB rescue, and `FM-1-transporter` recovery.
