# Changelog

Versions are shown on the radio in **Menu → Configuration → System → 991 Version**. Flash both images (DSP and ARM) when
you update: see [Flash](README.md#flash).

## V1.0b (2027-01-02)

### Added
- **DMR Tier III trunking.** The radio works as a Tier III mobile station (ETSI TS 102 361-4) on a single-carrier
  site. It was written and tested against the RadioFoundry Tier III site on a Pi-Star MMDVM duplex modem.
  See [DMR Tier III](README.md#dmr-tier-iii-trunked).
  - A DV channel with `T3` in its memory name and `TGnn` or `PCnn` as the UR call is a Tier III channel.
  - The radio registers by itself, with the channel's talkgroup as its subscription. It registers again when the
    site asks.
  - PTT sends a call request and waits for the grant, then gives the talk-permit beep and talks on the granted
    timeslot. During the site's hang time it talks straight away. A refusal gives the deny beep.
  - Private calls end with P_MAINT, so replies such as BrandMeister's parrot (`PC9990`) come back at once. Call
    alerts to the radio are answered, and the call is played.
  - Only calls the radio follows are played and shown.
  - The label shows the state: `REG`, `...`, `CALL`, `NOSITE`, `NOREG`.
  - `ID` plus a number in the memory name gives a Tier III channel its own DMR ID. On a Tier III site the ID is
    the radio's address.
  - Limits are listed in [Known issues](README.md#known-issues).
- **DMR Simplex: Idle bursts between ours** (#15). With menu 997 = DMR Simplex, the 30 ms between our bursts
  now carry DMR Idle bursts (our colour code) instead of bare carrier, which an openSPOT3 reads as a random colour
  code. This was tested on an MMDVM hotspot switched to simplex. An openSPOT3 result is still awaited (test build
  V0.09t1).

### Changed
- **DMR receive corrects single bit errors** in each row and column of voice headers, terminators and control
  messages (BPTC), as MMDVMHost does. Before, such a burst was dropped.

### Fixed
- **Main screen: channel names on DV/DR channels of our modes.** Turning the dial flashed the stock memory name
  before ours ("YSF Parrot", then "YSF ALL"), which looked like skipped channels. The name line now keeps the
  channel's name, and the footer shows the target.
- **Codeplug editor**: it says why Write to radio is greyed out (#8).

## V0.09b (2026-12-31)

Merges three pull requests: jcmerg's #10 (closed by its author, ported onto V0.08c by hand; their work continues in
[0xD74](https://github.com/jcmerg/0xD74)) and Sam Grimee's #13 and #14.

### Added
- **Our modes in the stock call display and RX history** (#10). DMR, YSF, NXDN, P25 and M17 calls appear like a
  D-STAR call, with the caller, the UR field and a message line, in DV and DR, and go into the radio's RX history. DMR
  UR shows the talkgroup with its timeslot (`TG91/1`) and the message line the name and the talkgroup name; YSF shows
  the DG-ID and DN / VW, NXDN the RAN, P25 the NAC, M17 the CAN.
- **Mode icons** DMR, YSF, NXD, M17 and P25 in place of DV/DR on the stock screen while one of these calls is on the
  band, or while UR selects the mode (#10).
- **YSF Voice/Fullrate (VW) receive**, next to DN (#10).
- **Voice AGC** for the digital modes: menu **652** (Off, Low, Normal, High; default Normal) (#10).
- **DMR receive filter**: menu **653 DMR RX** (TG Filter, TS Filter, TG+TS Filter, Monitor; default Monitor) (#10).
  See [DMR receive filter](README.md#dmr-receive-filter).
- **Call card** on the new main screen: a call addressed to you (a D-STAR call to your callsign, or one of our modes'
  calls in the stock call display) opens stock's call pop-up, which the new main screen now draws in its own style:
  caller, name or message, talkgroup or UR / RPT, the time, and stock's Back / OK. Before, that pop-up was invisible
  under the new main screen, blanked the band's labels and S-meter, and swallowed the next key.
- **DMR Simplex receives MS syncs** (#14): with menu 997 on DMR Simplex the receiver looks for both sync patterns, so
  calls from simplex hotspots such as the openSPOT3 are decoded. Transmitting to them doesn't work yet.

### Changed
- **AMBE+2 uses xombe** (MIT) for receive and for the D-STAR → AMBE+2 transcoder on transmit, in place of mbelib /
  mbelib-neo; P25 voice is played by xombe as well (#10). mbelib-neo is no longer part of OpenD74.
- **YSF transmits 12 dB lower than DMR**, measured against a Yaesu radio's own transmission, and Yaesu radios now show
  the caller's callsign (#10).
- The stock-mixer voice path of V0.08b is now jcmerg's original (V0.08b ported it from this PR); the M17 level comes
  from the PR's AGC and Codec2 headroom instead of our fixed gain. Our Codec2 prebuffer and fades stay.
- The OpenD74 settings are 650 Clock Format, 651 Main Screen, 652 Voice AGC, 653 DMR RX (the PR had numbered its two
  650 / 651).
- `install.py` on Linux names the group the radio's port really belongs to (`uucp` on Arch-based systems) when access
  is refused, and retries for 3 s while the port is being set up (#13).

### Fixed
- **Short dropouts with Battery Saver on** during DMR / YSF / NXDN / M17 / P25 traffic (#10).
- **Crackling** in quiet passages and at the start and end of DMR and YSF overs; a short "pip" at the start of a YSF
  call; the channel knob making digital voice louder; after DV → DR during a call the call stayed muted (#10).
- **Cleaner DMR, YSF, NXDN and P25 transmissions**: the transcoder's work is spread more evenly, so the signal no longer
  comes out late about fifty times a second; **M17 transmissions** no longer break up at an MMDVM hotspot (#10).
- In VFO, stock's "Program No.0" label (the frequency inside a program-scan range) now reads VFO on the main screen.

Tested on a TH-D74A: FM and D-STAR key-ups, DMR / YSF / NXDN / P25 parrots and the M17 echo (TX and RX), the call card,
menus 650–653, and terminal-mode RF-off (the PA stayed off on terminal key-ups, nothing on the HackRF).

## V0.08c (2026-12-31)

### Changed
- **Pages and APRS messages get the new look**: the message pop-up is drawn as a card with the sender ("Page · RIC"
  or "Message · callsign"), the time and the whole text wrapped by word (stock cuts it every 19 characters). Back and
  Detail stay. A received page is also the last call, so single band shows it under RECENT.
- Times in the pop-up and under RECENT follow the 12 hour clock setting, like the clock in the top bar.
- README screenshots retaken on the new main screen and menu; the DMR one is now a real parrot call.

### Fixed
- A repeated APRS message (stock shows a banner instead of the pop-up) let stock's S-meter bar of the APRS band through
  over the main screen: a black bar, then a green "5 7 9" scale over the band's name.
- A D-STAR caller with a long call and a suffix (e.g. 8 characters + "/TEST") was cut after 11 characters; it now shows
  whole, in a smaller font when it does not fit the large one.
- In VFO mode the band could keep showing a memory channel's name after leaving the channel; the name is only shown
  while it belongs to what the band is on (the DMR target label in VFO still shows).

## V0.08b (2026-12-31)

### Changed
- **Digital voice plays through the radio's own audio mixer**, as D-STAR does (after jcmerg's
  [PR #10](https://github.com/cspencer49519/OpenD74/pull/10)). Menu 617 FM Auto Det. on DV no longer has to be on:
  DMR, YSF, NXDN, M17 and P25 calls play with it off. Key beeps and the other band's audio now mix over a digital call
  the way they do over D-STAR, so the beep workaround is gone.
- **M17 is louder:** it now plays at the same level as DMR and D-STAR.
- **M17 playback:** a 150 ms buffer and short fades where playback starts and runs dry, so a late frame no longer
  cuts in with a hard click.
- **Configuration → System reads 990 to 999 in order:** 992 DMR Color Code now comes after 991 Version and Reset (999)
  is last, where it used to sit third.
- **NAVITRA menus on every model:** APRS → Others 586 Beacon Type and 587–589 NAVITRA Group Mode, Group Code and
  Message, which stock shows only on Japanese radios, so that group reads 580–589.

### Fixed
- The M17 decoder's underrun counter counted one gap up to four times.

### Added
- **A new main screen** (see [Main screen](README.md#main-screen)): dark rounded cards with Inter text, the active band
  large with coloured labels for channel, mode, power, shift, tone and ATT, a segmented S-meter, a red outline while
  transmitting, the caller in place of the frequency during a call (our modes and D-STAR), the other band or the last
  call below, and the clock, key lock, new message, GPS, Bluetooth, SD and battery on top. SCAN, CCS / DCS and
  APRS / NAVITRA / KISS / beacon labels. The F screen and the stock lock messages stay stock.
- **The menu in the same style:** group tiles, subgroup and item lists with their values (six rows), option lists
  with the current value ticked, checkboxes, two-line lists, value cards (with a slider for Balance, a gauge for
  Battery Level and a range bar for Programmable VFO), text entry, confirmations ("Are you sure?"), stock's "USE"
  badge and the APRS symbol on Icon, and the soft keys. The Digital Function Menu (F, MODE on a DV / DR channel), the
  Memory Channel List (OK on a channel) and its Set Property editor are drawn the same way. Screens are shown only
  once stock has finished drawing them, so fast scrolling no longer flashes a stock frame.
- **The battery in percent** on the main screen in place of the icon (green while charging, red at 15 % or less).
- **Menu Digital → 65 OpenD74:** 650 Clock Format (24 / 12 hour) and 651 Main Screen (OpenD74 / Stock, both the
  main screen and the menu).
- M17 receive counters for debugging: bit errors the decoder corrected per call, the worst frame, and a histogram.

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
