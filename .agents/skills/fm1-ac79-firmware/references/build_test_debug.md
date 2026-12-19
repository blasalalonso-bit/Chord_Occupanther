# Build System, Host Tests, Flashing & Debugging

## 1. Environment Setup (One-Time)

```sh
# Debian/Ubuntu host build tools + Python packages
sudo apt-get install build-essential python3-pip
pip3 install Pillow mido python-rtmidi

# JieLi pi32v2 toolchain -> ~/.jieli/toolchain
tools/get_toolchain.sh

# JieLi AC79 SDK -> ~/fw-AC79_AIoT_SDK
git clone --depth 1 --branch AC79NN_SDK_V1.2.1_2023-12-13 \
    https://gitee.com/Jieli-Tech/fw-AC79_AIoT_SDK.git ~/fw-AC79_AIoT_SDK
```

### Verified SDK File SHA-256 Hashes (`tools/build.py`)
- `cpu/wl82/tools/uboot.boot`: `4e3b4c220dc96641cb5a723f41e68ce41d5261ae9434bb33fbd7f2c59976ded4`
- `cpu/wl82/tools/cfg_tool.bin`: `276579954f076886a6a7694f65dc71c034a63a2c204b76749065c0ac7b010d1b`
- `cpu/wl82/tools/cfg/eq_cfg_hw.bin`: `41167491bffed4651750719c973d2758adeb9021a5670d02d6a53c85ed80ea7d`

Environment overrides: `JIELI_TOOLCHAIN`, `AC79_SDK`, `JIELI_DOCKER=1`, `BOARD=fm1|smk37`, `MODEL=pro|elite|mke`, `Chord_Occupanther_DEFS="-DFELUCCA_UAC=0"`.

## 2. Build Commands & Automated Anti-Brick Checks

```sh
./build.sh                        # FM-1 -> build/Chord_Occupanther.fwsc (+ dinghy.fwsc copy)
./build.sh --board smk37          # SMK-37 Pro
./build.sh --board smk37 --model elite
./build.sh --board smk37 --model mke
./build.sh --release 1.3          # Sets APP_VER & identity FM-1_993
```

`tools/build.py` fails automatically if any of these checks fail:
1. `_start` is not at `0x02000120` or entry stub header mismatch (`04818000`).
2. Loader has any section outside RAM (`>= 0x02000000`) or exceeds `0x14000` B.
3. App `.ram_text` contains any `call` instruction.
4. Disassembly references any address/constant in chip ROM (`0xFFC00000..0xFFCFFFFF`).
5. App image exceeds `APP_SLOT` (`0x8DFBC` FM-1, `0x97400` SMK-37) or `.data + .bss` exceeds `96 KiB`.
6. `mmio_check()` detects raw register literals, `volatile` pointer casts (not `&obj`), inline asm (other than `RING_PUBLISH()`), or HAL register macros in `firmware/src/` or `firmware/loader/`.

> Even without the JieLi toolchain installed, you can run `mmio_check()` locally with Python:
> `python3 -c 'import sys; sys.path.insert(0,"tools"); import build; print(build.mmio_check())'`

## 3. Host Simulation & Testing

Build SMK-37 first and FM-1 last (both share `build/` intermediates), then run:

```sh
sh tests/run_host.sh                                  # Default WAV + PNGs in build/host/
sh tests/run_host.sh tests/scripts/osc_ui.txt         # Specific UI script
env BOARD=smk37 sh tests/run_host.sh tests/scripts/smk37.txt
sh tests/run_tests.sh                                 # Full suite (host, DSP, flash, OTA, loader, installer)
```

## 4. Flashing & Debugging on Hardware

```sh
python3 tools/fm1_install.py --info                       # Inspect connected unit's firmware ID
python3 tools/fm1_install.py build/Chord_Occupanther.fwsc # Flash over USB (prompts before writing)
```

- **Crash diagnosis:** On a red crash screen, copy the `PC` hex value and locate the instruction in `build/Chord_Occupanther.dis`:
  `grep -n -C 8 '<pc_hex>:' build/Chord_Occupanther.dis`
- **Soft rescue:** Hold **OCT-** during power-on (or crash twice during boot) → USB rescue updater.
- **Hard recovery:** If boot guard itself fails, use [FM-1-transporter](https://github.com/kurogedelic/FM-1-transporter) against the JieLi boot ROM over USB.
