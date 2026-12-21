/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Snapshot Editor workspace (Hero feature).
 * Includes: 37-key C3..C6 trigger piano (FM-1 F3..G5 bracket),
 * exact chord_recognizer.h readout, V1..V4 voice cards with mouse-wheel +/-1 / Shift+/-12,
 * 1:1 hardware shortcut strip (Invert, 3rd/Sus, 5th, Ext), quick chord templates,
 * MIDI Learn (+ Auto-Advance), Output Voicing Piano (C2..C7), Diatonic Harmonizer,
 * 1-octave Tiler, and 37-row Chord Table.
 */

import {
  CHORD_TRIGGER_FIRST,
  CHORD_TRIGGER_LAST,
  CHORD_TRIGGER_COUNT,
  TOTAL_CHORD_PRESETS,
  TOTAL_PATCH_PRESETS,
  NOTE_NONE,
  cloneChordMap,
  parseSyxBank,
} from './protocol.js';
import {
  PITCH_NAMES,
  FM1_KEY_FIRST,
  FM1_KEY_LAST,
  midiNoteName,
  isBlackKey,
  chordName,
  factoryChordMap,
  adjustVoiceNote,
  shortcutInvertOctave,
  shortcutThirdSus,
  shortcutFifth,
  shortcutExt,
  setVoiceIntervalRelativeToRoot,
  CHORD_TEMPLATES,
  applyTemplate,
  SCALES,
  VOICING_STYLES,
  harmonizeTable,
  tileOctaveAcrossRange,
  transposeChordMap,
} from './chord_theory.js';
import { previewAudio } from './audio.js';

const VOICE_COLORS = ['#ff5a5a', '#ffc84b', '#5383ff', '#d868ff'];
const VOICE_LABELS = ['V1', 'V2', 'V3', 'V4'];
const OUTPUT_FIRST = 36; // C2
const OUTPUT_LAST = 96;  // C7

function el(tag, attrs = {}, children = []) {
  const node = document.createElement(tag);
  for (const [k, v] of Object.entries(attrs)) {
    if (k === 'class') node.className = v;
    else if (k === 'text') node.textContent = v;
    else if (k.startsWith('on') && typeof v === 'function') node.addEventListener(k.slice(2), v);
    else if (v !== null && v !== undefined && v !== false) node.setAttribute(k, v === true ? '' : String(v));
  }
  for (const c of children) {
    if (c === null || c === undefined || c === false) continue;
    node.append(typeof c === 'string' ? document.createTextNode(c) : c);
  }
  return node;
}

export class ChordEditorUI {
  constructor(rootEl, store, midi, toast, downloadFile) {
    this.root = rootEl;
    this.store = store;
    this.midi = midi;
    this.toast = toast;
    this.downloadFile = downloadFile;

    this.liveSyncTimer = null;
    this.heldLearnNotes = new Set();
    this.harmOpts = {
      rootPc: 0,
      scaleId: 'major',
      style: 'seventh',
      voiceLeading: 'parallel',
      centerMidi: 64,
      scope: 'all37',
      nonScalePolicy: 'borrowed',
    };

    this.midi.onLearnNote = ({ note, isOn }) => this._handleLearnNote(note, isOn);
    this.midi.onHardwareNote = ({ note, isOn }) => {
      if (isOn && this.store.editor.followHardware && !this.store.editor.learnMode) {
        if (note >= CHORD_TRIGGER_FIRST && note <= CHORD_TRIGGER_LAST) {
          this.store.editor.selectedTrigger = note;
          this.render();
        }
      }
    };
  }

  _currentRow() {
    const idx = this.store.editor.selectedTrigger - CHORD_TRIGGER_FIRST;
    return this.store.editor.chordMap[idx] ?? [NOTE_NONE, NOTE_NONE, NOTE_NONE, NOTE_NONE];
  }

  _commitRow(newNotes, { undo = true, audition = true } = {}) {
    if (undo) this.store.pushUndo();
    const idx = this.store.editor.selectedTrigger - CHORD_TRIGGER_FIRST;
    this.store.editor.chordMap[idx] = [newNotes[0], newNotes[1], newNotes[2], newNotes[3]];
    this.store.emit('editor');
    if (audition) this._auditionCurrent(false);
    this._scheduleLiveSync();
  }

  _commitMap(newMap, msg) {
    this.store.pushUndo();
    this.store.editor.chordMap = cloneChordMap(newMap);
    this.store.emit('editor');
    if (msg) this.toast(msg, 'ok');
    this._scheduleLiveSync();
  }

  _auditionCurrent(sendHardwareNote = false) {
    const notes = this._currentRow();
    if (this.store.editor.browserAudio) {
      previewAudio.enabled = true;
      previewAudio.playChord(notes, 680);
    }
    if (sendHardwareNote && this.midi.connected) {
      this.midi.sendNotePreview(this.store.editor.selectedTrigger, 550);
    }
  }

  _scheduleLiveSync() {
    if (!this.store.editor.liveSync || !this.midi.connected) return;
    clearTimeout(this.liveSyncTimer);
    this.liveSyncTimer = setTimeout(() => this.pushLiveAudition(true), 150);
  }

  async pushLiveAudition(silent = false) {
    if (!this.midi.connected) {
      if (!silent) this.toast('Connect FM-1 over USB-MIDI first to audition on hardware', 'warn');
      return;
    }
    try {
      await this.midi.auditionChord({
        name: this.store.editor.name,
        chordMap: this.store.editor.chordMap,
      });
      if (!silent) this.toast('Active chord table sent to FM-1 RAM (no flash write)', 'ok');
    } catch (err) {
      if (!silent) this.toast(`Audition failed: ${err.message}`, 'err');
    }
  }

  _handleLearnNote(note, isOn) {
    if (!this.store.editor.learnMode) return;
    if (note < 24 || note > 108) return;

    if (isOn) {
      this.heldLearnNotes.add(note);
      const sorted = Array.from(this.heldLearnNotes).sort((a, b) => a - b).slice(0, 4);
      while (sorted.length < 4) sorted.push(NOTE_NONE);
      this._commitRow(sorted, { undo: this.heldLearnNotes.size === 1, audition: true });
    } else {
      this.heldLearnNotes.delete(note);
      if (this.heldLearnNotes.size === 0 && this.store.editor.learnAutoAdvance) {
        this._advanceTrigger();
      }
    }
  }

  _advanceTrigger() {
    const scale = SCALES.find((s) => s.id === this.harmOpts.scaleId) ?? SCALES[0];
    let nextTrig = this.store.editor.selectedTrigger + 1;
    while (nextTrig <= CHORD_TRIGGER_LAST) {
      if (!this.store.editor.learnScaleOnly) break;
      const relPc = ((nextTrig - this.harmOpts.rootPc) % 12 + 12) % 12;
      if (scale.steps.includes(relPc)) break;
      nextTrig++;
    }
    if (nextTrig > CHORD_TRIGGER_LAST) nextTrig = CHORD_TRIGGER_FIRST;
    this.store.editor.selectedTrigger = nextTrig;
    this.render();
  }

  render() {
    const ed = this.store.editor;
    const row = this._currentRow();
    const recognized = chordName(row);
    const rootNote = row[0] !== NOTE_NONE ? row[0] : ed.selectedTrigger;
    const maxSlots = ed.targetKind === 'chord' ? TOTAL_CHORD_PRESETS : TOTAL_PATCH_PRESETS;

    this.root.innerHTML = '';

    // 1. Target / Name / Sync Toolbar
    const slotSelect = el('select', {
      id: 'ce-slot-select',
      class: 'ctrl-select mono',
      onchange: (e) => {
        this.store.loadEditorFromSlot(ed.targetKind, Number(e.target.value));
      },
    });
    for (let s = 0; s < maxSlots; s++) {
      const existing = ed.targetKind === 'chord'
        ? this.store.sendList.chords[s]
        : this.store.sendList.patches[s];
      const lbl = existing ? `${String(s).padStart(2, '0')} · ${existing.name.trim()}` : `${String(s).padStart(2, '0')} · <empty>`;
      slotSelect.append(el('option', { value: s, selected: s === ed.targetSlot, text: lbl }));
    }

    const kindSelect = el('select', {
      id: 'ce-kind-select',
      class: 'ctrl-select',
      onchange: (e) => this.store.loadEditorFromSlot(e.target.value, 0),
    }, [
      el('option', { value: 'chord', selected: ed.targetKind === 'chord', text: 'Chord Slot (00–31)' }),
      el('option', { value: 'patch', selected: ed.targetKind === 'patch', text: 'Patch Chords (00–63)' }),
    ]);

    const nameInput = el('input', {
      id: 'ce-name-input',
      type: 'text',
      class: 'ctrl-input mono',
      maxlength: 16,
      value: ed.name,
      placeholder: 'PRESET NAME',
      oninput: (e) => {
        ed.name = e.target.value.replace(/[^\x20-\x7E]/g, '').slice(0, 16);
      },
    });

    const importInput = el('input', {
      type: 'file',
      accept: '.syx,.SYX',
      hidden: true,
      onchange: async (e) => {
        const file = e.target.files?.[0];
        if (!file) return;
        const buf = new Uint8Array(await file.arrayBuffer());
        const { items, errors } = parseSyxBank(buf);
        const hit = items.find((x) => x.preset.type === 'chord' || x.preset.type === 'patch');
        if (hit) {
          this.store.pushUndo();
          ed.name = hit.preset.name.trim();
          ed.chordMap = cloneChordMap(hit.preset.chordMap);
          this.store.emit('editor');
          this.toast(`Imported chord map "${ed.name}" from ${file.name}`, 'ok');
        } else {
          this.toast(errors[0] || 'No valid chord/patch SysEx found in file', 'err');
        }
        e.target.value = '';
      },
    });

    const toolbar = el('div', { class: 'panel ce-toolbar' }, [
      el('div', { class: 'ce-toolbar-group' }, [
        kindSelect,
        slotSelect,
        nameInput,
        el('button', {
          id: 'ce-stage-btn',
          class: 'btn btn-primary',
          text: 'Stage to Send List',
          onclick: () => {
            this.store.stageEditorToSendList();
            this.toast(`Staged "${ed.name}" to ${ed.targetKind.toUpperCase()} ${String(ed.targetSlot).padStart(2, '0')}`, 'ok');
          },
        }),
      ]),
      el('div', { class: 'ce-toolbar-group' }, [
        el('button', {
          id: 'ce-audition-btn',
          class: 'btn btn-teal',
          text: 'Audition on FM-1',
          title: 'Send this chord table into active FM-1 RAM without touching flash',
          onclick: () => this.pushLiveAudition(false),
        }),
        el('label', { class: 'toggle-chip' + (ed.liveSync ? ' active-teal' : '') }, [
          el('input', {
            id: 'ce-live-sync',
            type: 'checkbox',
            checked: ed.liveSync,
            onchange: (e) => {
              ed.liveSync = e.target.checked;
              this.render();
              if (ed.liveSync && this.midi.connected) this.pushLiveAudition(true);
            },
          }),
          'Live Sync',
        ]),
        el('label', { class: 'toggle-chip' + (ed.browserAudio ? ' active' : '') }, [
          el('input', {
            id: 'ce-browser-audio',
            type: 'checkbox',
            checked: ed.browserAudio,
            onchange: (e) => {
              ed.browserAudio = e.target.checked;
              this.render();
            },
          }),
          'Audio Preview',
        ]),
        el('button', {
          class: 'btn btn-ghost',
          text: 'Undo',
          disabled: ed.undoStack.length === 0,
          onclick: () => this.store.undo(),
        }),
        el('button', {
          class: 'btn btn-ghost',
          text: 'Redo',
          disabled: ed.redoStack.length === 0,
          onclick: () => this.store.redo(),
        }),
        el('button', {
          class: 'btn btn-ghost',
          text: 'Import .syx',
          onclick: () => importInput.click(),
        }),
        importInput,
        el('button', {
          class: 'btn btn-ghost',
          text: 'Export .syx',
          onclick: () => {
            const bytes = this.store.exportSingleChordSyx();
            const safe = (ed.name.trim() || 'chords').replace(/[^a-zA-Z0-9_-]+/g, '_');
            this.downloadFile(bytes, `${safe}.syx`, 'application/octet-stream');
            this.toast(`Exported ${safe}.syx (${bytes.length} B)`, 'ok');
          },
        }),
      ]),
    ]);

    // 2. 37-Key C3..C6 Trigger Piano (showing FM-1 F3..G5 hardware window)
    const triggerPiano = this._buildTriggerPiano();

    // 3. Selected Trigger Voicing Inspector
    const inspector = el('div', { class: 'panel ce-inspector' }, [
      el('div', { class: 'ce-inspector-head' }, [
        el('div', { class: 'ce-readout' }, [
          el('span', { class: 'ce-trig-badge mono', text: midiNoteName(ed.selectedTrigger) }),
          el('span', { class: 'ce-trig-num mono', text: `MIDI ${ed.selectedTrigger}` }),
          el('span', { class: 'ce-arrow', text: '→' }),
          el('span', { id: 'ce-chord-name', class: 'ce-chord-name mono', text: recognized }),
        ]),
        el('div', { class: 'ce-inspector-actions' }, [
          el('button', {
            id: 'ce-play-btn',
            class: 'btn btn-sm',
            text: 'Play Chord',
            onclick: () => this._auditionCurrent(true),
          }),
          el('button', {
            id: 'ce-midi-learn-btn',
            class: 'btn btn-sm' + (ed.learnMode ? ' btn-learn-active' : ''),
            text: ed.learnMode ? '● Learning… (Release to Lock)' : 'MIDI Learn',
            onclick: () => {
              ed.learnMode = !ed.learnMode;
              this.heldLearnNotes.clear();
              this.render();
            },
          }),
          el('label', { class: 'toggle-chip compact' + (ed.learnAutoAdvance ? ' active' : '') }, [
            el('input', {
              type: 'checkbox',
              checked: ed.learnAutoAdvance,
              onchange: (e) => { ed.learnAutoAdvance = e.target.checked; this.render(); },
            }),
            'Auto-Advance',
          ]),
          el('label', { class: 'toggle-chip compact' + (ed.followHardware ? ' active' : '') }, [
            el('input', {
              type: 'checkbox',
              checked: ed.followHardware,
              onchange: (e) => { ed.followHardware = e.target.checked; this.render(); },
            }),
            'Follow FM-1 Key',
          ]),
        ]),
      ]),

      // Four Voice Cards (V1..V4)
      el('div', { class: 'ce-voices' }, [0, 1, 2, 3].map((v) => this._buildVoiceCard(v, row[v]))),

      // Hardware Shortcut Strip (1:1 mirror of OCT+ + K1..K4 on FM-1)
      el('div', { class: 'ce-shortcuts' }, [
        el('div', { class: 'shortcut-group' }, [
          el('span', { class: 'shortcut-label', text: 'Invert (OCT+ K1)' }),
          el('div', { class: 'btn-group' }, [
            el('button', {
              id: 'sc-inv-down',
              class: 'btn btn-xs',
              text: '↓ Oct',
              onclick: () => this._commitRow(shortcutInvertOctave(row, -1)),
            }),
            el('button', {
              id: 'sc-inv-up',
              class: 'btn btn-xs',
              text: '↑ Oct',
              onclick: () => this._commitRow(shortcutInvertOctave(row, 1)),
            }),
          ]),
        ]),
        el('div', { class: 'shortcut-group' }, [
          el('span', { class: 'shortcut-label', text: '3rd / Sus (K2)' }),
          el('div', { class: 'btn-group' }, [
            el('button', { class: 'btn btn-xs', text: '‹', onclick: () => this._commitRow(shortcutThirdSus(row, ed.selectedTrigger, -1)) }),
            ...[
              ['sus2', 2], ['m3', 3], ['M3', 4], ['sus4', 5],
            ].map(([lbl, off]) => el('button', {
              class: 'btn btn-xs' + (row[1] !== NOTE_NONE && (((row[1] - rootNote) % 12) + 12) % 12 === off ? ' pill-on' : ''),
              text: lbl,
              onclick: () => this._commitRow(setVoiceIntervalRelativeToRoot(row, ed.selectedTrigger, 1, off)),
            })),
            el('button', { class: 'btn btn-xs', text: '›', onclick: () => this._commitRow(shortcutThirdSus(row, ed.selectedTrigger, 1)) }),
          ]),
        ]),
        el('div', { class: 'shortcut-group' }, [
          el('span', { class: 'shortcut-label', text: '5th (K3)' }),
          el('div', { class: 'btn-group' }, [
            el('button', { class: 'btn btn-xs', text: '‹', onclick: () => this._commitRow(shortcutFifth(row, ed.selectedTrigger, -1)) }),
            ...[
              ['b5', 6], ['P5', 7], ['#5', 8],
            ].map(([lbl, off]) => el('button', {
              class: 'btn btn-xs' + (row[2] !== NOTE_NONE && (((row[2] - rootNote) % 12) + 12) % 12 === off ? ' pill-on' : ''),
              text: lbl,
              onclick: () => this._commitRow(setVoiceIntervalRelativeToRoot(row, ed.selectedTrigger, 2, off)),
            })),
            el('button', { class: 'btn btn-xs', text: '›', onclick: () => this._commitRow(shortcutFifth(row, ed.selectedTrigger, 1)) }),
          ]),
        ]),
        el('div', { class: 'shortcut-group' }, [
          el('span', { class: 'shortcut-label', text: 'Ext (K4)' }),
          el('div', { class: 'btn-group' }, [
            el('button', { class: 'btn btn-xs', text: '‹', onclick: () => this._commitRow(shortcutExt(row, ed.selectedTrigger, -1)) }),
            ...[
              ['Off', null], ['Oct', 12], ['6', 9], ['b7', 10], ['M7', 11], ['9', 14],
            ].map(([lbl, off]) => el('button', {
              class: 'btn btn-xs' + (off === null ? (row[3] === NOTE_NONE ? ' pill-on' : '') : (row[3] !== NOTE_NONE && row[3] - rootNote === off ? ' pill-on' : '')),
              text: lbl,
              onclick: () => this._commitRow(setVoiceIntervalRelativeToRoot(row, ed.selectedTrigger, 3, off)),
            })),
            el('button', { class: 'btn btn-xs', text: '›', onclick: () => this._commitRow(shortcutExt(row, ed.selectedTrigger, 1)) }),
          ]),
        ]),
      ]),

      // Quick Chord Quality Templates
      el('div', { class: 'ce-templates' }, [
        el('span', { class: 'shortcut-label', text: 'Quality' }),
        el('div', { class: 'template-pills' }, CHORD_TEMPLATES.map((t) => el('button', {
          class: 'btn btn-xs',
          text: t.label,
          onclick: () => this._commitRow(applyTemplate(rootNote, t.offsets)),
        }))),
      ]),

      // Interactive Output Voicing Piano (C2..C7)
      this._buildOutputPiano(row),
    ]);

    // 4. Diatonic Scale Harmonizer & Bulk Fill Panel
    const harmonizer = this._buildHarmonizer();

    // 5. 37-Row Scannable Chord Table
    const tablePanel = this._buildChordTable();

    this.root.append(toolbar, triggerPiano, inspector, harmonizer, tablePanel);
  }

  _buildTriggerPiano() {
    const ed = this.store.editor;
    const whiteKeys = [];
    for (let n = CHORD_TRIGGER_FIRST; n <= CHORD_TRIGGER_LAST; n++) {
      if (!isBlackKey(n)) whiteKeys.push(n);
    }
    const wPct = 100 / whiteKeys.length;
    const piano = el('div', { class: 'piano-wrap trigger-piano', id: 'ce-trigger-piano' });

    const whiteRow = el('div', { class: 'piano-whites' });
    let whiteIdx = 0;
    const whitePosByNote = new Map();

    for (let n = CHORD_TRIGGER_FIRST; n <= CHORD_TRIGGER_LAST; n++) {
      const idx = n - CHORD_TRIGGER_FIRST;
      const inFm1 = n >= FM1_KEY_FIRST && n <= FM1_KEY_LAST;
      const isSel = n === ed.selectedTrigger;
      const cname = chordName(ed.chordMap[idx]);
      const shortName = cname.replace(' va', '').slice(0, 6);

      if (!isBlackKey(n)) {
        whitePosByNote.set(n, whiteIdx);
        whiteRow.append(el('button', {
          type: 'button',
          class: 'pkey pkey-white' + (isSel ? ' selected' : '') + (inFm1 ? ' in-fm1' : ' out-fm1'),
          'data-note': n,
          title: `${midiNoteName(n)} (MIDI ${n}) → ${cname}`,
          onclick: () => {
            ed.selectedTrigger = n;
            this.render();
            this._auditionCurrent(true);
          },
        }, [
          el('span', { class: 'pkey-chord', text: shortName }),
          el('span', { class: 'pkey-note mono', text: midiNoteName(n) }),
        ]));
        whiteIdx++;
      }
    }

    const blackLayer = el('div', { class: 'piano-blacks' });
    for (let n = CHORD_TRIGGER_FIRST; n <= CHORD_TRIGGER_LAST; n++) {
      if (!isBlackKey(n)) continue;
      const idx = n - CHORD_TRIGGER_FIRST;
      const prevWhite = whitePosByNote.get(n - 1);
      if (prevWhite === undefined) continue;
      const inFm1 = n >= FM1_KEY_FIRST && n <= FM1_KEY_LAST;
      const isSel = n === ed.selectedTrigger;
      const cname = chordName(ed.chordMap[idx]);
      const leftPct = (prevWhite + 1) * wPct;
      blackLayer.append(el('button', {
        type: 'button',
        class: 'pkey pkey-black' + (isSel ? ' selected' : '') + (inFm1 ? ' in-fm1' : ' out-fm1'),
        style: `left:${leftPct}%;width:${wPct * 0.62}%;margin-left:${-wPct * 0.31}%;`,
        'data-note': n,
        title: `${midiNoteName(n)} (MIDI ${n}) → ${cname}`,
        onclick: (e) => {
          e.stopPropagation();
          ed.selectedTrigger = n;
          this.render();
          this._auditionCurrent(true);
        },
      }, [
        el('span', { class: 'pkey-bnote mono', text: PITCH_NAMES[n % 12] }),
      ]));
    }

    // FM-1 F3..G5 hardware window bracket indicator
    const f3Idx = whitePosByNote.get(FM1_KEY_FIRST);
    const g5Idx = whitePosByNote.get(FM1_KEY_LAST);
    const bracket = el('div', { class: 'fm1-bracket-row' }, [
      el('div', {
        class: 'fm1-bracket',
        style: `left:${f3Idx * wPct}%;width:${(g5Idx - f3Idx + 1) * wPct}%;`,
      }, [
        el('span', { text: 'FM-1 Physical Keybed (F3–G5)' }),
      ]),
    ]);

    piano.append(whiteRow, blackLayer);
    return el('div', { class: 'panel ce-piano-panel' }, [
      el('div', { class: 'panel-head-inline' }, [
        el('span', { class: 'section-title', text: 'Trigger Keyboard · C3–C6 (37 keys, SMK-37 full range)' }),
        el('span', { class: 'hint-text', text: 'Outside C3–C6 passes through on Voice 1' }),
      ]),
      piano,
      bracket,
    ]);
  }

  _buildVoiceCard(v, noteVal) {
    const ed = this.store.editor;
    const isActive = ed.activeVoice === v;
    const color = VOICE_COLORS[v];

    const select = el('select', {
      class: 'voice-select mono',
      'aria-label': `${VOICE_LABELS[v]} note`,
      onchange: (e) => {
        const val = Number(e.target.value);
        const next = [...this._currentRow()];
        next[v] = val;
        this._commitRow(next);
      },
    }, [
      el('option', { value: NOTE_NONE, selected: noteVal === NOTE_NONE, text: 'OFF' }),
      ...Array.from({ length: 85 }, (_, i) => 24 + i).map((n) =>
        el('option', { value: n, selected: noteVal === n, text: `${midiNoteName(n)} (${n})` })
      ),
    ]);

    return el('div', {
      class: 'voice-card' + (isActive ? ' active-lane' : ''),
      style: `--vcol:${color};`,
      onclick: () => {
        if (ed.activeVoice !== v) {
          ed.activeVoice = v;
          this.render();
        }
      },
      onwheel: (e) => {
        e.preventDefault();
        const dir = e.deltaY < 0 ? 1 : -1;
        const step = e.shiftKey ? 12 * dir : dir;
        this._commitRow(adjustVoiceNote(this._currentRow(), ed.selectedTrigger, v, step));
      },
    }, [
      el('div', { class: 'voice-card-top' }, [
        el('span', { class: 'voice-dot' }),
        el('span', { class: 'voice-id', text: VOICE_LABELS[v] }),
        el('span', { class: 'voice-note-big mono', text: noteVal === NOTE_NONE ? 'OFF' : midiNoteName(noteVal) }),
        el('button', {
          class: 'btn btn-xs' + (noteVal === NOTE_NONE ? ' pill-on' : ''),
          text: noteVal === NOTE_NONE ? 'ON' : 'Mute',
          onclick: (e) => {
            e.stopPropagation();
            const next = [...this._currentRow()];
            next[v] = noteVal === NOTE_NONE ? ed.selectedTrigger : NOTE_NONE;
            this._commitRow(next);
          },
        }),
      ]),
      el('div', { class: 'voice-card-controls' }, [
        el('button', { class: 'btn btn-xs', text: '-12', onclick: (e) => { e.stopPropagation(); this._commitRow(adjustVoiceNote(this._currentRow(), ed.selectedTrigger, v, -12)); } }),
        el('button', { class: 'btn btn-xs', text: '-1', onclick: (e) => { e.stopPropagation(); this._commitRow(adjustVoiceNote(this._currentRow(), ed.selectedTrigger, v, -1)); } }),
        select,
        el('button', { class: 'btn btn-xs', text: '+1', onclick: (e) => { e.stopPropagation(); this._commitRow(adjustVoiceNote(this._currentRow(), ed.selectedTrigger, v, 1)); } }),
        el('button', { class: 'btn btn-xs', text: '+12', onclick: (e) => { e.stopPropagation(); this._commitRow(adjustVoiceNote(this._currentRow(), ed.selectedTrigger, v, 12)); } }),
      ]),
    ]);
  }

  _buildOutputPiano(row) {
    const ed = this.store.editor;
    const assigned = new Map();
    for (let v = 0; v < 4; v++) {
      if (row[v] !== NOTE_NONE) {
        if (!assigned.has(row[v])) assigned.set(row[v], []);
        assigned.get(row[v]).push(v);
      }
    }

    const whiteCount = Array.from({ length: OUTPUT_LAST - OUTPUT_FIRST + 1 }, (_, i) => OUTPUT_FIRST + i)
      .filter((n) => !isBlackKey(n)).length;
    const wPct = 100 / whiteCount;

    const wrap = el('div', { class: 'piano-wrap output-piano' });
    const whiteRow = el('div', { class: 'piano-whites' });
    const blackLayer = el('div', { class: 'piano-blacks' });
    const whitePos = new Map();
    let wi = 0;

    const makeStripes = (voices) => {
      if (!voices || voices.length === 0) return '';
      if (voices.length === 1) return `background:${VOICE_COLORS[voices[0]]};`;
      const step = 100 / voices.length;
      const stops = voices.map((v, idx) => `${VOICE_COLORS[v]} ${idx * step}% ${(idx + 1) * step}%`);
      return `background:linear-gradient(90deg,${stops.join(',')});`;
    };

    const assignClick = (n) => {
      const next = [...this._currentRow()];
      next[ed.activeVoice] = n;
      this._commitRow(next);
    };

    for (let n = OUTPUT_FIRST; n <= OUTPUT_LAST; n++) {
      const vs = assigned.get(n);
      if (!isBlackKey(n)) {
        whitePos.set(n, wi);
        whiteRow.append(el('button', {
          type: 'button',
          class: 'pkey pkey-white out-key' + (vs ? ' lit' : ''),
          style: vs ? makeStripes(vs) : '',
          title: `Assign ${VOICE_LABELS[ed.activeVoice]} → ${midiNoteName(n)} (${n})`,
          onclick: () => assignClick(n),
        }, n % 12 === 0 ? [el('span', { class: 'pkey-c-label mono', text: midiNoteName(n) })] : []));
        wi++;
      }
    }

    for (let n = OUTPUT_FIRST; n <= OUTPUT_LAST; n++) {
      if (!isBlackKey(n)) continue;
      const prevW = whitePos.get(n - 1);
      if (prevW === undefined) continue;
      const vs = assigned.get(n);
      blackLayer.append(el('button', {
        type: 'button',
        class: 'pkey pkey-black out-key' + (vs ? ' lit' : ''),
        style: `left:${(prevW + 1) * wPct}%;width:${wPct * 0.62}%;margin-left:${-wPct * 0.31}%;${vs ? makeStripes(vs) : ''}`,
        title: `Assign ${VOICE_LABELS[ed.activeVoice]} → ${midiNoteName(n)} (${n})`,
        onclick: (e) => { e.stopPropagation(); assignClick(n); },
      }));
    }

    wrap.append(whiteRow, blackLayer);
    return el('div', { class: 'ce-output-piano-wrap' }, [
      el('div', { class: 'panel-head-inline' }, [
        el('span', { class: 'shortcut-label', text: `Output Voicing (C2–C7) · Click key to assign ${VOICE_LABELS[ed.activeVoice]}` }),
        el('span', { class: 'hint-text', text: 'Tip: Mouse wheel on a voice card steps ±1; Shift+wheel steps ±12' }),
      ]),
      wrap,
    ]);
  }

  _buildHarmonizer() {
    const h = this.harmOpts;
    const rootSel = el('select', { class: 'ctrl-select', onchange: (e) => { h.rootPc = Number(e.target.value); } },
      PITCH_NAMES.map((p, i) => el('option', { value: i, selected: i === h.rootPc, text: p }))
    );
    const scaleSel = el('select', { class: 'ctrl-select', onchange: (e) => { h.scaleId = e.target.value; } },
      SCALES.map((s) => el('option', { value: s.id, selected: s.id === h.scaleId, text: s.label }))
    );
    const styleSel = el('select', { class: 'ctrl-select', onchange: (e) => { h.style = e.target.value; } },
      VOICING_STYLES.map((s) => el('option', { value: s.id, selected: s.id === h.style, text: s.label }))
    );
    const vlSel = el('select', { class: 'ctrl-select', onchange: (e) => { h.voiceLeading = e.target.value; } }, [
      el('option', { value: 'parallel', selected: h.voiceLeading === 'parallel', text: 'Parallel' }),
      el('option', { value: 'smooth', selected: h.voiceLeading === 'smooth', text: 'Smooth Lead (E4)' }),
    ]);
    const scopeSel = el('select', { class: 'ctrl-select', onchange: (e) => { h.scope = e.target.value; } }, [
      el('option', { value: 'all37', selected: h.scope === 'all37', text: 'All 37 (C3–C6)' }),
      el('option', { value: 'fm1_27', selected: h.scope === 'fm1_27', text: 'FM-1 Keys (F3–G5)' }),
      el('option', { value: 'octave', selected: h.scope === 'octave', text: 'Selected Octave' }),
      el('option', { value: 'white_keys', selected: h.scope === 'white_keys', text: 'Scale → White Keys' }),
    ]);
    const nonScaleSel = el('select', { class: 'ctrl-select', onchange: (e) => { h.nonScalePolicy = e.target.value; } }, [
      el('option', { value: 'borrowed', selected: h.nonScalePolicy === 'borrowed', text: 'Off-scale: Borrowed' }),
      el('option', { value: 'chromatic', selected: h.nonScalePolicy === 'chromatic', text: 'Off-scale: Parallel' }),
      el('option', { value: 'untouched', selected: h.nonScalePolicy === 'untouched', text: 'Off-scale: Keep' }),
      el('option', { value: 'single_note', selected: h.nonScalePolicy === 'single_note', text: 'Off-scale: Single Note' }),
    ]);

    return el('div', { class: 'panel ce-harmonizer' }, [
      el('div', { class: 'panel-head-inline' }, [
        el('span', { class: 'section-title', text: 'Diatonic Scale Harmonizer & Bulk Fill' }),
        el('div', { class: 'btn-group' }, [
          el('button', {
            class: 'btn btn-xs',
            text: 'Tile C4–B4 → All',
            onclick: () => this._commitMap(tileOctaveAcrossRange(this.store.editor.chordMap, 60), 'Tiled C4–B4 across C3–C6'),
          }),
          el('button', { class: 'btn btn-xs', text: 'Tr -12', onclick: () => this._commitMap(transposeChordMap(this.store.editor.chordMap, -12), 'Transposed -12 st') }),
          el('button', { class: 'btn btn-xs', text: 'Tr -1', onclick: () => this._commitMap(transposeChordMap(this.store.editor.chordMap, -1), 'Transposed -1 st') }),
          el('button', { class: 'btn btn-xs', text: 'Tr +1', onclick: () => this._commitMap(transposeChordMap(this.store.editor.chordMap, 1), 'Transposed +1 st') }),
          el('button', { class: 'btn btn-xs', text: 'Tr +12', onclick: () => this._commitMap(transposeChordMap(this.store.editor.chordMap, 12), 'Transposed +12 st') }),
          el('button', {
            class: 'btn btn-xs btn-danger-ghost',
            text: 'Reset Factory',
            onclick: () => this._commitMap(factoryChordMap(), 'Reset chord table to factory map'),
          }),
        ]),
      ]),
      el('div', { class: 'harm-grid' }, [
        rootSel,
        scaleSel,
        styleSel,
        vlSel,
        scopeSel,
        nonScaleSel,
        el('button', {
          id: 'ce-harmonize-btn',
          class: 'btn btn-primary',
          text: 'Fill Table',
          onclick: () => {
            const next = harmonizeTable(this.store.editor.chordMap, {
              ...h,
              selectedTrigger: this.store.editor.selectedTrigger,
            });
            this._commitMap(next, `Harmonized in ${PITCH_NAMES[h.rootPc]} ${SCALES.find((s) => s.id === h.scaleId)?.label}`);
          },
        }),
      ]),
    ]);
  }

  _buildChordTable() {
    const ed = this.store.editor;
    const rows = [];
    for (let i = 0; i < CHORD_TRIGGER_COUNT; i++) {
      const trig = CHORD_TRIGGER_FIRST + i;
      const r = ed.chordMap[i];
      const isSel = trig === ed.selectedTrigger;
      const inFm1 = trig >= FM1_KEY_FIRST && trig <= FM1_KEY_LAST;
      rows.push(el('tr', {
        class: (isSel ? 'row-selected ' : '') + (inFm1 ? '' : 'row-out-fm1'),
        onclick: () => {
          ed.selectedTrigger = trig;
          this.render();
          this._auditionCurrent(true);
        },
      }, [
        el('td', { class: 'mono', text: `${midiNoteName(trig)} (${trig})` }),
        el('td', { class: 'mono chord-col', text: chordName(r) }),
        ...[0, 1, 2, 3].map((v) => el('td', {
          class: 'mono',
          style: r[v] !== NOTE_NONE ? `color:${VOICE_COLORS[v]};` : 'color:var(--text-muted);',
          text: r[v] === NOTE_NONE ? '—' : midiNoteName(r[v]),
        })),
        el('td', { class: 'table-actions' }, [
          el('button', {
            class: 'btn btn-xs',
            text: 'Copy',
            onclick: (e) => {
              e.stopPropagation();
              ed.copiedChord = [...r];
              this.toast(`Copied ${midiNoteName(trig)} chord`, 'ok');
            },
          }),
          el('button', {
            class: 'btn btn-xs',
            text: 'Paste',
            disabled: !ed.copiedChord,
            onclick: (e) => {
              e.stopPropagation();
              this.store.pushUndo();
              ed.chordMap[i] = [...ed.copiedChord];
              this.store.emit('editor');
              this._scheduleLiveSync();
            },
          }),
        ]),
      ]));
    }

    return el('div', { class: 'panel ce-table-panel' }, [
      el('div', { class: 'panel-head-inline' }, [
        el('span', { class: 'section-title', text: '37-Row Chord Snapshot Table (C3–C6)' }),
        el('button', {
          id: 'ce-toggle-table',
          class: 'btn btn-xs',
          text: ed.tableExpanded ? 'Collapse Table' : 'Expand Table',
          onclick: () => { ed.tableExpanded = !ed.tableExpanded; this.render(); },
        }),
      ]),
      el('div', { class: 'table-scroll' + (ed.tableExpanded ? ' expanded' : '') }, [
        el('table', { class: 'chord-table' }, [
          el('thead', {}, [
            el('tr', {}, [
              el('th', { text: 'Trigger' }),
              el('th', { text: 'Chord' }),
              el('th', { style: `color:${VOICE_COLORS[0]};`, text: 'V1' }),
              el('th', { style: `color:${VOICE_COLORS[1]};`, text: 'V2' }),
              el('th', { style: `color:${VOICE_COLORS[2]};`, text: 'V3' }),
              el('th', { style: `color:${VOICE_COLORS[3]};`, text: 'V4' }),
              el('th', { text: 'Actions' }),
            ]),
          ]),
          el('tbody', {}, rows),
        ]),
      ]),
    ]);
  }
}
