# AR Envelope Implementation Report

## Architecture & Signal Pipeline

The audio signal flow per voice is:

OSC -> 1-pole Low-Pass Filter -> **AR Envelope** -> DC Blocker -> Tilt EQ -> Mixer

The AR envelope scales the oscillator output by an exponential attack/release level curve before it reaches the mixer.

## Core Data Structure (`ar_envelope.h`)

```c
typedef enum { AR_STATE_IDLE = 0, AR_STATE_ATTACK, AR_STATE_SUSTAIN, AR_STATE_RELEASE } ar_state_t;

typedef struct {
    ar_state_t state;          // Current envelope state
    int32_t level_q16;         // Envelope level in Q16 format (0 to 0x7FFF0000)
    int32_t attack_inc;        // Attack increment per sample
    int32_t release_inc;       // Release increment per sample
    uint8_t attack_idx;        // Attack rate index (0-48)
    uint8_t release_idx;       // Release rate index (0-48)
    uint8_t sustain_enabled;   // 1 = sustain on (pads), 0 = cycling (tremolo)
    uint8_t is_gate_on;        // Current gate state
} ar_envelope_t;
```

**Q16 Format**: The level is stored as a 32-bit fixed-point number with 16 fractional bits. Maximum value `Q16_MAX = 0x7FFF0000` corresponds to full scale.

## Implementation (`ar_envelope.c`)

### Initialization
- `ar_envelope_init()`: Sets defaults - 18ms attack (minimum hard-clamped), 50ms release, sustain enabled

### Time Configuration
- `ar_envelope_set_attack_ms(ms)`: Sets attack time in milliseconds
  - Minimum: 5ms
  - Maximum: 5000ms
  - Computes `attack_inc = Q16_MAX / (ms * SAMPLES_PER_MS)` where `SAMPLES_PER_MS = 44` (for 44.1 kHz)
  
- `ar_envelope_set_release_ms(ms)`: Sets release time in milliseconds
  - Minimum: 5ms
  - Maximum: 800ms (clamped for snappier decays)
  - Computes `release_inc = Q16_MAX / (ms * SAMPLES_PER_MS)`

### State Machine & Non-Looping Behavior

The envelope implements a non-looping lifecycle where sustain is unconditionally ON:

#### Attack Phase
- Uses 64-bit headroom addition (`(int64_t)env->level_q16 + env->attack_inc`) to completely prevent 32-bit signed integer overflow on fast attacks (e.g. 5ms).
- When `next_level >= Q16_MAX`, clamps to `Q16_MAX` and unconditionally transitions to `AR_STATE_SUSTAIN`.

#### Sustain Phase
- Level is held at `Q16_MAX`.
- The voice sustains indefinitely as long as the key is held without looping or cycling.

#### Release Phase
- When note-off is received (`gate == 0`), the envelope transitions to `AR_STATE_RELEASE`.
- Decrements by `release_inc` each sample until `level_q16 <= release_inc`.
- Unconditionally clamps to 0 and transitions to `AR_STATE_IDLE`. No cycling or tremolo loop occurs.

### Note On/Off Behavior

- `ar_envelope_note_on()`: Sets `is_gate_on = 1` and enters `AR_STATE_ATTACK` without resetting `level_q16` to 0, ensuring smooth retriggering without click artifacts.
- `ar_envelope_note_off()`: Transitions active attack or sustain states to `AR_STATE_RELEASE`.
- **Key design**: A retriggered voice resumes its attack from the current envelope level rather than resetting to zero, so a mid-release or sustaining note does not click

### Index-Based Rate Selection

- `ar_envelope_set_attack_index(idx)` / `ar_envelope_set_release_index(idx)`: Set rates from a 48-step logarithmic lookup table (`ATTACK_STEP_TABLE`)
- Index range: 0-48, mapped to times from ~5ms to ~2000ms
- Used by the UI knob grid for real-time envelope editing

### Sample Processing

```c
int16_t ar_envelope_process(ar_envelope_t *env) {
    // ... state transitions ...
    return (int16_t)(env->level_q16 >> 16);  // Extract Q15 value for multiplication
}
```

The function returns the Q15-envelope level (top 16 bits of the Q16 value), which is then multiplied with the oscillator sample.

## Involved Files

| File | Purpose |
|------|---------|
| `firmware/src/ar_envelope.h` | Envelope type definitions and function prototypes |
| `firmware/src/ar_envelope.c` | Core envelope state machine and sample processing |
| `firmware/src/attack_table.h` | 48-step logarithmic rate lookup table (5ms - 2000ms) |
| `firmware/src/voice_filter.h` | Audio pipeline definition: OSC -> LPF -> **AR envelope** -> DC block -> Tilt EQ |
| `firmware/src/dinghy.c` | Main firmware: voice struct contains `ar_envelope_t env`, `app_audio()` processes envelopes |
| `tests/run_host.sh` | Host test binary that compiles and exercises the AR envelope |
| `docs/API.md` | API documentation describing envelope behavior and UI integration |
| `docs/Block Diagram_perplexity.md` | Block diagram showing AR Envelope as a Modulation Matrix source |

## Key Design Decisions

1. **Fixed-Point Q16 Arithmetic**: Avoids floating-point entirely; all operations use integer math suitable for the target DSP chip without an FPU.

2. **Exponential RC Curves**: The Q16 increment/decrement approach naturally creates exponential attack/release curves. The level moves faster when far from target and slows as it approaches maximum/minimum.

3. **Sustain Always ON (Non-Looping)**:
   - Sustain is unconditionally enabled (`sustain_enabled = 1`).
   - The envelope always reaches and holds `AR_STATE_SUSTAIN` until note-off, eliminating the previous cycling/tremolo behavior.
   - The UI knob grid retains the `Sus` row for visual continuity, but turning the sustain knobs has no action on the engine.

4. **Fast Attack Overflow Protection**:
   - For fast attacks (e.g. 5ms), `attack_inc` (~9.76 million) would previously overflow 32-bit signed `int32_t` arithmetic when near `Q16_MAX`.
   - Safe 64-bit headroom addition guarantees clean saturation to `Q16_MAX` and immediate transition to `AR_STATE_SUSTAIN`.

5. **Click Prevention**: Retriggering a voice resumes from the current envelope level rather than resetting to zero, preventing audible clicks during note transitions.

6. **Rate Caps**: Attack clamped from 5ms to 5000ms; release clamped from 5ms to 800ms for practical musical contexts.

7. **48 Rate Steps**: The `ATTACK_STEP_TABLE` provides logarithmic spacing from ~5ms to ~2000ms, giving granular control over the envelope timing.

## Pipeline Integration

The AR envelope sits in the fixed audio pipeline position:

```
OSC -> 1-pole LPF -> AR Envelope -> DC Blocker -> Tilt EQ -> Mixer
```

Each voice's `app_audio()` function in `dinghy.c`:
1. Processes the oscillator sample
2. Passes through the 1-pole low-pass filter
3. Multiplies by the AR envelope output
4. Passes through the DC blocker
5. Is mixed through the Tilt EQ
6. Contributes to the left/right master mix