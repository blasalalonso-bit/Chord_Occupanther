# mWave FM1 Synth - Architectural Block Diagram & Signal Flow

This document details the signal routing, voice architecture, pin/channel mappings, and mixing logic for the **mWave FM1 Synthesizer** based on the updated hardware/firmware schematic (`Drawing1-Layout2.pdf`). It is aligned with `especificaciones_tecnicas_chord_occupanther.md`.

> **Fixed-point note:** Target hardware is the Jieli AC79 (no FPU, 44.1 Khz sample rate, ~128-sample / ~4 ms block). All audio buffers and DSP arithmetic use **Q15 fixed-point** (`q15_t` / `int16_t`), not floating point.

---

## 1. Top-Level Signal Flow Diagram

```
[ MIDI IN (Force Single Note) ]
               |
               v
        [ MIDI PARSER ]
   Note On/Off, CC, Channel Pressure,
   Pitch Bend (Tilt), Program Change
               |
               v
   [ ARPEGGIATOR / SEQUENCER ]  <-- Internal / MIDI Clock
               |
               v
       [ CHORD MAPPER ]  <-- [ MODULATION MATRIX ]
        |   |   |   |
  +-----+---+---+-----+  (Pitches: Voice 1, 2, 3, 4)
  |         |         |         |
  v         v         v         v
[VOICE 1] [VOICE 2] [VOICE 3] [VOICE 4]
   / \       / \       / \       / \
 Direct FX Direct FX Direct FX Direct FX
  \   /     \   /     \   /     \   /
   \ /       \ /       \ /       \ /
    v         v         v         v
 (PAN 1-4 L/R)       (FX PAN 1-4 L/R)
    |                   |
    |                   v
    |            [ FX MOTOR ]
    |        (8 Q15 Inputs)
    |      Reverb + Delay 750 ms
    |             /          \
    |          FX OUT 1    FX OUT 2
    |             |          |
    +-------------+----------+
                  v
           [ AUDIO MIXER ]
           (10 Q15 Inputs)
                  |
            +-----+-----+
            |           |
        MAIN OUT 1  MAIN OUT 2
         (Left)      (Right)
```

### Global Modules (not per voice)

* **LFO with Macro Phase Spread**: Global LFO distributed across the 4 voices with per-voice phase offsets to generate spatial movement and avoid simultaneous volume peaks. Modes: **Unison, Quad, Pairs, Cascade**. LFO output feeds the Modulation Matrix.
* **Modulation Matrix**: Fixed slots per preset interconnecting sources → destinations:
  * **Sources**: AR Envelope, LFO, Velocity, Channel Pressure, Tilt, Expression
  * **Destinations**: Voice parameters (morph/PWM, sub/detune), Tilt EQ pivot, VCA, Pan, FX Send levels, LFO rate/depth

---

## 2. MIDI Message Handling

| MIDI Message | Implementation |
| :--- | :--- |
| **Note On / Off (`0x9n` / `0x8n`)** | Trigger notes/polyphony. Strict single-note-per-message FIFO / last-note priority with debounce filtering. |
| **Channel Pressure (`0xD0`)** | Global pressure / aftertouch (Modulation Matrix source). |
| **Pitch Bend (`0xE0`)** | Derived from the pedal's Tilt movement (Modulation Matrix source). |
| **Control Change (`0xB0`)** | Free mapping for pressure, tilt, and external expression pedal (Modulation Matrix sources). |
| **Program Change (`0xC0`)** | Preset / algorithm switching. |

---

## 3. Note & Voice Mapping Architecture

* **Input**: Single-note MIDI input (`MIDI IN (force single note)`).
* **Chord Mapper**: Fixed lookup tables triggered by input notes (**C3 to C5**), firing all 4 voices in **latch mode** or via **micro-crossfades (20–50 ms)** to avoid clicks:
  * `VOICE 1 (pitch)` → **OSC 1**
  * `VOICE 2 (pitch)` → **OSC 2**
  * `VOICE 3 (pitch)` → **OSC 3**
  * `VOICE 4 (pitch)` → **OSC 4**
* **Arpeggiator / Sequencer**: Rhythmic playback modules synchronized to the internal clock or external **MIDI Clock**, with trigger modes **Up, Down, Up&Down, Order, Random**, plus one monophonic step-sequence track.

---

## 4. Voice Channels (Voices 1–4)

Each voice channel follows an identical processing sequence, terminating in a split dual-stereo path (Direct Audio Path + FX Send Path):

$$\text{OSC } n \longrightarrow \text{Tilt EQ } n \longrightarrow \text{VCA } n \text{ (AR Env)} \longrightarrow \begin{cases} \text{LEVEL } n \longrightarrow \text{PAN } n \longrightarrow \text{Direct Stereo Out (L/R)} \\ \text{FX LEVEL } n \longrightarrow \text{FX PAN } n \longrightarrow \text{FX Send Stereo Out (L/R)} \end{cases}$$

### Processing Stages Per Voice ($n = 1, 2, 3, 4$):

1. **OSC $n$**: Virtual Analog oscillator core (Saw, Square, Triangle, Sine) driven by `VOICE n (pitch)`.
   * **Param 1 (Morph / PWM)**: Pulse width on the square wave, or continuous interpolation from triangle to saw.
   * **Param 2 (Sub / Detune)**: Sub-octave addition or internally detuned second oscillator.
   * **Anti-aliasing**: PolyBLEP or pre-smoothed wavetables at 44.1 kHz.
2. **Tilt EQ $n$**: 12 dB/oct second-order tilt EQ — symmetrical high-shelf and low-shelf sharing pivot frequency $f_c$ ("darken/brighten" spectral balance).
3. **VCA $n$**: Main voice amplitude controller with independent **Attack/Release envelope** per voice. Gain computed via precomputed logarithmic/exponential tables (Q15).
4. **Output Splitter**:
   * **Direct Audio Path**:
     * **LEVEL $n$**: Controls direct voice gain.
     * **PAN $n$**: Pans the direct signal into stereo left ($L$) and right ($R$).
   * **FX Send Path**:
     * **FX LEVEL $n$**: Independent FX send level control.
     * **FX PAN $n$**: Panning position of the send signal into the FX engine stereo field.

---

## 5. FX Motor Channel Routing

The FX Motor receives **8 dedicated discrete Q15 send inputs** directly from the four `FX PAN` blocks (Left and Right pairs for each voice).

| FX Motor Input | Source Signal | Description |
| :--- | :--- | :--- |
| **IN 1** | `from FX PAN 1 L` | Voice 1 FX Send Left |
| **IN 2** | `from FX PAN 1 R` | Voice 1 FX Send Right |
| **IN 3** | `from FX PAN 2 L` | Voice 2 FX Send Left |
| **IN 4** | `from FX PAN 2 R` | Voice 2 FX Send Right |
| **IN 5** | `from FX PAN 3 L` | Voice 3 FX Send Left |
| **IN 6** | `from FX PAN 3 R` | Voice 3 FX Send Right |
| **IN 7** | `from FX PAN 4 L` | Voice 4 FX Send Left |
| **IN 8** | `from FX PAN 4 R` | Voice 4 FX Send Right |

### FX Engine (Stereo In / Stereo Out):

* **Reverb**: Schroeder / Freeverb-style algorithm (low computational cost).
* **Delay**: Circular delay buffer up to **750 ms**.

### FX Engine Outputs:
* **FX OUT 1**: Left channel return from FX engine → `AUDIO MIXER IN 1`.
* **FX OUT 2**: Right channel return from FX engine → `AUDIO MIXER IN 2`.

---

## 6. Main Audio Mixer Channel Mapping

The main audio mixer sums **10 distinct Q15 inputs** (2 from the FX engine return + 8 direct panned voice outputs):

| Mixer Input Channel | Connected Source Signal | Description |
| :--- | :--- | :--- |
| **IN 1** | `FX OUT 1` | Stereo FX Return Left |
| **IN 2** | `FX OUT 2` | Stereo FX Return Right |
| **IN 3** | `From PAN 1 L` | Direct Voice 1 Left |
| **IN 4** | `From PAN 1 R` | Direct Voice 1 Right |
| **IN 5** | `From PAN 2 L` | Direct Voice 2 Left |
| **IN 6** | `From PAN 2 R` | Direct Voice 2 Right |
| **IN 7** | `From PAN 3 L` | Direct Voice 3 Left |
| **IN 8** | `From PAN 3 R` | Direct Voice 3 Right |
| **IN 9** | `From PAN 4 L` | Direct Voice 4 Left |
| **IN 10** | `From PAN 4 R` | Direct Voice 4 Right |

### Master Output:
* **MAIN OUT 1 (L)**: Master Left Output.
* **MAIN OUT 2 (R)**: Master Right Output.

---

## 7. Firmware Implementation Notes for Cline / C++

1. **Fixed-Point Arithmetic (Q15)**:
   * Target: Jieli AC79, **no FPU**, 44.1 Khz sample rate, block size ~128 samples (~4 ms).
   * All audio buffers and DSP use `q15_t` (`int16_t`) samples with Q15 fixed-point math. No `float` in the audio path.

2. **Buffer Allocations**:
   * Pre-allocate 8 Q15 input buffers for `FX_Motor_Process(q15_t* inBuffers[8], q15_t* outBuffers[2])`.
   * Pre-allocate 10 Q15 input buffers for `AudioMixer_Sum(q15_t* inBuffers[10], q15_t* mainOut[2])`.

3. **Panning Logic**:
   * Equal-power panning vectors should be calculated independently for `PAN n` and `FX PAN n` using **precomputed Q15 lookup tables** (no trig calls at runtime):
   * $\text{Out}_L = \text{Signal} \times \cos\left(\frac{\pi}{2} \times \text{Pan}\right)$
   * $\text{Out}_R = \text{Signal} \times \sin\left(\frac{\pi}{2} \times \text{Pan}\right)$

4. **Execution Order (Per Sample/Block)**:
   1. Process MIDI (Note On/Off, CC, Channel Pressure, Pitch Bend, Program Change) → Arpeggiator / Sequencer → Chord Mapper → set oscillator frequencies.
   2. Update LFO with macro phase spread (Unison, Quad, Pairs, Cascade) and Modulation Matrix slots.
   3. Render Voices 1–4 (OSC → Tilt EQ → VCA with AR envelope).
   4. Compute Direct Gain (`LEVEL`) & FX Send Gain (`FX LEVEL`).
   5. Pan Direct signals (Q15 lookup) → fill Audio Mixer inputs 3–10.
   6. Pan FX Send signals (Q15 lookup) → fill FX Motor inputs 1–8.
   7. Run `FX Motor` process (reverb + delay, Q15) → fill Audio Mixer inputs 1–2.
   8. Sum Audio Mixer inputs 1–10 (Q15 with saturation) → write to DAC / Hardware Audio Buffer (`MAIN OUT 1 & 2`).
