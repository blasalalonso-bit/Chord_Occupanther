/* SPDX-License-Identifier: GPL-3.0-only */
/* Web MIDI API client for Chord Occupanther bidirectional SysEx sync,
 * live auditioning, batch flash commit, MIDI Learn, and Follow Hardware Key.
 */

import {
  CMD_PING,
  CMD_INFO,
  CMD_LIST_REQ,
  CMD_LIST_RESP,
  CMD_DUMP_PATCH,
  CMD_DUMP_CHORD,
  CMD_DUMP_SNAP,
  CMD_GET_PATCH,
  CMD_GET_CHORD,
  CMD_GET_SNAP,
  CMD_PUT_PATCH,
  CMD_PUT_CHORD,
  CMD_PUT_SNAP,
  CMD_DELETE,
  CMD_COMMIT_FLASH,
  CMD_ACK,
  SYSEX_SLOT_ACTIVE,
  SYSEX_OK,
  LIST_PAGE_COUNT,
  TOTAL_PATCH_PRESETS,
  TOTAL_CHORD_PRESETS,
  TOTAL_MODULES,
  TOTAL_SNAPSHOT_PRESETS,
  encodeFrame,
  decodeFrame,
  encodePatchPreset,
  encodeChordPreset,
  encodeSnapshotPreset,
  decodePatchPreset,
  decodeChordPreset,
  decodeSnapshotPreset,
  decodeInfoPayload,
  decodeListPage,
  decodeAckPayload,
} from './protocol.js';

const PORT_RE = /fm-1|smk|elite|mke-p37|felucca|dinghy|chord|occupanther|sinco|usb-midi/i;

export class MidiLink {
  constructor() {
    this.access = null;
    this.inputs = [];
    this.outputs = [];
    this.selectedInputId = '';
    this.selectedOutputId = '';
    this.learnInputId = '';
    this.connected = false;
    this.deviceInfo = null;
    this.pending = null;
    this.queue = Promise.resolve();

    this.onStatusChange = () => {};
    this.onPortsChange = () => {};
    this.onLearnNote = () => {};
    this.onHardwareNote = () => {};
    this.onLog = () => {};
  }

  static checkSupport() {
    if (window.location.protocol === 'file:') {
      return {
        ok: false,
        reason: 'Web MIDI and offline PWA installation are blocked on file:// URLs. Open the hosted HTTPS app once online to install it for offline use, or run "python3 -m http.server -d web --bind 127.0.0.1 8080" and open http://localhost:8080 for local development.',
      };
    }
    if (!navigator.requestMIDIAccess) {
      return {
        ok: false,
        reason: 'This browser does not support Web MIDI. Use Chrome, Edge, Brave, or Opera for live USB sync. Offline editing and .syx/.json export still work.',
      };
    }
    return { ok: true, reason: '' };
  }

  async init() {
    const sup = MidiLink.checkSupport();
    if (!sup.ok) return sup;

    try {
      this.access = await navigator.requestMIDIAccess({ sysex: true });
    } catch (err) {
      return { ok: false, reason: `Web MIDI SysEx permission denied: ${err.message}` };
    }
    this.access.onstatechange = () => this._refreshPorts();
    this._refreshPorts(true);
    return { ok: true, reason: '' };
  }

  _refreshPorts(autoPick = false) {
    if (!this.access) return;
    this.inputs = Array.from(this.access.inputs.values());
    this.outputs = Array.from(this.access.outputs.values());

    if (autoPick || !this.inputs.some((p) => p.id === this.selectedInputId)) {
      const matchIn = this.inputs.find((p) => PORT_RE.test(p.name || ''));
      this.selectedInputId = matchIn?.id ?? this.inputs[0]?.id ?? '';
    }
    if (autoPick || !this.outputs.some((p) => p.id === this.selectedOutputId)) {
      const matchOut = this.outputs.find((p) => PORT_RE.test(p.name || ''));
      this.selectedOutputId = matchOut?.id ?? this.outputs[0]?.id ?? '';
    }
    if (this.learnInputId && !this.inputs.some((p) => p.id === this.learnInputId)) {
      this.learnInputId = '';
    }

    this._bindListeners();
    this.onPortsChange({
      inputs: this.inputs,
      outputs: this.outputs,
      selectedInputId: this.selectedInputId,
      selectedOutputId: this.selectedOutputId,
      learnInputId: this.learnInputId,
    });
  }

  selectPorts(inputId, outputId, learnInputId = this.learnInputId) {
    this.selectedInputId = inputId;
    this.selectedOutputId = outputId;
    this.learnInputId = learnInputId;
    this._bindListeners();
  }

  _bindListeners() {
    for (const inp of this.inputs) inp.onmidimessage = null;

    const mainIn = this.inputs.find((p) => p.id === this.selectedInputId);
    if (mainIn) {
      mainIn.onmidimessage = (ev) => this._handleMidiMessage(ev.data, true);
    }

    if (this.learnInputId && this.learnInputId !== this.selectedInputId) {
      const learnIn = this.inputs.find((p) => p.id === this.learnInputId);
      if (learnIn) {
        learnIn.onmidimessage = (ev) => this._handleMidiMessage(ev.data, false);
      }
    }
  }

  _handleMidiMessage(data, isHardwarePort) {
    if (!data || data.length === 0) return;
    const status = data[0];

    if (status === 0xF0 && isHardwarePort) {
      const frame = decodeFrame(data);
      if (!frame) return;
      if (this.pending && this.pending.expectedCmds.includes(frame.cmd)) {
        const p = this.pending;
        this.pending = null;
        clearTimeout(p.timer);
        p.resolve(frame);
      }
      return;
    }

    const type = status & 0xF0;
    if (type === 0x90 || type === 0x80) {
      const note = data[1] & 0x7F;
      const vel = data[2] & 0x7F;
      const isOn = type === 0x90 && vel > 0;
      const isLearnSource = this.learnInputId
        ? (!isHardwarePort || this.learnInputId === this.selectedInputId)
        : isHardwarePort;
      if (isLearnSource) this.onLearnNote({ note, vel, isOn });
      if (isHardwarePort) this.onHardwareNote({ note, vel, isOn });
    }
  }

  getOutput() {
    return this.outputs.find((p) => p.id === this.selectedOutputId) ?? null;
  }

  _sendRaw(bytes) {
    const out = this.getOutput();
    if (!out) throw new Error('No MIDI output port selected');
    out.send(Array.from(bytes));
  }

  request(cmd, arg0, rawPayload, expectedCmds, timeoutMs = 1500, retries = 1) {
    const run = async () => {
      const frame = encodeFrame(cmd, arg0, rawPayload);
      for (let attempt = 0; attempt <= retries; attempt++) {
        try {
          return await new Promise((resolve, reject) => {
            const timer = setTimeout(() => {
              if (this.pending && this.pending.timer === timer) {
                this.pending = null;
              }
              reject(new Error(`Timeout waiting for reply to 0x${cmd.toString(16)}`));
            }, timeoutMs);
            this.pending = { expectedCmds, resolve, reject, timer };
            try {
              this._sendRaw(frame);
            } catch (err) {
              clearTimeout(timer);
              this.pending = null;
              reject(err);
            }
          });
        } catch (err) {
          if (attempt === retries) throw err;
        }
      }
      throw new Error('Request failed');
    };

    const next = this.queue.then(run, run);
    this.queue = next.catch(() => {});
    return next;
  }

  async connectAndPing() {
    if (!this.access) {
      const initRes = await this.init();
      if (!initRes.ok) throw new Error(initRes.reason);
    }
    if (!this.getOutput()) {
      throw new Error('No FM-1 / SMK-37 MIDI output selected');
    }
    const resp = await this.request(CMD_PING, 0, null, [CMD_INFO], 1500, 1);
    const info = decodeInfoPayload(resp.raw);
    this.deviceInfo = info;
    this.connected = true;
    this.onStatusChange({ connected: true, info });
    this.onLog(`Connected: ${info.boardName} (Schema v${info.schemaVersion}, ${info.patchCount}p/${info.chordCount}c)`);
    return info;
  }

  disconnect() {
    this.connected = false;
    this.deviceInfo = null;
    if (this.pending) {
      clearTimeout(this.pending.timer);
      this.pending.reject(new Error('Disconnected'));
      this.pending = null;
    }
    this.onStatusChange({ connected: false, info: null });
  }

  async pullDirectory(onProgress) {
    const patches = [];
    const chords = [];
    const snapshots = Array.from({ length: TOTAL_MODULES }, () => []);

    for (let page = 0; page < LIST_PAGE_COUNT; page++) {
      const resp = await this.request(CMD_LIST_REQ, page, null, [CMD_LIST_RESP, CMD_ACK], 1500, 1);
      if (resp.cmd === CMD_ACK) {
        const ack = decodeAckPayload(resp.raw);
        throw new Error(`Directory page ${page} failed: ${ack.statusName}`);
      }
      const entries = decodeListPage(resp.raw);
      if (page < 4) {
        patches.push(...entries);
      } else if (page < 6) {
        chords.push(...entries);
      } else {
        for (let i = 0; i < entries.length; i++) {
          const lin = (page - 6) * 16 + i;
          const mod = Math.floor(lin / TOTAL_SNAPSHOT_PRESETS);
          if (mod < TOTAL_MODULES) snapshots[mod].push(entries[i]);
        }
      }
      if (onProgress) onProgress({ step: page + 1, total: LIST_PAGE_COUNT, label: `Directory ${page + 1}/${LIST_PAGE_COUNT}` });
    }
    return {
      patches: patches.slice(0, TOTAL_PATCH_PRESETS),
      chords: chords.slice(0, TOTAL_CHORD_PRESETS),
      snapshots,
    };
  }

  async pullPatch(slot) {
    const resp = await this.request(CMD_GET_PATCH, slot, null, [CMD_DUMP_PATCH, CMD_ACK], 2000, 1);
    if (resp.cmd === CMD_ACK) {
      const ack = decodeAckPayload(resp.raw);
      if (ack.status === 0x02) return null; // EMPTY
      throw new Error(`Get patch ${slot} failed: ${ack.statusName}`);
    }
    return decodePatchPreset(resp.raw);
  }

  async pullChord(slot) {
    const resp = await this.request(CMD_GET_CHORD, slot, null, [CMD_DUMP_CHORD, CMD_ACK], 2000, 1);
    if (resp.cmd === CMD_ACK) {
      const ack = decodeAckPayload(resp.raw);
      if (ack.status === 0x02) return null;
      throw new Error(`Get chord ${slot} failed: ${ack.statusName}`);
    }
    return decodeChordPreset(resp.raw);
  }

  async pullSnapshot(mod, slot) {
    const arg0 = ((mod & 0x07) << 3) | (slot & 0x07);
    const resp = await this.request(CMD_GET_SNAP, arg0, null, [CMD_DUMP_SNAP, CMD_ACK], 2000, 1);
    if (resp.cmd === CMD_ACK) {
      const ack = decodeAckPayload(resp.raw);
      if (ack.status === 0x02) return null;
      throw new Error(`Get snapshot ${mod}:${slot} failed: ${ack.statusName}`);
    }
    return decodeSnapshotPreset(resp.raw);
  }

  async pullAll(onProgress) {
    const dir = await this.pullDirectory(onProgress);
    const patches = Array(TOTAL_PATCH_PRESETS).fill(null);
    const chords = Array(TOTAL_CHORD_PRESETS).fill(null);
    const snapshots = Array.from({ length: TOTAL_MODULES }, () => Array(TOTAL_SNAPSHOT_PRESETS).fill(null));

    const jobs = [];
    dir.patches.forEach((e, i) => { if (e.used) jobs.push({ kind: 'patch', i }); });
    dir.chords.forEach((e, i) => { if (e.used) jobs.push({ kind: 'chord', i }); });
    dir.snapshots.forEach((arr, m) => arr.forEach((e, s) => { if (e.used) jobs.push({ kind: 'snap', m, s }); }));

    for (let idx = 0; idx < jobs.length; idx++) {
      const job = jobs[idx];
      if (job.kind === 'patch') {
        patches[job.i] = await this.pullPatch(job.i);
      } else if (job.kind === 'chord') {
        chords[job.i] = await this.pullChord(job.i);
      } else {
        snapshots[job.m][job.s] = await this.pullSnapshot(job.m, job.s);
      }
      if (onProgress) onProgress({ step: idx + 1, total: jobs.length, label: `Pulling ${job.kind} ${idx + 1}/${jobs.length}` });
    }
    return { patches, chords, snapshots };
  }

  async auditionChord(chordPreset) {
    const raw = encodeChordPreset(chordPreset);
    const resp = await this.request(CMD_PUT_CHORD, SYSEX_SLOT_ACTIVE, raw, [CMD_ACK], 1500, 1);
    const ack = decodeAckPayload(resp.raw);
    if (ack.status !== SYSEX_OK) throw new Error(`Audition chord failed: ${ack.statusName}`);
    return ack;
  }

  async auditionPatch(patchPreset) {
    const raw = encodePatchPreset(patchPreset);
    const resp = await this.request(CMD_PUT_PATCH, SYSEX_SLOT_ACTIVE, raw, [CMD_ACK], 2000, 1);
    const ack = decodeAckPayload(resp.raw);
    if (ack.status !== SYSEX_OK) throw new Error(`Audition patch failed: ${ack.statusName}`);
    return ack;
  }

  sendNotePreview(midiNote, durationMs = 550) {
    if (!this.connected) return;
    const out = this.getOutput();
    if (!out) return;
    const ch = this.deviceInfo?.activeMidiCh ? Math.max(0, Math.min(15, this.deviceInfo.activeMidiCh - 1)) : 0;
    const n = midiNote & 0x7F;
    out.send([0x90 | ch, n, 100]);
    setTimeout(() => {
      try {
        out.send([0x80 | ch, n, 0]);
      } catch {
        // port closed
      }
    }, durationMs);
  }

  async sendBatch(operations, onProgress) {
    const total = operations.length + 1;
    for (let i = 0; i < operations.length; i++) {
      const op = operations[i];
      let resp;
      if (op.op === 'put_patch') {
        resp = await this.request(CMD_PUT_PATCH, op.slot, encodePatchPreset(op.preset), [CMD_ACK], 2000, 1);
      } else if (op.op === 'put_chord') {
        resp = await this.request(CMD_PUT_CHORD, op.slot, encodeChordPreset(op.preset), [CMD_ACK], 2000, 1);
      } else if (op.op === 'put_snap') {
        const arg0 = ((op.mod & 0x07) << 3) | (op.slot & 0x07);
        resp = await this.request(CMD_PUT_SNAP, arg0, encodeSnapshotPreset(op.preset), [CMD_ACK], 2000, 1);
      } else if (op.op === 'delete') {
        const bankByte = op.bank === 'patch' ? 0 : op.bank === 'chord' ? 1 : 2;
        const slotByte = op.bank === 'snap' ? ((op.mod << 3) | op.slot) : op.slot;
        resp = await this.request(CMD_DELETE, bankByte, new Uint8Array([slotByte]), [CMD_ACK], 1500, 1);
      } else {
        continue;
      }
      const ack = decodeAckPayload(resp.raw);
      if (ack.status !== SYSEX_OK) {
        throw new Error(`Op ${op.label} failed: ${ack.statusName}`);
      }
      if (onProgress) onProgress({ step: i + 1, total, label: `Staging ${op.label}` });
    }

    if (onProgress) onProgress({ step: operations.length, total, label: 'Committing to FM-1 flash…' });
    const commitResp = await this.request(CMD_COMMIT_FLASH, 0x7F, null, [CMD_ACK], 8000, 0);
    const commitAck = decodeAckPayload(commitResp.raw);
    if (commitAck.status !== SYSEX_OK) {
      throw new Error(`Flash commit failed: ${commitAck.statusName}`);
    }
    if (onProgress) onProgress({ step: total, total, label: 'Saved to flash!' });
    return commitAck;
  }
}
