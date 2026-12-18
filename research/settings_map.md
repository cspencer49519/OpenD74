# TH-D74 V1.11 (+ OpenD74): every menu item → settings memory

Machine-readable version: `research/settings_map.json` (one object per menu item, 217 = 201 stock + 16 OpenD74).
Regenerate both: `/opt/homebrew/bin/python3.14 research/scratch_settings/extract.py [image.od74]` then
`python3 research/scratch_settings/gen_md.py` (rewrites the tables below; the prose is hand-written).

Settings memory = "region 0", 0x00000..0x4FFFF (the MCP-D74 map), RAM mirror 0xC0C00000+addr, accessors
`c0010824(addr,len,dst)` / `c00108da(addr,len,src)` (the write also schedules the flash save of the touched 256-byte
pages). Confidence: **H** = the address/encoding came out of the item's own code (executed, see Method) or was read in
code/data, **M** = inferred from code around it, **L** = guess / not located.

## Method

* The menu tables (groups 0xC012F07C, items 0xC012F138) give item index → menu number, label (T0), kind and flags.
* Every list (kind 0), numeric (kind 2), string (kind 3) and bit-list (kind 1) item's **own getter and setter are run
  in an emulator** (unicorn, `scratch_settings/emu.py`) with `c0010824`/`c00108da` hooked: the setter is called with
  every index min..max and the write (address, length, byte) recorded; the getter is run with every possible stored
  byte (0..255) to learn how out-of-range bytes are displayed. So list option ↔ stored byte mappings are exact, including
  the non-identity ones (reversed lists, +1/+6 offsets, holes). Option texts are the T1 strings of the descriptors.
* Numeric editors: getter/setter of the descriptor (0xC0069A84, 28 B) plus the special cases in `c006922a` / `c00696aa`
  (ids 5, 7, 8, 10); the displayed text of every value comes from running the descriptor's formatter.
* String editors: map 0xC005E614 → descriptor 0xC0060240; the setter is run on a test string; charset = dial page 1 +
  multi-tap key lists of the descriptor.
* Bit lists (kind 1): map 0xC00879B4 → descriptor 0xC0087E6C (20 B: count, get, set, …, T1 list); stored as one byte,
  bit n = option n checked.
* Dedicated screens (other kinds): read in the decompile (`all2_annot.c`), see the `notes` of each entry.
* Defaults: the firmware's own **full reset** `c001d14c` is executed on a copy of the image with the model code set to
  2 (K = TH-D74A); the resulting bytes are decoded with the same map. Exception: the 0x1100.. and 0x1A00.. default
  blocks are copied from initialised RAM data (0xC2214278 / 0xC22141B0, unpacked from a compressed load region at boot,
  not reproduced in the emulator), so for those items the list/numeric descriptor's default is given instead.
* OpenD74 items: from `dmr/arm/menu.c`, `trim.c`, `digi.c`.

## Encodings used in the JSON

| `enc` | meaning |
|---|---|
| `u8 index` | one byte = option index (stored 0..n-1 = options 0..n-1) |
| `u8 enum` | one byte, but not the index: use `options` (stored value → text). Cases: RX Beep 570, Display Area 573, LCD Brightness 902 (reversed), Backlight Control 900 (2,3,0,1), Auto Mute RET 701 (+1), Waypoint Length 541 (6..9), PF keys 940..944 (stored values 5, 23, 25, 26 unused; mic keys also 43) |
| `u8` / `u16le` + `min`/`max` | numeric value; `stored` gives an offset if any (Pitch Frequency: stored = value − 4); `display` = the radio's text for each value |
| `bitmask` | one byte, `options` = `bitN` → text, bit set = checked; `mask` = valid bits |
| `string` | fixed-size field, 0-padded (full length = no terminator), `maxlen`, `charset` (the editor's characters) |
| `pair32` | OpenD74 `{u32 w, u32 ~w}` LE; an invalid pair (e.g. erased FF) = not set |
| `bit` / `bits` + `record_offset` | field of the current channel/VFO record (no fixed address, see below) |
| other text | structures described in `enc` + `notes` |

`options` keys are the **stored** values (strings in JSON). `default` is the displayed text. Strings in the 0x1200
block etc. are plain ASCII; nothing is stored as a {value, ~value} pair in the stock settings — the pairs are OpenD74's.

**Per-channel items.** 103 FM Narrow, 140 Offset Frequency, 620 DSQ Select Type and 621 Digital Code are not global:
they edit the current band's VFO or memory channel record (40 B; VFOs at 0x400, 0x430, 0x460, 0x490, 0x4C0, 0x500, 0x530,
0x560, 0x590, 0x5C0, 0x600, 0x630, 0x660 = table 0xC0163450; memories at 0x4000 + (n/6)*0x100 + (n%6)*0x28): narrow
= record[9] bit 3, offset = u32 Hz at +4 (editor in 50 kHz steps, 0..599), DSQ type = record[14] bits 0..1, digital
code = record[39] (0..99). A codeplug editor should show them per channel, not as settings.

**Visibility flags** (item +3/+4/+5): +3 = only on K models (TH-D74A: 105 WX Alert, 136 Auto Weather Scan, 946 Secret
Access Code); +4 = only on J models (586..589 NAVITRA items); +5 = not available while 403 Operating Mode = GPS
Receiver (most items have it). Some items also have an enable check function (`notes`).

## Tables

<!-- TABLES -->

### 1xx TX/RX

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 100 | 0 | Programmable VFO | 0x5 | 0x750 | 24 | 3 x {u32 lower_hz, u32 upper_hz} LE |  | 136-174 / 216-260 / 410-470 MHz (full reset, K model) | H |
| 101 | 1 | Beat Shift | 0x0 | 0x1000 | 1 | u8 index | 0=Type 1, 1=Type 2, 2=Type 3, 3=Type 4, 4=Type 5, 5=Type 6, 6=Type 7, 7=Type 8 | Type 1 | H |
| 102 | 2 | Detect Out Select | 0x0 | 0x1002 | 1 | u8 index | 0=Off(AF), 1=IF, 2=Detect | Off(AF) | H |
| 103 | 3 | FM Narrow | 0x0 | — | 1 | bit mask 0x08 rec+9 | 0=Off, 1=On |  | H |
| 104 | 4 | MW/SW Antenna | 0x0 | 0x1005 | 1 | u8 index | 0=ANT Connector, 1=Bar Antenna | Bar Antenna | H |
| 105 | 5 | WX Alert | 0x0 | 0x1007 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 110 | 6 | TX Inhibit | 0x0 | 0x1001 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 111 | 7 | Time-out Timer | 0x0 | 0x1003 | 1 | u8 index | 0=0.5  min, 1=1.0  min, 2=1.5  min, 3=2.0  min, 4=2.5  min, 5=3.0  min, 6=3.5  min, 7=4.0  min, 8=4.5  min, 9=5.0  min, 10=10.0 min | 10.0 min | H |
| 112 | 8 | Mic. Sensitivity | 0x0 | 0x1006 | 1 | u8 index | 0=High, 1=Medium, 2=Low | Medium | H |
| 120 | 9 | SSB High Cut | 0x2 | 0x1008 | 1 | u8 | 0..4 (2.2 kHz .. 3.0 kHz) | 2.4 kHz | H |
| 121 | 10 | CW Width | 0x2 | 0x1009 | 1 | u8 | 0..4 (0.3 kHz .. 2.0 kHz) | 1.0 kHz | H |
| 122 | 11 | AM High Cut | 0x2 | 0x100A | 1 | u8 | 0..3 (3.0 kHz .. 7.5 kHz) | 6.0 kHz | H |
| 130 | 12 | Resume | 0x0 | 0x100C | 1 | u8 index | 0=Time, 1=Carrier, 2=Seek | Time | H |
| 131 | 13 | Resume(Digital) | 0x0 | 0x100D | 1 | u8 index | 0=Time, 1=Carrier, 2=Seek | Seek | H |
| 132 | 14 | Time Restart | 0x2 | 0x100E | 1 | u8 | 1..10 (1 sec .. 10 sec) | 5 sec | H |
| 133 | 15 | Carrier Restart | 0x2 | 0x100F | 1 | u8 | 1..10 (1 sec .. 10 sec) | 2 sec | H |
| 134 | 16 | Priority Scan | 0x0 | 0x1011 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 135 | 17 | Scan Auto Backlight | 0x0 | 0x1012 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 136 | 18 | Auto Weather Scan | 0x0 | 0x1013 | 1 | u8 index | 0=Off, 1=15   min, 2=30   min, 3=60   min | Off | H |
| 140 | 19 | Offset Frequency | 0x2 | — | 4 | u32le rec+4 | 0..599 (0.00 MHz .. 29.95 MHz) |  | H |
| 141 | 20 | Auto Offset | 0x0 | 0x1018 | 1 | u8 index | 0=Off, 1=On | On | H |
| 142 | 21 | CALL Key | 0x0 | 0x1019 | 1 | u8 index | 0=CALL, 1=1750Hz | CALL | H |
| 143 | 22 | 1750Hz TX Hold | 0x0 | 0x101A | 1 | u8 index | 0=Off, 1=On | Off | H |
| 150 | 23 | VOX | 0x0 | 0x101B | 1 | u8 index | 0=Off, 1=On | Off | H |
| 151 | 24 | Gain | 0x0 | 0x101C | 1 | u8 index | 0=0, 1=1, 2=2, 3=3, 4=4, 5=5, 6=6, 7=7, 8=8, 9=9 | 4 | H |
| 152 | 25 | Delay | 0x0 | 0x101D | 1 | u8 index | 0=250  ms, 1=500  ms, 2=750  ms, 3=1000 ms, 4=1500 ms, 5=2000 ms, 6=3000 ms | 500  ms | H |
| 153 | 26 | TX on Busy | 0x0 | 0x101E | 1 | u8 index | 0=Off, 1=On | Off | H |
| 160 | 27 | Encode Speed | 0x0 | 0x101F | 1 | u8 index | 0=50   ms, 1=100  ms, 2=150  ms | 100  ms | H |
| 161 | 28 | Pause Time | 0x0 | 0x1020 | 1 | u8 index | 0=100  ms, 1=250  ms, 2=500  ms, 3=750  ms, 4=1000 ms, 5=1500 ms, 6=2000 ms | 500  ms | H |
| 162 | 29 | TX Hold | 0x0 | 0x1021 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 163 | 30 | DTMF Memory | 0x27 | 0x40 | 352 | 10 x {code[16] at 0x40+16n, name[16] at 0x100+16n} | max 16 chars, 0123456789ABCD*# |  | M |
| 164 | 31 | EchoLink Memory | 0x28 | 0x200 | 160 | 10 x {code[8] at 0x200+8n, name[8] at 0x250+8n} | max 8 chars |  | M |
| 170 | 32 | Pitch Frequency | 0x2 | 0x1024 | 1 | u8 | 4..10 (400 Hz .. 1000 Hz), stored = value - 4 | 800 Hz | H |
| 171 | 33 | Reverse | 0x0 | 0x1026 | 1 | u8 index | 0=Normal, 1=Reverse | Normal | H |
| 180 | 34 | QSO Log | 0x0 | 0x1027 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 181 | 35 | LED Control | 0x1 | 0x1028 | 1 | bitmask mask 0x03 | bit0=RX, bit1=FM Radio | RX | H |

### 2xx Memory

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 200 | 36 | View List | 0x6 | — |  | view |  |  | H |
| 201 | 37 | Group Name | 0x0 | 0x14800 | 496 | 30 x char[16] at 0x14800+16g; group 32 (Weather) / 33 (Train) share 0x149E0 | max 16 chars, full ASCII (string editor desc 5) |  | H |
| 202 | 38 | Recall Method | 0x0 | 0x1030 | 1 | u8 index | 0=All Bands, 1=Current Band | All Bands | H |
| 203 | 39 | Group Link | 0xb | — |  | screen 0x17 |  |  | L |
| 204 | 40 | CALL Ch List | 0x7 | — |  | screen |  |  | L |
| 210 | 41 | View List | 0x8 | — |  | view |  |  | M |
| 220 | 42 | View List | 0x9 | — |  | view |  |  | M |

### 3xx Audio File

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 300 | 43 | View List | 0xc | — |  | action, not a setting |  |  | H |
| 301 | 44 | Recording | 0x0 | — |  | action, not a setting | 0=Off, 1=On |  | H |
| 302 | 45 | Recording Band | 0x0 | 0x1031 | 1 | u8 index | 0=A Band, 1=B Band | A Band | H |
| 310 | 46 | View List | 0xd | 0x4CE00 | 128 | 4 x 32-byte record at 0x4CE00+32n: name char[15] (+0), repeat interval u8 (+0x10) |  |  | M |
| 311 | 47 | TX Monitor | 0x0 | 0x1032 | 1 | u8 index | 0=Off, 1=On | On | H |
| 312 | 48 | Digital Auto Reply | 0xe | 0x1A21 | 1 | u8 | 0=Off, 1=Voice Message 1, 2=Voice Message 2, 3=Voice Message 3, 4=Voice Message 4 |  | H |

### 4xx GPS

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 400 | 49 | Built-in GPS | 0x0 | 0x1100 | 1 | u8 index | 0=Off, 1=On | On | H |
| 401 | 50 | My Position | 0xf | 0x11C0 | 1 | u8 + 5 x 32-byte records at 0x1120 | 0=My Position1, 1=My Position2, 2=My Position3, 3=My Position4, 4=My Position5, 5=GPS |  | M |
| 402 | 51 | Position Ambiguity | 0x0 | 0x1101 | 1 | u8 index | 0=Off, 1=1-Digit, 2=2-Digit, 3=3-Digit, 4=4-Digit | Off | H |
| 403 | 52 | Operating Mode | 0x0 | 0x1102 | 1 | u8 index | 0=Normal, 1=GPS Receiver | Normal | H |
| 404 | 53 | Battery Saver | 0x0 | 0x1103 | 1 | u8 index | 0=Off, 1=1    min, 2=2    min, 3=4    min, 4=8    min, 5=Auto | Auto | H |
| 405 | 54 | PC Output | 0x0 | 0x1104 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 406 | 55 | Sentence | 0x1 | 0x1105 | 1 | bitmask mask 0x3F | bit0=$GPGGA, bit1=$GPGLL, bit2=$GPGSA, bit3=$GPGSV, bit4=$GPRMC, bit5=$GPVTG |  | H |
| 410 | 56 | Track Log | 0x0 | 0x1106 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 411 | 57 | Clear Track Log | 0xc | — |  | action, not a setting |  |  | H |
| 412 | 58 | Record Method | 0x0 | 0x1108 | 1 | u8 index | 0=Time, 1=Distance, 2=Beacon | Time | H |
| 413 | 59 | Interval | 0x2 | 0x1110 | 2 | u16le | 2..1800 (2 sec .. 1800 sec) | 10 sec | H |
| 414 | 60 | Distance | 0x2 | 0x1112 | 2 | u16le | 1..999 (0.01 mile .. 9.99 mile) | 0.01 mile | H |

### 5xx APRS

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 500 | 61 | My Callsign | 0x3 | 0x1200 | 9 | string | max 9 chars, -0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ | NOCALL | H |
| 501 | 62 | Icon | 0x10 | 0x1367 | 3 | 0x1367 char symbol table ('/', '\\' or overlay), 0x1368 char symbol code; 0x1369 u8 NAVITRA icon |  |  | M |
| 502 | 63 | Position Comment | 0x0 | 0x1222 | 1 | u8 index | 15 options: 0=Off Duty, 1=Enroute, 2=In Service, 3=Returning, … (JSON) | In Service | H |
| 503 | 64 | Status Text | 0x11 | 0x122F | 1 | u8 selector + 5 x {char[42] text, u8 TX rate} | 0=Status Text1, 1=Status Text2, 2=Status Text3, 3=Status Text4, 4=Status Text5 | Status Text1 | H |
| 504 | 65 | Packet Path | 0x12 | 0x1375 | 168 | struct (RAM copy 0xC2359F6C) | 0=New-N, 1=Relay, 2=Region, 3=Others1, 4=Others2, 5=Others3 |  | H |
| 505 | 66 | Data Speed | 0x0 | 0x120C | 1 | u8 index | 0=1200 bps, 1=9600 bps | 1200 bps | H |
| 506 | 67 | Data Band | 0x0 | 0x120B | 1 | u8 index | 0=A Band, 1=B Band | A Band | H |
| 507 | 68 | DCD Sense | 0x0 | 0x120D | 1 | u8 index | 0=Busy, 1=Detect Data, 2=Off (Ignore) | Busy | H |
| 508 | 69 | TX Delay | 0x0 | 0x120F | 1 | u8 index | 0=100  ms, 1=150  ms, 2=200  ms, 3=300  ms, 4=400  ms, 5=500  ms, 6=750  ms, 7=1000 ms | 200  ms | H |
| 509 | 70 | APRS Lock | 0x1 | 0x120A | 1 | bitmask mask 0x07 | bit0=Frequency, bit1=PTT, bit2=APRS Key | (none) | H |
| 510 | 71 | Method | 0x0 | 0x136A | 1 | u8 index | 0=Manual, 1=PTT, 2=Auto, 3=SmartBeaconing | Auto | H |
| 511 | 72 | Initial Interval | 0x0 | 0x136B | 1 | u8 index | 0=0.2  min, 1=0.5  min, 2=1    min, 3=2    min, 4=3    min, 5=5    min, 6=10   min, 7=20   min, 8=30   min, 9=60   min | 1    min | H |
| 512 | 73 | Decay Algorithm | 0x0 | 0x136C | 1 | u8 index | 0=Off, 1=On | On | H |
| 513 | 74 | Prop. Pathing | 0x0 | 0x136D | 1 | u8 index | 0=Off, 1=On | On | H |
| 514 | 75 | Speed | 0x0 | 0x1220 | 1 | u8 index | 0=Off, 1=On | On | H |
| 515 | 76 | Altitude | 0x0 | 0x1221 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 516 | 77 | Object | 0x13 | 0x19C0 | 1 | u8 selector + 3 x 64-byte object records at 0x1900 | 0=Object1, 1=Object2, 2=Object3 | Object1 | M |
| 520 | 78 | QSY Info. in Status | 0x0 | 0x1361 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 521 | 79 | Tone/Narrow | 0x0 | 0x1362 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 522 | 80 | Shift/Offset | 0x0 | 0x1363 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 523 | 81 | QSY Limit Distance | 0x2 | 0x1364 | 1 | u8 | 0..250 (Off .. 2500 mile) | Off | H |
| 530 | 82 | Low/High Speed | 0x2 | 0x136E | 1 | u8 | 2..30 | 5 | H |
| 531 | 83 | Slow Rate | 0x2 | 0x1370 | 1 | u8 | 1..100 (1 min .. 100 min) | 30 min | H |
| 532 | 84 | Fast Rate | 0x2 | 0x1371 | 1 | u8 | 10..180 (10 sec .. 180 sec) | 120 sec | H |
| 533 | 85 | Turn Angle | 0x2 | 0x1372 | 1 | u8 | 5..90 (5 deg .. 90 deg) | 28 deg | H |
| 534 | 86 | Turn Slope | 0x2 | 0x1373 | 1 | u8 | 1..255 (1 (10deg/speed) .. 255 (10deg/speed)) | 26 (10deg/speed) | H |
| 535 | 87 | Turn Time | 0x2 | 0x1374 | 1 | u8 | 5..180 (5 sec .. 180 sec) | 60 sec | H |
| 540 | 88 | Format | 0x0 | 0x1213 | 1 | u8 index | 0=NMEA, 1=MAGELLAN, 2=KENWOOD | NMEA | H |
| 541 | 89 | Length | 0x0 | 0x1214 | 1 | u8 enum | 6=6-Char, 7=7-Char, 8=8-Char, 9=9-Char | 6-Char | H |
| 542 | 90 | Output | 0x0 | 0x1215 | 1 | u8 index | 0=All, 1=Local, 2=Filtered | All | H |
| 550 | 91 | Position Limit | 0x2 | 0x1365 | 1 | u8 | 0..250 (Off .. 2500 mile) | Off | H |
| 551 | 92 | Filter Type | 0x1 | 0x1366 | 1 | bitmask mask 0x7F | bit0=Weather, bit1=Digipeater, bit2=Mobile, bit3=Object, bit4=NAVITRA, bit5=1-Way, bit6=Others | Weather, Digipeater, Mobile, Object, NAVITRA, 1-Way, Others | H |
| 560 | 93 | User Phrases | 0x14 | 0x1500 | 256 | 8 x char[32] at 0x1500+32n | max 32 chars |  | H |
| 561 | 94 | Auto Reply | 0x0 | 0x14B0 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 562 | 95 | Reply To | 0x3 | 0x14F5 | 9 | string | max 9 chars, *-0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ | * | H |
| 563 | 96 | Reply Delay Time | 0x0 | 0x14B1 | 1 | u8 index | 0=0   sec, 1=10  sec, 2=20  sec, 3=30  sec, 4=60  sec | 10  sec | H |
| 564 | 97 | Reply Message Text | 0x3 | 0x14B2 | 67 | string | max 50 chars, printable ASCII |  | H |
| 570 | 98 | RX Beep | 0x0 | 0x185E | 1 | u8 enum | 4=Off, 3=Message Only, 2=Mine, 1=All New, 0=All | All | H |
| 571 | 99 | TX Beep | 0x0 | 0x185F | 1 | u8 index | 0=Off, 1=On | On | H |
| 572 | 100 | Special Call | 0x3 | 0x1860 | 9 | string | max 9 chars, -0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ |  | H |
| 573 | 101 | Display Area | 0x0 | 0x1869 | 1 | u8 enum | 2=Entire Always, 1=Entire Display, 0=One Line | Entire Always | H |
| 574 | 102 | Interrupt Time | 0x0 | 0x186A | 1 | u8 index | 0=3   sec, 1=5   sec, 2=10  sec, 3=20  sec, 4=30  sec, 5=60  sec, 6=Infinite | 10  sec | H |
| 575 | 103 | APRS Voice | 0x0 | 0x1219 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 580 | 104 | PC Output | 0x0 | 0x1216 | 1 | u8 index | 0=Off, 1=Raw Packets, 2=Waypoints | Off | H |
| 581 | 105 | Network | 0x15 | 0x1460 | 7 | u8 + char[6] | 0=APRS (APK004), 1=Altnet | APRS (APK004) | H |
| 582 | 106 | Voice Alert | 0x0 | 0x121A | 1 | u8 index | 0=Off, 1=On, 2=RX Only | Off | H |
| 583 | 107 | VA Frequency | 0x2 | 0x121B | 1 | u8 | 0..49 (67.0  Hz .. 254.1 Hz) | 100.0 Hz | H |
| 584 | 108 | Message Group Code | 0x3 | 0x1800 | 59 | string | max 59 chars, *,-0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ | ALL,QST,CQ,KWD | H |
| 585 | 109 | Bulletin Group Code | 0x3 | 0x183B | 35 | string | max 35 chars, ,-0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ |  | H |
| 586 | 110 | Beacon Type | 0x0 | 0x1209 | 1 | u8 index | 0=APRS, 1=NAVITRA | APRS | H |
| 587 | 111 | NAVITRA Group Mode | 0x0 | 0x1871 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 588 | 112 | NAVITRA Group Code | 0x3 | 0x1872 | 3 | string | max 3 chars, 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ | 000 | H |
| 589 | 113 | NAVITRA Message | 0x16 | 0x1875 | 101 | 5 x char[20] at 0x1875+20n; 0x18D9 u8 selected |  |  | M |
| 590 | 208 | Digipeat(MyCall) | 0x0 | 0x1B00 | 1 | u8 | 0=Off, 1=On | Off | H |
| 591 | 209 | UIcheck | 0x0 | 0x1B01 | 1 | u8 | 0..250 | 28 sec | H |
| 592 | 210 | UIdigipeat | 0x0 | 0x1B02 | 1 | u8 | 0=Off, 1=On | Off | H |
| 593 | 211 | UIdigi Aliases | 0x3 | 0x1B08 | 40 | string | max 39 chars, A-Z 0-9 - , |  | H |
| 594 | 212 | UIflood | 0x0 | 0x1B03 | 1 | u8 | 0=Off, 1=On | Off | H |
| 595 | 213 | UIflood Alias | 0x3 | 0x1B30 | 6 | string | max 5 chars, A-Z 0-9 - |  | H |
| 596 | 214 | UIfloodSubstitution | 0x0 | 0x1B04 | 1 | u8 | 2=First, 0=ID, 1=NOID | First | H |
| 597 | 215 | UItrace | 0x0 | 0x1B05 | 1 | u8 | 0=Off, 1=On | Off | H |
| 598 | 216 | UItrace Alias | 0x3 | 0x1B38 | 6 | string | max 5 chars, A-Z 0-9 - | TEMP | H |

### 6xx Digital

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 600 | 114 | View History | 0x17 | — |  | view |  |  | H |
| 610 | 115 | My Callsign | 0x18 | 0x2B0 | 73 | u8 selected 0..5 + 6 x {char[8] callsign, char[4] memo} at 0x2B1+12n | max 8 chars, A-Z 0-9 / space |  | H |
| 611 | 116 | TX Message | 0x19 | 0x1A60 | 101 | u8 0=Off,1..5 + 5 x char[20] at 0x1A61+20n | 0=Off, 1=TX Message 1, 2=TX Message 2, 3=TX Message 3, 4=TX Message 4, 5=TX Message 5 |  | H |
| 612 | 117 | Direct Reply | 0x0 | 0x1A00 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 613 | 118 | Auto Reply Timing | 0x0 | 0x1A01 | 1 | u8 index | 0=Immediate, 1=5   sec, 2=10  sec, 3=20  sec, 4=30  sec, 5=60  sec | Immediate | H |
| 614 | 119 | Data TX End Timing | 0x0 | 0x1A02 | 1 | u8 index | 0=Off, 1=0.5 sec, 2=1   sec, 3=1.5 sec, 4=2   sec | Off | H |
| 615 | 120 | EMR Volume Level | 0x2 | 0x1A03 | 1 | u8 | 1..50 (Level  1 .. Level 50) | Level 25 | H |
| 616 | 121 | RX AFC | 0x0 | 0x1A04 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 617 | 122 | FM Auto Det. on DV | 0x0 | 0x1A05 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 618 | 123 | Data Frame Output | 0x0 | 0x1A06 | 1 | u8 index | 0=All, 1=Related to DSQ, 2=DATA Mode | All | H |
| 619 | 124 | Break Call | 0x0 | — |  | runtime | 0=Off, 1=On |  | M |
| 620 | 125 | Select Type | 0x0 | — | 1 | bits mask 0x03 rec+14 | 0=Off, 1=Code Squelch, 2=Callsign Squelch |  | H |
| 621 | 126 | Digital Code | 0x2 | — | 1 | u8 rec+39 | 0..99 (00 .. 99) |  | H |
| 630 | 127 | GPS Info. in Frame | 0x0 | 0x1A0A | 1 | u8 index | 0=Off, 1=On | Off | H |
| 631 | 128 | Sentence | 0x1 | 0x1A0B | 1 | bitmask mask 0x3F | bit0=$GPGGA, bit1=$GPGLL, bit2=$GPGSA, bit3=$GPGSV, bit4=$GPRMC, bit5=$GPVTG |  | H |
| 632 | 129 | Auto TX | 0x0 | 0x1A0C | 1 | u8 index | 0=Off, 1=0.2  min, 2=0.5  min, 3=1    min, 4=2    min, 5=3    min, 6=5    min, 7=10   min, 8=20   min, 9=30   min, 10=60   min | Off | H |
| 640 | 130 | Display Method | 0x0 | 0x1A0D | 1 | u8 index | 0=Off, 1=All, 2=Related to DSQ, 3=My Station Only | All | H |
| 641 | 131 | Single Display Size | 0x0 | 0x1A0E | 1 | u8 index | 0=Half Display, 1=Entire Display | Entire Display | H |
| 642 | 132 | Dual Display Size | 0x0 | 0x1A0F | 1 | u8 index | 0=Half Display, 1=Entire Display | Entire Display | H |
| 643 | 133 | Display Hold Time | 0x0 | 0x1A10 | 1 | u8 index | 0=0   sec, 1=3   sec, 2=5   sec, 3=10  sec, 4=20  sec, 5=30  sec, 6=60  sec, 7=Infinite | 10  sec | H |
| 644 | 134 | Callsign Announce | 0x0 | 0x1A11 | 1 | u8 index | 0=Off, 1=Kerchunk, 2=Except Kerchunk, 3=My Station Only, 4=All | Off | H |
| 645 | 135 | Standby Beep | 0x0 | 0x1A12 | 1 | u8 index | 0=Off, 1=On | Off | H |

### 7xx FM Broadcasting

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 700 | 136 | FM Radio Mode | 0x0 | 0x1040 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 701 | 137 | Auto Mute RET. Time | 0x0 | 0x1041 | 1 | u8 enum | 1=1   sec, 2=2   sec, 3=3   sec, 4=4   sec, 5=5   sec, 6=6   sec, 7=7   sec, 8=8   sec, 9=9   sec, 10=10  sec | 3   sec | H |
| 710 | 138 | FM Radio List | 0xa | — |  | screen |  |  | L |

### 8xx SD Card

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 800 | 139 | Config Data | 0x1a | — |  | action, not a setting |  |  | H |
| 801 | 140 | Config Data + V.Msg | 0x1a | — |  | action, not a setting |  |  | H |
| 802 | 141 | Repeater List Only | 0x1a | — |  | action, not a setting |  |  | H |
| 803 | 142 | Callsign List Only | 0x1a | — |  | action, not a setting |  |  | H |
| 810 | 143 | Config Data | 0xc | — |  | action, not a setting |  |  | H |
| 811 | 144 | Config Data + V.Msg | 0xc | — |  | action, not a setting |  |  | H |
| 812 | 145 | Repeater List Only | 0xc | — |  | action, not a setting |  |  | H |
| 813 | 146 | Callsign List Only | 0xc | — |  | action, not a setting |  |  | H |
| 820 | 147 | Execute | 0x1b | — |  | action, not a setting |  |  | H |
| 830 | 148 | Execute | 0x1c | — |  | action, not a setting |  |  | H |
| 840 | 149 | View | 0x4 | — |  | info, not a setting |  |  | H |

### 9xx Configuration

| menu | item | label | kind | addr | len | encoding | values | default | conf |
|---|---|---|---|---|---|---|---|---|---|
| 900 | 150 | Backlight Control | 0x0 | 0x1060 | 1 | u8 enum | 2=Auto, 3=Auto(DC-IN), 0=Manual, 1=On | Auto(DC-IN) | H |
| 901 | 151 | Backlight Timer | 0x2 | 0x1061 | 1 | u8 | 3..60 (3 sec .. 60 sec) | 10 sec | H |
| 902 | 152 | LCD Brightness | 0x0 | 0x1062 | 1 | u8 enum | 2=High, 1=Medium, 0=Low | High | H |
| 903 | 153 | Power-on Message | 0x3 | 0x10C0 | 16 | string | max 16 chars, printable ASCII | HELLO !! | H |
| 904 | 154 | Single Band Display | 0x0 | 0x1063 | 1 | u8 index | 0=Off, 1=GPS(Altitude), 2=GPS(GS), 3=Date | Date | H |
| 905 | 155 | Meter Type | 0x0 | 0x1064 | 1 | u8 index | 0=Type 1, 1=Type 2, 2=Type 3 | Type 1 | H |
| 906 | 156 | Background Color | 0x0 | 0x1065 | 1 | u8 index | 0=Black, 1=White | Black | H |
| 910 | 157 | Balance | 0x1d | 0x1066 | 1 | u8 | 0=A:100/ B:0, 1=A:100/ B:25, 2=A:100/ B:50, 3=A:100/ B:75, 4=A:100/ B:100, 5=A: 75/ B:100, 6=A: 50/ B:100, 7=A: 25/ B:100, 8=A:  0/ B:100, 9=Operation Band Only | A:100/ B:100 | H |
| 911 | 158 | TX/RX EQ | 0x1 | 0x1067 | 1 | bitmask mask 0x07 | bit0=RX EQ, bit1=TX EQ(FM,NFM), bit2=TX EQ(DV) | (none) | H |
| 912 | 159 | TX EQ Level | 0x1f | 0x1068 | 4 | 4 x u8, one per EQ band | 0..12 | 9 9 9 9 | H |
| 913 | 160 | RX EQ Level | 0x1e | 0x106C | 5 | 5 x u8, one per EQ band | 0..18 | 9 9 9 9 9 | H |
| 914 | 161 | Beep | 0x0 | 0x1071 | 1 | u8 index | 0=Off, 1=On | On | H |
| 915 | 162 | Beep Volume | 0x2 | 0x1072 | 1 | u8 | 0..6 (Level 1 .. Level 7) | Level 5 | H |
| 916 | 163 | Voice Guidance | 0x0 | 0x1073 | 1 | u8 index | 0=Off, 1=Manual, 2=Auto1, 3=Auto2 | Off | H |
| 917 | 164 | Voice Guidance Vol. | 0x2 | 0x1074 | 1 | u8 | 0..6 (Level 1 .. Level 7) | Level 5 | H |
| 918 | 165 | USB Audio Out. Lvl. | 0x2 | 0x1075 | 1 | u8 | 0..6 (Level 1 .. Level 7) | Level 7 | H |
| 920 | 166 | Battery Saver | 0x0 | 0x1076 | 1 | u8 index | 0=Off, 1=0.2 sec, 2=0.4 sec, 3=0.6 sec, 4=0.8 sec, 5=1.0 sec, 6=2.0 sec, 7=3.0 sec, 8=4.0 sec, 9=5.0 sec | 1.0 sec | H |
| 921 | 167 | APO: Auto Power Off | 0x0 | 0x1077 | 1 | u8 index | 0=Off, 1=15   min, 2=30   min, 3=60   min | 30   min | H |
| 922 | 168 | Battery Level | 0x4 | — |  | info, not a setting |  |  | H |
| 930 | 169 | Bluetooth | 0x0 | 0x1078 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 931 | 170 | Connect | 0x21 | — |  | screen |  |  | L |
| 932 | 171 | Device Search | 0x23 | — |  | action, not a setting |  |  | H |
| 933 | 172 | Disconnect | 0x24 | — |  | action, not a setting |  |  | H |
| 934 | 173 | Pairing Mode | 0x25 | — |  | action, not a setting |  |  | H |
| 935 | 174 | Device Information | 0x26 | 0x10D0 | 19 | char[19] | max 19 chars |  | M |
| 936 | 175 | Auto Connect | 0x0 | 0x1079 | 1 | u8 index | 0=Off, 1=On | On | H |
| 940 | 176 | PF1 Key | 0x0 | 0x107A | 1 | u8 enum | 27 options: 0=Recording, 1=Voice Message 1, 2=Voice Message 2, 3=Voice Message 3, … (JSON) | Balance | H |
| 941 | 177 | PF2 Key | 0x0 | 0x107B | 1 | u8 enum | 27 options: 0=Recording, 1=Voice Message 1, 2=Voice Message 2, 3=Voice Message 3, … (JSON) | GPS | H |
| 942 | 178 | PF1 (Mic) | 0x0 | 0x107C | 1 | u8 enum | 51 options: 0=Recording, 1=Voice Message 1, 2=Voice Message 2, 3=Voice Message 3, … (JSON) | A/B | H |
| 943 | 179 | PF2 (Mic) | 0x0 | 0x107D | 1 | u8 enum | 51 options: 0=Recording, 1=Voice Message 1, 2=Voice Message 2, 3=Voice Message 3, … (JSON) | VFO | H |
| 944 | 180 | PF3 (Mic) | 0x0 | 0x107E | 1 | u8 enum | 51 options: 0=Recording, 1=Voice Message 1, 2=Voice Message 2, 3=Voice Message 3, … (JSON) | MR | H |
| 945 | 181 | Cursor Shift | 0x0 | 0x107F | 1 | u8 index | 0=Off, 1=1.0 sec, 2=1.5 sec, 3=2.0 sec | Off | H |
| 946 | 182 | Secret Access Code | 0x29 | 0x1080 | 3 | 3 bytes (code digits) | max 3 chars |  | M |
| 950 | 183 | Setting | 0x20 | — |  | screen |  |  | L |
| 960 | 184 | Keys Lock Type | 0x1 | 0x1084 | 1 | bitmask mask 0x03 | bit0=Key Lock, bit1=Frequency Lock | Key Lock, Frequency Lock | H |
| 961 | 185 | DTMF Keys Lock | 0x0 | 0x1085 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 962 | 186 | Mic Keys Lock | 0x0 | 0x1086 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 963 | 187 | Volume Lock | 0x0 | 0x1087 | 1 | u8 index | 0=Off, 1=On | Off | H |
| 970 | 188 | Speed, Distance | 0x0 | 0x1088 | 1 | u8 index | 0=mi/h, mile, 1=km/h, km, 2=knots, nm | mi/h, mile | H |
| 971 | 189 | Altitude, Rain | 0x0 | 0x1089 | 1 | u8 index | 0=feet, inch, 1=m, mm | feet, inch | H |
| 972 | 190 | Temperature | 0x0 | 0x108A | 1 | u8 index | 0=°F, 1=°C | °F | H |
| 973 | 191 | Latitude, Longitude | 0x0 | 0x108B | 1 | u8 index | 0=dd°mm.mm', 1=dd°mm'ss.s" | dd°mm.mm' | H |
| 974 | 192 | Grid Square Format | 0x0 | 0x108C | 1 | u8 index | 0=Maidenhead Grid, 1=SAR Grid (CONV), 2=SAR Grid (CELL) | Maidenhead Grid | H |
| 980 | 193 | USB Function | 0x0 | 0x108D | 1 | u8 index | 0=COM+AF/IF Output, 1=Mass Storage | COM+AF/IF Output | H |
| 981 | 194 | PC Output(GPS) | 0x0 | 0x108E | 1 | u8 index | 0=USB, 1=Bluetooth | USB | H |
| 982 | 195 | PC Output(APRS) | 0x0 | 0x108F | 1 | u8 index | 0=USB, 1=Bluetooth | USB | H |
| 983 | 196 | KISS | 0x0 | 0x1090 | 1 | u8 index | 0=USB, 1=Bluetooth | USB | H |
| 984 | 197 | DV/DR | 0x0 | 0x1091 | 1 | u8 index | 0=USB, 1=Bluetooth | USB | H |
| 990 | 198 | Language | 0x0 | 0x1092 | 1 | u8 index | 0=English, 1=Japanese | English | H |
| 991 | 199 | Version | 0x4 | — |  | info, not a setting |  |  | H |
| 992 | 207 | DMR Color Code | 0x0 | 0x10E4 | 8 | pair32 mask 0x0F000000 | 16 options: 0=0, 1=1, 2=2, 3=3, … (JSON) | 1 | H |
| 993 | 201 | DMR ID | 0x3 | 0x10F0 | 8 | pair32 | 1..16777215 | not set | H |
| 994 | 202 | NXDN ID | 0x3 | 0x10F8 | 8 | pair32 mask 0x0000FFFF | 1..65535 | not set | H |
| 995 | 203 | Pager RIC | 0x3 | 0x10E4 | 8 | pair32 mask 0x001FFFFF | 1..2097151 | not set | H |
| 996 | 204 | Digital TX Trim | 0x0 | 0x10EC | 4 | struct mask 0x3F | 42 options: 0=Auto, 1=-1000 Hz, 2=-950 Hz, 3=-900 Hz, … (JSON) | Auto | H |
| 997 | 205 | Hotspot / Terminal | 0x0 | 0x10EC | 1 | bits mask 0xC0 | 0=DMR Duplex, 128=DMR Simplex, 64=MMDVM Terminal, 192=MMDVM Hotspot | DMR Duplex | H |
| 998 | 206 | P25 NAC | 0x3 | 0x10F8 | 8 | pair32 mask 0xFFFF0000 | max 4 chars, 0123456789ABCDEF | Auto | H |
| 999 | 200 | Reset | 0x0 | — |  | action, not a setting | 0=VFO Reset, 1=Partial Reset, 2=Full Reset |  | H |

<!-- /TABLES -->

## Composite settings (the dedicated screens), in more detail

* **100 Programmable VFO** 0x750: 3 × {u32 lower Hz, u32 upper Hz}: 144 MHz band 0x750/0x754, 220 MHz band 0x758/0x75C,
  430 MHz band 0x760/0x764 (chosen by `c002f628`). Shown as whole MHz, upper shown as upper/1e6 − 1 (exclusive bound).
  Loaded into RAM 0xC235BA04 at boot → **needs a restart** to take effect if written behind the radio's back.
* **163 DTMF Memory** 10 × {code 16 B @0x40+16n, name 16 B @0x100+16n}; **164 EchoLink Memory** 10 × {code 8 B
  @0x200+8n, name 8 B @0x250+8n} (descriptor table 0xC0052B94). Code length = bytes before the first 0.
* **201 Group Name** 30 × 16 chars @0x14800+16g; one extra 16-char slot @0x149E0 shared by group 32 "Weather" / 33
  "Train". An empty name is saved as the default text.
* **310 Voice Message** 4 × 32 B @0x4CE00: name 15 chars (+0), repeat interval 0..60 s (+0x10, numeric editor 24).
  **312 Digital Auto Reply** 0x1A21: 0 Off, n = voice message n (1..4).
* **401 My Position** 0x11C0: 0..4 = My Position 1..5, 5 = GPS; 5 × 32 B @0x1120: lat/lon/alt u32 at +0/+4/+8, name 8 chars at +0xE (M).
* **501 Icon** 0x1367 symbol table char + 0x1368 symbol code char (APRS); 0x1369 NAVITRA icon.
* **503 Status Text** 0x122F selected (0..4); text n (42 chars) at 0x1230/0x1260/0x1290/0x12C0/**0x1300**; TX rate
  byte at 0x125A/0x128A/0x12BA/0x12EA/0x132A (Off, 1/1 … 1/8; M). Note the 5th text is not at 0x12F0.
* **504 Packet Path** 0x1375 type (New-N, Relay, Region, Others1..3); New-N: 0x1376 WIDE1-1 on/off, 0x1377 hops 0..7;
  Relay: 0x1378 RELAY on/off, 0x1379 hops 0..7; Region: 0x137A 5-char abbreviation, 0x137F hops 0..7; Others1 0x1380
  (79 chars), Others2 0x13CF (29), Others3 0x1400 (29).
* **516 Object** 0x19C0 selected (0..2); object n = 64 B @0x1900+0x40n: name 9 chars @+9, symbol @+0x14/+0x15,
  comment 42 chars @+0x16; +0..+8 position (M).
* **560 User Phrases** 8 × 32 chars @0x1500+32n. **581 Network** 0x1460 (0 APRS/APK004, 1 Altnet) + 0x1461 6-char
  Altnet UNPROTO. **589 NAVITRA Message** 5 × 20 chars @0x1875+20n, 0x18D9 selected.
* **610 D-STAR My Callsign** 0x2B0 selected 0..5 + 6 × {8-char callsign, 4-char memo} @0x2B1+12n.
  **611 TX Message** 0x1A60 (0 Off, 1..5) + 5 × 20 chars @0x1A61+20n.
* **500 APRS My Callsign**: 0x1200 6 chars (0-padded) + 0x1206 3-char SSID text ("-7", "-15", or 0 = none); the editor
  shows "CALL-SSID" as one 9-char field and the setter splits it at '-' (checked by running it).
* **910 Balance** 0x1066 0..9 (9 = "Operation Band Only"; > 9 reads as 4). **911 TX/RX EQ** 0x1067 bits RX EQ,
  TX EQ(FM,NFM), TX EQ(DV). **912 TX EQ Level** 0x1068 4 bands × 0..12; **913 RX EQ Level** 0x106C 5 bands × 0..18;
  9 = factory value (getters force out-of-range bytes to 9), so presumably −9..+3 dB / −9..+9 dB (M).
* **946 Secret Access Code** 0x1080, 3 bytes (sent as DTMF "A"+code+"#"); kept across a settings reset.
* **935 Device Information**: the Bluetooth name is at 0x10D0 (19 chars, string editor 46, factory "TH-D74").

## OpenD74 items

| menu | item | label | storage |
|---|---|---|---|
| 590..598 | 208..216 | Digipeater | 64 B at 0x1B00: 0 MyCall, 1 UIcheck s (≤250, else 28), 2 UIdigi, 3 UIflood, 4 substitution (0 ID, 1 NOID, 2 First; >2 = First), 5 UItrace (each "== 1" = On); aliases 0x1B08 (39 + NUL, comma list), 0x1B30 flood alias (5 + NUL), 0x1B38 trace alias (5 + NUL, empty = TEMP). Never written by a stock reset; erased FF reads as the defaults |
| 992 | 207 | DMR Color Code | bits 24..27 of the 0x10E4 pair = CC ^ 1 (erased/older word reads CC 1) |
| 993 | 201 | DMR ID | 0x10F0 {id, ~id}, 1..16777215 |
| 994 | 202 | NXDN ID | 0x10F8 pair, bits 0..15 |
| 995 | 203 | Pager RIC | 0x10E4 pair, bits 0..20 (0 = accept all) |
| 996 | 204 | Digital TX Trim | 0x10EC {sel, ~sel, s16 learned Hz (0x7FFF none)}, sel bits 0..5: 0 Auto, n = −1000+(n−1)·50 Hz |
| 997 | 205 | Hotspot / Terminal | 0x10EC sel bits 6..7: 00 DMR Duplex, 10 DMR Simplex, 01 MMDVM Terminal, 11 MMDVM Hotspot |
| 998 | 206 | P25 NAC | 0x10F8 pair, bits 16..31: bit 31 = fixed, bits 16..27 = NAC (fixed) or last heard (Auto) |

Several OpenD74 values share words: 0x10E4 holds RIC + colour code, 0x10F8 NXDN ID + NAC, 0x10EC trim + mode — an
editor must read-modify-write the whole pair/struct and recompute the complement. 991 Version and 990 Language keep
their stock numbers; 992 is drawn specially (menu.c).

## Not resolved (L)

* **203 Group Link** (screen 0x17): storage not located.
* **204 CALL Ch List** / **710 FM Radio List**: lists of channel-type records; the CALL channels are memory records
  above the 1000 ordinary channels (editor/codeplug.py); the FM radio memories are probably at 0x4D200 (0x140 B,
  `c00b0e4c`/`c00b0ed8`), not verified.
* **931 Bluetooth Connect**: paired-device data (probably 0x4D000, 0x16C B, `c006e204`), not a menu value.
* **950 Date & Time**: the clock is the RTC; the **time zone** (numeric editor 26: 0..112 = UTC−14:00..+14:00 in
  15-minute steps, 56 = UTC) is held in RAM 0xC235C46E — where it is persisted was not found.
* DTMF / EchoLink / Secret Access Code **digit byte encoding** (ASCII assumed; the sample image has small values like
  0x01/0x03 in DTMF memory 0, which suggests raw digit values — check on the radio before writing these).
* Status-text TX-rate byte values (Off, 1/1..1/8 assumed 0..8) and object record bytes +0..+8 / +0x12 (M).

## Firmware behaviour worth knowing

* **Getters validate on read, nothing is fixed at boot**: every list getter maps an unknown byte to one option (shown
  in each item's `notes`, e.g. "other stored values are shown as: Off (254 values)"), numeric getters clamp (> max →
  default, e.g. Interval ≥ 1801 → 10 s, EMR ≥ 51 → 25, Balance > 9 → 4, EQ > max → 9) but values **below** min are
  returned as-is (Interval 0, EMR 0 display as 0). The stored byte is not rewritten until the item is edited.
* Some menu commits go through wrappers: 502 Position Comment (EMERGENCY! is not stored directly — confirmation path),
  511 Initial Interval, 632 Auto TX; the JSON gives both the wrapper and the plain setter.
* Settings with RAM copies loaded at boot (need a power cycle if written by an external editor): Programmable VFO
  (0x750 → 0xC235BA04), the VFO records (0x400.. → 0xC2354D2C), Packet Path (0x1375.. copied to 0xC2359F6C each time
  the screen opens: fine). Most simple items are read from the mirror on every use.
* Model-dependent factory defaults (`c0041cd6`, `c0041d58`, `c00420dc`): E models: 142 CALL Key = 1750Hz, 0x1083 = 0x38;
  J models: 990 Language = Japanese, 0x1083 = 0x5C, some APRS/GPS bytes = 3; every model except K: 970..972 units
  metric (km/h, m, °C). Defaults in the tables are for K (TH-D74A).
* A settings reset (`c001d190`) rewrites the blocks 0x1000+0xE4, 0x1100+0xC4, 0x1200+0xF0, 0x1300+0xEC, 0x1400+0xFE,
  0x1500/0x1600 (0), 0x1700, 0x1800+0xDB, 0x1900+0xC4, 0x1A00+0xC5, the repeater/callsign areas, and 0x2B0..0x2F8; it
  keeps 0x1080 (Secret Access Code). It does not touch 0x10E4..0x10FF or 0x1B00.. (OpenD74 settings survive).
* 0x38C = current menu item (u16, written by `c0041cbc`); 0x2B0 = D-STAR MY callsign selector (both confirmed).

## Settings outside the menu (seen in code, not reachable from a menu item)

| addr | what (conf) |
|---|---|
| 0x0000..0x003F | band / VFO / mode state (current band, memory/VFO mode, …), written all over the radio task (M) |
| 0x0300 (0xB8 B) | VFO-reset block (`c001cf9c` writes it) (M) |
| 0x038C | current menu item (u16) (H) |
| 0x03A4 (6), 0x03B2/0x03B4 (u16) | Bluetooth / misc state (L) |
| 0x0690 (0x28) | a channel-format record (last call / temporary channel; contains callsigns) (M) |
| 0x0700 (0x4E) | per-band memory of the last frequency band / step (loaded at boot `c00132ea`) (M) |
| 0x1042, 0x1083, 0x186B, 0x1A20, 0x1A22 | single bytes with getters/setters but no menu item (0x1083 has model-dependent defaults; 0x1A20 = 0/1/2 written by `c008a7c0`) (L) |
| 0x10D0 (19) | Bluetooth device name (H) |
| 0x2000.., 0x4000.., 0x10000.. | memory channel flags / records / names (see editor/codeplug.py) (H) |
| 0x14700 (0x60), 0x144D0 | names of special channels (program-scan edges, WX channels) (M) |
| 0x15000.., 0x15100.. | APRS message list / station list (M) |
| 0x1FB00.., 0x20000.., 0x23200.., 0x25000.. | repeater list / callsign list / D-STAR RX history (M) |
| 0x493F0..0x493F6 | list counters (u16) (M) |
| 0x4A100, 0x4AB00 | 16-byte callsign tables (M) |
| 0x4CD00 (24-byte entries), 0x4CF00 | recording / voice data index (M) |
| 0x4D000 (0x16C), 0x4D200.., 0x4D400 (0x6A0) | Bluetooth pairing, FM radio list (?), other lists (L) |
| 0x4E000 (0x76), 0x4E200, 0x4E3E0.. | factory adjustment / calibration (read-only for us) (M) |
| 0x4FF00..0x4FFFF | factory area: model, serial, options, reset-kind byte 0x4FFFF (do not write) (M) |
