<p align="center">
  <img src="dmr/arm/boot_logo.jpg" alt="OpenD74 power-on logo" width="480">
</p>

<h1 align="center">OpenD74</h1>

<p align="center">
  <b>Open-source digital voice modes for the Kenwood TH-D74</b><br>
  DMR · YSF · NXDN · M17 · P25 · POCSAG, on the radio's own DSP, alongside stock FM, D-STAR and APRS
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
- [Using it](#using-it) · [DMR Tier III](#dmr-tier-iii-trunked) · [Main screen](#main-screen) · [Codeplug editor](#codeplug-editor) · [APRS digipeater](#aprs-digipeater)
- **[Install](#install)** · [Build from source](#build) · [Flash by hand](#flash) · [Troubleshooting](#troubleshooting)
- [Changelog](CHANGELOG.md) · [Repository layout](#repository-layout) · [Credits](#credits-and-references) · [Licence](#licence)

## Features

| Mode | Receive | Transmit | Voice codec |
|---|---|---|---|
| DMR (Tier II) | yes, caller ID + talkgroup names | yes (group / private call, TS1/TS2, color code) | AMBE+2 |
| DMR Tier III (trunked) | yes, follows the site's grants | yes (registration, group / private call) | AMBE+2 |
| YSF / System Fusion (V/D mode 2, Voice/Fullrate) | yes | yes (DG-ID) | AMBE+2 |
| NXDN48 | yes | yes (talk group / unit call, RAN) | AMBE+2 |
| M17 | yes | yes | Codec2 3200 |
| P25 Phase 1 | yes, caller ID + talkgroup | yes (group / unit call) | IMBE |
| POCSAG pager | yes, as APRS-style messages | no | – |
| D-STAR | stock, **on both bands at once** (as the TH-D75) | stock; **MMDVM terminal and hotspot modes** (as the TH-D75) | stock |
| FM, APRS | stock | stock; **standalone APRS digipeater** (as the TH-D75) | stock |


Also included:

- **Dual D-STAR receive, as on the TH-D75.** Both bands can be in DV (or one in DV and the other in DR) and both
  decode D-STAR at the same time; the voices are mixed (menu 910 balance).
- **A codeplug editor** for the computer that knows every mode and the whole codeplug: channels with proper fields for
  talkgroup, timeslot, color code, RAN and DG-ID, scan limits and call channels, group names, all menu settings, the
  D-STAR repeater and callsign lists, DTMF, APRS texts and FM radio memories. It reads the radio over USB and writes back
  only what you changed. See [Codeplug editor](#codeplug-editor).
- **MMDVM terminal mode, as the TH-D75's Reflector Terminal Mode, and beyond it.** The radio acts as an MMDVM modem on
  USB or Bluetooth: D-STAR, DMR, YSF, P25 and NXDN from the host play on band A, and PTT sends your voice to the host
  with the transmitter **off** (menu 997). See [MMDVM terminal mode](#mmdvm-terminal-mode-bluedv-mmdvmhost).
- **MMDVM hotspot mode, as the TH-D75's DV Gateway hotspot.** The same USB/Bluetooth modem link with the transmitter
  **on**: band A becomes the RF side of a D-STAR hotspot. Calls from the host go out on band A's frequency (the radio
  keys up by itself), and D-STAR heard on band A goes to the host (menu 997). See
  [MMDVM hotspot mode](#mmdvm-hotspot-mode).
- **A standalone APRS digipeater, as on the TH-D75.** UIdigipeat, UIflood, UItrace and Digipeat(MyCall) with the D75's
  rules, aliases and duplicate check, in APRS menu 590–598. See [APRS digipeater](#aprs-digipeater).
- **Per-channel receive modes.** Each channel listens only for what it is meant for: a memory name prefix or the UR
  call picks the mode.
- **A new main screen and menu**: dark cards, large frequency or caller, coloured labels for channel, mode, power,
  shift and tone, a segmented S-meter, a red outline while transmitting and the battery in percent; the menu, its
  lists, editors and confirmations, and the memory channel list in the same style. Switch back to the stock screens in
  menu 651. See [Main screen](#main-screen).
- **Caller ID** on the main screen, with a last-heard line after the call and DMR names from an SD-card database. A
  call addressed to you opens a call card (caller, name, talkgroup) like stock's D-STAR call pop-up.
- **Our modes in the stock call display and RX history** (jcmerg): DMR, YSF, NXDN, M17 and P25 calls are listed in
  the RX history like D-STAR calls, and the stock screen shows them with mode icons (DMR, YSF, NXD, M17, P25).
- **Voice AGC** for the digital modes (menu 652) and a **DMR receive filter** by talkgroup and timeslot (menu 653).
- **UR-field transmit targets.** Type `TG91`, `YSF`, `NX10`, `M17ECHO` or `P2510` as the UR call in DV mode.
- **DMR Tier III trunking**, tested against the [RadioFoundry](#dmr-tier-iii-trunked) site on a Pi-Star: the radio
  registers by itself, asks for a channel when you press PTT, follows the site's grants, answers call alerts, and
  shows its registration state after the channel's label. See [DMR Tier III](#dmr-tier-iii-trunked).
- **Menu items** for DMR ID, DMR color code, NXDN ID, Pager RIC, Digital TX Trim, Hotspot / Terminal and P25 NAC
  (Configuration → System 992–998). Menu 991 shows the OpenD74 version (V1.0b, also shown as "Current Version" in
  programming mode), while CAT `FV` still reports V1.11 so Kenwood's software keeps working. The NAVITRA items
  (APRS → Others 586–589), hidden by stock outside Japan, are shown on every model.
- **Pager messages** in the stock APRS message list, with pop-up and beep.
- **SD-card logs:** last-heard and received pages, as CSV.
- **A full-screen power-on logo**, replaceable with any 240 × 180 image.
- **A single-band status strip** for the hidden band.
- **A one-command installer**: give it Kenwood's V1.11 updater and it guides you through the rest, with nothing to compile.
  See [Install](#install).

> **Status:** hobby modifications, tested on one TH-D74A against an MMDVM duplex hotspot: parrots and echoes for
> every mode, and BrandMeister for DMR; DMR Tier III against a RadioFoundry site on the same modem. Expect rough
> edges, and read [Known issues](#known-issues) first.

## Screenshots

The new main screen (host preview, placeholder callsigns) and the menu (from the radio's framebuffer):

<img src="docs/images/main_screen.png" width="720">

<img src="docs/images/menu_screens.png" width="720">

More on both in [Main screen](#main-screen).

The captures below show the calls of each mode on the new main screen. They are taken from the radio's own
framebuffer over USB with `tools/thd74dbg.py shot`, while real calls came back from hotspot parrots and echoes; the
pages and the APRS message were sent with a HackRF. The tester's callsign, name and IDs are replaced with N0CALL /
Jane or blanked.

<table>
  <tr>
    <td align="center"><img src="docs/images/rx_m17.png" width="240"><br><sub><b>M17</b>: echo received, Codec2 voice<br>
      on the speaker</sub></td>
    <td align="center"><img src="docs/images/rx_ysf.png" width="240"><br><sub><b>YSF</b>: parrot playback, source
      callsign and DG-ID</sub></td>
    <td align="center"><img src="docs/images/rx_nxdn.png" width="240"><br><sub><b>NXDN</b>: parrot on TG 10, source
      unit ID (the parrot's)</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/rx_dmr.png" width="240"><br><sub><b>DMR</b>: private-call reply
      from the 9990 parrot,<br>with the caller's name</sub></td>
    <td align="center"><img src="docs/images/pager_line.png" width="240"><br><sub><b>POCSAG</b>: page received on
      band B<br>(RECENT in single band)</sub></td>
    <td align="center"><img src="docs/images/pager_popup.png" width="240"><br><sub><b>POCSAG</b>: full text in the
      <br>message pop-up</sub></td>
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
      Pager RIC<br>(Configuration → System)</sub></td>
    <td align="center" colspan="2"><img src="dmr/arm/boot_logo.jpg" width="320"><br><sub><b>Power-on logo</b>
      (240 × 180, full colour; <code>make arm LOGO="--image your.png"</code>)</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/menu_terminal.png" width="240"><br><sub><b>Menu 997</b> Hotspot / Terminal:
      <br>MMDVM Terminal turns terminal mode on</sub></td>
    <td align="center"><img src="docs/images/term_main.png" width="240"><br><sub><b>Terminal mode</b>: band A reads
      <br>MMDVM TERMINAL</sub></td>
    <td align="center"><img src="docs/images/term_rx.png" width="240"><br><sub><b>Host call</b> playing on band A
      <br>(test header from <code>tools/mmdvm_test.py</code>)</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/menu_hotspot.png" width="240"><br><sub><b>Menu 997</b>: MMDVM Hotspot
      <br>turns hotspot mode on</sub></td>
    <td align="center"><img src="docs/images/hot_main.png" width="240"><br><sub><b>Hotspot mode</b>: band A in DV
      <br>reads MMDVM HOTSPOT</sub></td>
    <td align="center"><img src="docs/images/ur_colorcode.png" width="240"><br><sub><b>DMR color code</b>: shown with the
      <br>target when it is not 1</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/menu_digi.png" width="240"><br><sub><b>APRS digipeater</b>: menus 590–598,
      <br>as on the TH-D75</sub></td>
    <td align="center"><img src="docs/images/menu_digi_flood.png" width="240"><br><sub><b>UIflood</b> settings in the
      <br>same group</sub></td>
    <td align="center"><img src="docs/images/aprs_popup.png" width="240"><br><sub><b>APRS message</b> in the
      <br>message pop-up</sub></td>
  </tr>
</table>

The codeplug editor, with made-up data:

<table>
  <tr>
    <td align="center" colspan="2"><img src="docs/images/editor_channels.png" width="720"><br><sub><b>Channels</b>: every
      mode with its own fields</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/editor_edit.png" width="355"><br><sub><b>Editing</b> a DMR channel</sub></td>
    <td align="center"><img src="docs/images/editor_write.png" width="355"><br><sub><b>Writing</b>: only the listed channels
      change</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/editor_settings.png" width="355"><br><sub><b>Settings</b>: every menu setting,
      by the radio's menu numbers</sub></td>
    <td align="center"><img src="docs/images/editor_repeaters.png" width="355"><br><sub><b>Repeater list</b>: the D-STAR
      repeater list used in DR mode</sub></td>
  </tr>
  <tr>
    <td align="center" colspan="2"><img src="docs/images/editor_callsigns.png" width="355"><br><sub><b>Callsign list</b>:
      reflectors and stations to call</sub></td>
  </tr>
</table>

## Known issues

- **DMR Tier III has been tested with one site only**, RadioFoundry's on a Pi-Star MMDVM duplex modem. Things that
  differ on other sites:
  - **Single-carrier sites only.** The radio stays on its channel's frequency pair and takes every grant as timeslot 1
    or 2 there. On a site with several carriers it would follow grants meant for another carrier to the wrong place.
  - **Each request is its own key-up.** The TH-D74 can't switch from transmit to receive as fast as a commercial DMR
    radio: every key-up starts with a short stock D-STAR lead-in, and the radio can't unkey sooner than about a third
    of a second after keying up. The request is placed in the last control-channel slot before that, so the site's
    answer (180 ms after the request's slot on RadioFoundry's site) is heard. A site that answers much sooner may not
    be heard on the first try; the radio then tries again.
  - **No access-busy check.** The radio can't read the busy flag for the slot it transmits in (it is already keyed),
    so on a busy site its requests can collide with other radios'. It backs off and retries as the standard asks.
  - **Not supported:** authentication, short data and status messages, emergency calls, and the site's power save.
    The radio declines these politely.
- **M17 through a duplex hotspot can click.** A duplex hotspot receives while it repeats, and its own transmitter
  causes bit errors in what it hears. Codec2 turns a damaged frame into a short click, so the M17 echo can click even
  though the radio's transmission and reception are clean (measured on the test radio: 0.04% symbol errors in its
  transmission, 0.01% bit errors in what it received from the hotspot). A simplex hotspot doesn't have this problem.
- **Set the digital TX frequency trim (menu 996).** The TH-D74's reference oscillator can be several hundred Hz
  off; on the test radio it is about 470 Hz low (≈ −1.1 ppm, within spec). D-STAR and FM don't mind, but MMDVM
  hotspots decode 4FSK badly that far off: the hotspot hears the DMR wake-up, then sees about 15% BER or nothing.

  **Menu → Configuration → System → 996 Digital TX Trim** moves the TX frequency of DMR, YSF, NXDN, M17 and P25
  key-ups only, on every channel, from −1000 to +1000 Hz in 50 Hz steps. FM and D-STAR are never shifted. On the
  test radio, +500 Hz took the hotspot's BER from nothing or 15% down to 0.2–1.2%.

  **Auto** (the first option) learns the trim by itself. Whenever the radio receives a DMR downlink (your hotspot
  or repeater answering anyone), it measures how far that signal is from its own receiver and stores the result.
  It then shifts digital key-ups by the same amount. The menu shows the learned value, for example "Auto +399 Hz".
  To teach it, let the radio hear one DMR transmission through the hotspot, for example someone else's call or a
  parrot reply. It keeps the value across power-off.

  On the test radio, Auto learned +337…+442 Hz over several days, and every D74 key-up reached the hotspot with
  0.1–1.0% BER. A sweep of fixed values into the P25 parrot gave 1.4% BER at +50 Hz, 0.1–0.2% at +250…+350 Hz,
  2.5% at +650 Hz and nothing at +950 Hz: the best value was about +330 Hz, and Auto had learned +337. A HackRF
  measured the radio alone at about +506 Hz; Auto measures it against the hotspot, whose own oscillator is off
  too, and that difference is what matters.

  If you prefer a fixed value:
  1. Key up to a parrot.
  2. Read the BER in the hotspot's log or dashboard.
  3. Step the trim until BER is lowest.
- **DMR slot timing in DMR Simplex mode (997) is blind.** Without the walk, the D74 can't hear the hotspot between the
  wake-up and the call, so it puts its bursts a fixed time after the wake-up. That time was calibrated against an
  MMDVM_HS Dual Hat (v1.6.5, MMDVMHost 20240210) on a Pi Zero W, at 108 symbols for TS2 and 234 for TS1. A
  hotspot with different latency can need other values: if the hotspot logs "Downlink Activate" but no voice
  header, recalibrate. Build with `-DTX_SHIFT_SWEEP=36`, power-cycle the radio, make 8 key-ups, and see which
  ones the hotspot accepts. Each key-up *n* uses a shift of (*n*−1)×36 symbols. Then set `TX_SHIFT_SYMS` in
  `dmr/dsp/hook.c`. In Duplex mode the call is timed from the downlink, so this doesn't apply.
- **Duplex hotspots need a good link.** A duplex hotspot hears much worse while it transmits its own downlink.
  A path that is fine for D-STAR, and for the DMR wake-up, can still lose DMR, YSF and NXDN voice. This happened
  in testing: the hotspot was behind a metal wall about 25 ft away. Move closer, or improve the antenna
  separation, before debugging anything else.
- **P25 transmit is checked against our own decoder only.** The radio can only encode the microphone as D-STAR
  voice; for P25 each frame is decoded to its voice model and re-quantized as IMBE. Through the hotspot's TG 10
  parrot it sounds good, but the parrot plays it back through the same open-source decoder. How it sounds on a
  commercial P25 radio or a scanner has not been checked yet. Reports welcome.
- **P25 NAC (menu 998).** A P25 hotspot or repeater silently ignores calls with the wrong NAC. **Auto** (the default)
  copies the NAC of the last P25 call the radio heard on a DV band whose UR is a P25 target, and uses 0x293
  (MMDVMHost's default) until it has heard one. Or type a fixed NAC as 1–3 hex digits (keys 2 and 3 give A–C and
  D–F by repeated presses). **If P25 transmit stops working, check menu 998 first**, or set it to a fixed 293.
- **P25 unit calls (`U<id>`) unlink Pi-Star's P25Gateway** from its talkgroup (relink from the dashboard or with
  a group call); they are only useful on systems that route unit calls.
- **Dual D-STAR: DR on one band only, and not kept across power-off.** Both bands can be DV, or one DV and one DR;
  DR on both bands at once is refused, because the D74 keeps a single DR route (the TH-D75 keeps one per band).
  When the radio is switched off with both bands digital, band B comes back in FM (the stock power-on check, kept
  as a safety net for now). With band A in DR, [MODE] on band B goes to DV. The received-call pop-up shows the
  most recent call, as on the TH-D75.
- **In MMDVM terminal mode, DMR and NXDN are not tested yet.** D-STAR, YSF and P25 have been tested with echoes and
  parrots. D-STAR was tested with BlueDV Connect (Android, Bluetooth) and DroidStar (macOS, USB), YSF and P25 with a
  macOS client that embeds MMDVMHost. BlueDV for Windows is not tested. While 997 = MMDVM Terminal, DV/DR key-ups
  never go on the air, including APRS/D-PRS beacons sent in DV.
- **The display may stay dark when you key up in terminal mode** in DMR, YSF, P25 or NXDN. Over the air it lights as usual.
- **Watch for freezes during terminal-mode key-ups.** Test builds before V0.06b froze a few times. The likely cause, a task
  stack that was too small, is fixed, and about 30 key-ups since then ran without a freeze. If yours freezes, wait 40
  seconds before you pull the battery (a watchdog may restart it), and please report it.
- **Set the mic to Medium** (menu 112 Mic Sensitivity) for DMR, YSF and NXDN. On High, a parrot that checks levels
  called the audio too loud. Versions before V0.06b sent these modes 6 dB too quiet.
- **MMDVM hotspot mode is D-STAR only, and new.** So far it is tested only with `tools/mmdvm_test.py` as the host.
  MMDVMHost / Pi-Star / WPSD with the D74 as their modem should work, but are untested. It needs band A in **DV**
  (not DR). A call that starts within about 0.2 s of the hotspot's own transmission ending (for example a reflector
  echo) is caught by late entry, while the receiver is still turning around: the host gets its header only from the
  slow data. Later calls arrive with their header.
- **Only one voice call at a time** in our modes. During an M17 call, DMR/YSF/NXDN voice on the other band is detected but not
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
* **No Kenwood firmware is included or distributed.** You need a copy of Kenwood's TH-D74 V1.11 updater. The installer or build extracts
  the stock segments from it and patches them locally. The resulting images contain Kenwood's code: do not
  redistribute them.
* **Codec patents:** this repository contains these codecs as source and, in `firmware/opend74.patch`, compiled.
  AMBE+2 voice is decoded and encoded (transcoded from the radio's own D-STAR AMBE) with open-source code (xombe).
  P25's IMBE voice is played by xombe as well (only the IMBE bits' error correction and dequantization use code and
  tables derived from mbelib) and encoded by re-quantizing the D-STAR voice model. Some jurisdictions may still have
  active patents on these codecs (xombe's README carries a note). Check what applies to you.
* Not affiliated with Kenwood / JVCKENWOOD, DVSI, or any network named here.

## How it works (short)

The TH-D74 has an ARM9 application processor and a TI C674x DSP. The DSP demodulates and modulates all baseband
audio, and its firmware image (flash segment `DATA_00E0`) is loaded at boot without a signature check.

**DSP patch (`dmr/dsp`).** It hooks the DSP's 0.5 ms audio loop. On receive, it runs a shared 4FSK front end on the
FM discriminator of both bands: DMR, YSF, M17 and P25 at 4800 sym/s, NXDN at 2400 sym/s, POCSAG at 1200 bit/s. Decoded
voice (AMBE+2, IMBE or Codec2) is mixed into the speaker path. On transmit in DV mode, it replaces the GMSK modulator
input with 4FSK baseband. The source is the microphone, encoded through the stock D-STAR AMBE encoder and
transcoded to AMBE+2 for DMR/YSF/NXDN or to IMBE for P25, or through Codec2 for M17.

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
| DV / DR mode, UR = a mode target (below) | that mode only (DMR, YSF, NXDN, M17 or P25) |
| DV / DR mode, any other UR | D-STAR (stock) |
| FM memory channel named `DMR…`, `YSF…`, `NXDN…`, `M17…` or `P25…` | that mode only |
| any other FM channel or VFO | FM + POCSAG pages |

Memory names are matched by prefix, ignoring case: `DMR HS`, `m17 local` and so on. On a digital-only channel the
stock audio is muted while a signal plays that we are not decoding. This keeps, for example, D-STAR traffic on a
shared hotspot frequency from coming through as noise.

### DMR receive filter

**Menu 653 DMR RX** (jcmerg) applies to a DV/DR channel whose UR is a DMR target:

| Setting | Plays |
|---|---|
| `TG Filter` | only group calls to the UR's talkgroup (`TG91`), on either timeslot |
| `TS Filter` | every call on the UR's timeslot (`TG91` = TS2, `TG91/1` or a memory name `… TS1` = TS1) |
| `TG+TS Filter` | only group calls to that talkgroup on that timeslot |
| `Monitor` (default) | every call |

A call you join late stays muted under `TG Filter` until its embedded LC names the talkgroup (under a second). The
timeslot comes from the repeater's CACH; a simplex hotspot sends none, so there the timeslot filter lets everything
through. Channels without a DMR target, such as `DMR…` memory channels, play every call. When both timeslots carry
calls that pass, the radio follows the first one it hears until that call ends.

**D-STAR on both bands.** Put band A and band B in DV with [MODE] (or one of them in DR): each band decodes
D-STAR on its own and both voices play together. PTT transmits on the operating band. A band whose UR is one of
our mode targets (for example `TG91`) listens for that mode instead.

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
| `P2510` | P25 group call to talkgroup 10 (shown as `P25 TG10`; TG 10 = the gateway's parrot); source = your DMR ID |
| `U3100000` | P25 unit call to ID 3100000 (shown as `P25 U3100000`) |
| anything else | D-STAR (stock) |

The UR line then shows the target, for example `DMR TG91 TS2` or a talkgroup name from the SD card. Set your IDs
under **Menu → Configuration → System**:
- **992 DMR Color Code**: 0 to 15, 1 by default; see [DMR color code](#dmr-color-code-and-the-codeplug);
- **993 DMR ID**: your own ID from [RadioID.net](https://radioid.net). DMR and P25 need it: without one, PTT sends D-STAR;
- **994 NXDN ID**;
- **995 Pager RIC**: only pages to this RIC pop up; 0 shows all;
- **996 Digital TX Trim**: see [Known issues](#known-issues);
- **997 Hotspot / Terminal**: **DMR Duplex** (the default), **DMR Simplex** (see below), **MMDVM Terminal** (see
  [MMDVM terminal mode](#mmdvm-terminal-mode-bluedv-mmdvmhost)) or **MMDVM Hotspot** (see
  [MMDVM hotspot mode](#mmdvm-hotspot-mode));
- **998 P25 NAC**: **Auto** (the default) or a fixed NAC; see [Known issues](#known-issues).

#### DMR color code and the codeplug

A DMR repeater or hotspot ignores a call with the wrong color code, and the radio stays silent for a signal with the
wrong one, as other DMR radios do. There are two ways to set it:
- **Menu 992 DMR Color Code** is the radio-wide setting. It applies wherever the channel has none of its own.
- **In the memory name**, for one channel: write `CC` and the number as a separate word. `TS1` or `TS2` sets the
  timeslot the same way, which helps with 7-digit IDs that leave no room for `/1` in the UR call.

The [codeplug editor](#codeplug-editor) has fields for both and writes the name and UR call for you. They are ordinary parts
of a memory channel, so other programs such as MCP-D74 should be able to edit them too (not tested). This is what the radio
makes of them:

| Memory name | UR call | Result |
|---|---|---|
| `CITY RPT CC7` | `TG91` | TG 91, timeslot 2, color code 7 |
| `LOCAL CC3 TS1` | `T3100123` | TG 3100123, timeslot 1, color code 3 |
| `HOTSPOT` | `TG91/1` | TG 91, timeslot 1, color code from menu 992 |
| `DMR CC7 RPT` (FM channel) | none | receives DMR with color code 7 |

A `/1` or `/2` in the UR call takes precedence over the name. The UR line shows the color code when it is not 1, for
example `TG92 TS2 CC7`. In MMDVM terminal mode the host's color code is used.

> **Upgrading from V0.05b or earlier:** those versions always transmitted on color code 1 and played DMR with any color
> code. If your repeater or hotspot uses another one, set it, or the radio will stay silent on it.

**Starting a DMR call: just press PTT and hold it.** With 997 = DMR Duplex, the D74 "walks the repeater" like a
commercial DMR radio:
1. It sends a short wake-up.
2. It drops back to receive while you keep holding PTT, and listens for the hotspot's downlink.
3. When the hotspot answers, it keys up again by itself and sends the call, timed to the downlink.

When the hotspot answers you hear a short **talk-permit beep** and the radio keys up again, under 1 s after you
press PTT: start talking then.
If nothing answers, it wakes the hotspot again, up to 6 tries, then gives up with a **deny beep**. A duplex hotspot (two antennas or two
radio chips, like the MMDVM Dual Hat) or a repeater answers every time. A **simplex** hotspot never transmits
while it receives, so the walk can't hear it: set 997 to **DMR Simplex**. The D74 then sends one long blind wake-up
and the call in a single transmission, as earlier versions did.

**To hear the talk-permit and deny beeps, turn the radio's beeps on:** menu **914 Beep** = On, and set
menu **915 Beep Volume** high enough to hear (level 1 is easy to miss). With Beep off the walk still works, but
silently: wait for the TX indicator before you talk. The display stays lit for the whole digital transmission.

For testing, use parrots (DMR 9990 private call, YSF parrot, NXDN TG 10, M17 echo, P25 TG 10) rather than live talkgroups.

**P25.** Set UR to `P25` plus a talkgroup number, such as `P2510`, or name an FM memory channel `P25…` (receive only).
The radio then decodes P25 Phase 1 voice from any NAC, and shows the caller (P25 IDs on the hotspot networks are DMR
IDs, so names come from `USERS.DB`) and the talkgroup. Encrypted calls are detected and stay muted. PTT sends a P25
group call to that talkgroup with your **DMR ID** (menu 993) as the source and the NAC from menu 998; with no DMR ID set, PTT
sends ordinary D-STAR. `P25…` UR calls
take precedence over the DMR private-call form `P…`: to make a DMR private call to an ID that starts with 25,
write it as `PC25…`.

### DMR Tier III (trunked)

On a Tier III site the radio doesn't pick a timeslot or simply key up. It registers with the site, asks for a channel
on the control channel, and talks only where the site grants it one. The D74 does this as the mobile station (MS) of
ETSI TS 102 361-4. It was written and tested against the **RadioFoundry** Tier III site (`rdofradio --tier3`) running
on a Pi-Star's MMDVM duplex modem. That site uses one frequency pair: timeslot 1 is the control channel, timeslot 2
carries the calls, so the radio never changes frequency.

**Setting up a channel:** a DV channel on the site's frequency pair (duplex shift, as for the hotspot), with the word
`T3` in the memory name and a DMR target as the UR call:

| Memory name | UR call | Result |
|---|---|---|
| `T3 TG9` | `TG9` | registers with TG 9 as its talkgroup; PTT makes a group call to TG 9 |
| `T3 Parrot` | `PC9990` | registers without a talkgroup (clearing the one it had); PTT makes a private call to 9990 (BrandMeister's parrot) |
| `T3 TG91 ID1234567` | `TG91` | as the first, with its own DMR ID (see below) |

The [codeplug editor](#codeplug-editor) writes these as ordinary DMR channels; add `T3` to the name. The timeslot and
color code of the UR call and the name don't apply: the site decides.

**What the radio does:**
- **Registration.** When you select the channel and the radio hears the site, it registers by itself: a short
  key-up, about 0.3 s, with no PTT. A group channel registers with its talkgroup, and the site then carries that
  talkgroup from BrandMeister. It registers again when the site asks, and after you change channels.
- **PTT.** Hold PTT: the radio sends the call request, drops back to receive while you keep holding, and waits for the
  site's grant. Then you hear the **talk-permit beep** and it keys up again on the granted channel: start talking.
  A refusal, no answer, or someone else talking on your talkgroup gives the **deny beep**. Within 3 s after a call on
  your talkgroup (the site's hang time), PTT goes straight to talking. Beeps need menu 914 Beep on, as for the DMR walk.
- **Private calls** end with the release messages the site expects, so a reply (such as the parrot's) can start at
  once. A call to you (the parrot's playback) arrives as a call alert: the radio answers it by itself with a short
  key-up, then plays the call.
- **Receive.** The radio follows every grant for its talkgroup, all-calls and calls to its ID, and plays only those:
  the site's other calls on the same channel stay silent.
- **The site's talkgroups.** A site carries a talkgroup while any registered radio has it as its subscription. A
  registration without a talkgroup doesn't remove an old subscription on every radio, so if a talkgroup keeps coming
  after you leave it, one of your radios may still hold it (the D74 clears its own).
- **Status.** The channel's label ends with its state: `DMR T3 TG9 REG` (registered), `...` (registering),
  `CALL` (in a call), `NOSITE` (no control channel heard for 3 s), `NOREG` (registration failed).

**The DMR ID.** Without an `ID` word the channel uses menu 993's DMR ID. On a Tier III site the ID is the radio's
address, so two radios with the same ID on one site share one registration, and both answer a private call. If you
run two radios on the same site, give one of them its own ID: write `ID` and the number as a word in the memory name
(up to 8 digits, at most 16777215: over-the-air DMR IDs are 24 bits). Use an ID registered to you (RadioID.net lets
you self-assign one second ID); a hotspot's 9-digit ID can't be sent over the air.

For testing, use the parrot (`PC9990`) or a talkgroup that stays on the site (on RadioFoundry's Pi-Star setup, TG 9).

### MMDVM terminal mode (BlueDV, MMDVMHost)

Like the TH-D75's Reflector Terminal Mode, the D74 can be the "modem" of a reflector client on a PC or phone, with no
hotspot and no RF. D-STAR works with any of the clients below. DMR, YSF, P25 and NXDN need a host that sends MMDVM frames for
those modes, such as MMDVMHost; put the band in DV and set the UR call to the mode's target (`YSF`, `P2510`, `TG91`…):

1. Set **Menu → Configuration → System → 997 Hotspot / Terminal** to **MMDVM Terminal**. A DV or DR band's UR line then
   reads **MMDVM TERMINAL** (see [Screenshots](#screenshots)).
2. Connect the host to the radio's USB port or over Bluetooth:
   - **BlueDV Connect** (Android): turn on the radio's Bluetooth (menu 930), pair the tablet or phone, and connect
     to the TH-D74 in the app. The Frequency setting doesn't matter;
   - **DroidStar** (macOS, Linux, Windows): choose the radio's serial port as the MMDVM modem;
   - BlueDV for Windows ([SERIAL] + [DSTAR], Enable DTR) or MMDVMHost / Pi-Star (D-Star only) should work the same way,
     but are untested.
3. Link the host to a reflector. Calls from it play on **band A** (put it in DV or DR) at your volume, with the
   caller pop-up and RX history, as if received over the air.
4. **Press PTT on a DV/DR band to talk:** the radio runs its D-STAR encoder and sends your voice to the host, with
   your MY call, suffix and UR call, addressed DIRECT (the host routes it to its reflector). **The transmitter stays
   off.** The radio's TX indicator may still show. The audio of the reflector plays on the **radio**, not the tablet.

FM key-ups transmit normally, as on the TH-D75; only DV/DR key-ups go to the host. The CAT port keeps working
alongside (MMDVM frames and CAT commands share it). Set 997 back to DMR Duplex or Simplex for normal over-the-air
D-STAR and our digital modes.

Tested through the REF001 E echo with **BlueDV Connect** on an Android tablet (Bluetooth) and **DroidStar** on macOS
(USB): the key-up reached the reflector with the transmitter off and the echo played back on band A. The no-RF key-up was also verified with a hotspot log and a HackRF
scan (`tools/rfoff_watch.py`, `tools/rf_power.py`); `tools/mmdvm_test.py` checks the protocol. Tips:
- On macOS pick the `cu.usbmodem…` port, not `tty.usbmodem…`. DroidStar keeps the port open after Disconnect:
  quit and restart it instead of reconnecting.
- A DPlus (REF) reflector answers **BUSY** to a second link with the same callsign from the same internet address,
  for example while your hotspot is linked to it. DroidStar then sends headers with blank RPT1/RPT2 and nothing
  comes back. Unlink the hotspot first, or use another reflector.
- BlueDV for iPad/Mac can't reach the D74 (it only sees Bluetooth LE devices), and macOS drops the D74's Bluetooth
  serial link whenever a program closes the port: on a Mac, use USB.

### MMDVM hotspot mode

In hotspot mode the D74 is the **radio of a D-STAR hotspot**. The host (MMDVMHost and a D-STAR gateway, as on
Pi-Star or WPSD) handles the network side, as it would with an MMDVM hotspot board. The D74 transmits what the host
sends and passes on what it hears, all on band A's frequency.

1. Set **Menu → Configuration → System → 997 Hotspot / Terminal** to **MMDVM Hotspot**.
2. Put **band A in DV mode** (not DR) on the hotspot frequency. Use a simplex frequency for a normal hotspot, or set a
   shift/offset if the other radios listen and talk on different frequencies. Keep band A as the operating (PTT)
   band. Band A's UR line then reads **MMDVM HOTSPOT** (see [Screenshots](#screenshots)).
3. **Before the first use, set the time-out timer** (menu **111 Time-out Timer**; 3 min matches MMDVMHost's own
   limit). **Turn off anything that transmits on its own:** DV auto reply, D-PRS / APRS beacons, VOX.
4. Connect the host to the radio's USB port (or Bluetooth serial) as an **MMDVM modem**. In MMDVMHost (`MMDVM.ini`):
   - `[Modem]`: `Protocol=uart`, `UARTPort=` the radio's serial port (`/dev/ttyACM0` on a Raspberry Pi), speed 115200;
   - enable **D-Star only** (`[D-Star] Enable=1`, every other mode `Enable=0`);
   - `[General] Duplex=0` for a simplex hotspot;
   - the frequencies are ignored: band A's frequency is used.
5. Link the gateway to a reflector as usual.

What happens then:
- **A call from the host keys band A up by itself.** The radio sends the host's header (MY, UR, RPT1/RPT2 as the
  host made them), voice and slow data (messages, D-PRS), and releases right after the last frame. Every stock
  transmit check still applies: band edges, TX inhibit, key lock and the time-out timer. Your own TX message and GPS
  data are left out of host calls.
- **A host call is refused** while band A is not in DV, band B is the operating band, or you hold PTT. If you press
  PTT during a host call the host keeps the transmitter until you let go, and your release ends the call. If the host
  goes silent for 1 s, the call ends.
- **D-STAR heard on band A goes to the host** with its header, voice, slow data and end, and also plays on the
  radio's speaker.
- **Your own PTT works normally** and transmits with your own settings: only host calls use the host's header.

You are the licensee of an unattended transmitter: follow your country's rules for hotspots (frequency, ID,
control), and pick a frequency your band plan sets aside for simplex digital or hotspots, not a repeater input.

**Tested** with `tools/mmdvm_test.py` as the host and a Pi-Star duplex hotspot as the "other radio", through the
REF001 E echo:
- the Pi-Star decoded the D74's host-keyed transmission (header, 4.8 s of voice, BER 0.1%);
- the echo came back on band A and reached the host intact (audio level matched the original second by second);
- a 20-character slow-data message made the full round trip.

Your own DV/FM key-ups and terminal mode (transmitter off) were re-checked as unchanged. Try it yourself:

```bash
# band A in DV on the hotspot's input; MY/RPT1/RPT2 from a Pi-Star's config (read over ssh, never printed)
.venv/bin/python tools/mmdvm_test.py --hot --play voice.bin --mmdvm-order --pistar pi-star@pi-star.local \
    --msg "OpenD74 hotspot test" --listen 20 --save echo.bin
```

### Main screen

<img src="docs/images/main_screen.png" width="720">

<sub>Idle on a D-STAR channel, a DMR call, transmitting FM, and single-band mode with the last call (host preview,
placeholder callsigns).</sub>

The active band gets the large card: channel name, frequency (the TX frequency while you transmit), labels for the
channel number, mode (DMR, YSF, NXDN, M17 and P25 included), power, shift, tone and ATT, and the S-meter. During a call
the caller replaces the frequency: DMR / P25 ID or callsign with the name from the SD-card database, the YSF, NXDN or
M17 source, or the D-STAR MY callsign with its suffix and the slow-data message. The other band is the strip below; in
single-band mode that strip shows the last call. The footer shows the talkgroup during a call and the UR / RPT routing
on D-STAR channels.

Settings, in **Menu → Digital → 65 OpenD74**:

| menu | setting | options |
|---|---|---|
| 650 | Clock Format | 24 Hour, 12 Hour |
| 651 | Main Screen | OpenD74, Stock |
| 652 | Voice AGC | Off, Low, Normal (default), High: evens out the level of digital voice (DMR, YSF, NXDN, M17, P25) |
| 653 | DMR RX | TG Filter, TS Filter, TG+TS Filter, Monitor (default): see [DMR receive filter](#dmr-receive-filter) |

The top bar has the clock, key lock, new-message, GPS (grey while searching), Bluetooth and SD card icons and the
battery in percent (green while charging, red at 15 % or less; the radio reports it in steps of about 9 %). During a
scan the card shows a SCAN label, and APRS / NAVITRA / KISS / beacon modes get a label of their own.

<img src="docs/images/menu_screens.png" width="720">

<sub>The menu on the radio: the group tiles, a subgroup list, an item list with values, an option list with the
current value ticked, the Balance slider, the Programmable VFO range, Battery Level, text entry and a confirmation.</sub>

The menu is drawn the same way: the nine groups as coloured tiles, then lists of subgroups, items with their values
(six to a screen) and the option lists of the settings, with the current value ticked and the soft keys (Back, OK,
Write, ...) at the bottom. Value screens get a large card (with a slider for Balance, a gauge for Battery Level and a
bar for the Programmable VFO range), text entry a card with the cursor, confirmations ("Are you sure?") a message
card, and stock's "USE" badge and APRS symbol (Icon) are kept. The Digital Function Menu (F, MODE on a DV / DR
channel) has tiles of its own, and the Memory Channel List (OK on a channel) and its Set Property editor are drawn the
same way, and so is the message pop-up of a page or an APRS message (sender, time and the whole text on one card).
The menu logic and the keys are stock. The F screen and the other stock pop-ups (the banner of a repeated APRS message,
the key-lock message) stay stock, as does any screen the renderer does not know. Not checked on the new screen yet: the
priority-scan indicator. Switch to Stock (651) if something is missing; that turns both off. How it is drawn:
[research/skin.md](research/skin.md).

### Codeplug editor

Kenwood's MCP-D74 and other programs see a P25 or DMR channel as just "DV" with an odd UR call. OpenD74 has its own
editor, a page that runs on your computer and opens in the browser:

```sh
make editor         # or: .venv/bin/python editor/editor.py      ->  http://127.0.0.1:7474
```

On Windows: `.venv\Scripts\python editor\editor.py`. The editor finds the radio by its USB ID, so it picks the right
COM port by itself.

1. Connect the radio with USB, turn it on normally, and choose **Read radio** (about 8 seconds).
2. Edit on the tabs. Each mode shows only the fields it needs, and the editor refuses anything the radio would not
   understand, such as a name with no room left for its `CC7`.
3. Choose **Write to radio**. The button counts your edits ("Write to radio (3)"); with no edits there is nothing to
   write. It lists everything that will change and asks first. The radio restarts when it is done.

| Tab | What you edit |
|---|---|
| Channels | Memories 0 to 999, every mode |
| Scan & call | Program scan limits L0/U0 to L49/U49, the priority channel, the six call channels and their names |
| Groups | The 30 memory group names |
| My D-STAR | Your MY callsigns and TX messages, and which one is in use |
| Callsign list | Reflectors and stations to call (UR calls), in the radio's order: add, edit, move, delete |
| Repeater list | The D-STAR repeater list used in DR mode, with search, and the names it is grouped by |
| APRS | User phrases and status texts |
| DTMF | DTMF and EchoLink memories |
| FM radio | The 10 FM broadcast memories |
| Settings | Every menu setting by its menu number, with the radio's own choices, OpenD74's included |

**What it does to your radio.** It writes through the radio's own PC programming mode. Before writing it saves a backup
in `backups/editor/`. It writes only the bytes you changed, and only if the radio still holds what was read there.
Channels and the two D-STAR lists must be exactly as read, or nothing is written: read again, and the editor keeps your
edits. After writing it reads everything back.

The repeater and callsign lists are linked lists; the radio empties the repeater list, or erases the callsign list, if
their links are broken. The editor checks both before every write and refuses to write lists the radio would reject.
It never writes the calibration, the factory data, Bluetooth pairings or the radio's logs.

Lengths, characters and choices are the firmware's own, read from its editors and run in an emulator:
[research/settings_map.md](research/settings_map.md) and [research/codeplug_map.md](research/codeplug_map.md).

**D-STAR channels** can go **through a repeater or hotspot** (the radio's DR mode, with RPT1 and RPT2) or **direct**. A
repeater or a duplex hotspot ignores a direct call; Pi-Star then logs "non repeater RF header received".

**Limits for now**
- Not yet editable: the 100 position memories, My Position 1 to 5 and APRS object details, voice message slots, the
  secret access code, the time zone and group link.
- The weather channels are shown only. The repeater list has no CSV import or export yet.
- It opens its own files only, not MCP-D74's `.d74` files, and it writes only changes to what it has just read from the
  radio. It can't put a whole old backup back yet, so keep a copy of your radio's data made with MCP-D74 or the SD card
  export too.
- It is tested on macOS. Linux and Windows should work. Before 2026-12-18 it couldn't find the radio on Windows,
  because it looked only for macOS and Linux port names.

The page is served to your own computer only. Codeplug files and backups contain your callsign and IDs, so be careful who
you share them with.

### APRS digipeater

The TH-D75's standalone digipeater, in **Menu → APRS → Digipeater (590–598)**. It relays APRS packets heard on the APRS
data band while the TNC is in APRS mode (not KISS), and it works with the stock APRS functions: beacons, messages and
the station list carry on as before.

| Menu | Setting | Default | What it does |
|---|---|---|---|
| 590 | Digipeat(MyCall) | Off | Relays a packet addressed through your callsign (the APRS My Callsign, with its SSID). |
| 591 | UIcheck | 28 sec | Does not relay the same packet (same source and text) again within this time. 0 turns the check off. Digipeat(MyCall) skips it. |
| 592 | UIdigipeat | Off | Relays a packet whose next hop is one of the 593 aliases, and puts your callsign in its place. |
| 593 | UIdigi Aliases | empty | Up to four aliases, comma separated, each with its exact SSID: `WIDE1-1` matches WIDE1-1 only. |
| 594 | UIflood | Off | Relays flood paths such as `CA3-3` and counts the hops down. |
| 595 | UIflood Alias | empty | The flood name without a number, such as `CA`. |
| 596 | UIfloodSubstitution | First | **First**: adds your callsign on the first hop only. **ID**: on every hop. **NOID**: never. |
| 597 | UItrace | Off | Relays `WIDEn-N` paths, counts the hops down and adds your callsign each time, so the path shows the route. |
| 598 | UItrace Alias | TEMP | The trace name without a number, such as `WIDE`. |

For a fill-in digipeater, set 592 On and 593 to `WIDE1-1`. For a wide-area one, also set 597 On and 598 to `WIDE`.
When more than one matches, they are tried in the D75's order: Digipeat(MyCall), UIdigipeat,
UIflood, UItrace.

To type the aliases: the keypad enters letters and digits, **[#]** types `-`, and **[A/B]** deletes a character.

**How it relays.** A packet waits until the channel is clear and the radio is not transmitting, then goes out like a
stock beacon: on the APRS data band, with the stock TX delay, DCD sense and power. It is dropped if it has waited 30
seconds, or if another digipeater relays it first. The radio never relays its own packets, or a packet that already
went through it.

**Tested** on the air with packets from a HackRF: a `WIDE1-1,WIDE2-1` packet relayed by UIdigipeat, a `WIDE2-2` packet by
UItrace, and a repeat of the same packet held back by UIcheck. Digipeat(MyCall), UIflood and the UIcheck timer are
tested by the host tests (`dmr/test/digi_test.c`), not yet on the air.

### SD card (optional)

Files live in `/KENWOOD/TH-D74/DMR/` on the radio's microSD:
- `USERS.DB`: DMR ID → callsign/name, built with `tools/dmrdb.py` from RadioID.net's public list;
- `TGS.DB`: talkgroup names, built with `tools/dmrdb.py --tg` from BrandMeister;
- `LASTHEARD.CSV` and `PAGES.CSV`: written by the radio.

### Hotspot notes

Tested with an MMDVM duplex hotspot.
- **DMR:** tested on a duplex hotspot (BrandMeister). On a simplex hotspot
  (openSPOT3, 997 = DMR Simplex) receiving works, but transmitting to it doesn't yet.
- **NXDN:** needs a matching RAN.
- **M17:** needs an M17-capable stack, because upstream MMDVMHost dropped M17. Examples: WPSD, or an M17 gateway.
- **P25:** enable P25 in the hotspot (Pi-Star: P25 Mode + P25 Network). The radio's NAC (menu 998) must match the
  hotspot's (default 293).
  The hotspot's ID must be your DMR ID (Pi-Star's SelfOnly). The radio decodes any NAC. The gateway's parrot is
  talkgroup 10. Tested: BER 0.4% into an MMDVM duplex hotspot.
- **POCSAG:** pages come from DAPNET through the hotspot, usually on 439.9875 MHz.

## Install

You need:
- your TH-D74 with a charged battery, and a USB **data** cable;
- a copy of Kenwood's **TH-D74 V1.11** updater (`TH-D74_V111_E.zip` or `TH-D74_V111_e.exe`). Kenwood no longer offers it and
  it can't be included here, so you have to find one yourself. The installer refuses a wrong or changed file;
- Python 3.9 or newer. There is nothing to compile.

1. Save your memories (MCP-D74, or the SD card export).
2. [Download OpenD74](https://github.com/cspencer49519/OpenD74/archive/refs/heads/main.zip) and unpack it.
3. Connect the radio and turn it on normally.
4. In a terminal window, in the OpenD74 folder, run:

```sh
python3 install.py
```

It looks for the updater in this folder and in Downloads, or asks you to drag it into the window. Then it checks your radio,
tells you when to press what, and installs both parts. It takes about 3 minutes. If something is interrupted, run it again.

- **Back to Kenwood's firmware:** `python3 install.py --stock`
- **Try it without touching the radio:** `python3 install.py --check`
- The first run may download `pyserial`, Python's serial port library, into `.venv` in this folder.
- The radio must be on V1.11 (or any OpenD74 version). The installer checks this.
- Tested on one TH-D74A from macOS. Linux, Windows (`py install.py`) and `--stock` on a real radio are untested.

The installer uses `firmware/opend74.patch`, which holds only OpenD74's own code. Your copy of the updater supplies the rest.

## Build

Only needed if you want to change the code or the power-on logo.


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

Get a copy of Kenwood's **TH-D74 V1.11** updater (`TH-D74_V111_e.exe`, see [Install](#install)) and extract its segments:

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

This is the manual way, for images you built yourself. Otherwise use the [installer](#install).

OpenD74 is **two firmware images, and you must flash both**:

| Image | Built as | Radio flash segment | What it contains |
|---|---|---|---|
| **DSP** | `build/opend74_dsp.bin` | `DATA_00E0` | demodulators, modulators and vocoders: DMR, YSF, NXDN, M17, P25, POCSAG |
| **ARM** | `build/opend74_fw.bin` | `FIRMWARE` | the user interface: caller ID, UR targets, receive modes, menus, SD services, logo, version |

The two work as a pair. With only the DSP flashed, the radio has no way to choose a mode or show a call. With only
the ARM flashed, there is nothing to decode or transmit the digital modes. Each image needs its own trip into
programming mode, with a power-cycle in between. The order doesn't matter.

### Enter firmware programming mode

1. Turn the radio **off** and connect it to the computer with a USB **data** cable.
2. Press and **hold PTT and the `1` key** together.
3. While still holding both, **turn the radio on**. Keep holding until the screen changes to the firmware
   programming screen (it shows **Current Version …**), then let go.

   If the radio boots normally instead, turn it off and try again.
4. Check that the computer sees it in programming mode:
   ```sh
   .venv/bin/python tools/thd74flash.py detect --port /dev/cu.usbmodemXXXX   # must print "mode: FWPROG"
   ```
   `PCRIG` means the radio is running normally: go back to step 1. The port is `/dev/cu.usbmodem…` on macOS
   (`ls /dev/cu.usbmodem*`) and usually `/dev/ttyACM0` on Linux. Under WSL, attach the radio to Linux with
   `usbipd` first; that path is untested.

### Flash both images

1. Enter programming mode (above), then flash the **DSP** image:
   ```sh
   make flash-dsp PORT=/dev/cu.usbmodemXXXX
   ```
   Type `FLASH MY RADIO` when asked. The tool erases, writes and has the radio verify the checksum. It ends with
   **FLASH COMPLETE**, or **FAILED** and the reason.
2. **Turn the radio off.** It stays in programming mode until you do; the bootloader shows its own
   "Information Completed" screen.
3. Enter programming mode again, then flash the **ARM** image:
   ```sh
   make flash-arm PORT=/dev/cu.usbmodemXXXX
   ```
4. Turn the radio off, then **on normally**. You should see the OpenD74 power-on logo, and
   **Menu → Configuration → System → 991 Version** should show **V1.0b**.

Notes:
- **The bootloader is never touched.** The flasher refuses to write below flash `0x00200000`. Whatever goes wrong
  with an image, programming mode still works, so you can always flash again.
- **Interrupted flash** (cable pulled, battery flat): enter programming mode and flash the same image again.
- **Back to stock:** flash the extracted stock segments the same way, or run Kenwood's own updater. That should
  work on a radio running OpenD74: the update protocol treats a different version as "update required". It has not
  been tried yet.
  ```sh
  .venv/bin/python tools/thd74flash.py flashseg --port … --segment DATA_00E0 --image re/v111/02_DATA_00E0_00e00000.bin --execute
  .venv/bin/python tools/thd74flash.py flashstock --port … --firmware re/v111/00_FIRMWARE_00200000.bin --execute
  ```
- **The version in programming mode** shows OpenD74's version (V1.0b). CAT `FV` keeps answering V1.11, so
  Kenwood's PC programming software still recognises the radio.

## Troubleshooting

| Symptom | What to check |
|---|---|
| `detect` reports `PCRIG` | The radio is running normally. Power off, then hold **PTT + 1** while powering on. |
| No `/dev/cu.usbmodem*` port | USB cable (data, not charge-only), the radio is powered on, and macOS USB permission prompts. |
| Flash fails part-way, or the radio does not answer | Turn the radio off, start it with **PTT + 1** again and repeat. Each flash needs a fresh start: programming mode accepts one connection per power-on. The bootloader is never touched. |
| The radio still looks stock after flashing | Both parts are needed. With only the DSP part, nothing visible changes. |
| Radio stuck at boot after a DSP flash | Flash the last good DSP image, or the stock `DATA_00E0`. Always build the DSP clean (`make dsp` does). |
| Digital channel stays silent | Memory name prefix or UR call (see [Using it](#using-it)); the hotspot mode is enabled; the color code (menu 992 or `CC7` in the name), RAN or CAN matches. |
| DMR key-ups wake the hotspot but no call follows | Fixed in V0.06b for single-band mode. On older versions, switch to dual band with [F], [A/B]. |
| D-STAR: the hotspot ignores the call | The channel is direct (DV). Use DR mode, or set it in the [codeplug editor](#codeplug-editor) to go through a repeater or hotspot. |
| Two memories suddenly hold the same channel | [F] then [MR] stores the current channel into another memory. Press [MR] alone to recall one. |
| Hear noise on a digital channel | Another mode is on the frequency. Stock audio is muted only while a digital-only channel hears a signal we do not decode. |
| Pager messages do not pop up | Menu 995 Pager RIC must match the page's RIC (0 = show every page). |
| Talkgroup or caller names missing | `USERS.DB` / `TGS.DB` in `/KENWOOD/TH-D74/DMR/` on the microSD (`tools/dmrdb.py`). |

## Repository layout

```
Makefile                 top-level build / flash (tested settings)
dmr/                     receivers / transmitters (freestanding C, host + DSP):
                         dmr_*, ysf_*, nxdn_*, m17*, p25_*, pocsag_rx, golay24, k5 (Viterbi),
                         t3 (DMR Tier III mobile station)
  dsp/                   DSP hook (hook.c), entry, linker script, image build
  arm/                   ARM patch: caller ID, UI, menus, SD services, logo, MMDVM modem / terminal mode,
                         APRS digipeater, main screen (skin*.c)
  vocoder/               AMBE+2 and IMBE: xombe (MIT: AMBE+2 decoder, D-STAR -> AMBE+2 transcoder), mbelib-derived IMBE FEC
                         and dequantization (ISC; xombe synthesizes), IMBE encoder (re-quantizes the D-STAR voice model), voice AGC
  codec2/                Codec2 3200 subset (LGPL-2.1) + staged decoder/encoder for the DSP
  test/                  host tests (some need reference clones under ref/, see dmr/test/Makefile)
install.py               installer: Kenwood's updater + firmware/opend74.patch -> radio
firmware/                OpenD74's changes as a patch (no Kenwood code), made by `make patch`
editor/                  codeplug editor: local web page, channel format, radio link, tests
tools/                   flasher, firmware container, CAT / debug clients, patchers, analysis helpers
re/                      reverse-engineering notes, Ghidra scripts and decompile excerpts (V1.11)
research/                protocol / UI / TX-path research and the roadmap
scripts/build_toolchain.sh   tic6x-elf binutils + GCC
docs/images/             README screenshots
fonts/inter/             Inter typeface (SIL OFL 1.1) for the main screen
CHANGELOG.md             what changed in each version
PLAN.md                  engineering log
```

## Credits and references

* DD4CR, TH-D74 updater format and flashing: https://github.com/cr/thd74
* swiftraccoon, TH-D75 firmware tools: https://github.com/swiftraccoon/thd75-fw
* LA3QMA, TH-D74 CAT command reference: https://github.com/LA3QMA/TH-D74-Kenwood
* geepot, Ghidra C6000 module: https://github.com/geepot/ghidra-c6000
* xombe (x0rro), the AMBE+2 decoder and the D-STAR -> AMBE+2 transcoder: https://github.com/x0rro/xombe
* mbelib: https://github.com/szechyjs/mbelib
* mbelib-neo (https://github.com/arancormonk/mbelib-neo) and urfd-ng's tcd, used as test references (not included)
* jcmerg: the stock mixer injection, xombe integration, voice AGC, DMR receive filter, mode icons and our modes in the
  stock call display (GitHub PR #10; their project continues as https://github.com/jcmerg/0xD74)
* DSD, DMR AMBE interleave tables: https://github.com/szechyjs/dsd
* Codec2 (David Rowe): https://github.com/drowe67/codec2
* G4KLX MMDVMHost and the M17 Project's libm17, used as test references (not included)
* The main screen's layout follows ideas from WaveX for the Baofeng DM-32 (https://github.com/uv32-wavex/wavex-dm32);
  OpenD74's design and code are its own
* Inter typeface (Rasmus Andersson and the Inter Project Authors): https://github.com/rsms/inter

## Contributing

Issues and pull requests are welcome, especially:
- reports from other TH-D74 units (A and E) and from other hotspot setups;
- DSP performance work.

Keep test transmissions on parrots and echoes, and keep `make` producing images that have been tested on the air.

## Licence

OpenD74 is released under the **GNU General Public License v2.0 or later** (`LICENSE`). Included third-party code
keeps its own licence:

* `dmr/vocoder/xombe/`: xombe, MIT (`dmr/vocoder/xombe/LICENSE`, `SOURCE`);
* `dmr/vocoder/` mbelib files and the DSD tables in `dmr/dmr_rx.c`: ISC (`dmr/vocoder/COPYRIGHT.mbelib`);
* `dmr/codec2/`: Codec2, LGPL-2.1 (`dmr/codec2/COPYING`, `README`);
* `tools/thd74fw.py`: GPL-3.0 (based on DD4CR's work);
* `fonts/inter/`: the Inter typeface, SIL Open Font License 1.1 (`fonts/inter/LICENSE.txt`). The main screen's
  bitmap fonts are made from it at build time (`tools/mkfont.py`).

The power-on logo artwork (`dmr/arm/boot_logo.jpg`) is part of OpenD74.
