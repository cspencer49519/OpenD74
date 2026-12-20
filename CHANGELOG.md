# Changelog

Versions are shown on the radio in **Menu → Configuration → System → 991 Version**. Flash both images (DSP and ARM) when
you update: see [Flash](README.md#flash).

## V0.08b (2026-12-20)

### Added
- **Received calls in the stock D-STAR call display.** DMR, YSF, NXDN, P25 and M17 calls now appear just like a
  D-STAR call, with the caller, the UR field and a message line, in DV and DR. They also go into the radio's RX history.
  - DMR UR shows the talkgroup with its timeslot, e.g. `TG91/1`. The message line shows the name and the talkgroup
    name, e.g. `Name (WORLD-WIDE)`.
  - YSF shows `YSF` and the DG-ID, with the mode: `DG-ID 10 (DN)` / `(VW)`.
  - NXDN shows the RAN, P25 the NAC, M17 the CAN.
  - The old OpenD74 caller-ID line is gone (the pager line stays).
- **Mode icons** DMR, YSF, NXD, M17 and P25 in place of DV/DR while one of these calls is on the band, or while UR
  selects the mode.
- **YSF Voice/Fullrate (VW) receive**, next to DN.
- **Voice AGC** for the digital modes (menu 650: Off, Low, Normal, High; default Normal).
- **DMR RX filter** (menu 651: TG Filter, TS Filter, TG+TS Filter, Monitor; default Monitor). TG Filter plays only
  the talkgroup in UR, TS Filter only its timeslot. Late entry uses the embedded LC.

### Changed
- **AMBE+2 transmit now uses xombe's D-STAR → AMBE+2 transcoder** (MIT) in place of mbelib-neo. mbelib-neo is no longer
  part of OpenD74. P25 receive is played by xombe as well.
- **YSF transmits 12 dB lower than DMR.** YSF radios play the same voice frame louder than DMR radios, so YSF sounded
  far too loud. Measured against a Yaesu radio's own transmission (same speaker, decoded at the hotspot).
- **Yaesu radios now show the caller's callsign on YSF.** They show it only when the call also carries a radio ID and
  a data record, so OpenD74 now sends both (the radio ID is made from your callsign). Tested with a Yaesu radio.
- Key beeps during a call now come from the stock tone generator, at the menu Beep Volume, as in D-STAR.
- **Digital voice now goes into the stock mixer like D-STAR audio.** The volume knob, the A/B balance and the other
  band work as for D-STAR: an FM call on band A stays audible while a digital call plays on band B. The level matches
  D-STAR.

### Fixed
- After switching DV → DR during a call, the call stayed muted until the next one.
- **Menu 617 FM Auto Det. on DV no longer needs to be on.** With it off, DMR, YSF, NXDN, M17 and P25 calls on a DV
  channel used to decode but play silently. OpenD74 now opens the band's audio itself during the call.
- YSF voice quality (likely issue #7): xombe decoder, AGC, VW frames.
- **Short dropouts with Battery Saver on** (S-meter and busy LED collapsing during DMR/YSF/NXDN/M17/P25 traffic). The
  stock counts a carrier on a DV/DR band as idle after 2 s without D-STAR sync and put the radio to sleep. A carrier on
  a band set to one of our modes now counts as busy, as on FM.
- A short "pip" at the start of a YSF call (the 4FSK noise before the first voice frame), heard in dual band.
- Turning the channel knob no longer makes digital voice louder.
- The mode icon of a DR band no longer falls back to DR at the end of a call when UR selects one of our modes.
- Lower DSP load during digital voice (the voice AGC runs from fast internal memory).
- **Crackling in quiet passages and at the start and end of DMR and YSF overs.** The voice output dropped to exact
  digital zero there, and the speaker path crackled each time it did. Our voice now keeps an inaudible noise floor, as
  D-STAR does. It also enters the speaker only after the amplifier has powered up and leaves before it powers down.
- **Cleaner DMR, YSF, NXDN and P25 transmissions**: the AMBE+2 transcoder's work is spread more evenly, so the
  transmit signal no longer comes out late about fifty times a second.
- **M17 transmissions broke up at an MMDVM hotspot** (dropouts after a second, garbled echo): the AMBE+2 transcoder
  kept running during M17 transmit, on top of the Codec2 encoder, and the DSP ran out of time.
- **M17 was far too quiet with the Voice AGC on, and loud stations clipped.** The AGC now aims at the same speaker
  level for Codec2 as for AMBE+2, and the Codec2 output has headroom.

## Codeplug editor hotfix: Windows (2026-12-18)

The firmware is still V0.07b.

- **The editor now finds the radio on Windows.** It looked only for macOS and Linux port names, so on Windows it always
  said "No radio found". Now it finds the radio by its USB ID, the same way `install.py` does, on every system.
  Start it on Windows with `.venv\Scripts\python editor\editor.py`.
- If another program (MCP-D74, a terminal) has the port open on Windows, the editor now says so.

## Codeplug editor: the whole codeplug (2026-12-18)

The firmware is still V0.07b. This is the editor on your computer (`make editor`).

- **Everything the radio stores, not just channels:** scan limits, the priority and call channels, group names, every
  menu setting by its menu number, your MY callsigns and TX messages, the D-STAR callsign list and repeater list, DTMF
  and EchoLink memories, APRS phrases and status texts, and the FM radio memories. See
  [Codeplug editor](README.md#codeplug-editor).
- **Safer writes.** Settings share storage with values the radio changes by itself, so the editor writes only the bytes
  you changed. It checks the repeater and callsign lists before every write, because the radio would empty or erase a
  list with broken links.
- Tested on a TH-D74A: one change of each kind written, then read back and checked on the radio's own screens.
- The settings and memory layout found for it: [research/settings_map.md](research/settings_map.md),
  [research/codeplug_map.md](research/codeplug_map.md).

## V0.07b (2026-12-18)

### Added
- **Standalone APRS digipeater, as on the TH-D75** (issue #5): Digipeat(MyCall), UIcheck, UIdigipeat with up to four
  aliases, UIflood with ID / NOID / First substitution, and UItrace, in APRS menu 590–598. It follows the D75's rules and
  order, keeps a duplicate check, and sends through the stock APRS transmitter. See
  [APRS digipeater](README.md#aprs-digipeater). Tested on the air with UIdigipeat, UItrace and the duplicate check;
  the rest by host tests.

### Fixed
- **The flashing tool could pick a programming key the radio ignores.** Some images can't be sent with every key. The
  tool then fell back to a key the radio acknowledges but then ignores, so the flash stopped with "no answer" before
  anything was erased. It now uses only the three keys that work, and `make` checks every image it builds.

### Tools
- `tools/aprs_gen.py` and `tools/aprs_demod.py`: make APRS test packets for a HackRF or a sound card, and decode
  captures.
- `tools/dstar_rf.py`: decodes a D-STAR key-up from a HackRF capture (header, checksum, voice frame sync).

The digipeater starts with every function off.

## Installer (2026-12-17)

The firmware is still V0.06b.

- **Installer** (`python3 install.py`): give it Kenwood's V1.11 updater and it guides you through the whole installation. No
  compilers needed. `--stock` puts Kenwood's firmware back.
- The flashing tool tries again when the radio misses the first command, and says what to do if it can't connect.

## V0.06b (2026-12-17)

### Check this before you update
- **The radio now respects DMR color codes.** Earlier versions played any color code and always transmitted on 1. If your
  repeater or hotspot uses another code, set it (menu 992 or the channel name), or the radio will stay silent on it.
- **Set your DMR ID** in menu 993 if you have not. The radio no longer transmits DMR without one. Earlier versions fell back
  to a test ID that was built in, so calls from a radio without an ID went out under someone else's.
- **Set menu 112 Mic Sensitivity to Medium** if you had turned it up for DMR, YSF or NXDN. These modes used to be sent
  6 dB too quiet.

### Added
- **DMR color code**, 0 to 15: menu 992 for the whole radio, or `CC7` in a memory name for one channel. `TS1` / `TS2` in
  the name sets the timeslot. The UR line shows the code when it is not 1.
- **Codeplug editor** (`make editor`): reads the radio over USB, edits channels of every mode with their own fields,
  backs up, writes and checks them. See [Codeplug editor](README.md#codeplug-editor).
- **MMDVM terminal mode for YSF, P25, DMR and NXDN**, besides D-STAR. YSF and P25 are tested with parrots. DMR and NXDN
  are not tested yet.

### Fixed
- **Voice levels.** DMR, YSF and NXDN are transmitted 6 dB louder, at the level of the microphone. Received voice in these
  modes was about 17 dB too loud and clipped, because one gain term came out wrong on the DSP; it is now clean, and about as
  loud as FM over the air and as D-STAR in terminal mode.
- **DMR calls in single-band mode** woke the hotspot but never sent the call.
- **Freezes during terminal-mode key-ups**, most likely. Seen in test builds: the serial task's stack was too small, and
  sending to a slow host could block. No freeze in about 30 key-ups since.
- Typing 999 in the menu opens Reset again, not P25 NAC.

### Known issues
- The display may stay dark when you key up in terminal mode in the new modes.
- Keep menu 617 FM Auto Det. on DV on, or received digital voice can be silent.

## V0.05b (2026-12-14)
- **MMDVM hotspot mode** (menu 997), as the TH-D75's DV Gateway hotspot: the radio is the RF side of a D-STAR hotspot.

## V0.04b (2026-12-13)
- **MMDVM terminal mode** for D-STAR (menu 997), as the TH-D75's Reflector Terminal Mode, over USB and Bluetooth, with the
  transmitter off.

## V0.03b (2026-12-13)
- **Dual D-STAR receive**: both bands decode D-STAR at the same time, as the TH-D75.

## V0.02b (2026-12-13)
- **P25 Phase 1** receive and transmit, with group and unit calls.
- Menu 998 P25 NAC, automatic or fixed.
- **DMR walks the repeater** with one PTT press, with talk-permit and deny beeps. Menu 997 chooses duplex or simplex.
- **Automatic digital TX trim** (menu 996).
- Stock beeps are heard on digital channels, and the display stays lit while transmitting.

## V0.01b (2026-12-12)
- First public version: DMR, YSF, NXDN48 and M17 receive and transmit, POCSAG pager receive, caller ID, per-channel
  receive modes, UR-field targets, SD-card names and logs, power-on logo, flashing tool.
