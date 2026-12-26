/* SPDX-License-Identifier: GPL-3.0-only */
/* Main application wiring for Chord Occupanther WebMIDI Preset & Chord Manager. */

import { MidiLink } from './midi.js';
import { store } from './state.js';
import { ChordEditorUI } from './ui_chord_editor.js';
import { SendListUI } from './ui_send_list.js';

const midi = new MidiLink();

function toast(message, kind = 'info') {
  const container = document.getElementById('toast-container');
  const node = document.createElement('div');
  node.className = `toast toast-${kind}`;
  node.textContent = message;
  container.append(node);
  setTimeout(() => {
    node.classList.add('toast-out');
    setTimeout(() => node.remove(), 250);
  }, 3200);
}

function downloadFile(data, filename, mime) {
  const blob = new Blob([data], { type: mime });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.append(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(url);
}

const chordEditorEl = document.getElementById('view-chord-editor');
const sendListEl = document.getElementById('view-send-list');
const tabChordBtn = document.getElementById('nav-chord-editor');
const tabSendBtn = document.getElementById('nav-send-list');
const midiBanner = document.getElementById('midi-banner');
const statusDot = document.getElementById('conn-dot');
const statusText = document.getElementById('conn-text');
const connectBtn = document.getElementById('btn-connect');
const pullAllBtn = document.getElementById('btn-pull-all');
const inSelect = document.getElementById('midi-in-select');
const outSelect = document.getElementById('midi-out-select');
const learnSelect = document.getElementById('midi-learn-select');

function switchTab(tab) {
  store.activeTab = tab;
  chordEditorEl.hidden = tab !== 'chord-editor';
  sendListEl.hidden = tab !== 'send-list';
  tabChordBtn.classList.toggle('active', tab === 'chord-editor');
  tabSendBtn.classList.toggle('active', tab === 'send-list');
  if (tab === 'chord-editor') chordEditor.render();
  else sendList.render();
}

const chordEditor = new ChordEditorUI(chordEditorEl, store, midi, toast, downloadFile);
const sendList = new SendListUI(sendListEl, store, midi, toast, downloadFile, (kind, slot) => {
  store.loadEditorFromSlot(kind, slot);
  switchTab('chord-editor');
});

function populateSelect(sel, ports, selectedId, includeNone = false) {
  sel.innerHTML = '';
  if (includeNone) {
    const o = document.createElement('option');
    o.value = '';
    o.textContent = 'Same as FM-1 In';
    o.selected = !selectedId;
    sel.append(o);
  }
  if (ports.length === 0 && !includeNone) {
    const o = document.createElement('option');
    o.value = '';
    o.textContent = 'No ports';
    sel.append(o);
    return;
  }
  ports.forEach((p) => {
    const o = document.createElement('option');
    o.value = p.id;
    o.textContent = p.name || p.id;
    o.selected = p.id === selectedId;
    sel.append(o);
  });
}

midi.onPortsChange = ({ inputs, outputs, selectedInputId, selectedOutputId, learnInputId }) => {
  populateSelect(inSelect, inputs, selectedInputId, false);
  populateSelect(outSelect, outputs, selectedOutputId, false);
  populateSelect(learnSelect, inputs, learnInputId, true);
};

midi.onStatusChange = ({ connected, info }) => {
  store.connected = connected;
  store.deviceInfo = info;
  statusDot.classList.toggle('connected', connected);
  if (connected && info) {
    statusText.textContent = `${info.boardName} · v${info.schemaVersion} · CH ${info.activeMidiCh || 'OMNI'}`;
    connectBtn.textContent = 'Disconnect';
    pullAllBtn.disabled = false;
  } else {
    statusText.textContent = 'Offline';
    connectBtn.textContent = 'Connect';
    pullAllBtn.disabled = true;
  }
};

inSelect.addEventListener('change', () => midi.selectPorts(inSelect.value, outSelect.value, learnSelect.value));
outSelect.addEventListener('change', () => midi.selectPorts(inSelect.value, outSelect.value, learnSelect.value));
learnSelect.addEventListener('change', () => midi.selectPorts(inSelect.value, outSelect.value, learnSelect.value));

connectBtn.addEventListener('click', async () => {
  if (midi.connected) {
    midi.disconnect();
    toast('Disconnected from FM-1', 'info');
    return;
  }
  connectBtn.disabled = true;
  try {
    const info = await midi.connectAndPing();
    toast(`Linked ${info.boardName} (${info.patchCount}p / ${info.chordCount}c / ${info.moduleCount}×${info.snapPerModule}s)`, 'ok');
  } catch (err) {
    toast(err.message, 'err');
  } finally {
    connectBtn.disabled = false;
  }
});

pullAllBtn.addEventListener('click', async () => {
  if (!midi.connected) return;
  pullAllBtn.disabled = true;
  try {
    const pulled = await midi.pullAll(({ label }) => {
      statusText.textContent = label;
    });
    store.applyPulledBanks(pulled);
    const pCnt = pulled.patches.filter(Boolean).length;
    const cCnt = pulled.chords.filter(Boolean).length;
    toast(`Pulled ${pCnt} patches & ${cCnt} chord snapshots from FM-1`, 'ok');
    statusText.textContent = `${midi.deviceInfo.boardName} · v${midi.deviceInfo.schemaVersion} · CH ${midi.deviceInfo.activeMidiCh || 'OMNI'}`;
  } catch (err) {
    toast(`Pull failed: ${err.message}`, 'err');
  } finally {
    pullAllBtn.disabled = false;
  }
});

document.getElementById('btn-backup-json').addEventListener('click', () => {
  const txt = store.exportJsonBackup();
  downloadFile(txt, `chord_occupanther_backup_v3.json`, 'application/json');
  toast('Saved JSON backup', 'ok');
});

const jsonInput = document.getElementById('input-load-json');
document.getElementById('btn-load-json').addEventListener('click', () => jsonInput.click());
jsonInput.addEventListener('change', async (e) => {
  const f = e.target.files?.[0];
  if (!f) return;
  try {
    store.importJsonBackup(await f.text());
    toast(`Loaded ${f.name}`, 'ok');
  } catch (err) {
    toast(`Backup load failed: ${err.message}`, 'err');
  }
  e.target.value = '';
});

tabChordBtn.addEventListener('click', () => switchTab('chord-editor'));
tabSendBtn.addEventListener('click', () => switchTab('send-list'));

store.subscribe((_s, reason) => {
  if (store.activeTab === 'chord-editor' && (reason === 'editor' || reason === 'editor-target' || reason === 'pulled' || reason === 'imported' || reason === 'committed')) {
    chordEditor.render();
  }
  if (store.activeTab === 'send-list' || reason === 'pulled' || reason === 'imported' || reason === 'committed') {
    if (store.activeTab === 'send-list') sendList.render();
  }
});

// Undo / Redo keyboard shortcuts
window.addEventListener('keydown', (e) => {
  if (e.target.tagName === 'INPUT' || e.target.tagName === 'TEXTAREA' || e.target.tagName === 'SELECT') return;
  if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'z') {
    e.preventDefault();
    if (e.shiftKey) store.redo();
    else store.undo();
  }
});

// Initial render + immediate empty port placeholders + passive MIDI availability check
populateSelect(inSelect, [], '', false);
populateSelect(outSelect, [], '', false);
populateSelect(learnSelect, [], '', true);

const sup = MidiLink.checkSupport();
if (!sup.ok) {
  midiBanner.hidden = false;
  midiBanner.textContent = sup.reason;
} else {
  midi.init().then((res) => {
    if (!res.ok) {
      midiBanner.hidden = false;
      midiBanner.textContent = res.reason;
    }
  });
}

function initPwa() {
  if (window.location.protocol === 'file:') return;

  const installBtn = document.getElementById('btn-install-pwa');
  let deferredInstallPrompt = null;
  const isStandalone = () =>
    window.matchMedia('(display-mode: standalone)').matches || window.navigator.standalone === true;

  window.addEventListener('beforeinstallprompt', (e) => {
    e.preventDefault();
    deferredInstallPrompt = e;
    if (installBtn && !isStandalone()) {
      installBtn.hidden = false;
    }
  });

  if (installBtn) {
    installBtn.addEventListener('click', async () => {
      if (!deferredInstallPrompt) return;
      installBtn.disabled = true;
      try {
        deferredInstallPrompt.prompt();
        const { outcome } = await deferredInstallPrompt.userChoice;
        if (outcome === 'accepted') {
          installBtn.hidden = true;
        }
      } finally {
        deferredInstallPrompt = null;
        installBtn.disabled = false;
      }
    });
  }

  window.addEventListener('appinstalled', () => {
    deferredInstallPrompt = null;
    if (installBtn) installBtn.hidden = true;
    toast('App installed — launch offline anytime from your apps menu.', 'ok');
  });

  if ('serviceWorker' in navigator) {
    const hadController = Boolean(navigator.serviceWorker.controller);
    navigator.serviceWorker.register('./sw.js', { scope: './' })
      .then((reg) => {
        reg.addEventListener('updatefound', () => {
          const worker = reg.installing;
          if (!worker) return;
          worker.addEventListener('statechange', () => {
            if (worker.state !== 'installed') return;
            if (!hadController) {
              toast('Offline cache ready — click Install App for offline desktop use.', 'ok');
            } else {
              toast('Update downloaded — reload to apply the latest version.', 'info');
            }
          });
        });
      })
      .catch((err) => {
        console.warn('Service worker registration failed:', err);
      });
  }
}

initPwa();
switchTab('chord-editor');
