# Chord Occupanther

Custom 4-voice virtual-analog chord and polyphonic synthesizer firmware for the **M-VAVE FM-1** (and **M-VAVE SMK-37** Pro / Elite / MKE-P37), built on the JieLi AC791N (`pi32v2`) platform using [Dinghy](https://github.com/zvenson/dinghy) / [Felucca](https://github.com/hugelton/Felucca) as a foundation.

> **Current release:** **V2.0** (verified on FM-1 hardware).  
> **Architecture blueprint:** [docs/V2_0_ROADMAP.md](docs/V2_0_ROADMAP.md).

## Features (V2.0)

- **4-voice morphing VA oscillator** (`va_osc.c`): 512-entry Flash wavetables (Sine → Triangle → Saw → Square/PWM), octave sub-oscillator, per-voice analog pitch drift (±15 cents), and PolyBLEP helpers.
- **Filter & velocity-triggered glide** (`juno_filter.h`, `voice_filter.h`, `glide.h`): Juno-106-style 4-pole TPT/ZDF low-pass filter, 4-mode HPF pre-stage, 1-pole LP + DC blocker, and per-voice portamento (`OFF` / `ALL` / `VEL`, global threshold in `GLOBAL → MIDI`, duration coupled to Attack).
- **Per-voice AR envelopes** (`ar_envelope.c`): Q16 internal level, 49-step attack/release table (5–2000 ms), click-free retriggering.
- **Unified clock & modulation** (`clock_engine.h`, `voice_lfo.c`, `macro_engine.h`): Shared fixed-point MIDI `0xF8` / internal BPM (`30–300`) clock; 8 LFOs (2 per voice, 5 waveforms including S&H noise, onset delay, per-voice `FREE`/`RTRG`/`SYNC`/`S+RT`, 1-pole smoothing); 2×12 macro matrix targeting 69 destinations.
- **Stereo FX & Juno chorus** (`stereo_fx.h`, `voice_mixer.h`): Tempo-synced stereo delay line (~747 ms @ 44.1 kHz) with smooth slew/clamp, feedback damping, and tape flutter; dual-tap Juno-style BBD stereo chorus (`OFF`/`I`/`II`/`I+II`, Master Dry Insert); per-voice level/pan/FX send and master soft-clipper.
- **Modern Dark UI & navigation** (`ui_theme.h`, `gfx.c`, `tools/gen_assets.py`): Anti-aliased 4-bit Noto Sans typography, voice-colored rotary dials, zero-blink solid highlight cards, 1.5 s non-blocking boot splash, centralized top-right battery icon, and **`BTN_menu + top-row black key`** quick subpage selector (`GLO`, `LFO`, `EDIT`, `FX`) with LCD hold legend strip.
- **3-octave chord mapper & performance tools** (`chord_mapper.h`, `chord_recognizer.h`, `arpeggiator.h`, `sequencer.h`): `C3–C6` (37-trigger) 4-voice chord mapper with full-trigger/`V1` mute, real-time chord recognition, clock-synced arpeggiator (6 modes, 11 divisions, swing), and 64-step single-track sequencer.
- **Persistence, SysEx & WebMIDI Manager** (`preset_manager.c`, `sysex.c`, `store.h`, `web/`): Schema v3 — 64 full patches (slots `0..3`), 32 chord snapshots (slot `4`), 6×8 module snapshots (blob `0`), bidirectional 7-bit SysEx (`F0 7D 43 4F ... F7`) with live RAM audition, and a zero-build WebMIDI Chord Snapshot Editor & Preset Send List webapp.
- **Connectivity**: Class-compliant USB-MIDI (in/out), TRS UART MIDI IN (FM-1, 31250 baud), MIDI Clock/Transport sync, and 16-bit stereo USB Audio Class input (44.1 / 48 kHz).
- **Safety**: Boot guard, crash screen showing faulting PC, **OCT-** USB rescue mode, and OTA updater (`FELUCCA_OTA`).

## Prerequisites & Build Setup

On Linux x86-64 (or macOS/WSL with Docker):

```sh
# 1. Host compiler & Python dependencies (Debian/Ubuntu)
sudo apt-get install build-essential python3-pip
pip3 install Pillow mido python-rtmidi

# 2. JieLi pi32v2 toolchain -> ~/.jieli/toolchain
tools/get_toolchain.sh

# 3. JieLi AC79 SDK (provides uboot.boot, cfg_tool.bin, eq_cfg_hw.bin) -> ~/fw-AC79_AIoT_SDK
git clone --depth 1 --branch AC79NN_SDK_V1.2.1_2023-12-13 \
    https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git ~/fw-AC79_AIoT_SDK
```

Override default locations with `JIELI_TOOLCHAIN` and `AC79_SDK` if installed elsewhere.

## Building & Flashing

```sh
# Build for M-VAVE FM-1 -> build/Chord_Occupanther.fwsc (and build/dinghy.fwsc alias)
./build.sh

# Build for M-VAVE SMK-37 (Pro, Elite, MKE-P37)
./build.sh --board smk37
./build.sh --board smk37 --model elite
./build.sh --board smk37 --model mke

# Release build (embeds version string and package identity)
./build.sh --release 2.0

# Flash over USB (asks for confirmation before writing)
python3 tools/fm1_install.py build/Chord_Occupanther.fwsc

# Query currently running firmware identity
python3 tools/fm1_install.py --info
```

### Recovery
- **Crash screen**: Note the faulting PC shown on screen and look it up in `build/Chord_Occupanther.dis`.
- **USB rescue mode**: Hold **OCT-** while powering on (also entered automatically after two consecutive boot crashes). Flash a known-good `.fwsc` from rescue mode.

## WebMIDI Preset & Chord Manager

A zero-build offline-ready **PWA** in `web/` provides a `C3–C6` Chord Snapshot Editor, diatonic harmonizer, live **HW Sync** / **Web Preview**, and batch Preset Send List manager over USB-MIDI SysEx (Chrome, Edge, Brave, or Opera):

- **Offline desktop install (recommended):** Visit <https://blasalalonso-bit.github.io/Chord_Occupanther/> once while online and click **Install App** (requires GitHub Pages *Source: GitHub Actions*). On both Windows and Linux it installs as a standalone app that runs 100% offline with no local server.
- **Local development server:**

```sh
python3 -m http.server -d web --bind 127.0.0.1 8080
```

Then open <http://localhost:8080> and allow MIDI device control and reprogramming (SysEx) when prompted. See [web/README.md](web/README.md) for details.

## Host Simulation & Testing

No hardware required:

```sh
# Build and run the host simulator (generates WAV + screen PNGs in build/host/)
sh tests/run_host.sh

# Run full test suite (host UI scripts, DSP unit tests, flash map, OTA/loader tests)
sh tests/run_tests.sh
```

## Documentation

| Document | Purpose |
| --- | --- |
| [docs/FM1_PLATFORM_GUIDE.md](docs/FM1_PLATFORM_GUIDE.md) | Complete engineering guide for FM-1 / JieLi AC791N firmware development |
| [docs/chord_occupanther_v1_3_technical_reference.md](docs/chord_occupanther_v1_3_technical_reference.md) | Detailed V1.3 DSP, UI, button/encoder, MIDI, and storage reference |
| [docs/V2_0_ROADMAP.md](docs/V2_0_ROADMAP.md) | V2.0 architecture plan, specs, and orchestration blueprint |
| [docs/API.md](docs/API.md) | Upstream Dinghy/Felucca `platform.c` API reference |
| [docs/RULES.md](docs/RULES.md) | JieLi AC791N hardware constraints and automated build checks |
| [.agents/skills/fm1-ac79-firmware/SKILL.md](.agents/skills/fm1-ac79-firmware/SKILL.md) | Antigravity skill for AI-assisted FM-1 firmware development |
| [AGENTS.md](AGENTS.md) | Always-on workspace engineering guardrails |

## License & Credits

Released under **GPL-3.0-only** (see [LICENSE](LICENSE)). Full attribution and upstream credits are preserved in [LICENSING.md](LICENSING.md).

- **Chord Occupanther** firmware additions: Copyright (C) 2026 Blasala
- **Dinghy** app/host/docs/storage: Copyright (C) 2026 zvenson
- **Felucca** platform: Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments, with changes from **SLOOP** (isod89)
- **SMK-37** board layer: Copyright (C) 2026 M. Geisler (genkigenki/makkuro)
- **Loader screen** concept/font: after **Skiff** (illuminus5)
