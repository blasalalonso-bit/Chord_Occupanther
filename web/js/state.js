/* SPDX-License-Identifier: GPL-3.0-only */
/* Central reactive state store with undo/redo, Send List diff engine,
 * library staging pool, .json backup import/export, and localStorage autosave.
 */

import {
  PRESET_SCHEMA_VERSION,
  PRESET_FLAG_USED,
  TOTAL_PATCH_PRESETS,
  TOTAL_CHORD_PRESETS,
  TOTAL_MODULES,
  TOTAL_SNAPSHOT_PRESETS,
  PATCHES_PER_FLASH_SLOT,
  CHORD_TRIGGER_FIRST,
  MODULE_NAMES,
  PRESET_CAT_EDIT,
  normalizePresetName,
  trimPresetName,
  cloneChordMap,
  encodeChordPreset,
  encodePatchPreset,
  encodeSnapshotPreset,
  decodeChordPreset,
  decodePatchPreset,
  decodeSnapshotPreset,
  presetBytesEqual,
  CMD_DUMP_PATCH,
  CMD_DUMP_CHORD,
  CMD_DUMP_SNAP,
  encodeFrame,
  concatSyxMessages,
} from './protocol.js';
import { factoryChordMap } from './chord_theory.js';

const STORAGE_KEY = 'chord_occupanther_mgr_v3';

function makeUid() {
  return `p_${Date.now().toString(36)}_${Math.random().toString(36).slice(2, 8)}`;
}

export function clonePreset(p) {
  if (!p) return null;
  if (p.type === 'chord') {
    return {
      type: 'chord',
      uid: p.uid || makeUid(),
      origin: p.origin || null,
      name: normalizePresetName(p.name),
      version: PRESET_SCHEMA_VERSION,
      flags: p.flags ?? PRESET_FLAG_USED,
      chordMap: cloneChordMap(p.chordMap),
    };
  }
  if (p.type === 'patch') {
    return {
      type: 'patch',
      uid: p.uid || makeUid(),
      origin: p.origin || null,
      name: normalizePresetName(p.name),
      version: PRESET_SCHEMA_VERSION,
      flags: p.flags ?? PRESET_FLAG_USED,
      synthParameters: [...p.synthParameters],
      chordMap: cloneChordMap(p.chordMap),
      macrosBytes: p.macrosBytes ? new Uint8Array(p.macrosBytes) : new Uint8Array(100),
      rawBytes: p.rawBytes ? new Uint8Array(p.rawBytes) : null,
    };
  }
  if (p.type === 'snapshot') {
    return {
      type: 'snapshot',
      uid: p.uid || makeUid(),
      origin: p.origin || null,
      name: normalizePresetName(p.name),
      moduleIndex: p.moduleIndex ?? 0,
      moduleId: PRESET_CAT_EDIT + (p.moduleIndex ?? 0),
      flags: p.flags ?? PRESET_FLAG_USED,
      params: [...p.params],
    };
  }
  return null;
}

export function makeDefaultChordPreset(name = 'INIT CHORDS') {
  return {
    type: 'chord',
    uid: makeUid(),
    origin: null,
    name: normalizePresetName(name),
    version: PRESET_SCHEMA_VERSION,
    flags: PRESET_FLAG_USED,
    chordMap: factoryChordMap(),
  };
}

export function makeDefaultPatchPreset(name = 'INIT PATCH') {
  const synthParameters = new Array(38).fill(0);
  for (let k = 0; k < 4; k++) {
    synthParameters[12 + k] = 36;
    synthParameters[16 + k] = 24;
    synthParameters[24 + k] = 24;
  }
  synthParameters[28] = 20;
  synthParameters[30] = 48 | (48 << 8);
  synthParameters[31] = 48 | (48 << 8);
  synthParameters[34] = 1 | (1 << 4);
  synthParameters[35] = 20 | (40 << 8);
  synthParameters[37] = 1;
  const macrosBytes = new Uint8Array(100);
  macrosBytes[0] = 11;
  macrosBytes[50] = 1;
  return {
    type: 'patch',
    uid: makeUid(),
    origin: null,
    name: normalizePresetName(name),
    version: PRESET_SCHEMA_VERSION,
    flags: PRESET_FLAG_USED,
    synthParameters,
    chordMap: factoryChordMap(),
    macrosBytes,
    rawBytes: null,
  };
}

function emptyBanks() {
  return {
    patches: new Array(TOTAL_PATCH_PRESETS).fill(null),
    chords: new Array(TOTAL_CHORD_PRESETS).fill(null),
    snapshots: Array.from({ length: TOTAL_MODULES }, () => new Array(TOTAL_SNAPSHOT_PRESETS).fill(null)),
  };
}

function bytesToB64(bytes) {
  let bin = '';
  for (let i = 0; i < bytes.length; i++) bin += String.fromCharCode(bytes[i]);
  return btoa(bin);
}

function b64ToBytes(b64) {
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

class AppStore {
  constructor() {
    this.listeners = new Set();
    this.activeTab = 'chord-editor';
    this.sendBankTab = 'chords'; // 'patches' | 'chords' | 'snapshots'
    this.sendSnapMod = 0;
    this.deviceInfo = null;
    this.connected = false;

    this.hardwareBaseline = emptyBanks();
    this.sendList = emptyBanks();
    this.library = [];

    // Seed slot 0 defaults offline so users can start editing immediately
    this.sendList.patches[0] = makeDefaultPatchPreset('INIT PATCH');
    this.sendList.chords[0] = makeDefaultChordPreset('INIT CHORDS');

    this.editor = {
      targetKind: 'chord', // 'chord' | 'patch'
      targetSlot: 0,
      name: 'INIT CHORDS',
      chordMap: factoryChordMap(),
      selectedTrigger: 60, // C4
      activeVoice: 0,
      liveSync: false,
      browserAudio: true,
      followHardware: true,
      learnMode: false,
      learnAutoAdvance: true,
      learnScaleOnly: false,
      undoStack: [],
      redoStack: [],
      tableExpanded: false,
      copiedChord: null,
    };

    this._loadLocal();
  }

  subscribe(fn) {
    this.listeners.add(fn);
    return () => this.listeners.delete(fn);
  }

  emit(reason = 'change') {
    this._saveLocalDebounced();
    for (const fn of this.listeners) fn(this, reason);
  }

  pushUndo() {
    this.editor.undoStack.push({
      name: this.editor.name,
      chordMap: cloneChordMap(this.editor.chordMap),
    });
    if (this.editor.undoStack.length > 50) this.editor.undoStack.shift();
    this.editor.redoStack = [];
  }

  undo() {
    const prev = this.editor.undoStack.pop();
    if (!prev) return false;
    this.editor.redoStack.push({
      name: this.editor.name,
      chordMap: cloneChordMap(this.editor.chordMap),
    });
    this.editor.name = prev.name;
    this.editor.chordMap = prev.chordMap;
    this.emit('editor');
    return true;
  }

  redo() {
    const next = this.editor.redoStack.pop();
    if (!next) return false;
    this.editor.undoStack.push({
      name: this.editor.name,
      chordMap: cloneChordMap(this.editor.chordMap),
    });
    this.editor.name = next.name;
    this.editor.chordMap = next.chordMap;
    this.emit('editor');
    return true;
  }

  loadEditorFromSlot(kind, slot) {
    this.editor.targetKind = kind;
    this.editor.targetSlot = slot;
    this.editor.undoStack = [];
    this.editor.redoStack = [];
    if (kind === 'chord') {
      const existing = this.sendList.chords[slot];
      if (existing) {
        this.editor.name = trimPresetName(existing.name);
        this.editor.chordMap = cloneChordMap(existing.chordMap);
      } else {
        this.editor.name = `CHORD ${String(slot).padStart(2, '0')}`;
        this.editor.chordMap = factoryChordMap();
      }
    } else {
      const existing = this.sendList.patches[slot];
      if (existing) {
        this.editor.name = trimPresetName(existing.name);
        this.editor.chordMap = cloneChordMap(existing.chordMap);
      } else {
        this.editor.name = `PATCH ${String(slot).padStart(2, '0')}`;
        this.editor.chordMap = factoryChordMap();
      }
    }
    this.emit('editor-target');
  }

  stageEditorToSendList() {
    const { targetKind, targetSlot, name, chordMap } = this.editor;
    if (targetKind === 'chord') {
      const prev = this.sendList.chords[targetSlot];
      const next = clonePreset({
        type: 'chord',
        uid: prev?.uid,
        origin: prev?.origin,
        name,
        chordMap,
      });
      this.sendList.chords[targetSlot] = next;
    } else {
      const prev = this.sendList.patches[targetSlot] || makeDefaultPatchPreset(name);
      const next = clonePreset(prev);
      next.name = normalizePresetName(name);
      next.chordMap = cloneChordMap(chordMap);
      this.sendList.patches[targetSlot] = next;
    }
    this.emit('sendlist');
  }

  extractPatchChordsToChordSlot(patchSlot, chordSlot) {
    const p = this.sendList.patches[patchSlot];
    if (!p) return null;
    const target = chordSlot !== undefined
      ? chordSlot
      : this.sendList.chords.findIndex((c) => !c);
    const dst = target >= 0 ? target : 1;
    const extracted = {
      type: 'chord',
      uid: makeUid(),
      origin: null,
      name: normalizePresetName(`${trimPresetName(p.name).slice(0, 12)} CHD`),
      version: PRESET_SCHEMA_VERSION,
      flags: PRESET_FLAG_USED,
      chordMap: cloneChordMap(p.chordMap),
    };
    this.sendList.chords[dst] = extracted;
    this.addToLibrary(extracted);
    this.emit('sendlist');
    return dst;
  }

  addToLibrary(preset) {
    const c = clonePreset(preset);
    if (!c) return;
    c.uid = makeUid();
    c.origin = null;
    this.library.unshift(c);
    if (this.library.length > 256) this.library.length = 256;
    this.emit('library');
  }

  applyPulledBanks(pulled) {
    const hw = emptyBanks();
    const sl = emptyBanks();
    pulled.patches.forEach((p, i) => {
      if (p) {
        const c = clonePreset(p);
        c.origin = { kind: 'patch', slot: i };
        hw.patches[i] = clonePreset(c);
        sl.patches[i] = clonePreset(c);
      }
    });
    pulled.chords.forEach((c, i) => {
      if (c) {
        const cc = clonePreset(c);
        cc.origin = { kind: 'chord', slot: i };
        hw.chords[i] = clonePreset(cc);
        sl.chords[i] = clonePreset(cc);
      }
    });
    pulled.snapshots.forEach((arr, m) => {
      arr.forEach((s, slt) => {
        if (s) {
          const cs = clonePreset(s);
          cs.origin = { kind: 'snap', mod: m, slot: slt };
          hw.snapshots[m][slt] = clonePreset(cs);
          sl.snapshots[m][slt] = clonePreset(cs);
        }
      });
    });
    this.hardwareBaseline = hw;
    this.sendList = sl;
    // Refresh editor if currently pointing at a pulled slot
    this.loadEditorFromSlot(this.editor.targetKind, this.editor.targetSlot);
    this.emit('pulled');
  }

  markCommittedToHardware(ops) {
    for (const op of ops) {
      if (op.op === 'put_patch') {
        const c = clonePreset(op.preset);
        c.origin = { kind: 'patch', slot: op.slot };
        this.hardwareBaseline.patches[op.slot] = clonePreset(c);
        this.sendList.patches[op.slot] = clonePreset(c);
      } else if (op.op === 'put_chord') {
        const c = clonePreset(op.preset);
        c.origin = { kind: 'chord', slot: op.slot };
        this.hardwareBaseline.chords[op.slot] = clonePreset(c);
        this.sendList.chords[op.slot] = clonePreset(c);
      } else if (op.op === 'put_snap') {
        const c = clonePreset(op.preset);
        c.origin = { kind: 'snap', mod: op.mod, slot: op.slot };
        this.hardwareBaseline.snapshots[op.mod][op.slot] = clonePreset(c);
        this.sendList.snapshots[op.mod][op.slot] = clonePreset(c);
      } else if (op.op === 'delete') {
        if (op.bank === 'patch') {
          this.hardwareBaseline.patches[op.slot] = op.slot === 0 ? makeDefaultPatchPreset('INIT PATCH') : null;
          this.sendList.patches[op.slot] = op.slot === 0 ? makeDefaultPatchPreset('INIT PATCH') : null;
        } else if (op.bank === 'chord') {
          this.hardwareBaseline.chords[op.slot] = op.slot === 0 ? makeDefaultChordPreset('INIT CHORDS') : null;
          this.sendList.chords[op.slot] = op.slot === 0 ? makeDefaultChordPreset('INIT CHORDS') : null;
        } else {
          this.hardwareBaseline.snapshots[op.mod][op.slot] = null;
          this.sendList.snapshots[op.mod][op.slot] = null;
        }
      }
    }
    this.emit('committed');
  }

  getSlotDiff(bank, slot, mod = 0) {
    let base, cur;
    if (bank === 'patch') {
      base = this.hardwareBaseline.patches[slot];
      cur = this.sendList.patches[slot];
    } else if (bank === 'chord') {
      base = this.hardwareBaseline.chords[slot];
      cur = this.sendList.chords[slot];
    } else {
      base = this.hardwareBaseline.snapshots[mod][slot];
      cur = this.sendList.snapshots[mod][slot];
    }
    if (!base && !cur) return 'empty';
    if (!base && cur) return 'new';
    if (base && !cur) return 'clear';
    if (cur.origin) {
      const moved = bank === 'snap'
        ? (cur.origin.kind !== 'snap' || cur.origin.mod !== mod || cur.origin.slot !== slot)
        : (cur.origin.kind !== bank || cur.origin.slot !== slot);
      if (moved) return 'moved';
    }
    return presetBytesEqual(base, cur) ? 'synced' : 'modified';
  }

  computeSendPlan(changedOnly = true) {
    const ops = [];
    const dirtyFlashAreas = new Set();

    for (let s = 0; s < TOTAL_PATCH_PRESETS; s++) {
      const diff = this.getSlotDiff('patch', s);
      const cur = this.sendList.patches[s];
      if (changedOnly && (diff === 'synced' || diff === 'empty')) continue;
      if (cur) {
        ops.push({ op: 'put_patch', slot: s, preset: cur, diff, label: `PATCH ${String(s).padStart(2, '0')} (${trimPresetName(cur.name)})` });
        dirtyFlashAreas.add(`Patch Slot ${Math.floor(s / PATCHES_PER_FLASH_SLOT)}`);
      } else if (!changedOnly || diff === 'clear') {
        ops.push({ op: 'delete', bank: 'patch', slot: s, diff: 'clear', label: `CLEAR PATCH ${String(s).padStart(2, '0')}` });
        dirtyFlashAreas.add(`Patch Slot ${Math.floor(s / PATCHES_PER_FLASH_SLOT)}`);
      }
    }

    for (let s = 0; s < TOTAL_CHORD_PRESETS; s++) {
      const diff = this.getSlotDiff('chord', s);
      const cur = this.sendList.chords[s];
      if (changedOnly && (diff === 'synced' || diff === 'empty')) continue;
      if (cur) {
        ops.push({ op: 'put_chord', slot: s, preset: cur, diff, label: `CHORD ${String(s).padStart(2, '0')} (${trimPresetName(cur.name)})` });
        dirtyFlashAreas.add('Chord Slot 4');
      } else if (!changedOnly || diff === 'clear') {
        ops.push({ op: 'delete', bank: 'chord', slot: s, diff: 'clear', label: `CLEAR CHORD ${String(s).padStart(2, '0')}` });
        dirtyFlashAreas.add('Chord Slot 4');
      }
    }

    for (let m = 0; m < TOTAL_MODULES; m++) {
      for (let s = 0; s < TOTAL_SNAPSHOT_PRESETS; s++) {
        const diff = this.getSlotDiff('snap', s, m);
        const cur = this.sendList.snapshots[m][s];
        if (changedOnly && (diff === 'synced' || diff === 'empty')) continue;
        if (cur) {
          ops.push({ op: 'put_snap', mod: m, slot: s, preset: cur, diff, label: `${MODULE_NAMES[m]} ${s} (${trimPresetName(cur.name)})` });
          dirtyFlashAreas.add('Snapshot Blob 0');
        } else if (!changedOnly || diff === 'clear') {
          ops.push({ op: 'delete', bank: 'snap', mod: m, slot: s, diff: 'clear', label: `CLEAR ${MODULE_NAMES[m]} ${s}` });
          dirtyFlashAreas.add('Snapshot Blob 0');
        }
      }
    }

    return { ops, dirtyFlashAreas: Array.from(dirtyFlashAreas) };
  }

  swapSlots(bank, a, b, mod = 0) {
    if (a === b) return;
    if (bank === 'patch') {
      [this.sendList.patches[a], this.sendList.patches[b]] = [this.sendList.patches[b], this.sendList.patches[a]];
    } else if (bank === 'chord') {
      [this.sendList.chords[a], this.sendList.chords[b]] = [this.sendList.chords[b], this.sendList.chords[a]];
    } else {
      [this.sendList.snapshots[mod][a], this.sendList.snapshots[mod][b]] = [this.sendList.snapshots[mod][b], this.sendList.snapshots[mod][a]];
    }
    this.emit('sendlist');
  }

  exportJsonBackup() {
    const ser = (p) => {
      if (!p) return null;
      if (p.type === 'chord') return bytesToB64(encodeChordPreset(p));
      if (p.type === 'patch') return bytesToB64(encodePatchPreset(p));
      return bytesToB64(encodeSnapshotPreset(p));
    };
    return JSON.stringify({
      format: 'chord-occupanther-bank',
      schemaVersion: PRESET_SCHEMA_VERSION,
      triggerFirst: CHORD_TRIGGER_FIRST,
      exportedAt: new Date().toISOString(),
      patches: this.sendList.patches.map(ser),
      chords: this.sendList.chords.map(ser),
      snapshots: this.sendList.snapshots.map((arr) => arr.map(ser)),
      library: this.library.map((p) => ({ type: p.type, b64: ser(p) })),
    }, null, 2);
  }

  importJsonBackup(jsonText) {
    const data = JSON.parse(jsonText);
    if (data.format !== 'chord-occupanther-bank') throw new Error('Unrecognized backup JSON format');
    if (data.schemaVersion !== PRESET_SCHEMA_VERSION) {
      throw new Error(`Schema mismatch: file is v${data.schemaVersion}, expected v${PRESET_SCHEMA_VERSION}`);
    }
    const next = emptyBanks();
    (data.patches || []).forEach((b64, i) => {
      if (b64 && i < TOTAL_PATCH_PRESETS) next.patches[i] = clonePreset(decodePatchPreset(b64ToBytes(b64)));
    });
    (data.chords || []).forEach((b64, i) => {
      if (b64 && i < TOTAL_CHORD_PRESETS) next.chords[i] = clonePreset(decodeChordPreset(b64ToBytes(b64)));
    });
    (data.snapshots || []).forEach((arr, m) => {
      if (m >= TOTAL_MODULES) return;
      (arr || []).forEach((b64, s) => {
        if (b64 && s < TOTAL_SNAPSHOT_PRESETS) next.snapshots[m][s] = clonePreset(decodeSnapshotPreset(b64ToBytes(b64)));
      });
    });
    this.sendList = next;
    if (Array.isArray(data.library)) {
      this.library = data.library.map((entry) => {
        if (entry.type === 'chord') return clonePreset(decodeChordPreset(b64ToBytes(entry.b64)));
        if (entry.type === 'patch') return clonePreset(decodePatchPreset(b64ToBytes(entry.b64)));
        return clonePreset(decodeSnapshotPreset(b64ToBytes(entry.b64)));
      }).filter(Boolean);
    }
    this.loadEditorFromSlot(this.editor.targetKind, this.editor.targetSlot);
    this.emit('imported');
  }

  exportSyxBank(bank) {
    const frames = [];
    if (bank === 'patches' || bank === 'all') {
      this.sendList.patches.forEach((p, i) => {
        if (p) frames.push(encodeFrame(CMD_DUMP_PATCH, i, encodePatchPreset(p)));
      });
    }
    if (bank === 'chords' || bank === 'all') {
      this.sendList.chords.forEach((c, i) => {
        if (c) frames.push(encodeFrame(CMD_DUMP_CHORD, i, encodeChordPreset(c)));
      });
    }
    if (bank === 'snapshots' || bank === 'all') {
      this.sendList.snapshots.forEach((arr, m) => {
        arr.forEach((s, i) => {
          if (s) frames.push(encodeFrame(CMD_DUMP_SNAP, (m << 3) | i, encodeSnapshotPreset(s)));
        });
      });
    }
    return concatSyxMessages(frames);
  }

  exportSingleChordSyx() {
    const preset = {
      type: 'chord',
      name: this.editor.name,
      chordMap: this.editor.chordMap,
    };
    return encodeFrame(CMD_DUMP_CHORD, this.editor.targetSlot & 0x7F, encodeChordPreset(preset));
  }

  _saveLocalDebounced() {
    clearTimeout(this._saveTimer);
    this._saveTimer = setTimeout(() => {
      try {
        localStorage.setItem(STORAGE_KEY, this.exportJsonBackup());
      } catch {
        // quota exceeded or disabled
      }
    }, 500);
  }

  _loadLocal() {
    try {
      const saved = localStorage.getItem(STORAGE_KEY);
      if (!saved) return;
      const data = JSON.parse(saved);
      if (data.format === 'chord-occupanther-bank' && data.schemaVersion === PRESET_SCHEMA_VERSION) {
        this.importJsonBackup(saved);
      }
    } catch {
      // ignore corrupted localStorage
    }
  }
}

export const store = new AppStore();
