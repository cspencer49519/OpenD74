# OpenD74

Open-source firmware modifications for the **Kenwood TH-D74** handheld (firmware **V1.11**). OpenD74 adds digital
voice modes the radio was never sold with. They run on the radio's own DSP and ARM processors, alongside the stock
FM, D-STAR and APRS features.

| Mode | Receive | Transmit | Voice codec |
|---|---|---|---|
| DMR (Tier II) | yes, caller ID + talkgroup names | yes (group / private call, TS1/TS2) | AMBE+2 |
| YSF / System Fusion (V/D mode 2) | yes | yes (DG-ID) | AMBE+2 |
| NXDN48 | yes | yes (talk group / unit call, RAN) | AMBE+2 |
| M17 | yes | yes | Codec2 3200 |
| POCSAG pager | yes, as APRS-style messages | no | – |
| D-STAR, FM, APRS | stock | stock | stock |

Also included:
- a full-screen power-on logo;
- a single-band status strip;
- DMR ID, NXDN ID and Pager RIC menu items;
- SD-card DMR ID and talkgroup name lookup, plus last-heard and page logs;
- a flashing tool for macOS (and likely Linux) with progress and verification.

> **Status:** these are hobby modifications, tested on one TH-D74A against an MMDVM hotspot (DMR, YSF and NXDN
> through BrandMeister and other parrots; M17 through an M17 gateway echo). Expect rough edges.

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

Tested on macOS (Apple Silicon). Linux should work with the same tools.

```sh
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
brew install gmp mpfr libmpc isl      # for building the DSP cross compiler
scripts/build_toolchain.sh            # binutils + GCC for tic6x-elf  ->  toolchain/bin/tic6x-elf-*
```

The ARM side needs `arm-none-eabi-gcc` on the `PATH`. The Arm GNU Toolchain 15.x from developer.arm.com was used
here.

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

1. Connect USB and power the radio on while holding **PTT + 1**. This is firmware programming mode.
2. Flash one image. You will be asked to type a confirmation:
   ```sh
   make flash-dsp PORT=/dev/cu.usbmodemXXXX
   make flash-arm PORT=/dev/cu.usbmodemXXXX
   ```
3. Power-cycle the radio. Repeat steps 1–3 for the other image.

The order does not matter, but both images are needed for the features above.
`tools/thd74flash.py detect --port …` reports whether the radio is in programming mode (`FWPROG`) or normal mode
(`PCRIG`). To go back to stock, flash the extracted stock segments the same way, or run Kenwood's updater.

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

## Licence

OpenD74 is released under the **GNU General Public License v2.0 or later** (`LICENSE`). Included third-party code
keeps its own licence:

* `dmr/vocoder/neo/`: mbelib-neo, GPL-2.0-or-later (`dmr/vocoder/neo/LICENSE`, `SOURCE`);
* `dmr/vocoder/` mbelib files and the DSD tables in `dmr/dmr_rx.c`: ISC (`dmr/vocoder/COPYRIGHT.mbelib`);
* `dmr/codec2/`: Codec2, LGPL-2.1 (`dmr/codec2/COPYING`, `README`);
* `tools/thd74fw.py`: GPL-3.0 (based on DD4CR's work).

The power-on logo artwork (`dmr/arm/boot_logo.jpg`) is part of OpenD74.
