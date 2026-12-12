<p align="center">
  <img src="dmr/arm/boot_logo.jpg" alt="OpenD74 power-on logo" width="480">
</p>

<h1 align="center">OpenD74</h1>

<p align="center">
  <b>Open-source digital voice modes for the Kenwood TH-D74</b><br>
  DMR · YSF · NXDN · M17 · POCSAG, on the radio's own DSP, alongside stock FM, D-STAR and APRS
</p>

<p align="center">
  <img alt="Licence: GPL-2.0-or-later" src="https://img.shields.io/badge/licence-GPL--2.0--or--later-blue">
  <img alt="Radio: TH-D74 firmware V1.11" src="https://img.shields.io/badge/radio-TH--D74%20V1.11-orange">
  <img alt="Host: macOS, Linux" src="https://img.shields.io/badge/host-macOS%20%7C%20Linux-lightgrey">
  <img alt="Status: experimental" src="https://img.shields.io/badge/status-experimental-red">
</p>

---

OpenD74 is a set of firmware modifications for the **Kenwood TH-D74** handheld (firmware **V1.11**). It adds digital
voice modes the radio was never sold with. The demodulators, modulators and vocoders run on the radio's own
TI C674x DSP; the user interface runs on its ARM9. There is no external hardware: you flash two patched firmware
segments, and the radio keeps every stock feature.

## Contents

- [Features](#features)
- [Screenshots](#screenshots)
- [Known issues](#known-issues)
- [Important](#important)
- [How it works](#how-it-works-short)
- [Using it](#using-it)
- [Build](#build) · [Flash](#flash) · [Troubleshooting](#troubleshooting)
- [Repository layout](#repository-layout) · [Credits](#credits-and-references) · [Licence](#licence)

## Features

| Mode | Receive | Transmit | Voice codec |
|---|---|---|---|
| DMR (Tier II) | yes, caller ID + talkgroup names | yes (group / private call, TS1/TS2) ¹ | AMBE+2 |
| YSF / System Fusion (V/D mode 2) | yes | yes (DG-ID) ¹ | AMBE+2 |
| NXDN48 | yes | yes (talk group / unit call, RAN) ¹ | AMBE+2 |
| M17 | yes | yes | Codec2 3200 |
| POCSAG pager | yes, as APRS-style messages | no | – |
| D-STAR, FM, APRS | stock | stock | stock |

¹ See [Known issues](#known-issues).

Also included:

- **Per-channel receive modes.** Each channel listens only for what it is meant for: a memory name prefix or the UR
  call picks the mode.
- **Caller ID** on the main screen, with a last-heard line after the call and DMR names from an SD-card database.
- **UR-field transmit targets.** Type `TG91`, `YSF`, `NX10` or `M17ECHO` as the UR call in DV mode.
- **Menu items** for DMR ID, NXDN ID and Pager RIC (Configuration → System 993–995).
- **Pager messages** in the stock APRS message list, with pop-up and beep.
- **SD-card logs:** last-heard and received pages, as CSV.
- **A full-screen power-on logo**, replaceable with any 240 × 180 image.
- **A single-band status strip** for the hidden band.
- **A flashing tool** for macOS / Linux with a progress bar, radio-side checksum verification and a clear summary.

> **Status:** hobby modifications, tested on one TH-D74A against an MMDVM duplex hotspot: parrots and echoes for
> every mode, and BrandMeister for DMR. Expect rough edges, and read [Known issues](#known-issues) first.

## Screenshots

These are taken from the radio's own framebuffer over USB with `tools/thd74dbg.py shot`, while real calls came back
from hotspot parrots. The one exception is marked.

<table>
  <tr>
    <td align="center"><img src="docs/images/rx_m17.png" width="240"><br><sub><b>M17</b>: echo received, Codec2 voice<br>
      on the speaker</sub></td>
    <td align="center"><img src="docs/images/rx_ysf.png" width="240"><br><sub><b>YSF</b>: parrot playback, source
      callsign and DG-ID</sub></td>
    <td align="center"><img src="docs/images/rx_nxdn.png" width="240"><br><sub><b>NXDN</b>: parrot on TG 10, source
      unit ID</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/rx_dmr_simulated.png" width="240"><br><sub><b>DMR</b>: private-call reply
      from the 9990 parrot<br>(display driven with the debug command <code>ZD</code>)</sub></td>
    <td align="center"><img src="docs/images/pager_line.png" width="240"><br><sub><b>POCSAG</b>: page received on
      band B<br>(call line)</sub></td>
    <td align="center"><img src="docs/images/pager_popup.png" width="240"><br><sub><b>POCSAG</b>: full text in the
      stock<br>message pop-up</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/tx_m17.png" width="240"><br><sub><b>Transmitting</b> M17 to the echo<br>
      (UR <code>M17ECHO</code>)</sub></td>
    <td align="center"><img src="docs/images/lastheard_m17.png" width="240"><br><sub><b>Last heard</b> after the call
      ends</sub></td>
    <td align="center"><img src="docs/images/ur_talkgroup.png" width="240"><br><sub><b>DMR target</b> from the UR call,
      with<br>the talkgroup name from <code>TGS.DB</code></sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/menu_ids.png" width="240"><br><sub><b>Menu</b>: DMR ID, NXDN ID and
      Pager RIC<br>(Config (MOD) → System)</sub></td>
    <td align="center" colspan="2"><img src="dmr/arm/boot_logo.jpg" width="320"><br><sub><b>Power-on logo</b>
      (240 × 180, full colour; <code>make arm LOGO="--image your.png"</code>)</sub></td>
  </tr>
</table>

## Known issues

- **DMR, YSF and NXDN transmit are broken in the current build.** The hotspot hears the DMR wake-up but never a
  voice header. YSF and NXDN lose sync every 0.1–0.5 s and keep recovering, so a parrot plays back fragments. M17
  transmit, which does not use the AMBE+2 transcoder, works. This is a regression from recent DSP changes and is
  being investigated. All receive modes are unaffected.
- **Only one voice call at a time.** During an M17 call, DMR/YSF/NXDN voice on the other band is detected but not
  decoded until the call ends.
- **The DSP is close to its limits.** CPU and memory are nearly full (see `research/ROADMAP.md` §5).
- **A short click** can be heard as a digital signal starts.

## Important

* **Amateur radio use only.** Transmit only where your licence allows it. There is no encryption support, and none
  is planned.
* **You flash at your own risk.** The flasher refuses to write below flash `0x00200000`, where the bootloader lives,
  so a bad image can always be replaced from programming mode (**PTT + 1** at power-on). That includes the stock
  segments or Kenwood's own Windows updater. Even so, nothing here is endorsed by Kenwood, and it can void your
  warranty.
* **No Kenwood firmware is included or distributed.** You need the official TH-D74 V1.11 updater. The build extracts
  the stock segments from it and patches them locally. The resulting images contain Kenwood's code: do not
  redistribute them.
* **Codec patents:** AMBE+2 voice is decoded and encoded with open-source code (mbelib, mbelib-neo). Some
  jurisdictions may still have active patents on it (mbelib-neo's documentation names US 8,359,197). Check what
  applies to you.
* Not affiliated with Kenwood / JVCKENWOOD, DVSI, or any network named here.

## How it works (short)

The TH-D74 has an ARM9 application processor and a TI C674x DSP. The DSP demodulates and modulates all baseband
audio, and its firmware image (flash segment `DATA_00E0`) is loaded at boot without a signature check.

**DSP patch (`dmr/dsp`).** It hooks the DSP's 0.5 ms audio loop. On receive, it runs a shared 4FSK front end on the
FM discriminator of both bands: DMR, YSF and M17 at 4800 sym/s, NXDN at 2400 sym/s, POCSAG at 1200 bit/s. Decoded
voice (AMBE+2 or Codec2) is mixed into the speaker path. On transmit in DV mode, it replaces the GMSK modulator
input with 4FSK baseband. The source is the microphone, encoded through the stock D-STAR AMBE encoder and
transcoded to AMBE+2 for DMR/YSF/NXDN, or through Codec2 for M17.

**ARM patch (`dmr/arm`).** It lives in unused space in the `FIRMWARE` segment, together with a few redirected table
entries and calls. It provides:
- the caller-ID line and pop-ups;
- the UR-field mode selector and per-channel receive modes;
- the menu items;
- SD-card lookups and logs;
- pager messages in the stock APRS message list;
- the power-on logo.

The full engineering log is `PLAN.md`. Research notes are in `research/`, and reverse-engineering notes and
decompiles are in `re/`.

## Using it

### Receive: each channel monitors what it is for

| Channel | Listens for |
|---|---|
| DV / DR mode, UR = a mode target (below) | that mode only (DMR, YSF, NXDN or M17) |
| DV / DR mode, any other UR | D-STAR (stock) |
| FM memory channel named `DMR…`, `YSF…`, `NXDN…` or `M17…` | that mode only |
| any other FM channel or VFO | FM + POCSAG pages |

Memory names are matched by prefix, ignoring case: `DMR HS`, `m17 local` and so on. On a digital-only channel the
stock audio is muted while a signal plays that we are not decoding. This keeps, for example, D-STAR traffic on a
shared hotspot frequency from coming through as noise.

### Transmit: put the band in DV mode and set the UR call

| UR call | Transmits |
|---|---|
| `TG91`, `T91` | DMR group call to TG 91 (timeslot 2) |
| `TG91/1` | the same on timeslot 1 |
| `PC9990`, `P3100000` | DMR private call (9990 = BrandMeister parrot) |
| `YSF`, `YSF12` | YSF V/D mode 2, DG-ID 0 / 12; source = your D-STAR MY callsign |
| `NX202`, `NX202/5` | NXDN talk group 202 (RAN 1 by default, here 5) |
| `NXPC41280` | NXDN unit call |
| `M17ECHO`, `M17672E` | M17 to the gateway echo / reflector M17-672 E. A bare `M17` never transmits. |
| anything else | D-STAR (stock) |

The UR line then shows the target, for example `DMR TG91 TS2` or a talkgroup name from the SD card. Set your IDs
under **Menu → Configuration (shown as "Config (MOD)") → System**:
- **993 DMR ID**;
- **994 NXDN ID**;
- **995 Pager RIC**: only pages to this RIC pop up; 0 shows all.

For testing, use parrots (DMR 9990 private call, YSF parrot, NXDN TG 10, M17 echo) rather than live talkgroups.

### SD card (optional)

Files live in `/KENWOOD/TH-D74/DMR/` on the radio's microSD:
- `USERS.DB`: DMR ID → callsign/name, built with `tools/dmrdb.py` from RadioID.net's public list;
- `TGS.DB`: talkgroup names, built with `tools/dmrdb.py --tg` from BrandMeister;
- `LASTHEARD.CSV` and `PAGES.CSV`: written by the radio.

### Hotspot notes

Tested with an MMDVM duplex hotspot.
- **DMR:** tested on a duplex hotspot (BrandMeister). Simplex hotspots are untested.
- **NXDN:** needs a matching RAN.
- **M17:** needs an M17-capable stack, because upstream MMDVMHost dropped M17. Examples: WPSD, or an M17 gateway.
- **POCSAG:** pages come from DAPNET through the hotspot, usually on 439.9875 MHz.

## Build

The build runs on macOS and on Linux, including Ubuntu under Windows WSL. It needs:
- Python 3 with a virtual environment;
- a DSP cross compiler (GCC for `tic6x-elf`), built once by `scripts/build_toolchain.sh` into `toolchain/`;
- `arm-none-eabi-gcc` for the ARM side.

**macOS** (Apple Silicon, Homebrew; this is what the release was built and tested on):

```sh
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
brew install gmp mpfr libmpc isl      # libraries for building the DSP cross compiler
scripts/build_toolchain.sh            # binutils + GCC for tic6x-elf  ->  toolchain/bin/tic6x-elf-*
```

Install the Arm GNU Toolchain 15.x from developer.arm.com and put `arm-none-eabi-gcc` on the `PATH`.

**Ubuntu / Windows WSL** (reported working by a user; the build succeeded, flashing from WSL is untested):

```sh
sudo apt install build-essential curl xz-utils python3-venv \
                 libgmp-dev libmpfr-dev libmpc-dev libisl-dev zlib1g-dev gcc-arm-none-eabi
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
scripts/build_toolchain.sh            # uses gcc/g++ and nproc on Linux automatically
```

`zlib1g-dev` and `gcc-arm-none-eabi` are the two packages that are easy to miss. Older copies of
`build_toolchain.sh` were macOS-only: they used clang and `sysctl -n hw.ncpu`, and needed hand edits (`gcc`/`g++`,
`make -j4`) on Linux. The current script handles both.

Get Kenwood's official **TH-D74 V1.11** updater (`TH-D74_V111_e.exe`) and extract its segments:

```sh
.venv/bin/python tools/thd74fw.py extract TH-D74_V111_E/TH-D74_V111_e.exe re/v111
```

Then build both images:

```sh
make            # -> build/opend74_dsp.bin (DSP, segment DATA_00E0) + build/opend74_fw.bin (ARM, FIRMWARE)
```

The power-on logo defaults to `dmr/arm/boot_logo.jpg`. To use your own, give a 240 × 180 image:

```sh
make arm LOGO="--image /path/to/logo.png"   # preview: build/logo_full.png
make arm LOGO="--text N0CALL"                # text on white
make arm LOGO=                               # stock KENWOOD logo
```

## Flash

1. Connect USB and power the radio on while holding **PTT + 1**. This is firmware programming mode. On macOS the
   port is `/dev/cu.usbmodem…`; on Linux it is usually `/dev/ttyACM0`. Under WSL, attach the radio to Linux first
   with `usbipd` (untested).
2. Flash one image. You will be asked to type a confirmation:
   ```sh
   make flash-dsp PORT=/dev/cu.usbmodemXXXX
   make flash-arm PORT=/dev/cu.usbmodemXXXX
   ```
3. Power-cycle the radio. Repeat steps 1–3 for the other image.

The order does not matter, but both images are needed for the features above.
`tools/thd74flash.py detect --port …` reports whether the radio is in programming mode (`FWPROG`) or normal mode
(`PCRIG`). To go back to stock, flash the extracted stock segments the same way, or run Kenwood's updater.

## Troubleshooting

| Symptom | What to check |
|---|---|
| `detect` reports `PCRIG` | The radio is running normally. Power off, then hold **PTT + 1** while powering on. |
| No `/dev/cu.usbmodem*` port | USB cable (data, not charge-only), the radio is powered on, and macOS USB permission prompts. |
| Flash fails part-way | Re-enter programming mode and flash again. The bootloader is never touched. |
| Radio stuck at boot after a DSP flash | Flash the last good DSP image, or the stock `DATA_00E0`. Always build the DSP clean (`make dsp` does). |
| Digital channel stays silent | Memory name prefix or UR call (see [Using it](#using-it)); the hotspot mode is enabled; the colour code / RAN / CAN match. |
| Hear noise on a digital channel | Another mode is on the frequency. Stock audio is muted only while a digital-only channel hears a signal we do not decode. |
| Pager messages do not pop up | Menu 995 Pager RIC must match the page's RIC (0 = show every page). |
| Talkgroup or caller names missing | `USERS.DB` / `TGS.DB` in `/KENWOOD/TH-D74/DMR/` on the microSD (`tools/dmrdb.py`). |

## Repository layout

```
Makefile                 top-level build / flash (tested settings)
dmr/                     receivers / transmitters (freestanding C, host + DSP):
                         dmr_*, ysf_*, nxdn_*, m17*, pocsag_rx, golay24, k5 (Viterbi)
  dsp/                   DSP hook (hook.c), entry, linker script, image build
  arm/                   ARM patch: caller ID, UI, menus, SD services, logo
  vocoder/               AMBE+2: mbelib (ISC), mbelib-neo subset (GPL-2.0+), D-STAR -> AMBE+2 transcoder
  codec2/                Codec2 3200 subset (LGPL-2.1) + staged decoder/encoder for the DSP
  test/                  host tests (some need reference clones under ref/, see dmr/test/Makefile)
tools/                   flasher, firmware container, CAT / debug clients, patchers, analysis helpers
re/                      reverse-engineering notes, Ghidra scripts and decompile excerpts (V1.11)
research/                protocol / UI / TX-path research and the roadmap
scripts/build_toolchain.sh   tic6x-elf binutils + GCC
docs/images/             README screenshots
PLAN.md                  engineering log
```

## Credits and references

* DD4CR, TH-D74 updater format and flashing: https://github.com/cr/thd74
* swiftraccoon, TH-D75 firmware tools: https://github.com/swiftraccoon/thd75-fw
* LA3QMA, TH-D74 CAT command reference: https://github.com/LA3QMA/TH-D74-Kenwood
* geepot, Ghidra C6000 module: https://github.com/geepot/ghidra-c6000
* mbelib: https://github.com/szechyjs/mbelib, and mbelib-neo: https://github.com/arancormonk/mbelib-neo
* DSD, DMR AMBE interleave tables: https://github.com/szechyjs/dsd
* Codec2 (David Rowe): https://github.com/drowe67/codec2
* G4KLX MMDVMHost and the M17 Project's libm17, used as test references (not included)

## Contributing

Issues and pull requests are welcome, especially:
- reports from other TH-D74 units (A and E) and from other hotspot setups;
- DSP performance work.

Keep test transmissions on parrots and echoes, and keep `make` producing images that have been tested on the air.

## Licence

OpenD74 is released under the **GNU General Public License v2.0 or later** (`LICENSE`). Included third-party code
keeps its own licence:

* `dmr/vocoder/neo/`: mbelib-neo, GPL-2.0-or-later (`dmr/vocoder/neo/LICENSE`, `SOURCE`);
* `dmr/vocoder/` mbelib files and the DSD tables in `dmr/dmr_rx.c`: ISC (`dmr/vocoder/COPYRIGHT.mbelib`);
* `dmr/codec2/`: Codec2, LGPL-2.1 (`dmr/codec2/COPYING`, `README`);
* `tools/thd74fw.py`: GPL-3.0 (based on DD4CR's work).

The power-on logo artwork (`dmr/arm/boot_logo.jpg`) is part of OpenD74.
