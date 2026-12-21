#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Dinghy's host tests (no hardware). Run from the repo root after building, the SMK-37 first, the FM-1 last
# (both boards write the same build/ intermediates; the tests expect the FM-1 binaries):
#   BOARD=smk37 sh build.sh; BOARD=smk37 MODEL=elite sh build.sh; BOARD=smk37 MODEL=mke sh build.sh; sh build.sh
#   sh tests/run_tests.sh
# The FM-1 app on the host (tests/run_host.sh), MIDI and the SMK-37 on the host (tests/scripts), the flash map, the
# update path (ota.c, the loader, tools/fm1_install.py; from the fm1-to-smk37 kit's reference layer,
# genkigenki/sloop-fm1 smk37) and the packages.
set -e
export AC79_SDK="${AC79_SDK:-$HOME/fw-AC79_AIoT_SDK}"   # (fm1pkg_make.py: the SDK files of a package)
cd "$(dirname "$0")/.."
OUT=build/host
mkdir -p "$OUT"
CC="${CC:-cc} -O1 -Wall -Wno-unused-function"
fail=0
run() { echo "== $1"; shift; "$@" || fail=1; }

[ -f build/dinghy.fwsc ] || { echo "run ./build.sh first"; exit 1; }

run "FM-1 app on the host: the default script plays, screens and sound" sh tests/run_host.sh
run "SMK-37 app on the host: the default script" env BOARD=smk37 sh tests/run_host.sh
run "FM-1 MIDI: USB, the TRS jack, a clock, the channel" sh tests/run_host.sh tests/scripts/midi.txt
run "SMK-37: velocity, a pad, an outer key, the pitch wheel" env BOARD=smk37 sh tests/run_host.sh tests/scripts/smk37.txt
run "Chord mapper UI and tempo-clocked arp on the host" sh tests/run_host.sh tests/scripts/chord_arp.txt
run "OSC setup page UI on the host: BTN_SEL, ENC_SELECT, ENC_ALGORITHM, Knobs 1-4" sh tests/run_host.sh tests/scripts/osc_ui.txt
run "LFO modulation & settings UI on the host: BTN_LFO, ENC_SELECT, ENC_ALGORITHM, Knobs 1-4" sh tests/run_host.sh tests/scripts/lfo_ui.txt
run "ARP menu page UI on the host: BTN_ARP, ENC_SELECT, ENC_ALGORITHM, long-press reset" sh tests/run_host.sh tests/scripts/arp_ui.txt
run "Sequencer menu page UI on the host: BTN_SEQ, ENC_SELECT, ENC_ALGORITHM" sh tests/run_host.sh tests/scripts/seq_ui.txt
run "GLOBAL (MIDI) menu page UI on the host: BTN_GLO, ENC_SELECT, ENC_ALGORITHM, Knobs 1-3" sh tests/run_host.sh tests/scripts/glo_ui.txt
run "GLOBAL BEND page two-mode pitch bend: mode toggle, cents/semitone slots, long-press reset" sh tests/run_host.sh tests/scripts/glo_bend.txt
run "Quick subpage selector combos: black-key jumps, hold legend strip, tap fallback, no stuck notes" sh tests/run_host.sh tests/scripts/subpage_combo.txt

$CC -DBOARD_SMK37=1 -Ifirmware/hal -o "$OUT/smk_flash_test" tests/smk_flash_test.c
run "SMK-37 flash map: settings, blobs, owner tag, slots in the store; never the head, BTIF/USRTRIM, USR, key_mac" "$OUT/smk_flash_test"
$CC -o "$OUT/smk_wheel_test" tests/smk_wheel_test.c
run "SMK-37 pitch wheel: the bend is back to 0 at rest, however slowly the wheel was moved" "$OUT/smk_wheel_test"

$CC -Ifirmware/src -o "$OUT/va_osc_test" firmware/src/va_osc.c tests/va_osc_test.c
run "VA oscillator: Q15 math, PolyBLEP edges, PWM and octave sub" "$OUT/va_osc_test"
$CC -Ifirmware/src -o "$OUT/va_osc_morph_test" firmware/src/va_osc.c tests/va_osc_morph_test.c
run "VA morphing oscillator: 512-entry Flash wavetables, analog drift, context PWM/Sub" "$OUT/va_osc_morph_test"
$CC -Ifirmware/src -o "$OUT/chord_arp_test" firmware/src/va_osc.c tests/chord_arp_test.c
run "Chord mapper and arp: factory map, sentinel fallback, clock modes and strum" "$OUT/chord_arp_test"
$CC -Ifirmware/src -o "$OUT/sequencer_test" tests/sequencer_test.c
run "Single-track step sequencer: step calculation, live recording, clock step, chords" "$OUT/sequencer_test"
$CC -Ifirmware/src -o "$OUT/juno_filter_test" tests/juno_filter_test.c
run "Juno Filter: 4-pole TPT LPF and 4-mode HPF pre-stage" "$OUT/juno_filter_test"
$CC -Ifirmware/src -o "$OUT/voice_filter_test" tests/voice_filter_test.c
run "Voice filters: 1-pole LP convergence and DC blocker bias rejection" "$OUT/voice_filter_test"
$CC -Ifirmware/src -o "$OUT/clock_engine_test" tests/clock_engine_test.c
run "Clock engine: BPM sweep, exact ratios, delay clamping, MIDI 0xF8 lock & fallback" "$OUT/clock_engine_test"
$CC -Ifirmware/src -o "$OUT/stereo_fx_test" tests/stereo_fx_test.c
run "Stereo FX: delay timing, sync slew/clamp, Juno chorus, send panning, routing, feedback" "$OUT/stereo_fx_test"
$CC -DFX_ZERO_FEEDBACK_DIAGNOSTIC=1 -Ifirmware/src -o "$OUT/stereo_fx_zero_feedback_mono_test" tests/stereo_fx_zero_feedback_test.c
run "Stereo FX zero-feedback diagnostic: mono delay recirculation disabled" "$OUT/stereo_fx_zero_feedback_mono_test"
$CC -DFX_ZERO_FEEDBACK_DIAGNOSTIC=1 -DFX_MONO_DIAGNOSTIC=0 -Ifirmware/src -o "$OUT/stereo_fx_zero_feedback_stereo_test" tests/stereo_fx_zero_feedback_test.c
run "Stereo FX zero-feedback diagnostic: stereo delay recirculation disabled" "$OUT/stereo_fx_zero_feedback_stereo_test"
$CC -Ifirmware/src -o "$OUT/stereo_fx_bypass_test" tests/stereo_fx_bypass_test.c
run "Stereo FX bypass: no sends, delay processing or wet output" "$OUT/stereo_fx_bypass_test"

$CC -Ifirmware/hal -Ifirmware/src -o "$OUT/voice_lfo_test" firmware/src/voice_lfo.c firmware/src/va_osc.c tests/voice_lfo_test.c
run "Dual Per-Voice LFO: 8 LFOs, wavetable lookups, S&H noise, retriggering, destination smoothing" "$OUT/voice_lfo_test"

$CC -Ifirmware/src -o "$OUT/ar_envelope_test" firmware/src/ar_envelope.c tests/ar_envelope_test.c
run "AR Envelope: sustain always ON, overflow-safe fast attacks, monotonic curves, smooth retrigger, 2000ms release" "$OUT/ar_envelope_test"

$CC -Ifirmware/src -o "$OUT/handoff_voice_test" firmware/src/ar_envelope.c tests/handoff_voice_test.c
run "Voice Handoff: single-voice non-legato envelope handoff, 0 fading voices, preserved sustain/legato" "$OUT/handoff_voice_test"

$CC -Ifirmware/src -o "$OUT/glide_test" tests/glide_test.c
run "Glide engine: fixed-point increments, remainder distribution, attack curve tie-in" "$OUT/glide_test"
$CC -Ifirmware/src -o "$OUT/glide_voice_integration_test" tests/glide_voice_integration_test.c
run "Voice Glide: zero bleed, cold start snap, legato portamento, note-off abort" "$OUT/glide_voice_integration_test"

$CC -DDINGHY_HOST -Ifirmware/hal -Ifirmware/src -Ifirmware/gen -o "$OUT/preset_manager_test" tests/preset_manager_test.c
run "Preset Manager: rotational checksum, next slot scan, dual-bank 4-knob entry, and UI states" "$OUT/preset_manager_test"

$CC -DDINGHY_HOST -DAPP_VER="\"test\"" -Ifirmware/hal -Ifirmware/src -Ifirmware/gen -o "$OUT/patch_roundtrip_test" tests/patch_roundtrip_test.c firmware/src/ar_envelope.c
run "Patch serialization round-trip: all 38 V2.0 synth params, glide/env_mod, per-voice LFO sync, FX/chorus, chord map, macros" "$OUT/patch_roundtrip_test"

$CC -DDINGHY_HOST -Ifirmware/hal -Ifirmware/src -Ifirmware/gen -o "$OUT/sysex_test" tests/sysex_test.c
run "SysEx Protocol: bidirectional PING/LIST/GET/PUT/AUDITION/DELETE/COMMIT_FLASH and legacy DUMP" "$OUT/sysex_test"
if command -v node >/dev/null 2>&1; then
    run "WebApp <-> Firmware SysEx & Chord Theory Parity (Node.js)" node tests/sysex_interop_test.mjs
fi

$CC -o "$OUT/ota_test" tests/ota_test.c
run "M-UPGRADE entry (FM-1)" "$OUT/ota_test" build/dinghy.fwsc
head -c 60000 build/dinghy.bin > "$OUT/old_app.bin"
python3 tools/fm1pkg_make.py "$OUT/old_app.bin" build/loader/ota.bin "$OUT/old.fwsc" >/dev/null
$CC -o "$OUT/ldr_screen_test" tests/ldr_screen_test.c
run "update loader's screen (from Skiff): UPDATE MODE, WRITING and its bar, UPDATE FAILED" "$OUT/ldr_screen_test" "$OUT"
$CC -o "$OUT/ldr_test" tests/ldr_test.c
run "update loader (FM-1): other app -> this build" "$OUT/ldr_test" "$OUT/old.fwsc" build/dinghy.fwsc

# SMK-37: the OTA staging and the loader windows on SMK-layout packages (made here from the FM-1 binaries: only the
# layout and the protocol are under test), then the real SMK packages
python3 tools/fm1pkg_make.py --board smk37 build/dinghy.bin build/loader/ota.bin "$OUT/smk_new.fwsc" >/dev/null
python3 tools/fm1pkg_make.py --board smk37 "$OUT/old_app.bin" build/loader/ota.bin "$OUT/smk_old.fwsc" >/dev/null
run "SMK-37 package layout (fm1pkg_make --board smk37): PRCT 0x9D000, stock region table" \
    python3 tests/smk_pkg_test.py "$OUT/smk_new.fwsc" "SMK-37 Pro_900"
$CC -DBOARD_SMK37=1 -o "$OUT/ota_test_smk" tests/ota_test.c
run "M-UPGRADE entry, SMK-37 Pro (staging 0xBB000, parm ota-SMK-37 Pro_016)" "$OUT/ota_test_smk" "$OUT/smk_new.fwsc"
for m in 1 2; do
    $CC -DBOARD_SMK37=1 -DT_MODEL=$m -o "$OUT/ota_test_smk_m$m" tests/ota_test.c
    run "M-UPGRADE entry, SMK-37 model $m (1 Elite, 2 MKE-P37): identity and parm under its name" "$OUT/ota_test_smk_m$m" "$OUT/smk_new.fwsc"
done
$CC -DBOARD_SMK37=1 -o "$OUT/ldr_test_smk" tests/ldr_test.c
run "update loader, SMK-37: app area 0x4000-0x9CFFF, protected ranges untouched" "$OUT/ldr_test_smk" "$OUT/smk_old.fwsc" "$OUT/smk_new.fwsc"
found=0
for m in ":SMK-37 Pro_94" "-elite:SMK-37 Elite_94" "-mke:MKE-P37_94"; do
    for f in build/Chord_Occupanther*-smk37${m%%:*}.fwsc; do
        [ -f "$f" ] || continue
        found=1
        v=$(echo "$f" | sed -n 's/.*Chord_Occupanther-[0-9]\.\([0-9]\).*/\1/p'); v=${v:-0}
        run "SMK-37 package $f: layout, identity ${m#*:}$v, the loader marker" python3 tests/smk_pkg_test.py "$f" "${m#*:}$v"
    done
done
[ "$found" = 1 ] || echo "(no SMK-37 packages in build/: BOARD=smk37 sh build.sh first)"

run "installer (tools/fm1_install.py): FM-1 and SMK-37, install and the update-mode resume check the model" python3 tests/install_test.py

[ "$fail" = 0 ] && echo "ALL TESTS PASSED" || echo "SOME TESTS FAILED"
exit "$fail"
