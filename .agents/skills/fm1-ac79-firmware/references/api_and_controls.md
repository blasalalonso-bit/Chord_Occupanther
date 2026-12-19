# Platform API, Controls, Display, MIDI & Storage

Quick reference for the Dinghy/Felucca APIs exposed by `firmware/src/platform.c` and board layers.

## 1. Platform Contract & Timing

```c
#define LCD_IDLE app_idle
#define APP_NAME "Chord Occupanther"
#include "platform.c"

static void app_audio(int32_t *out, uint32_t n); /* ISR: add stereo Q15 frames */
static void app_main(void);                      /* Main loop: call platform_poll() every few ms */
```

- `platform_poll()`: feeds the 8 s watchdog, runs USB (MIDI, OTA, updater entry), reads MASTER knob ADC.
- `fm1_ms`: `volatile uint32_t` ms counter (10 kHz timer).
- `fm1_ticks()`: 24 MHz free-running counter (`FM1_TICKS_PER_US = 24`); subtract for wrap-safe deltas.
- `fm1_micros()`, `fm1_delay_ms(ms)`, `fm1_delay_us(us)` (busy waits; keep short).

## 2. Controls — FM-1 vs SMK-37

| Concept | FM-1 (`BOARD_SMK37 == 0`) | SMK-37 (`BOARD_SMK37 == 1`) |
| --- | --- | --- |
| Keys | `fm1_in.notes` (27 keys: bit 0 = F3 .. bit 26 = G5) | Middle 27 in `fm1_in.notes`; all 37 in `fm1_in.keys` |
| Velocity | None (fixed/MIDI) | `fm1_in.key_vel[SMK_KEY_F3 + k]` (1..127) |
| Outer keys | — | `smk_extkey_take()` (`key << 8 \| vel`, `-1` = none) |
| Pads | — | 16 pads (`smk_pad_events = 1` → `smk_pad_take()`, `pad_press[p]`, `padled_set/flush`) |
| Faders / Wheels | — | `fm1_in.fader[0..3]` (0..127), `fm1_in.wheel[0..1]` (0..1023), `smk_pw_bend()` |
| Key LEDs | `fm1_led_key(id, on)`, `fm1_led_key_glow(id, on)` | Buttons only (`KEY_LED` is no-op) |
| MASTER / Batt ADC | `fm1_adc_read(FM1_ADC_MASTER / FM1_ADC_BATT)` | K1 controls volume |

### Button & Encoder IDs
- **FM-1 Buttons (0..13):** `BTN_OCT_DOWN=0`, `BTN_OCT_UP=1`, `BTN_FX=2`, `BTN_SEL=3`, `BTN_ENV=4`, `BTN_LFO=5`, `BTN_EDIT=6`, `BTN_GLO=7`, `BTN_HOME=8`, `BTN_SAVE=9`, `BTN_ARP=10`, `BTN_SEQ=11`, `BTN_PLAY=12`, `BTN_REC=13`.
- **FM-1 Encoders (0..6):** `ENC_SELECT=0`, `ENC_ALGORITHM=1`, `ENC_KNOB1=2`, `ENC_KNOB2=3`, `ENC_KNOB3=4`, `ENC_KNOB4=5`, `ENC_PRESETS=6`.
- **SMK-37 Buttons (0..17):** `BTN_KNOB_BANK=0`, `BTN_FADER_BANK=1`, `BTN_LEFT=2`, `BTN_RIGHT=3`, `BTN_OCT_DOWN=4`, `BTN_OCT_UP=5`, `BTN_ARP=6`, `BTN_LFO=7`, `BTN_SEL=8`, `BTN_ENV=9`, `BTN_GLO=10`, `BTN_SAVE=11`, `BTN_HOME=12`, `BTN_EDIT=13`, `BTN_FX=14`, `BTN_SEQ=15`, `BTN_PLAY=16`, `BTN_REC=17`.
- **SMK-37 Encoders (0..7):** `ENC_MASTER=0`, `ENC_SELECT=1`, `ENC_ALGORITHM=2`, `ENC_PRESETS=3`, `ENC_KNOB1=4`, `ENC_KNOB2=5`, `ENC_KNOB3=6`, `ENC_KNOB4=7`.
- Edge reading: `uint32_t pressed = fm1_input_edges(&released);`, `fm1_enc_take(ENC_...)`, `fm1_input_note_edges()`.

## 3. Display (ST7789 240×240 RGB565 Big-Endian over SPI1 DMA)

- Color macro: `RGB(r, g, b)` (0..255 each). Canvas pixels in `cv_px[]` are byte-swapped via `swap16()`.
- Direct screen draw: `lcd_fill(x, y, w, h, colour)`, `draw_text_box(x, y, w, font, s, colour, align)`.
- Off-screen strip canvas (`CV_MAX = 240 * 64` in `platform.c`, allocated in `.pool`):
  - `cv_begin(w, h, bg)` (calls `lcd_sync()` automatically before reusing `cv_px`)
  - `cv_pset(x, y, c)`, `cv_rect(x, y, w, h, c)`, `cv_line(x0, y0, x1, y1, c)`, `cv_text(x, y, &FONT_S, s, c)`
  - `cv_blit(x, y)` or `cv_blit_from(x, y, r0)`
- Fonts (`firmware/gen/felucca_font.h`): `FONT_S` (16 px, ASCII 32..126), `FONT_L` (32 px, ASCII 32..95 uppercase/digits/symbols).
- **`LCD_IDLE` re-entrancy:** `lcd_sync()` invokes `LCD_IDLE()` repeatedly while DMA finishes (~3 ms per `240×64` strip). Guard with a boolean flag (`if (idle_ok) midi_in();`) so platform crash/update screens never re-enter app code.

## 4. MIDI & SysEx

- `midi_get(&status, &d1, &d2)`: returns `1` (USB-MIDI), `2` (TRS UART MIDI IN, FM-1 only @ 31250 baud), or `0` (empty). Call in loop until `0`.
- `midi_send(status, d1, d2)`: sends over USB-MIDI out (main loop only). Backpressure: respect `(mo_w - mo_r < MQ - 8u)` when streaming bulk SysEx.
- Real-time messages delivered: `0xF8` (24 PPQN clock), `0xFA` (Start), `0xFB` (Continue), `0xFC` (Stop).
- Custom SysEx (`firmware/src/sysex.c`): 7-bit packed frames `F0 7D 43 4F <type> ... F7` (`0x10` = Patch, `0x11` = Chord). OTA updater SysEx is intercepted by `ota.c`.
- USB Audio Class (`FELUCCA_UAC = 1`): 16-bit stereo input to host @ 44.1 / 48 kHz via `ua_ring`.

## 5. Storage API (`store.h` + `platform.c`)

```c
static int settings_load(void *p, uint32_t n);
static int settings_save(const void *p, uint32_t n);
static int blob_load(uint32_t i, void *p, uint32_t n);   /* i = 0..7, max SECTOR_MAX = 4084 B */
static int blob_save(uint32_t i, const void *p, uint32_t n);
static int slot_load(uint32_t i, void *p, uint32_t n);   /* i = 0..7, max SLOT_MAX = 16372 B */
static int slot_save(uint32_t i, const void *p, uint32_t n);
```

- `settings_load` / `blob_load` leave `*p` untouched on failure.
- **`slot_load` reads straight into `p`** — on `-1`, `p` contains garbage and must be cleared/re-initialized.
- Always defer saves until all voices are silent (`quiet()`) and `>= 2000 ms` since last change (`t_change`).
- Always give a distinct fork its own `STORE_MAGIC` (`store.h`), `DATA_FAMILY` (`tools/build.py`), and `BOARD_PREFIX`/`PRODUCT` (`FM-1_9NN`).
