/* SPDX-License-Identifier: GPL-3.0-only */
/* Cross-language C <-> JavaScript interop parity test.
 * Verifies web/js/protocol.js matches firmware/src/sysex.c & preset_manager.c byte-for-byte,
 * and web/js/chord_theory.js matches firmware/src/chord_recognizer.h & chord_mapper.h character-for-character.
 */
import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import {
  CMD_INFO,
  CMD_DUMP_CHORD,
  CMD_DUMP_PATCH,
  CMD_DUMP_SNAP,
  CMD_LIST_RESP,
  CMD_ACK,
  calculatePresetChecksum,
  encodeFrame,
  decodeFrame,
  encodeChordPreset,
  decodeChordPreset,
  encodePatchPreset,
  decodePatchPreset,
  encodeSnapshotPreset,
  decodeSnapshotPreset,
  decodeInfoPayload,
  decodeListPage,
  decodeAckPayload,
  splitSyxFile,
  concatSyxMessages,
  parseSyxBank,
} from '../web/js/protocol.js';
import {
  chordName,
  factoryChordMap,
  shortcutInvertOctave,
  shortcutThirdSus,
  shortcutFifth,
  shortcutExt,
  harmonizeTable,
  tileOctaveAcrossRange,
} from '../web/js/chord_theory.js';

function hexToBytes(hex) {
  const out = new Uint8Array(hex.length / 2);
  for (let i = 0; i < out.length; i++) out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  return out;
}

function bytesEqual(a, b) {
  assert.equal(a.length, b.length, `Length mismatch: JS=${a.length} C=${b.length}`);
  for (let i = 0; i < a.length; i++) {
    assert.equal(a[i], b[i], `Byte mismatch at offset ${i}: JS=0x${a[i].toString(16)} C=0x${b[i].toString(16)}`);
  }
}

const goldenJson = execFileSync('./build/host/sysex_test', ['--dump-golden'], { encoding: 'utf8' });
const g = JSON.parse(goldenJson);

// 1. INFO frame decoding
const infoFrame = decodeFrame(hexToBytes(g.info_frame));
assert.equal(infoFrame.cmd, CMD_INFO);
const info = decodeInfoPayload(infoFrame.raw);
assert.equal(info.schemaVersion, 3);
assert.equal(info.patchCount, 64);
assert.equal(info.chordCount, 32);
assert.equal(info.moduleCount, 6);
assert.equal(info.snapPerModule, 8);
assert.equal(info.triggerFirst, 48);
assert.equal(info.triggerLast, 84);
assert.equal(info.patchBytes, 348);
assert.equal(info.chordBytes, 176);
assert.equal(info.snapBytes, 56);

// 2. Chord preset byte-for-byte parity (struct + checksum + full F0..F7 frame)
const chordRawC = hexToBytes(g.chord_raw);
const chordFrameC = hexToBytes(g.chord_frame);
assert.equal(calculatePresetChecksum(chordRawC), g.chord_checksum);
const decodedChord = decodeChordPreset(chordRawC);
const reencodedChord = encodeChordPreset(decodedChord);
bytesEqual(reencodedChord, chordRawC);
bytesEqual(encodeFrame(CMD_DUMP_CHORD, 0, reencodedChord), chordFrameC);

// Verify factoryChordMap matches C byte-for-byte
const jsFactory = factoryChordMap();
assert.deepEqual(jsFactory, decodedChord.chordMap);

// 3. Patch preset byte-for-byte parity
const patchRawC = hexToBytes(g.patch_raw);
const patchFrameC = hexToBytes(g.patch_frame);
assert.equal(calculatePresetChecksum(patchRawC), g.patch_checksum);
const decodedPatch = decodePatchPreset(patchRawC);
const reencodedPatch = encodePatchPreset(decodedPatch);
bytesEqual(reencodedPatch, patchRawC);
bytesEqual(encodeFrame(CMD_DUMP_PATCH, 0, reencodedPatch), patchFrameC);

// 4. Snapshot preset byte-for-byte parity
const snapRawC = hexToBytes(g.snap_raw);
const snapFrameC = hexToBytes(g.snap_frame);
assert.equal(calculatePresetChecksum(snapRawC), g.snap_checksum);
const decodedSnap = decodeSnapshotPreset(snapRawC);
const reencodedSnap = encodeSnapshotPreset(decodedSnap);
bytesEqual(reencodedSnap, snapRawC);
bytesEqual(encodeFrame(CMD_DUMP_SNAP, (1 << 3) | 2, reencodedSnap), snapFrameC);

// 5. ACK + LIST_RESP page 0
const ackFrame = decodeFrame(hexToBytes(g.ack_frame));
assert.equal(ackFrame.cmd, CMD_ACK);
const ack = decodeAckPayload(ackFrame.raw);
assert.equal(ack.status, 0);

const listFrame = decodeFrame(hexToBytes(g.list0_frame));
assert.equal(listFrame.cmd, CMD_LIST_RESP);
const listPage = decodeListPage(listFrame.raw);
assert.equal(listPage.length, 16);
assert.equal(listPage[0].used, true);
assert.equal(listPage[0].name.trim(), 'INIT PATCH');
assert.equal(listPage[1].used, false);

// 6. .syx multi-message concat/split/parse round-trip
const bankSyx = concatSyxMessages([patchFrameC, chordFrameC, snapFrameC]);
assert.equal(splitSyxFile(bankSyx).length, 3);
const parsed = parseSyxBank(bankSyx);
assert.equal(parsed.errors.length, 0);
assert.equal(parsed.items.length, 3);
assert.equal(parsed.items[0].preset.type, 'patch');
assert.equal(parsed.items[1].preset.type, 'chord');
assert.equal(parsed.items[2].preset.type, 'snapshot');

// 7. Chord recognizer 1:1 parity against C chord_name()
for (const v of g.chord_names) {
  assert.equal(chordName(v.notes), v.name, `chordName mismatch for [${v.notes}]`);
}

// 8. Hardware shortcut 1:1 parity against chord_mapper.h
const c4Factory = jsFactory[60 - 48];
const invUp = shortcutInvertOctave(c4Factory, 1);
assert.deepEqual(invUp, g.shortcuts.inv_up);
const invDn = shortcutInvertOctave(invUp, -1);
assert.deepEqual(invDn, g.shortcuts.inv_dn);
const thirdUp = shortcutThirdSus(invDn, 60, 1);
assert.deepEqual(thirdUp, g.shortcuts.third_up);
const fifthUp = shortcutFifth(thirdUp, 60, 1);
assert.deepEqual(fifthUp, g.shortcuts.fifth_up);
const extUp = shortcutExt(fifthUp, 60, 1);
assert.deepEqual(extUp, g.shortcuts.ext_up);

// 9. Harmonizer & 1-octave tiler sanity checks
const harm = harmonizeTable(jsFactory, {
  rootPc: 0,
  scaleId: 'major',
  style: 'seventh',
  voiceLeading: 'parallel',
  scope: 'all37',
  nonScalePolicy: 'untouched',
});
assert.equal(chordName(harm[60 - 48]), 'Cmaj7');
assert.equal(chordName(harm[62 - 48]), 'Dm7');
assert.equal(chordName(harm[67 - 48]), 'G7');
assert.equal(chordName(harm[71 - 48]), 'Bm7b5');

const tiled = tileOctaveAcrossRange(harm, 60);
assert.deepEqual(tiled[48 - 48], tiled[60 - 48].map((n) => (n < 0 ? -1 : n - 12)));
assert.deepEqual(tiled[72 - 48], tiled[60 - 48].map((n) => (n < 0 ? -1 : n + 12)));

console.log(`C <-> JS interop parity passed (${g.chord_names.length} chord vectors, all struct/frame codecs exact)!`);
