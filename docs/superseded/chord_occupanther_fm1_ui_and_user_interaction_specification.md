# Chord_Occupanther (mwave FM-1) — UI & User Interaction Specification

**Target Architecture:** mwave FM-1 (JieLi AC791N / Dinghy & Felucca firmware framework)  
**Document Purpose:** Definitive technical reference for AI coding agents implementing the UI rendering engine, state machines, and hardware control mappings.

---

## 1. Platform & Rendering Constraints (Dinghy / AC791N Rules)

Before implementing any UI logic, the coding agent must adhere strictly to the underlying hardware and firmware platform rules:
* **Integer-Only Math (No FPU):** `float` and `double` are strictly forbidden (compilation/linking will fail). All rotary dial angles, parameter scaling, and UI animations must use integer math or fixed-point arithmetic (e.g., Q15/Q12). Precompute lookup tables (LUTs) for trigonometric dial pointer coordinates if needed.
* **Dirty-Rectangle / Partial Rendering:** Full-screen SPI transfers take ~115 KB and stall CPU/audio margins. Only redraw screen regions/widgets whose state or values have changed (`dirty` flags).
* **Main Loop Execution:** All LCD drawing must execute in the main loop alongside `platform_poll()`, never inside the `app_audio()` interrupt.
* **Flash Safety:** Saving presets erases/writes flash and halts execution for tens of milliseconds. Mute audio / wait for silence before committing preset writes in the `SAVE` menu.
* **Fonts & Primitives:** Use the stock bitmap fonts and drawing primitives provided by the Dinghy HAL/UI layer.

---

## 2. Color Palette & Visual States

All RGB values below must be converted to the display's native **RGB565** format at compile time.

### 2.1 Base Palette
* **Background (`COLOR_BG`):** Black — `R0, G0, B0` (`0x0000`)
* **Static Text / Labels / Inactive Grid (`COLOR_STATIC`):** White — `R255, G255, B255` (`0xFFFF`)
* **Global Headers & Modifiable Values (`COLOR_CYAN`):** Cyan — `R0, G255, B255` (`0x07FF`)

### 2.2 Voice Colors (`VOICE_COLOR[4]`)
Used for per-voice rotary knobs, voice page headers, active modulation matrix cells, and chord mapper key highlights:
* **Voice 1:** Red/Coral — `R255, G75, B75`
* **Voice 2:** Amber/Yellow — `R255, G200, B75`
* **Voice 3:** Blue/Indigo — `R75, G75, B255`
* **Voice 4:** Purple/Magenta — `R200, G75, B255`

### 2.3 Selection & Blinking State
* **Blinking State:** Any currently selected modifiable parameter enters a **blinking state** using the standard Dinghy UI blink timer implementation.
* **Visual Behavior:** When blinking, the parameter's value text (or active matrix cell/label) alternates between its active color (`COLOR_CYAN` or `VOICE_COLOR[n]`) and `COLOR_BG` (or inverted/dimmed state per Dinghy standard).

---

## 3. Page Architecture Types

Every screen in the firmware belongs to one of four layout archetypes:

1. **`Global` Type:**
   * Header rendered in `COLOR_CYAN` (top-left).
   * Parameter labels rendered in `COLOR_STATIC` (White).
   * Parameter values rendered in `COLOR_CYAN` (blinks when selected).
2. **`All` Type (4-Voice Knob Grid):**
   * Header rendered in `COLOR_CYAN` (top-left).
   * Displays up to 3 parameter rows. Each row has a White label on the left (e.g., `Lvl`, `Pan`, `Att`) followed horizontally by 4 circular virtual knobs colored with `VOICE_COLOR[0..3]`.
   * **Virtual Knob Geometry:**
     * Total sweep angle: **300°** divided into **48 discrete steps** (~6.25°–7° per step using integer LUT).
     * Minimum value (`0`) pointer angle: **240°** (bottom-left, ~7 o'clock).
     * Maximum value (`47` or `48`) pointer angle: **300°** (bottom-right, ~5 o'clock, wrapping clockwise through 12 o'clock / 0°).
     * Knobs feature a 1px White circular outline, solid voice-color fill, and a White indicator line from center to edge.
     * Directly beneath each knob, a small White text string displays the instantaneous numeric or discrete text value (e.g., `00`, `on`, `off`).
     * The currently active parameter row is indicated by blinking the row's label and/or values.
3. **`Voice` Type:**
   * Header, active matrix cell, and bottom parameter readout are all rendered in the active voice's `VOICE_COLOR[n]`.
4. **`Custom` Type:**
   * Bespoke layout specific to the module (`CHORD MAPPER` and `SAVE`).

---

## 4. Hardware Controls & Interaction Matrix

### 4.1 Hardware Buttons
* **Short Press Behavior:** Calls the assigned menu. Repeated short presses of the *same* active menu button cycle through that menu's sub-pages (if multiple pages exist).
* **Long Press Behavior:** Resets all parameters on the current page to their default/initial state, *except where explicitly overridden* (e.g., `BTN_FX` long press toggles FX motor bypass).

| Button | Primary Function | Multi-Page Cycle / Notes |
| :--- | :--- | :--- |
| `BTN_HOME` | Calls **HOME** menu | Toggles Page 1 (`CHORD MAPPER`) ↔ Page 2 (`SETTINGS`) |
| `BTN_SEL` | Calls **OSCILLATOR** menu | Single page (`OSC`) |
| `BTN_ENV` | Calls **ENVELOPES** menu | Single page (`ENV`) |
| `BTN_LFO` | Calls **LFO** menu | Single page (`LFO`) |
| `BTN_EDIT` | Calls **EDIT** menu | Toggles Page 1 (`VOICE`) ↔ Page 2 (`FILTER`) |
| `BTN_FX` | Calls **FX** menu | Toggles Page 1 (`DELAY`) ↔ Page 2 (`FX SEND`). **Long press:** Bypass FX motor |
| `BTN_GLO` | Calls **GLOBAL (MOD MATRIX)** menu | Cycles Voice 1 → Voice 2 → Voice 3 → Voice 4 (`VOICE 1..4 - MOD`) |
| `BTN_SAVE` | Calls **SAVE / PRESET** menu | Single page (`PRESETS / SAVE`) |
| `BTN_ARP` | Calls **ARPEGGIATOR** menu | Single page (`ARPEGGIATOR`). **Long press:** Reset ARP parameters |
| `BTN_SEQ` | Calls **SEQUENCER** menu | Reserved / To be expanded |
| `BTN_PLAY/STOP` | Transport Play/Stop | Context-dependent (Sequencer/Arp) |
| `BTN_RECORD` | Transport Record | Context-dependent (Sequencer) |
| `BTN_OCT-` / `BTN_OCT+` | Octave Shift / Alt Selection | Alternate parameter selection method when held/combined |

### 4.2 Rotary Encoders
All hardware encoders output **48 detent steps per full revolution**. Continuous parameters are scaled to 48 steps (`0..47` or `-24..+24`) for responsive, single-turn control without velocity-acceleration overhead. Discrete toggles (e.g., `on/off`, waveform selection) advance by **1 step per encoder detent**.

| Encoder | `Global` Pages | `All` Pages (4-Voice) | `Voice` Pages (Mod Matrix) | `HOME` (Chord Mapper) |
| :--- | :--- | :--- | :--- | :--- |
| **`ENC_select`** | Cycles active parameter (wraps around) | Cycles active parameter row (wraps around) | Moves cursor horizontally across row (cols 1–9), then wraps down to next row (rows 1–6) | *Unused* |
| **`ENC_algorithm`** | Adjusts selected parameter value | *Unused* | Adjusts modulation depth (`%`) of selected matrix cell | *Unused* |
| **`ENC_Knob1`** | *Unused* | Adjusts Voice 1 parameter | Jumps directly to Voice 1 Mod page | Adjusts Voice 1 chromatic note |
| **`ENC_Knob2`** | *Unused* | Adjusts Voice 2 parameter | Jumps directly to Voice 2 Mod page | Adjusts Voice 2 chromatic note |
| **`ENC_Knob3`** | *Unused* | Adjusts Voice 3 parameter | Jumps directly to Voice 3 Mod page | Adjusts Voice 3 chromatic note |
| **`ENC_Knob4`** | *Unused* | Adjusts Voice 4 parameter | Jumps directly to Voice 4 Mod page | Adjusts Voice 4 chromatic note |
| **`ENC_preset`** | Jumps to `SAVE` menu | Adjust all Voices at the same time | Jumps to `SAVE` menu | Jumps to `SAVE` menu |

---

## 5. Menu & Page Specifications

### 5.1 FX Menu (`BTN_FX`)
* **Page 1 — Type: `Global`**
  * **Header:** `DELAY` (`COLOR_CYAN`)
  * **Parameter 1:** `Time:` | Range: `0` – `750` | Suffix: `ms` (Format: `000` or `000ms`)
  * **Parameter 2:** `Feedback:` | Range: `0` – `99` | Suffix: `%` (Format: `00%`)
  * *Note:* Long-pressing `BTN_FX` toggles global FX bypass rather than resetting values.
* **Page 2 — Type: `All`**
  * **Header:** `FX SEND` (`COLOR_CYAN`)
  * **Row 1 (`Lvl`):** Per-voice FX send level | Range: `0` – `48`
  * **Row 2 (`Pan`):** Per-voice FX send pan | Range: `0` – `48` (24 = center)

### 5.2 OSCILLATOR Menu (`BTN_SEL`)
* **Page 1 — Type: `All`**
  * **Header:** `OSC` (`COLOR_CYAN`)
  * **Row 1 (`Wav`):** Oscillator waveform | Discrete states (1 step/detent): `Sn` (Sine), `Tri` (Triangle), `Saw` (Sawtooth), `Sqr` (Square)
  * **Row 2 (`S/Pw`):** Sub-oscillator level / Pulse Width | Range: `0` – `48`
  * **Row 3 (`Drf`):** Analog pitch drift amount | Range: `0` – `48`

### 5.3 ENVELOPES Menu (`BTN_ENV`)
* **Page 1 — Type: `All`**
  * **Header:** `ENV` (`COLOR_CYAN`)
  * **Row 1 (`Att`):** Attack time | Range: `0` – `48`
  * **Row 2 (`Rel`):** Release time | Range: `0` – `48`
  * **Row 3 (`Gld`):** Per-voice glide / portamento toggle | Discrete states: `off`, `on`

### 5.4 LFO Menu (`BTN_LFO`)
* **refer to direct promt indicated guidelines"

### 5.5 EDIT Menu (`BTN_EDIT`)
* **Page 1 — Type: `All`**
  * **Header:** `VOICE` (`COLOR_CYAN`)
  * **Row 1 (`Lvl`):** Voice output level | Range: `0` – `48`
  * **Row 2 (`Pan`):** Voice stereo pan | Range: `0` – `48` (24 = center)
* **Page 2 — Type: `All`**
  * **Header:** `FILTER` (`COLOR_CYAN`)
  * **Row 1 (`Frq`):** Filter cutoff frequency | Discrete steps: `80`, `160`, `320`, `640`, `1.2`, `2.5`, `5.1` (Hz / kHz)
  * **Row 2 (`Tlt`):** Filter tilt / resonance character | Range: `0` – `48`
  * **Row 3 (`Fmod`):** Modulation depth | Range: `0` – `100%`

### 5.6 GLOBAL / MODULATION MATRIX Menu (`BTN_GLO`)
* **Pages 1 to 4 — Type: `Voice`**
  * **Headers:** `VOICE 1 - MOD` (Page 1), `VOICE 2 - MOD` (Page 2), `VOICE 3 - MOD` (Page 3), `VOICE 4 - MOD` (Page 4) — rendered in `VOICE_COLOR[0..3]`.
  * **Grid Layout:** 6 rows (Modulation Sources on Y-axis, white labels) × 9 columns (Modulation Destinations on X-axis, vertical rotated white labels).
  * **Matrix Cells:**
    * Unselected / inactive cells: small solid White squares (`COLOR_STATIC`).
    * Active / cursor-selected cell: filled with the current voice's `VOICE_COLOR[n]` (and blinks per standard blink state).
    * Non-zero routed cells (unselected): can optionally be outlined or tinted in `VOICE_COLOR[n]` to distinguish active routings from empty (`00%`) slots.
  * **Navigation (`ENC_select`):** Advances linearly left-to-right across columns `0..8`. Reaching column `8` wraps to column `0` of row `r + 1` (wrapping from `[5][8]` back to `[0][0]`).
  * **Bottom Readout:** Displays the currently selected routing pair and depth in `VOICE_COLOR[n]` (e.g., `LFO -> PITCH : 00 %`), adjusted via `ENC_algorithm` (`-99%` to `+99%` or `00%` to `99%`).

### 5.7 HOME Menu (`BTN_HOME`)
* **Page 1 — Type: `Custom`**
  * **Header:** `CHORD MAPPER` (`COLOR_CYAN`)
  * **Top Status Row (White):**
    * Left: Incoming MIDI root note detected (e.g., `C`).
    * Right: Recognized chord name (e.g., `Cmaj7`).
  * **Voice Note Labels:** Above the keyboard graphic, displays the assigned chromatic note + octave for each voice in its corresponding `VOICE_COLOR[0..3]` (e.g., `D4` in Red, `E4` in Yellow, `G4` in Blue, `C5` in Purple).
  * **Keyboard Graphic:** 2-octave piano keybed rendered at the lower half. Inactive natural keys are light grey/white, black keys are black, and keys triggered by Voices 1–4 are filled with `VOICE_COLOR[0..3]`.
  * **Bottom Footer:** Current active patch name centered in White (e.g., `INIT PATCH`).
* **Page 2 — Type: `Global`**
  * **Header:** `SETTINGS` (`COLOR_CYAN`)
  * **Parameter 1 (`Midi Ch`):** MIDI Receive Channel | Range: `all`, `1` – `16`
  * **Parameter 2 (`Master tune`):** Reference A4 tuning | Range: `415.3` – `466.2` (stored as integer tenths `4153..4662`) | Suffix: `Hz`
  * **Parameter 3 (`Tempo Sync`):** External MIDI clock sync | Discrete states: `yes`, `no`
  * **Static Footer:** Displays firmware version string (e.g., `FW v0.1`) in `COLOR_STATIC`.

### 5.8 SAVE / PRESET Menu (`BTN_SAVE` or `ENC_preset`)
* **Page 1 — Type: `Custom` (Preliminary Specification)**
  * **Header:** `PRESETS` (`COLOR_CYAN`)
  * **Parameter 1 (`Slot`):** Preset slot index | Range: `01` – `32` (selected/changed via `ENC_select` or `ENC_algorithm`)
  * **Parameter 2 (`Name`):** 8-character ASCII patch name (editable character-by-character when selected)
  * **Parameter 3 (`Action`):** Discrete action selector: `LOAD` / `SAVE` / `INIT`
  * **Execution:** Pressing `BTN_RECORD`` confirmation executes the selected action. When `SAVE` is triggered, the audio engine must briefly mute/quiesce before writing to flash storage via Dinghy's `store.h` API (`STORE_MAGIC`).

### 5.9 ARPEGGIATOR Menu (`BTN_ARP`)
* **Page 1 — Type: `Global`**
  * **Header:** `ARPEGGIATOR` (`COLOR_CYAN`)
  * **Parameter 1 (`Mode:`):** Arpeggiation playback mode | Discrete states: `UP`, `DOWN`, `UP/DOWN`, `RANDOM`, `STRUM`, `OFF`
  * **Parameter 2 (`Rate:`):** Arpeggiator clock division rate | Discrete states: `1/4`, `1/4D`, `1/4T`, `1/8`, `1/8D`, `1/8T`, `1/16`, `1/16D`, `1/16T`, `1/32`, `1/32D`, `1/32T`
  * **Parameter 3 (`Tempo:`):** Internal tempo BPM | Range: `30` – `300` | Suffix: `BPM` (Format: `000 BPM`)
  * **Parameter 4 (`Swing:`):** Swing percentage | Range: `50` – `75` | Suffix: `%` (Format: `00%`)
  * *Note:* Long-pressing `BTN_ARP` (≥ 600 ms) resets all ARP parameters on this page to their defaults (`UP`, `1/16`, `120 BPM`, `50%`). Transport start/stop is controlled by `BTN_PLAY`.
