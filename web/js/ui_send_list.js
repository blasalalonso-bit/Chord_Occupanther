/* SPDX-License-Identifier: GPL-3.0-only */
/* Hardware Preset Send List & Library Manager.
 * Allows importing/pulling presets, dragging & reordering across hardware memory slots
 * (64 Patches in Flash Slots 0..3, 32 Chords in Slot 4, 6x8 Module Snapshots in Blob 0),
 * extracting chord maps from patches, inspecting diffs, and batch-sending to FM-1 flash.
 */

import {
  TOTAL_PATCH_PRESETS,
  TOTAL_CHORD_PRESETS,
  TOTAL_SNAPSHOT_PRESETS,
  PATCHES_PER_FLASH_SLOT,
  MODULE_NAMES,
  normalizePresetName,
  trimPresetName,
  parseSyxBank,
} from './protocol.js';
import { clonePreset, makeDefaultChordPreset, makeDefaultPatchPreset } from './state.js';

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

export class SendListUI {
  constructor(rootEl, store, midi, toast, downloadFile, onOpenChordEditor) {
    this.root = rootEl;
    this.store = store;
    this.midi = midi;
    this.toast = toast;
    this.downloadFile = downloadFile;
    this.onOpenChordEditor = onOpenChordEditor;
    this.search = '';
    this.changedOnly = true;
    this.dragPayload = null;
  }

  _bankType() {
    const tab = this.store.sendBankTab;
    return tab === 'patches' ? 'patch' : tab === 'chords' ? 'chord' : 'snapshot';
  }

  _diffBadge(diff) {
    const map = {
      synced: ['SYNCED', 'badge-synced'],
      modified: ['MODIFIED', 'badge-modified'],
      moved: ['MOVED', 'badge-moved'],
      new: ['NEW', 'badge-new'],
      clear: ['CLEAR', 'badge-clear'],
      empty: ['EMPTY', 'badge-empty'],
    };
    const [txt, cls] = map[diff] || map.empty;
    return el('span', { class: `diff-badge ${cls}`, text: txt });
  }

  render() {
    const tab = this.store.sendBankTab;
    const plan = this.store.computeSendPlan(this.changedOnly);
    const fullPlan = this.store.computeSendPlan(true);

    this.root.innerHTML = '';

    const importFile = el('input', {
      type: 'file',
      accept: '.syx,.SYX,.json',
      hidden: true,
      multiple: true,
      onchange: async (e) => {
        const files = Array.from(e.target.files || []);
        let added = 0;
        for (const f of files) {
          try {
            if (f.name.toLowerCase().endsWith('.json')) {
              const txt = await f.text();
              this.store.importJsonBackup(txt);
              this.toast(`Loaded backup ${f.name}`, 'ok');
            } else {
              const buf = new Uint8Array(await f.arrayBuffer());
              const { items, errors } = parseSyxBank(buf);
              items.forEach((it) => { this.store.addToLibrary(it.preset); added++; });
              if (errors.length) this.toast(`${errors.length} SysEx warning(s): ${errors[0]}`, 'warn');
            }
          } catch (err) {
            this.toast(`Import failed: ${err.message}`, 'err');
          }
        }
        if (added > 0) this.toast(`Added ${added} preset(s) to Library`, 'ok');
        e.target.value = '';
        this.render();
      },
    });

    // Sub-tabs
    const bankBar = el('div', { class: 'panel sl-bankbar' }, [
      el('div', { class: 'btn-group' }, [
        el('button', {
          id: 'sl-tab-patches',
          class: 'btn' + (tab === 'patches' ? ' btn-primary' : ''),
          text: 'Patches (00–63)',
          onclick: () => { this.store.sendBankTab = 'patches'; this.render(); },
        }),
        el('button', {
          id: 'sl-tab-chords',
          class: 'btn' + (tab === 'chords' ? ' btn-primary' : ''),
          text: 'Chord Snapshots (00–31)',
          onclick: () => { this.store.sendBankTab = 'chords'; this.render(); },
        }),
        el('button', {
          id: 'sl-tab-snapshots',
          class: 'btn' + (tab === 'snapshots' ? ' btn-primary' : ''),
          text: 'Module Snapshots (6×8)',
          onclick: () => { this.store.sendBankTab = 'snapshots'; this.render(); },
        }),
      ]),
      el('div', { class: 'sl-bankbar-actions' }, [
        el('button', {
          class: 'btn btn-ghost',
          text: 'Import .syx / .json',
          onclick: () => importFile.click(),
        }),
        importFile,
        el('button', {
          class: 'btn btn-ghost',
          text: 'Export Bank .syx',
          onclick: () => {
            const bytes = this.store.exportSyxBank(tab);
            this.downloadFile(bytes, `chord_occupanther_${tab}.syx`, 'application/octet-stream');
            this.toast(`Exported ${tab}.syx (${bytes.length} B)`, 'ok');
          },
        }),
      ]),
    ]);

    // Split layout: Library (left) | Hardware Send List (right)
    const split = el('div', { class: 'sl-split' }, [
      this._buildLibraryPanel(),
      this._buildSendListPanel(),
    ]);

    // Sticky Send Action Bar
    const stickyBar = el('div', { class: 'panel sl-sticky-bar' }, [
      el('div', { class: 'sl-plan-summary' }, [
        el('strong', { class: 'mono', text: `${plan.ops.length} op(s)` }),
        el('span', {
          class: 'hint-text',
          text: plan.dirtyFlashAreas.length
            ? `Flash writes: ${plan.dirtyFlashAreas.join(', ')} (1 erase each)`
            : `No pending hardware changes (${fullPlan.ops.length} diff)`,
        }),
      ]),
      el('div', { class: 'sl-bar-controls' }, [
        el('label', { class: 'toggle-chip' + (this.changedOnly ? ' active' : '') }, [
          el('input', {
            type: 'checkbox',
            checked: this.changedOnly,
            onchange: (e) => { this.changedOnly = e.target.checked; this.render(); },
          }),
          'Changed Only',
        ]),
        el('button', {
          id: 'sl-send-fm1-btn',
          class: 'btn btn-primary',
          text: 'Send to FM-1 Flash…',
          disabled: plan.ops.length === 0,
          onclick: () => this._openSendConfirmModal(plan),
        }),
      ]),
    ]);

    this.root.append(bankBar, split, stickyBar);
  }

  _buildLibraryPanel() {
    const typeFilter = this._bankType();
    const filtered = this.store.library.filter((p) => {
      if (p.type !== typeFilter) return false;
      if (typeFilter === 'snapshot' && p.moduleIndex !== this.store.sendSnapMod) return false;
      if (this.search && !p.name.toLowerCase().includes(this.search.toLowerCase())) return false;
      return true;
    });

    const list = el('div', { class: 'sl-library-list' });
    if (filtered.length === 0) {
      list.append(el('div', {
        class: 'empty-state',
        text: `No ${typeFilter} presets in Library yet. Pull from FM-1, import a .syx file, or save a slot here.`,
      }));
    } else {
      filtered.forEach((p) => {
        list.append(el('div', {
          class: 'sl-lib-item',
          draggable: true,
          ondragstart: (e) => {
            this.dragPayload = { source: 'library', preset: p };
            e.dataTransfer.effectAllowed = 'copy';
          },
        }, [
          el('div', { class: 'sl-lib-name mono', text: trimPresetName(p.name) || '(unnamed)' }),
          el('div', { class: 'btn-group' }, [
            el('button', {
              class: 'btn btn-xs',
              text: '+ Place',
              title: 'Place into first empty slot in Send List',
              onclick: () => this._placeInFirstEmpty(p),
            }),
            el('button', {
              class: 'btn btn-xs btn-danger-ghost',
              text: '×',
              onclick: () => {
                this.store.library = this.store.library.filter((x) => x.uid !== p.uid);
                this.store.emit('library');
              },
            }),
          ]),
        ]));
      });
    }

    return el('div', { class: 'panel sl-library-panel' }, [
      el('div', { class: 'panel-head-inline' }, [
        el('span', { class: 'section-title', text: 'Library Pool' }),
        el('button', {
          class: 'btn btn-xs',
          text: '+ New',
          onclick: () => {
            if (typeFilter === 'chord') this.store.addToLibrary(makeDefaultChordPreset('NEW CHORDS'));
            else if (typeFilter === 'patch') this.store.addToLibrary(makeDefaultPatchPreset('NEW PATCH'));
            else this.store.addToLibrary({
              type: 'snapshot',
              name: 'NEW SNAP',
              moduleIndex: this.store.sendSnapMod,
              params: new Array(16).fill(0),
            });
          },
        }),
      ]),
      el('input', {
        type: 'search',
        class: 'ctrl-input',
        placeholder: 'Filter library…',
        value: this.search,
        oninput: (e) => { this.search = e.target.value; this.render(); },
      }),
      list,
    ]);
  }

  _placeInFirstEmpty(preset) {
    const tab = this.store.sendBankTab;
    const mod = this.store.sendSnapMod;
    if (tab === 'patches') {
      const idx = this.store.sendList.patches.findIndex((x) => !x);
      if (idx < 0) return this.toast('All 64 patch slots are occupied', 'warn');
      this.store.sendList.patches[idx] = clonePreset(preset);
    } else if (tab === 'chords') {
      const idx = this.store.sendList.chords.findIndex((x) => !x);
      if (idx < 0) return this.toast('All 32 chord slots are occupied', 'warn');
      this.store.sendList.chords[idx] = clonePreset(preset);
    } else {
      const idx = this.store.sendList.snapshots[mod].findIndex((x) => !x);
      if (idx < 0) return this.toast(`All 8 ${MODULE_NAMES[mod]} snapshot slots are occupied`, 'warn');
      this.store.sendList.snapshots[mod][idx] = clonePreset(preset);
    }
    this.store.emit('sendlist');
  }

  _buildSendListPanel() {
    const tab = this.store.sendBankTab;
    const mod = this.store.sendSnapMod;
    const container = el('div', { class: 'panel sl-slots-panel' });

    if (tab === 'snapshots') {
      container.append(el('div', { class: 'mod-subtabs' }, MODULE_NAMES.map((mName, mIdx) => el('button', {
        class: 'btn btn-xs' + (mIdx === mod ? ' pill-on' : ''),
        text: mName,
        onclick: () => { this.store.sendSnapMod = mIdx; this.render(); },
      }))));
    }

    const bankKey = tab === 'patches' ? 'patch' : tab === 'chords' ? 'chord' : 'snap';
    const arr = tab === 'patches'
      ? this.store.sendList.patches
      : tab === 'chords'
        ? this.store.sendList.chords
        : this.store.sendList.snapshots[mod];
    const maxSlots = tab === 'patches' ? TOTAL_PATCH_PRESETS : tab === 'chords' ? TOTAL_CHORD_PRESETS : TOTAL_SNAPSHOT_PRESETS;

    const list = el('div', { class: 'sl-slots-list' });
    for (let s = 0; s < maxSlots; s++) {
      if (tab === 'patches' && s % PATCHES_PER_FLASH_SLOT === 0) {
        const fs = Math.floor(s / PATCHES_PER_FLASH_SLOT);
        list.append(el('div', {
          class: 'flash-slot-divider mono',
          text: `FLASH SLOT ${fs} · PATCHES ${String(s).padStart(2, '0')}–${String(s + PATCHES_PER_FLASH_SLOT - 1).padStart(2, '0')}`,
        }));
      }
      if (tab === 'chords' && s === 0) {
        list.append(el('div', { class: 'flash-slot-divider mono', text: 'FLASH SLOT 4 · CHORD SNAPSHOTS 00–31' }));
      }
      if (tab === 'snapshots' && s === 0) {
        list.append(el('div', { class: 'flash-slot-divider mono', text: `FLASH BLOB 0 · ${MODULE_NAMES[mod]} SNAPSHOTS 0–7` }));
      }

      const preset = arr[s];
      const diff = this.store.getSlotDiff(bankKey, s, mod);
      const row = this._buildSlotRow(bankKey, s, mod, preset, diff, maxSlots);
      list.append(row);
    }

    container.append(list);
    return container;
  }

  _buildSlotRow(bankKey, slot, mod, preset, diff, maxSlots) {
    const slotLabel = String(slot).padStart(2, '0');
    const row = el('div', {
      class: 'sl-slot-row' + (preset ? '' : ' is-empty'),
      draggable: Boolean(preset),
      'data-slot': slot,
      ondragstart: (e) => {
        if (!preset) return;
        this.dragPayload = { source: 'slot', bankKey, mod, slot };
        e.dataTransfer.effectAllowed = 'move';
        row.classList.add('dragging');
      },
      ondragend: () => row.classList.remove('dragging'),
      ondragover: (e) => {
        e.preventDefault();
        row.classList.add('drag-over');
      },
      ondragleave: () => row.classList.remove('drag-over'),
      ondrop: (e) => {
        e.preventDefault();
        row.classList.remove('drag-over');
        const pl = this.dragPayload;
        this.dragPayload = null;
        if (!pl) return;
        if (pl.source === 'library') {
          if (bankKey === 'patch') this.store.sendList.patches[slot] = clonePreset(pl.preset);
          else if (bankKey === 'chord') this.store.sendList.chords[slot] = clonePreset(pl.preset);
          else this.store.sendList.snapshots[mod][slot] = clonePreset(pl.preset);
          this.store.emit('sendlist');
        } else if (pl.source === 'slot' && pl.bankKey === bankKey && pl.mod === mod) {
          this.store.swapSlots(bankKey, pl.slot, slot, mod);
        }
      },
    });

    const nameCell = preset
      ? el('input', {
          type: 'text',
          class: 'slot-name-input mono',
          maxlength: 16,
          value: trimPresetName(preset.name),
          onchange: (e) => {
            preset.name = normalizePresetName(e.target.value);
            this.store.emit('sendlist');
          },
        })
      : el('span', { class: 'slot-empty-text mono', text: '<empty>' });

    const actions = el('div', { class: 'slot-actions' });
    if (preset) {
      actions.append(
        el('button', { class: 'btn btn-xs', text: '▲', disabled: slot === 0, title: 'Move up (swap)', onclick: () => this.store.swapSlots(bankKey, slot, slot - 1, mod) }),
        el('button', { class: 'btn btn-xs', text: '▼', disabled: slot === maxSlots - 1, title: 'Move down (swap)', onclick: () => this.store.swapSlots(bankKey, slot, slot + 1, mod) }),
        el('button', { class: 'btn btn-xs', text: '→ Lib', title: 'Copy to Library Pool', onclick: () => { this.store.addToLibrary(preset); this.toast('Copied to Library Pool', 'ok'); } }),
      );
      if (bankKey === 'chord') {
        actions.append(el('button', {
          class: 'btn btn-xs btn-teal',
          text: 'Edit',
          onclick: () => this.onOpenChordEditor('chord', slot),
        }));
      } else if (bankKey === 'patch') {
        actions.append(
          el('button', {
            class: 'btn btn-xs btn-teal',
            text: 'Edit Chords',
            onclick: () => this.onOpenChordEditor('patch', slot),
          }),
          el('button', {
            class: 'btn btn-xs',
            text: 'Extract Chords',
            title: 'Copy this patch’s chord table into the Chord Snapshot bank',
            onclick: () => {
              const dst = this.store.extractPatchChordsToChordSlot(slot);
              if (dst !== null) this.toast(`Extracted chord map to Chord Slot ${String(dst).padStart(2, '0')}`, 'ok');
            },
          }),
        );
      }
      actions.append(el('button', {
        class: 'btn btn-xs btn-danger-ghost',
        text: slot === 0 && bankKey !== 'snap' ? 'Reset' : 'Clear',
        onclick: () => {
          if (bankKey === 'patch') this.store.sendList.patches[slot] = slot === 0 ? makeDefaultPatchPreset('INIT PATCH') : null;
          else if (bankKey === 'chord') this.store.sendList.chords[slot] = slot === 0 ? makeDefaultChordPreset('INIT CHORDS') : null;
          else this.store.sendList.snapshots[mod][slot] = null;
          this.store.emit('sendlist');
        },
      }));
    }

    row.append(
      el('span', { class: 'drag-handle', text: preset ? '⋮⋮' : '' }),
      el('span', { class: 'slot-num mono', text: slotLabel }),
      nameCell,
      this._diffBadge(diff),
      actions,
    );
    return row;
  }

  _openSendConfirmModal(plan) {
    if (!this.midi.connected) {
      this.toast('Connect FM-1 / SMK-37 over USB-MIDI first to send to flash', 'warn');
      return;
    }
    const overlay = el('div', { class: 'modal-backdrop' });
    const progressFill = el('div', { class: 'progress-fill', style: 'width:0%' });
    const progressLabel = el('div', { class: 'hint-text mono', text: 'Ready to stage & commit.' });
    const confirmBtn = el('button', { class: 'btn btn-primary', text: `Confirm & Write (${plan.dirtyFlashAreas.length} erase)` });
    const cancelBtn = el('button', { class: 'btn btn-ghost', text: 'Cancel', onclick: () => overlay.remove() });

    confirmBtn.onclick = async () => {
      confirmBtn.disabled = true;
      cancelBtn.disabled = true;
      try {
        await this.midi.sendBatch(plan.ops, ({ step, total, label }) => {
          const pct = Math.round((step / Math.max(1, total)) * 100);
          progressFill.style.width = `${pct}%`;
          progressLabel.textContent = label;
        });
        this.store.markCommittedToHardware(plan.ops);
        this.toast(`Saved ${plan.ops.length} change(s) to FM-1 flash!`, 'ok');
        setTimeout(() => overlay.remove(), 400);
      } catch (err) {
        progressLabel.textContent = `Error: ${err.message}`;
        cancelBtn.disabled = false;
        this.toast(`Send failed: ${err.message}`, 'err');
      }
    };

    const modal = el('div', { class: 'modal' }, [
      el('h3', { text: 'Send Presets to FM-1 Flash' }),
      el('p', {
        class: 'hint-text',
        text: `Streams ${plan.ops.length} item(s) to FM-1 RAM with per-frame ACK, then executes a single batch flash commit across: ${plan.dirtyFlashAreas.join(', ')}. Active voices will briefly mute during erase (~200 ms per slot).`,
      }),
      el('div', { class: 'modal-ops mono' }, plan.ops.slice(0, 40).map((op) => el('div', { text: `• ${op.label}` }))),
      plan.ops.length > 40 ? el('div', { class: 'hint-text', text: `…and ${plan.ops.length - 40} more.` }) : null,
      el('div', { class: 'progress-track' }, [progressFill]),
      progressLabel,
      el('div', { class: 'modal-footer' }, [cancelBtn, confirmBtn]),
    ]);

    overlay.append(modal);
    document.body.append(overlay);
  }
}
