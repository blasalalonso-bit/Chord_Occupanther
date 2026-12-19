# Hardware, Chip Rules & Memory Map (JieLi AC791N / pi32v2)

Reference for the M-VAVE FM-1 and SMK-37 hardware target running Chord Occupanther.

## 1. JieLi AC791N (`pi32v2`) Rules

| Constraint | Why It Matters | Required Practice |
| --- | --- | --- |
| No FPU / no `libgcc` | `float` and `double` fail to link | Use integer fixed-point: Q15 (`×32768`), Q12 (`×4096`), Q16 (`×65536`), 32-bit phase |
| No 64-bit division/modulo | Requires `__udivdi3` (missing); link fails | `int64_t` *multiply* is OK; use shifts (`>> 15`, `>> 16`) or 32-bit division |
| Divide-by-zero does not trap | Returns garbage silently | Always guard divisors (`if (d == 0)`) before dividing |
| ROM window `0xFFC00000..0xFFCFFFFF` | `tools/build.py` rejects any call or literal constant in this range | Watch negative shifts like `-32767 << 7` (`0xFFC00080`); clamp after or restructure |
| Keep `-Os` in `CFLAGS` | `-O2` in the unity build caused USB-MIDI IN babbling on FM-1 hardware | Leave `-Os -ffunction-sections -fno-builtin -Wall -Wno-unused-function` |
| Strict `hal/` MMIO isolation | Direct register writes break portability & fail `mmio_check()` | No raw addresses, `volatile` casts (except `*(volatile T *)&x`), inline asm, or HAL reg macros in `src/` or `loader/` |
| `.ram_text` no-call rule | Runs while XIP flash is turned off during erase/write | Functions in `.ram_text` must contain zero `call` instructions |
| Single compilation unit | `dinghy.c` `#include`s `platform.c` and modules (except `ar_envelope.c` linked separately) | Preserve include order (`APP_NAME` / `LCD_IDLE` defined before `#include "platform.c"`) |

## 2. Linker Memory Map (`firmware/app.ld`)

| Region | Origin | Capacity | V1.3 Used (Dec 8 ELF) | % Used | Contents |
| --- | --- | ---: | ---: | ---: | --- |
| `XIP` (`rx`) | `0x02000120` | `581,564 B` (`568 KiB`) | `114,060 B` | `19.6%` | Code + `const` tables/wavetables/fonts/assets |
| `RAMTEXT` (`rwx`) | `0x01C00000` | `24,576 B` (`24 KiB`) | `2,924 B` | `11.9%` | Flash driver code running while XIP is off |
| `RAM` (`rwx`) | `0x01C08000` | `98,304 B` (`96 KiB`) | `68,100 B` | `69.3%` | `.data` + `.bss` globals & statics |
| `POOL` (`rw`) | `0x01C20000` | `344,064 B` (`336 KiB`) | `163,020 B` | `47.4%` | Large zero-init buffers (`__attribute__((section(".pool")))`) |
| `STACKS` | `0x01C74100`..`0x01C7C000` | ~`31 KiB` (with guards) | — | — | User stack (`0x01C74100..0x01C7A000`), supervisor stack (`0x01C7A100..0x01C7C000`) |
| `NOINIT` (`rw`) | `0x01C7C000` | `15,696 B` | — | — | Survives resets / UBOOT entry |

### Top RAM Consumers (V1.3 Dec 8 ELF)
- `delay_line_buffer` — `132,300 B` (`0x204CC`, in `.pool`)
- `cv_px` (canvas `240×64`, `CV_MAX` in `platform.c`) — `30,720 B` (`0x7800`, in `.pool`)
- `g_patch_bank` (64 × 552 B) — `35,328 B` (in `.bss` — **V2.0 candidate for `.pool`**)
- `g_chord_bank` (16 × 380 B) — `6,080 B` (in `.bss` — **V2.0 candidate for `.pool`**)
- `abuf` (audio DMA buffer) — `4,096 B` (in `.bss`)
- `sector_load.buf` — `4,084 B` (in `.bss`)
- `g_snapshot_bank` (6 × 8 × 56 B) — `2,688 B` (in `.bss` — **V2.0 candidate for `.pool`**)
- `ua_ring` (USB Audio ring) — `2,048 B` (in `.bss`)

> **Note:** On SMK-37, `tools/build.py` overrides `app.ld` XIP `LENGTH` from `0x8DFBC` (FM-1) to `0x97400` (`fm1pkg_make.APP_SLOT`).

## 3. Flash Layout (`1 MiB`, `firmware/src/store.h`)

| Area | FM-1 Address | SMK-37 Address | Size | Current Chord Occupanther Use |
| --- | --- | --- | --- | --- |
| App XIP slot | `0x00000`–`0x8DFBB` | `0x04000`–`0x9CFFF` | `568 KiB` / `605 KiB` | Firmware image |
| OTA staging | `0xE0000`+ | `0xBB000`+ | — | Managed by `ota.c` |
| `settings` | `0xFC000` | `0x9D000` | `4 KiB` (`SECTOR_MAX = 4084 B`) | Global synth/MIDI/bend/aftertouch state |
| `blob 0` | `0xF4000` | `0x9E000` | `4 KiB` | 6×8 module snapshots (`2,688 B`) |
| `blobs 1..7` | `0xF5000`–`0xFBFFF` | `0x9F000`–`0xA5FFF` | `7 × 4 KiB` | **FREE** for V2.0 |
| `slots 0..3` | `0x97000`–`0xA6FFF` | `0xC2000`–`0xD1FFF` | `4 × 16 KiB` (`SLOT_MAX = 16372 B`) | 64 full patches (16 × 552 B = `8,832 B`/slot) |
| `slot 4` | `0xA7000`–`0xAAFFF` | `0xD2000`–`0xD5FFF` | `16 KiB` | 16 chord presets (16 × 380 B = `6,080 B`) |
| `slots 5..7` | `0xAB000`–`0xB6FFF` | `0xD6000`–`0xE1FFF` | `3 × 16 KiB` | **FREE** for V2.0 (e.g., sequences, user presets) |
| Owner tag | — | `0xAF000` | `4 KiB` | `"SMK37DATA" + DATA_FAMILY` |

**Safety guards:** `FL_RANGE_OK(off, n)` in `store.h` plus `FL_GUARD` in `hal/fm1_flash_map.h` block any write outside allowed regions. Calibration, Bluetooth pairing, stock resources, and `key_mac` on SMK-37 are strictly unreachable.

## 4. Real-Time Audio ISR Contract

- Sample rate: `FS = 44100 Hz`
- Sub-block size: `AUDIO_BLOCK_SIZE = 32` frames (modulation/control update rate)
- DMA half-buffer: `HALF_FRAMES = 256` frames = **`5.805 ms`** budget
- Practical ceiling: **`< 2.9 ms`** (USB and 10 kHz key-scan IRQs preempt audio ISR)
- Output buffer: interleaved `int32_t out[2 * n]` (`L R L R ...`), pre-zeroed; full scale is `±32767` (Q15). Post-processing in `platform.c` applies MASTER gain, clipping, USB Audio tap (`ua_ring`), and DAC output (-6 dB headroom).
- Profiling:
  ```c
  uint32_t t0 = fm1_ticks();
  /* ... DSP code ... */
  uint32_t us = (fm1_ticks() - t0) / FM1_TICKS_PER_US; /* 24 ticks/us */
  ```
- Forbidden in `app_audio()`: flash read/erase/write, LCD/SPI operations, `platform_poll()`, busy loops, non-trivial division.
