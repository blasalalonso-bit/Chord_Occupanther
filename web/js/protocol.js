/* SPDX-License-Identifier: GPL-3.0-only */
/* Chord Occupanther SysEx protocol & binary preset codec.
 * Byte-exact mirror of firmware/src/preset_manager.h, chord_mapper.h, and sysex.c.
 */

export const PRESET_SCHEMA_VERSION = 3;
export const PRESET_NAME_LEN = 16;
export const PRESET_FLAG_USED = 0x01;

export const TOTAL_PATCH_PRESETS = 64;
export const TOTAL_CHORD_PRESETS = 32;
export const TOTAL_MODULES = 6;
export const TOTAL_SNAPSHOT_PRESETS = 8;
export const PATCHES_PER_FLASH_SLOT = 16;

export const CHORD_TRIGGER_FIRST = 48; // C3
export const CHORD_TRIGGER_LAST = 84;  // C6
export const CHORD_TRIGGER_COUNT = CHORD_TRIGGER_LAST - CHORD_TRIGGER_FIRST + 1; // 37
export const CHORD_VOICE_COUNT = 4;
export const NOTE_NONE = -1;

export const CHORD_MAP_BYTES = 148;
export const MACROS_BYTES = 100;
export const PATCH_BYTES = 348;
export const CHORD_BYTES = 176;
export const SNAP_BYTES = 56;
export const LIST_ENTRY_BYTES = 17;
export const LIST_PAGE_ENTRIES = 16;
export const LIST_PAGE_COUNT = 9; // 0..3 patches, 4..5 chords, 6..8 snapshots

export const MODULE_NAMES = ['EDIT', 'FX', 'OSC', 'ENV', 'LFO', 'GLOBAL'];
export const PRESET_CAT_EDIT = 2;

export const SYSEX_HEADER = [0xF0, 0x7D, 0x43, 0x4F];

export const CMD_PING = 0x01;
export const CMD_INFO = 0x02;
export const CMD_LIST_REQ = 0x03;
export const CMD_LIST_RESP = 0x04;

export const CMD_DUMP_PATCH = 0x10;
export const CMD_DUMP_CHORD = 0x11;
export const CMD_DUMP_SNAP = 0x12;

export const CMD_GET_PATCH = 0x20;
export const CMD_GET_CHORD = 0x21;
export const CMD_GET_SNAP = 0x22;

export const CMD_PUT_PATCH = 0x30;
export const CMD_PUT_CHORD = 0x31;
export const CMD_PUT_SNAP = 0x32;
export const CMD_DELETE = 0x33;
export const CMD_COMMIT_FLASH = 0x34;

export const CMD_ACK = 0x7E;
export const SYSEX_SLOT_ACTIVE = 0x7F;

export const SYSEX_OK = 0x00;
export const SYSEX_ERR_NAMES = {
  0x00: 'OK',
  0x01: 'BAD_SLOT',
  0x02: 'EMPTY',
  0x03: 'BAD_LEN',
  0x04: 'BAD_SCHEMA',
  0x05: 'BAD_CHECKSUM',
  0x06: 'FLASH_FAIL',
  0x07: 'UNKNOWN_CMD',
};

export function normalizePresetName(name) {
  const raw = String(name ?? '');
  let out = '';
  for (let i = 0; i < PRESET_NAME_LEN; i++) {
    const ch = i < raw.length ? raw.charCodeAt(i) : 32;
    out += (ch >= 32 && ch <= 126) ? String.fromCharCode(ch) : ' ';
  }
  return out;
}

export function trimPresetName(name) {
  return String(name ?? '').replace(/\0.*$/, '').trimEnd();
}

export function writeNameBytes(buf, offset, name) {
  const padded = normalizePresetName(name);
  for (let i = 0; i < PRESET_NAME_LEN; i++) {
    buf[offset + i] = padded.charCodeAt(i);
  }
  buf[offset + PRESET_NAME_LEN] = 0;
}

export function readNameBytes(buf, offset) {
  let out = '';
  for (let i = 0; i < PRESET_NAME_LEN; i++) {
    const c = buf[offset + i];
    if (c === 0) break;
    out += (c >= 32 && c <= 126) ? String.fromCharCode(c) : ' ';
  }
  return out;
}

/* Exact rotational XOR checksum over data[0 .. len-3] with seed 0x5A3C */
export function calculatePresetChecksum(bytes, totalSize = bytes.length) {
  if (!bytes || totalSize <= 2) return 0;
  const len = totalSize - 2;
  let cs = 0x5A3C;
  for (let i = 0; i < len; i++) {
    cs = (((cs << 1) | (cs >>> 15)) ^ bytes[i]) & 0xFFFF;
  }
  return cs;
}

/* 7-bit packing matching firmware/src/sysex.c: 7 raw bytes -> 8 MIDI bytes */
export function pack7Bit(src) {
  const out = [];
  let idx = 0;
  while (idx < src.length) {
    let msb = 0;
    const chunkLen = Math.min(7, src.length - idx);
    const msbPos = out.length;
    out.push(0);
    for (let i = 0; i < chunkLen; i++) {
      const b = src[idx++] & 0xFF;
      out.push(b & 0x7F);
      if (b & 0x80) msb |= (1 << i);
    }
    out[msbPos] = msb;
  }
  return new Uint8Array(out);
}

/* 7-bit unpacking matching firmware/src/sysex.c: 8 MIDI bytes -> 7 raw bytes */
export function unpack7Bit(src) {
  const out = [];
  let idx = 0;
  while (idx < src.length) {
    const msb = src[idx++] & 0x7F;
    const chunkLen = Math.min(7, src.length - idx);
    for (let i = 0; i < chunkLen; i++) {
      let b = src[idx++] & 0x7F;
      if (msb & (1 << i)) b |= 0x80;
      out.push(b);
    }
  }
  return new Uint8Array(out);
}

/* Build wire frame: F0 7D 43 4F <CMD> <ARG0> <LEN_MSB> <LEN_LSB> <PACKED> <CHK7> F7 */
export function encodeFrame(cmd, arg0 = 0, rawBytes = null) {
  const raw = rawBytes ? (rawBytes instanceof Uint8Array ? rawBytes : new Uint8Array(rawBytes)) : new Uint8Array(0);
  const packed = raw.length ? pack7Bit(raw) : new Uint8Array(0);
  const frame = new Uint8Array(10 + packed.length);
  frame[0] = SYSEX_HEADER[0];
  frame[1] = SYSEX_HEADER[1];
  frame[2] = SYSEX_HEADER[2];
  frame[3] = SYSEX_HEADER[3];
  frame[4] = cmd & 0x7F;
  frame[5] = arg0 & 0x7F;
  frame[6] = (raw.length >>> 7) & 0x7F;
  frame[7] = raw.length & 0x7F;
  frame.set(packed, 8);
  let chk = 0;
  const end = 8 + packed.length;
  for (let i = 4; i < end; i++) chk ^= frame[i];
  frame[end] = chk & 0x7F;
  frame[end + 1] = 0xF7;
  return frame;
}

/* Parse wire frame (accepts full F0..F7) -> { cmd, arg0, raw } or null */
export function decodeFrame(bytes) {
  const p = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  if (p.length < 10) return null;
  if (p[0] !== 0xF0 || p[1] !== 0x7D || p[2] !== 0x43 || p[3] !== 0x4F || p[p.length - 1] !== 0xF7) {
    return null;
  }
  const chkPos = p.length - 2;
  let chk = 0;
  for (let i = 4; i < chkPos; i++) chk ^= p[i];
  if ((chk & 0x7F) !== (p[chkPos] & 0x7F)) {
    return null;
  }
  const cmd = p[4];
  const arg0 = p[5];
  const rawLen = ((p[6] & 0x7F) << 7) | (p[7] & 0x7F);
  const packed = p.subarray(8, chkPos);
  const raw = packed.length ? unpack7Bit(packed) : new Uint8Array(0);
  if (raw.length !== rawLen) {
    return null;
  }
  return { cmd, arg0, raw };
}

function writeChordMap(buf, offset, chordMap) {
  for (let t = 0; t < CHORD_TRIGGER_COUNT; t++) {
    const row = chordMap[t] ?? [NOTE_NONE, NOTE_NONE, NOTE_NONE, NOTE_NONE];
    for (let v = 0; v < CHORD_VOICE_COUNT; v++) {
      let n = row[v] ?? NOTE_NONE;
      if (n !== NOTE_NONE && (n < 21 || n > 108)) n = NOTE_NONE;
      buf[offset + t * 4 + v] = n & 0xFF;
    }
  }
}

function readChordMap(buf, offset) {
  const dv = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  const map = [];
  for (let t = 0; t < CHORD_TRIGGER_COUNT; t++) {
    map.push([
      dv.getInt8(offset + t * 4 + 0),
      dv.getInt8(offset + t * 4 + 1),
      dv.getInt8(offset + t * 4 + 2),
      dv.getInt8(offset + t * 4 + 3),
    ]);
  }
  return map;
}

export function cloneChordMap(chordMap) {
  return chordMap.map((row) => [row[0], row[1], row[2], row[3]]);
}

export function encodeChordPreset(preset) {
  const buf = new Uint8Array(CHORD_BYTES);
  const dv = new DataView(buf.buffer);
  writeNameBytes(buf, 0, preset.name ?? 'INIT CHORDS');
  buf[17] = PRESET_SCHEMA_VERSION;
  buf[18] = (preset.flags ?? PRESET_FLAG_USED) & 0xFF;
  buf[19] = 0;
  writeChordMap(buf, 20, preset.chordMap);
  const cs = calculatePresetChecksum(buf, CHORD_BYTES);
  dv.setUint16(174, cs, true);
  return buf;
}

export function decodeChordPreset(bytes) {
  const p = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  if (p.length !== CHORD_BYTES) throw new Error(`Invalid chord preset size: ${p.length}`);
  const dv = new DataView(p.buffer, p.byteOffset, p.byteLength);
  const version = p[17];
  const flags = p[18];
  const storedChk = dv.getUint16(174, true);
  const calcChk = calculatePresetChecksum(p, CHORD_BYTES);
  if (version !== PRESET_SCHEMA_VERSION) throw new Error(`Unsupported chord schema v${version}`);
  if (storedChk !== calcChk) throw new Error('Chord preset checksum mismatch');
  return {
    type: 'chord',
    name: readNameBytes(p, 0),
    version,
    flags,
    chordMap: readChordMap(p, 20),
    checksum: storedChk,
  };
}

export function encodePatchPreset(preset) {
  const buf = new Uint8Array(PATCH_BYTES);
  const dv = new DataView(buf.buffer);
  if (preset.rawBytes && preset.rawBytes.length === PATCH_BYTES) {
    buf.set(preset.rawBytes);
  }
  writeNameBytes(buf, 0, preset.name ?? 'INIT PATCH');
  buf[17] = PRESET_SCHEMA_VERSION;
  buf[18] = (preset.flags ?? PRESET_FLAG_USED) & 0xFF;
  buf[19] = 0;
  if (Array.isArray(preset.synthParameters) && preset.synthParameters.length === 38) {
    for (let i = 0; i < 38; i++) {
      dv.setInt16(20 + i * 2, preset.synthParameters[i] | 0, true);
    }
  } else if (!preset.rawBytes) {
    // Sensible INIT PATCH defaults matching firmware/src/preset_manager.c
    for (let k = 0; k < 4; k++) {
      dv.setInt16(20 + (12 + k) * 2, 36, true); // level
      dv.setInt16(20 + (16 + k) * 2, 24, true); // pan
      dv.setInt16(20 + (24 + k) * 2, 24, true); // release
    }
    dv.setInt16(20 + 28 * 2, 20, true);                 // delay_ms
    dv.setInt16(20 + 30 * 2, 48 | (48 << 8), true);     // V1/V2 cutoff
    dv.setInt16(20 + 31 * 2, 48 | (48 << 8), true);     // V3/V4 cutoff
    dv.setInt16(20 + 34 * 2, 1 | (1 << 4), true);       // LFO1/2 Tri
    dv.setInt16(20 + 35 * 2, 20 | (40 << 8), true);     // LFO1 2.0Hz, LFO2 4.0Hz
    dv.setInt16(20 + 37 * 2, 1, true);                  // MIDI ch 1
  }
  if (preset.chordMap) {
    writeChordMap(buf, 96, preset.chordMap);
  }
  if (preset.macrosBytes && preset.macrosBytes.length === MACROS_BYTES) {
    buf.set(preset.macrosBytes, 244);
  } else if (!preset.rawBytes) {
    // macro_system_init defaults: slot 0 CC11, slot 1 CC1
    buf[244] = 11;
    buf[294] = 1;
  }
  dv.setUint16(344, 0, true);
  const cs = calculatePresetChecksum(buf, PATCH_BYTES);
  dv.setUint16(346, cs, true);
  return buf;
}

export function decodePatchPreset(bytes) {
  const p = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  if (p.length !== PATCH_BYTES) throw new Error(`Invalid patch preset size: ${p.length}`);
  const dv = new DataView(p.buffer, p.byteOffset, p.byteLength);
  const version = p[17];
  const flags = p[18];
  const storedChk = dv.getUint16(346, true);
  const calcChk = calculatePresetChecksum(p, PATCH_BYTES);
  if (version !== PRESET_SCHEMA_VERSION) throw new Error(`Unsupported patch schema v${version}`);
  if (storedChk !== calcChk) throw new Error('Patch preset checksum mismatch');
  const synthParameters = [];
  for (let i = 0; i < 38; i++) synthParameters.push(dv.getInt16(20 + i * 2, true));
  const rawCopy = new Uint8Array(p);
  const macrosBytes = rawCopy.slice(244, 244 + MACROS_BYTES);
  return {
    type: 'patch',
    name: readNameBytes(p, 0),
    version,
    flags,
    synthParameters,
    chordMap: readChordMap(p, 96),
    macrosBytes,
    rawBytes: rawCopy,
    checksum: storedChk,
  };
}

export function encodeSnapshotPreset(preset) {
  const buf = new Uint8Array(SNAP_BYTES);
  const dv = new DataView(buf.buffer);
  writeNameBytes(buf, 0, preset.name ?? 'INIT SNAP');
  const mod = preset.moduleIndex ?? ((preset.moduleId ?? PRESET_CAT_EDIT) - PRESET_CAT_EDIT);
  buf[17] = (PRESET_CAT_EDIT + Math.max(0, Math.min(TOTAL_MODULES - 1, mod))) & 0xFF;
  buf[18] = (preset.flags ?? PRESET_FLAG_USED) & 0xFF;
  buf[19] = 0;
  for (let i = 0; i < 16; i++) {
    dv.setInt16(20 + i * 2, (preset.params?.[i] ?? 0) | 0, true);
  }
  dv.setUint16(52, 0, true);
  const cs = calculatePresetChecksum(buf, SNAP_BYTES);
  dv.setUint16(54, cs, true);
  return buf;
}

export function decodeSnapshotPreset(bytes) {
  const p = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  if (p.length !== SNAP_BYTES) throw new Error(`Invalid snapshot preset size: ${p.length}`);
  const dv = new DataView(p.buffer, p.byteOffset, p.byteLength);
  const moduleId = p[17];
  const flags = p[18];
  const storedChk = dv.getUint16(54, true);
  const calcChk = calculatePresetChecksum(p, SNAP_BYTES);
  if (moduleId < PRESET_CAT_EDIT || moduleId >= PRESET_CAT_EDIT + TOTAL_MODULES) {
    throw new Error(`Invalid snapshot moduleId: ${moduleId}`);
  }
  if (storedChk !== calcChk) throw new Error('Snapshot checksum mismatch');
  const params = [];
  for (let i = 0; i < 16; i++) params.push(dv.getInt16(20 + i * 2, true));
  return {
    type: 'snapshot',
    name: readNameBytes(p, 0),
    moduleId,
    moduleIndex: moduleId - PRESET_CAT_EDIT,
    flags,
    params,
    checksum: storedChk,
  };
}

export function decodeInfoPayload(raw) {
  if (!raw || raw.length !== 16) throw new Error('Invalid INFO payload length');
  const dv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
  return {
    schemaVersion: raw[0],
    boardId: raw[1],
    boardName: raw[1] === 1 ? 'SMK-37' : 'FM-1',
    patchCount: raw[2],
    chordCount: raw[3],
    moduleCount: raw[4],
    snapPerModule: raw[5],
    triggerFirst: raw[6],
    triggerLast: raw[7],
    patchBytes: dv.getUint16(8, true),
    chordBytes: dv.getUint16(10, true),
    snapBytes: dv.getUint16(12, true),
    protoVer: raw[14],
    activeMidiCh: raw[15],
  };
}

export function decodeListPage(raw) {
  if (!raw || raw.length !== LIST_PAGE_ENTRIES * LIST_ENTRY_BYTES) {
    throw new Error(`Invalid LIST_RESP payload length: ${raw?.length}`);
  }
  const entries = [];
  for (let i = 0; i < LIST_PAGE_ENTRIES; i++) {
    const off = i * LIST_ENTRY_BYTES;
    const flags = raw[off];
    const name = flags & PRESET_FLAG_USED ? readNameBytes(raw, off + 1) : '';
    entries.push({ flags, used: (flags & PRESET_FLAG_USED) !== 0, name });
  }
  return entries;
}

export function decodeAckPayload(raw) {
  if (!raw || raw.length < 3) throw new Error('Invalid ACK payload length');
  return {
    origCmd: raw[0],
    status: raw[1],
    statusName: SYSEX_ERR_NAMES[raw[1]] ?? `ERR_${raw[1]}`,
    extra: raw[2],
  };
}

/* Parse concatenated F0..F7 messages from a .syx binary buffer */
export function splitSyxFile(data) {
  const bytes = data instanceof Uint8Array ? data : new Uint8Array(data);
  const messages = [];
  let start = -1;
  for (let i = 0; i < bytes.length; i++) {
    const b = bytes[i];
    if (b === 0xF0) {
      start = i;
    } else if (b === 0xF7 && start >= 0) {
      messages.push(bytes.slice(start, i + 1));
      start = -1;
    }
  }
  return messages;
}

export function concatSyxMessages(frames) {
  let total = 0;
  for (const f of frames) total += f.length;
  const out = new Uint8Array(total);
  let pos = 0;
  for (const f of frames) {
    out.set(f, pos);
    pos += f.length;
  }
  return out;
}

export function parseSyxBank(data) {
  const messages = splitSyxFile(data);
  const items = [];
  const errors = [];
  messages.forEach((msg, idx) => {
    const frame = decodeFrame(msg);
    if (!frame) {
      errors.push(`Message #${idx + 1}: invalid frame or checksum`);
      return;
    }
    try {
      if (frame.cmd === CMD_DUMP_PATCH || frame.cmd === CMD_PUT_PATCH) {
        items.push({ slotHint: frame.arg0, preset: decodePatchPreset(frame.raw) });
      } else if (frame.cmd === CMD_DUMP_CHORD || frame.cmd === CMD_PUT_CHORD) {
        items.push({ slotHint: frame.arg0, preset: decodeChordPreset(frame.raw) });
      } else if (frame.cmd === CMD_DUMP_SNAP || frame.cmd === CMD_PUT_SNAP) {
        items.push({ slotHint: frame.arg0, preset: decodeSnapshotPreset(frame.raw) });
      }
    } catch (err) {
      errors.push(`Message #${idx + 1}: ${err.message}`);
    }
  });
  return { items, errors };
}

export function presetBytesEqual(a, b) {
  if (!a || !b) return a === b;
  if (a.type !== b.type) return false;
  if (a.type === 'chord') {
    const ba = encodeChordPreset(a);
    const bb = encodeChordPreset(b);
    return ba.every((v, i) => v === bb[i]);
  }
  if (a.type === 'patch') {
    const ba = encodePatchPreset(a);
    const bb = encodePatchPreset(b);
    return ba.every((v, i) => v === bb[i]);
  }
  if (a.type === 'snapshot') {
    const ba = encodeSnapshotPreset(a);
    const bb = encodeSnapshotPreset(b);
    return ba.every((v, i) => v === bb[i]);
  }
  return false;
}
