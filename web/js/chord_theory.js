/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther chord recognition, hardware voicing shortcuts,
 * diatonic scale harmonizer, and octave tiling tools.
 * Exact 1:1 port of firmware/src/note_names.h, chord_recognizer.h, and chord_mapper.h.
 */

import {
  CHORD_TRIGGER_FIRST,
  CHORD_TRIGGER_LAST,
  CHORD_TRIGGER_COUNT,
  CHORD_VOICE_COUNT,
  NOTE_NONE,
} from './protocol.js';

export const PITCH_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
export const BLACK_PCS = new Set([1, 3, 6, 8, 10]);

export const FM1_KEY_FIRST = 53; // F3
export const FM1_KEY_LAST = 79;  // G5

export function midiNoteName(note) {
  if (note === null || note === undefined || note < 0 || note > 127) return '-';
  const n = note | 0;
  const pitch = PITCH_NAMES[n % 12];
  const octave = Math.floor(n / 12) - 1;
  return `${pitch}${octave}`;
}

export function isBlackKey(midiNote) {
  return BLACK_PCS.has(((midiNote % 12) + 12) % 12);
}

/* Exact port of firmware/src/chord_recognizer.h */
const QUALITY_TABLE = [
  /* Triads & Power Chords */
  [0x091, 2, 'maj'],
  [0x089, 2, 'm'],
  [0x111, 4, 'aug'],
  [0x049, 4, 'dim'],
  [0x0A1, 6, 'sus4'],
  [0x085, 6, 'sus2'],
  [0x081, 8, '5'],

  /* 4-Note & Extended Chords */
  [0x891, 10, 'maj7'],
  [0x491, 10, '7'],
  [0x489, 10, 'm7'],
  [0x449, 12, 'm7b5'],
  [0x249, 12, 'dim7'],
  [0x889, 14, 'm(maj7)'],
  [0x291, 14, '6'],
  [0x289, 14, 'm6'],
  [0x451, 16, '7b5'],
  [0x511, 16, '7#5'],
  [0x911, 16, 'maj7#5'],
  [0x851, 16, 'maj7b5'],
  [0x4A1, 18, '7sus4'],
  [0x8A1, 18, 'maj7sus4'],
  [0x485, 18, '7sus2'],
  [0x885, 18, 'maj7sus2'],
  [0x095, 20, 'add9'],
  [0x08D, 20, 'madd9'],
  [0x0B1, 20, 'add4'],
  [0x0A9, 20, 'madd4'],
  [0x295, 22, '6/9'],
  [0x28D, 22, 'm6/9'],
  [0x493, 22, '7(b9)'],
  [0x499, 22, '7(#9)'],
];

export function chordPitchMask(notes) {
  let mask = 0;
  for (let v = 0; v < CHORD_VOICE_COUNT; v++) {
    if (notes[v] >= 0) mask |= (1 << (notes[v] % 12));
  }
  return mask;
}

export function chordHasCoincidence(notes) {
  let seen = 0;
  for (let v = 0; v < CHORD_VOICE_COUNT; v++) {
    if (notes[v] >= 0) {
      const bit = 1 << (notes[v] % 12);
      if (seen & bit) return true;
      seen |= bit;
    }
  }
  return false;
}

export function chordRecognize4Full(notes) {
  const pitches = chordPitchMask(notes);
  let minNote = 128;
  for (let i = 0; i < CHORD_VOICE_COUNT; i++) {
    if (notes[i] >= 0 && notes[i] < minNote) minNote = notes[i];
  }
  if (!pitches || minNote >= 128) return null;
  const bass = minNote % 12;

  let bestScore = 999999;
  let bestSuffix = null;
  let bestRoot = 0;

  for (let root = 0; root < 12; root++) {
    const relative = ((pitches >>> root) | (pitches << (12 - root))) & 0x0FFF;
    for (let q = 0; q < QUALITY_TABLE.length; q++) {
      const [intervals, priorityX2, suffix] = QUALITY_TABLE[q];
      if (relative === intervals) {
        const isRootPos = bass === root;
        const score = priorityX2 - (isRootPos ? 1 : 0);
        if (score < bestScore) {
          bestScore = score;
          bestSuffix = suffix;
          bestRoot = root;
        }
      }
    }
  }

  if (!bestSuffix) return null;
  return { root: bestRoot, bass, suffix: bestSuffix };
}

export function chordName(notes) {
  const pitches = chordPitchMask(notes);
  const rec = chordRecognize4Full(notes);
  if (!rec) {
    return pitches === 0 ? 'N.C.' : 'jazz!';
  }
  let out = `${PITCH_NAMES[rec.root]}${rec.suffix}`;
  if (rec.root !== rec.bass) {
    out += `/${PITCH_NAMES[rec.bass]}`;
  }
  if (chordHasCoincidence(notes)) {
    out += ' va';
  }
  return out;
}

/* Exact port of firmware/src/chord_mapper.h */
export function factoryChordMap() {
  const thirdByRoot = [4, 3, 3, 4, 3, 4, 3, 4, 3, 3, 4, 3];
  const map = [];
  for (let i = 0; i < CHORD_TRIGGER_COUNT; i++) {
    const root = CHORD_TRIGGER_FIRST + i;
    const third = root + thirdByRoot[root % 12];
    const fifth = root + 7;
    let octave = root + 12;
    if (octave > 108) octave = 108;
    map.push([root, third, fifth, octave]);
  }
  return map;
}

export function clampVoiceNote(note) {
  if (note === NOTE_NONE) return NOTE_NONE;
  let n = note | 0;
  if (n > 108) n = 108;
  if (n < 24) return NOTE_NONE;
  return n;
}

/* Exact port of chord_mapper_adjust() */
export function adjustVoiceNote(notes, triggerNote, voiceIdx, semitones) {
  const next = [notes[0], notes[1], notes[2], notes[3]];
  let target = next[voiceIdx];
  if (target === NOTE_NONE) target = triggerNote;
  target += semitones;
  if (target < 21) target = 21;
  if (target > 108) target = 108;
  if (target < 24) target = NOTE_NONE;
  next[voiceIdx] = target;
  return next;
}

/* Exact port of chord_shortcut_invert_octave() (OCT+ + K1) */
export function shortcutInvertOctave(notes, dir) {
  const next = [notes[0], notes[1], notes[2], notes[3]];
  if (dir > 0) {
    let minNote = 128;
    let minV = 0;
    for (let v = 0; v < CHORD_VOICE_COUNT; v++) {
      if (next[v] !== NOTE_NONE && next[v] < minNote) {
        minNote = next[v];
        minV = v;
      }
    }
    if (minNote !== 128 && minNote + 12 <= 108) {
      next[minV] += 12;
    }
  } else if (dir < 0) {
    let maxNote = -1;
    let maxV = 0;
    for (let v = 0; v < CHORD_VOICE_COUNT; v++) {
      if (next[v] !== NOTE_NONE && next[v] > maxNote) {
        maxNote = next[v];
        maxV = v;
      }
    }
    if (maxNote !== -1 && maxNote - 12 >= 21) {
      next[maxV] -= 12;
      if (next[maxV] < 24) next[maxV] = NOTE_NONE;
    }
  }
  return next;
}

/* Exact port of chord_shortcut_cycle_interval() */
function cycleVoiceInterval(notes, triggerNote, voiceIdx, dir, intervals) {
  const next = [notes[0], notes[1], notes[2], notes[3]];
  let targetNote = next[voiceIdx];
  if (targetNote === NOTE_NONE) targetNote = triggerNote;
  let rootNote = next[0];
  if (rootNote === NOTE_NONE) rootNote = triggerNote;

  let currentInterval = (targetNote - rootNote) % 12;
  if (currentInterval < 0) currentInterval += 12;

  let currentIdx = -1;
  for (let i = 0; i < intervals.length; i++) {
    if (intervals[i] === currentInterval) {
      currentIdx = i;
      break;
    }
  }

  let octaveBase = targetNote - currentInterval;
  let nextIdx;

  if (dir > 0) {
    if (currentIdx === -1) {
      nextIdx = 0;
      for (let i = 0; i < intervals.length; i++) {
        if (intervals[i] > currentInterval) {
          nextIdx = i;
          break;
        }
      }
    } else {
      nextIdx = currentIdx + 1;
      if (nextIdx >= intervals.length) {
        nextIdx = 0;
        octaveBase += 12;
      }
    }
  } else if (dir < 0) {
    if (currentIdx === -1) {
      nextIdx = intervals.length - 1;
      for (let i = intervals.length; i > 0; i--) {
        if (intervals[i - 1] < currentInterval) {
          nextIdx = i - 1;
          break;
        }
      }
    } else {
      nextIdx = currentIdx - 1;
      if (nextIdx < 0) {
        nextIdx = intervals.length - 1;
        octaveBase -= 12;
      }
    }
  } else {
    return next;
  }

  let newNote = octaveBase + intervals[nextIdx];
  if (newNote < 21) newNote = 21;
  if (newNote > 108) newNote = 108;
  if (newNote < 24) newNote = NOTE_NONE;
  next[voiceIdx] = newNote;
  return next;
}

export const THIRD_SUS_INTERVALS = [2, 3, 4, 5];
export const FIFTH_INTERVALS = [6, 7, 8];
export const EXT_INTERVALS = [9, 10, 11, 14];

export function shortcutThirdSus(notes, triggerNote, dir) {
  return cycleVoiceInterval(notes, triggerNote, 1, dir, THIRD_SUS_INTERVALS);
}

export function shortcutFifth(notes, triggerNote, dir) {
  return cycleVoiceInterval(notes, triggerNote, 2, dir, FIFTH_INTERVALS);
}

export function shortcutExt(notes, triggerNote, dir) {
  return cycleVoiceInterval(notes, triggerNote, 3, dir, EXT_INTERVALS);
}

export function setVoiceIntervalRelativeToRoot(notes, triggerNote, voiceIdx, semitoneOffset) {
  const next = [notes[0], notes[1], notes[2], notes[3]];
  if (semitoneOffset === null) {
    next[voiceIdx] = NOTE_NONE;
    return next;
  }
  const root = next[0] !== NOTE_NONE ? next[0] : triggerNote;
  next[voiceIdx] = clampVoiceNote(root + semitoneOffset);
  return next;
}

export const CHORD_TEMPLATES = [
  { id: 'maj',    label: 'Maj',    offsets: [0, 4, 7, 12] },
  { id: 'min',    label: 'Min',    offsets: [0, 3, 7, 12] },
  { id: 'maj7',   label: 'Maj7',   offsets: [0, 4, 7, 11] },
  { id: 'm7',     label: 'm7',     offsets: [0, 3, 7, 10] },
  { id: 'dom7',   label: '7',      offsets: [0, 4, 7, 10] },
  { id: 'm7b5',   label: 'm7b5',   offsets: [0, 3, 6, 10] },
  { id: 'dim7',   label: 'dim7',   offsets: [0, 3, 6, 9] },
  { id: 'sus2',   label: 'sus2',   offsets: [0, 2, 7, 12] },
  { id: 'sus4',   label: 'sus4',   offsets: [0, 5, 7, 12] },
  { id: '69',     label: '6/9',    offsets: [0, 4, 9, 14] },
  { id: 'add9',   label: 'add9',   offsets: [0, 4, 7, 14] },
  { id: 'pow',    label: '5',      offsets: [0, 7, 12, NOTE_NONE] },
];

export function applyTemplate(rootNote, offsets) {
  return offsets.map((off) => (off === NOTE_NONE ? NOTE_NONE : clampVoiceNote(rootNote + off)));
}

/* Diatonic Scale Harmonizer */
export const SCALES = [
  { id: 'major',      label: 'Major (Ionian)',    steps: [0, 2, 4, 5, 7, 9, 11] },
  { id: 'nat_minor',  label: 'Natural Minor',     steps: [0, 2, 3, 5, 7, 8, 10] },
  { id: 'harm_minor', label: 'Harmonic Minor',    steps: [0, 2, 3, 5, 7, 8, 11] },
  { id: 'mel_minor',  label: 'Melodic Minor',     steps: [0, 2, 3, 5, 7, 9, 11] },
  { id: 'dorian',     label: 'Dorian',            steps: [0, 2, 3, 5, 7, 9, 10] },
  { id: 'phrygian',   label: 'Phrygian',          steps: [0, 1, 3, 5, 7, 8, 10] },
  { id: 'lydian',     label: 'Lydian',            steps: [0, 2, 4, 6, 7, 9, 11] },
  { id: 'mixolydian', label: 'Mixolydian',        steps: [0, 2, 4, 5, 7, 9, 10] },
  { id: 'locrian',    label: 'Locrian',           steps: [0, 1, 3, 5, 6, 8, 10] },
  { id: 'maj_pent',   label: 'Major Pentatonic',  steps: [0, 2, 4, 7, 9] },
  { id: 'min_pent',   label: 'Minor Pentatonic',  steps: [0, 3, 5, 7, 10] },
  { id: 'blues',      label: 'Blues',             steps: [0, 3, 5, 6, 7, 10] },
  { id: 'whole_tone', label: 'Whole Tone',        steps: [0, 2, 4, 6, 8, 10] },
];

export const VOICING_STYLES = [
  { id: 'triad_oct',  label: 'Triad + Oct' },
  { id: 'seventh',    label: '7th Chords' },
  { id: 'drop2',      label: 'Drop-2 7ths' },
  { id: 'open',       label: 'Open / Spread' },
  { id: 'shell_oct',  label: 'Shell + Oct' },
  { id: 'sus2',       label: 'Sus2 + Oct' },
  { id: 'sus4',       label: 'Sus4 + Oct' },
  { id: 'quartal',    label: 'Quartal (4ths)' },
  { id: 'power_oct',  label: 'Power + Oct' },
];

function scaleDegreePitch(rootPc, steps, degreeIndex, baseMidi) {
  const len = steps.length;
  const wrappedOct = Math.floor(degreeIndex / len);
  const idx = ((degreeIndex % len) + len) % len;
  const semi = steps[idx] + wrappedOct * 12;
  const baseOct = Math.floor((baseMidi - rootPc) / 12);
  let note = rootPc + baseOct * 12 + semi;
  return note;
}

function buildDiatonicChord(rootPc, steps, deg, style, anchorMidi) {
  const n = (offset) => scaleDegreePitch(rootPc, steps, deg + offset, anchorMidi);
  const root = n(0);
  let voices;
  switch (style) {
    case 'seventh':
      voices = [root, n(2), n(4), n(6)];
      break;
    case 'drop2': {
      const c = [root, n(2), n(4), n(6)];
      voices = [c[0], c[2] - 12, c[1], c[3]];
      break;
    }
    case 'open':
      voices = [root, n(4), n(2) + 12, n(6)];
      break;
    case 'shell_oct':
      voices = [root, n(2), n(6), root + 12];
      break;
    case 'sus2':
      voices = [root, n(1), n(4), root + 12];
      break;
    case 'sus4':
      voices = [root, n(3), n(4), root + 12];
      break;
    case 'quartal':
      voices = [root, n(3), n(6), n(9)];
      break;
    case 'power_oct':
      voices = [root, n(4), root + 12, NOTE_NONE];
      break;
    case 'triad_oct':
    default:
      voices = [root, n(2), n(4), root + 12];
      break;
  }
  return voices.map(clampVoiceNote);
}

function smoothVoiceLead(voices, centerMidi) {
  const active = voices.map((n, idx) => ({ n, idx })).filter((x) => x.n !== NOTE_NONE);
  if (active.length === 0) return voices;
  const out = [...voices];
  for (const item of active) {
    let best = item.n;
    let bestDist = Math.abs(best - centerMidi);
    for (let shift = -24; shift <= 24; shift += 12) {
      const cand = item.n + shift;
      if (cand < 24 || cand > 108) continue;
      const d = Math.abs(cand - centerMidi);
      if (d < bestDist) {
        bestDist = d;
        best = cand;
      }
    }
    out[item.idx] = best;
  }
  return out;
}

export function harmonizeTable(currentMap, {
  rootPc = 0,
  scaleId = 'major',
  style = 'seventh',
  voiceLeading = 'parallel',
  centerMidi = 64,
  scope = 'all37',
  selectedTrigger = 60,
  nonScalePolicy = 'borrowed',
}) {
  const scale = SCALES.find((s) => s.id === scaleId) ?? SCALES[0];
  const steps = scale.steps;
  const next = currentMap.map((row) => [row[0], row[1], row[2], row[3]]);

  const octStart = selectedTrigger - (selectedTrigger % 12);
  const WHITE_SEMITONES = [0, 2, 4, 5, 7, 9, 11];

  for (let i = 0; i < CHORD_TRIGGER_COUNT; i++) {
    const trig = CHORD_TRIGGER_FIRST + i;
    if (scope === 'fm1_27' && (trig < FM1_KEY_FIRST || trig > FM1_KEY_LAST)) continue;
    if (scope === 'octave' && (trig < octStart || trig > octStart + 11)) continue;

    if (scope === 'white_keys') {
      const pc = trig % 12;
      const wIdx = WHITE_SEMITONES.indexOf(pc);
      if (wIdx === -1) {
        if (nonScalePolicy === 'single_note') {
          next[i] = [trig, NOTE_NONE, NOTE_NONE, NOTE_NONE];
        }
        continue;
      }
      const octShift = Math.floor(trig / 12) - 5; // C4 (60) -> 0
      const baseAnchor = Math.max(36, Math.min(84, 60 + rootPc + octShift * 12));
      const deg = wIdx % steps.length;
      let chord = buildDiatonicChord(rootPc, steps, deg, style, baseAnchor);
      if (voiceLeading === 'smooth') chord = smoothVoiceLead(chord, centerMidi);
      next[i] = chord;
      continue;
    }

    const relPc = ((trig - rootPc) % 12 + 12) % 12;
    const degIdx = steps.indexOf(relPc);

    let chord;
    if (degIdx !== -1) {
      chord = buildDiatonicChord(rootPc, steps, degIdx, style, trig - relPc);
    } else if (nonScalePolicy === 'untouched') {
      continue;
    } else if (nonScalePolicy === 'single_note') {
      chord = [trig, NOTE_NONE, NOTE_NONE, NOTE_NONE];
    } else if (nonScalePolicy === 'chromatic') {
      const tmpl = style === 'seventh' || style === 'drop2' || style === 'open' || style === 'shell_oct'
        ? [0, 4, 7, 10]
        : style === 'sus2' ? [0, 2, 7, 12]
        : style === 'sus4' ? [0, 5, 7, 12]
        : style === 'power_oct' ? [0, 7, 12, NOTE_NONE]
        : [0, 4, 7, 12];
      chord = applyTemplate(trig, tmpl);
    } else {
      // borrowed: build chord on nearest lower scale degree shifted chromatically onto trig
      let lowerDeg = 0;
      for (let d = 0; d < steps.length; d++) {
        if (steps[d] < relPc) lowerDeg = d;
      }
      const baseChord = buildDiatonicChord(rootPc, steps, lowerDeg, style, trig - (relPc - steps[lowerDeg]));
      const shift = relPc - steps[lowerDeg];
      chord = baseChord.map((n) => (n === NOTE_NONE ? NOTE_NONE : clampVoiceNote(n + shift)));
    }

    if (voiceLeading === 'smooth' && nonScalePolicy !== 'single_note') {
      chord = smoothVoiceLead(chord, centerMidi);
    }
    next[i] = chord;
  }

  return next;
}

/* Tile a 12-semitone octave (default C4..B4 = 60..71) across the full C3..C6 table */
export function tileOctaveAcrossRange(currentMap, sourceOctStart = 60) {
  const next = currentMap.map((row) => [row[0], row[1], row[2], row[3]]);
  for (let i = 0; i < CHORD_TRIGGER_COUNT; i++) {
    const trig = CHORD_TRIGGER_FIRST + i;
    const pc = trig % 12;
    const srcTrig = sourceOctStart + pc;
    const srcIdx = srcTrig - CHORD_TRIGGER_FIRST;
    if (srcIdx < 0 || srcIdx >= CHORD_TRIGGER_COUNT) continue;
    const diff = trig - srcTrig;
    next[i] = currentMap[srcIdx].map((n) => (n === NOTE_NONE ? NOTE_NONE : clampVoiceNote(n + diff)));
  }
  return next;
}

export function transposeChordMap(currentMap, semitones) {
  return currentMap.map((row) =>
    row.map((n) => (n === NOTE_NONE ? NOTE_NONE : clampVoiceNote(n + semitones)))
  );
}
