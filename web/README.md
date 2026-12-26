# Chord Occupanther — WebMIDI Preset & Chord Manager

Zero-build static **Progressive Web App (PWA)** for managing **Chord Occupanther** (Schema v3) presets and filling the 3-octave **`C3–C6` (37-trigger) Chord Snapshot tables** (`00–31`) on the **M-VAVE FM-1** and **SMK-37**.

## Install as an Offline Desktop App (PWA)

Hosted URL (GitHub Pages): <https://blasalalonso-bit.github.io/Chord_Occupanther/>

> **Maintainer one-time setup:** In GitHub, open **Settings → Pages** and set **Source** to **GitHub Actions** so `.github/workflows/pages.yml` deploys `web/` automatically on pushes to `main`.

Browsers block Service Workers and Web MIDI on `file://` URLs, so visit the HTTPS URL **once while online** to install the app. Afterward it launches **100% offline** in its own standalone window with no `localhost` server required:

- **Windows (Edge, Chrome, Brave):** Open the URL → click **Install App** in the top bar (or the install icon in the address bar / `⋯ → Apps → Install this site as an app`). Launch anytime from the Start Menu, Desktop, or Taskbar.
- **Linux (Chrome, Chromium, Brave, Edge):** Open the URL → click **Install App** in the top bar (or `⋮ → Cast, save, and share → Install page as app…`). Launch anytime from your desktop app menu or dock.
- **Updates:** Automatic the next time you open the installed app while online; reload when prompted to switch to the new version.

## Running Locally (Development)

Web MIDI requires `http://localhost` or `https://` (browsers block Web MIDI on `file://`). Run from the repository root:

```sh
python3 -m http.server -d web --bind 127.0.0.1 8080
```

Then open <http://localhost:8080> in Chrome, Edge, Brave, or Opera.

## Features

- **Chord Snapshot Editor:**
  - Interactive 37-key **`C3–C6`** trigger keyboard with the FM-1's physical **`F3–G5`** window highlighted.
  - 1:1 port of the firmware's chord recognizer (`chord_recognizer.h`) and voicing shortcuts (`Invert`, `3rd/Sus`, `5th`, `Ext`).
  - Slim voice cards `V1–V4` with compact note selector, `OCT-`/`OCT+`, `MUTE`, quick chord templates, and clickable Output Piano (`C2–C7`).
  - **MIDI Learn** (works with an external MIDI keyboard or the FM-1 itself) with Auto-Advance, plus **Follow FM-1 Key**.
  - **Diatonic Scale Harmonizer** (13 scales × 9 voicing styles, parallel/smooth voice leading, White-Keys mode) and **1-Octave Tiler (`C4–B4 → C3–C6`)**.
  - **Audition on FM-1** / **HW Sync** pushes the edited table straight into active FM-1 RAM (`CMD_PUT_CHORD` with `0x7F`) with zero flash wear, playing through your currently loaded synth patch.
- **Preset Send List Manager:**
  - Pull all **64 Patches** (Slots `0–3`), **32 Chord Snapshots** (Slot `4`), and **6×8 Module Snapshots** (Blob `0`).
  - Drag-and-drop reorder, swap, rename, clear, or place presets from the Library Pool.
  - Open any Patch's embedded chord table in the Chord Editor (`Edit Chords`) or extract it into the Chord Snapshot bank (`Extract Chords`).
  - Batch commit writes each modified flash slot **once** (`CMD_COMMIT_FLASH`), muting voices briefly with an on-device LCD toast.
- **Offline Backups:** Full `.json` bank backup/load and `.syx` import/export work in any browser without hardware attached.
