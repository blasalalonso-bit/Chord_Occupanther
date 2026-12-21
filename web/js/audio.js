/* SPDX-License-Identifier: GPL-3.0-only */
/* Optional offline Web Audio 4-voice Juno-inspired preview synth. */

import { NOTE_NONE } from './protocol.js';

function midiToHz(midi) {
  return 440 * Math.pow(2, (midi - 69) / 12);
}

class PreviewSynth {
  constructor() {
    this.ctx = null;
    this.master = null;
    this.enabled = true;
    this.activeVoices = [];
  }

  ensureContext() {
    if (!this.ctx) {
      const AC = window.AudioContext || window.webkitAudioContext;
      if (!AC) return null;
      this.ctx = new AC();
      this.master = this.ctx.createGain();
      this.master.gain.value = 0.22;
      this.master.connect(this.ctx.destination);
    }
    if (this.ctx.state === 'suspended') {
      this.ctx.resume().catch(() => {});
    }
    return this.ctx;
  }

  stopAll() {
    const now = this.ctx ? this.ctx.currentTime : 0;
    for (const v of this.activeVoices) {
      try {
        v.gain.gain.cancelScheduledValues(now);
        v.gain.gain.setTargetAtTime(0.0001, now, 0.025);
        v.osc1.stop(now + 0.12);
        v.osc2.stop(now + 0.12);
      } catch {
        // ignore stopped oscillators
      }
    }
    this.activeVoices = [];
  }

  playChord(notes, durationMs = 700) {
    if (!this.enabled) return;
    const ctx = this.ensureContext();
    if (!ctx) return;
    this.stopAll();

    const activeNotes = notes.filter((n) => n !== NOTE_NONE && n >= 0 && n <= 127);
    if (activeNotes.length === 0) return;

    const now = ctx.currentTime;
    const relTime = Math.max(0.18, durationMs / 1000);
    const voiceGainLevel = 0.72 / Math.max(1.5, Math.sqrt(activeNotes.length));

    activeNotes.forEach((midi, idx) => {
      const freq = midiToHz(midi);
      const osc1 = ctx.createOscillator();
      const osc2 = ctx.createOscillator();
      const filter = ctx.createBiquadFilter();
      const gain = ctx.createGain();

      osc1.type = 'sawtooth';
      osc1.frequency.setValueAtTime(freq, now);
      osc1.detune.setValueAtTime(-4 + idx * 2, now);

      osc2.type = 'triangle';
      osc2.frequency.setValueAtTime(freq * 0.5, now); // subtle sub octave warmth
      osc2.detune.setValueAtTime(4 - idx * 2, now);

      const subGain = ctx.createGain();
      subGain.gain.value = 0.28;

      filter.type = 'lowpass';
      filter.Q.value = 1.6;
      filter.frequency.setValueAtTime(Math.min(7200, freq * 7.5), now);
      filter.frequency.exponentialRampToValueAtTime(Math.max(420, freq * 2.4), now + relTime);

      gain.gain.setValueAtTime(0.0001, now);
      gain.gain.linearRampToValueAtTime(voiceGainLevel, now + 0.018);
      gain.gain.exponentialRampToValueAtTime(voiceGainLevel * 0.65, now + 0.14);
      gain.gain.setTargetAtTime(0.0001, now + relTime * 0.68, 0.14);

      osc1.connect(filter);
      osc2.connect(subGain);
      subGain.connect(filter);
      filter.connect(gain);
      gain.connect(this.master);

      osc1.start(now);
      osc2.start(now);
      const stopAt = now + relTime + 0.45;
      osc1.stop(stopAt);
      osc2.stop(stopAt);

      this.activeVoices.push({ osc1, osc2, gain });
    });
  }
}

export const previewAudio = new PreviewSynth();
