/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther — USB/TRS MIDI parser, clock tracking, and LCD_IDLE hook. */

/* ---- MIDI in: from the main loop, and from app_idle while the screen draws (idle_ok) */
static void midi_in(void)
{
    if (midi_in_active) return; /* prevent nested re-entry */
    midi_in_active = 1;
    uint8_t st, d1, d2;
    int src;
    while ((src = midi_get(&st, &d1, &d2)) != 0) {   /* 1 USB, 2 the TRS jack */
        uint32_t ty = st & 0xF0u;
        if (st == 0xF8u) {                      /* clock: 24 a quarter note */
            clock_engine_on_midi_clock(&clock_engine, fm1_ms);
            arp_external_clock(&arpeggiator, fm1_ms);
            seq_external_clock(&sequencer, fm1_ms);
            if (clk_n % 24u == 0u) {
                if (clk_n) {
                    uint32_t ms = fm1_ms - clk_t0;   /* a quarter's length */
                    clk_bpm = ms ? (60000u + ms / 2u) / ms : 0;
                }
                clk_t0 = fm1_ms;
                clk_beat_ms = fm1_ms;
            }
            clk_n++;
            continue;
        }
        if (st == 0xFAu) {
            clk_run = 1;
            clk_n = 0;
            clock_engine_on_midi_start(&clock_engine);
            arpeggiator.external_clock_count = 0;
            arpeggiator.internal_clock_count = 0;
            arpeggiator.phase_units = 0;
            seq_start(&sequencer);
            continue;
        }
        if (st == 0xFBu) { clk_run = 1; seq_start(&sequencer); continue; }              /* CONTINUE */
        if (st == 0xFCu) { clk_run = 0; clock_engine_on_midi_stop(&clock_engine); seq_stop(&sequencer); continue; }              /* STOP */
        if (set.ch && (st & 15u) != set.ch - 1u) continue;      /* not our channel */
        if (ty == 0x90u && d2) {
            midi_note_seen = 1u;
            /* Same-note Note-On suppression:
             * When enabled and note matches current active trigger, suppress duplicate
             * play() and seq_record_note() so leaning on foot pedal does not re-trigger. */
            if (midi_suppress_same_note && (uint32_t)d1 == current_trigger) {
                /* Suppress duplicate trigger */
            } else {
                if (seq_is_recording(&sequencer)) {
                    seq_record_note(&sequencer, d1, d2);
                }
                play(d1, d2);
            }
        }
        else if (ty == 0x80u || ty == 0x90u) stop(d1);
        else if (ty == 0xB0u) {
            dinghy_handle_cc(d1, d2);
        }
        else if (ty == 0xD0u) {
            dinghy_handle_channel_pressure(d1);
        }
        else if (ty == 0xE0u) {
            dinghy_handle_pitch_bend(d1, d2);
        }
    }
    midi_in_active = 0; /* allow next call to drain remaining packets */
}
static void app_idle(void)
{
    if (idle_ok) midi_in();
}
