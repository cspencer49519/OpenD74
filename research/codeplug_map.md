# TH-D74 (V1.11) settings memory map: the whole codeplug, 0x00000..0x4FFFF

Region 0 of the settings store ("codeplug" as MCP-D74 reads and writes it), 320 KB. RAM mirror 0xC0C00000 + addr.
Accessors: read `c0010824(addr,len,dst)`, write `c00108da(addr,len,src)` (posts a flush of every touched
256-byte page), memset `c00109f6`. There is **no checksum or CRC** anywhere: no reader or writer computes one and
the flush code only compares the mirror with flash page by page. Consistency instead comes from index arrays,
linked lists, counters and three boot checks (see "Write hazards").

Sources: every accessor call in the Ghidra decompile (`research/scratch_codeplug/calls.txt`, made by `calls.py`),
the factory reset (`c001d14c` full, `c001d190` settings), the CAT ME formatter, firmware tables, the manual, and
the image `backups/editor/before-write-2026-12-18-110443.od74`, checked with `research/scratch_codeplug/decode_all.py`.
This document gives only counts for that image, never its contents.
Confidence: **H** = read in code and matches the image, **M** = strong inference, **L** = guess.
Little-endian throughout. "Text" = ASCII, NUL padded (D-STAR callsigns are space padded).

Ordinary single-value menu settings (most of 0x1000..0x1AFF) are left to the separate menu map. Only lists,
texts and multi-byte structures in those blocks are covered here.

Machine-readable version: `research/codeplug_map.json` (61 structures).
Decoder: `python3 research/scratch_codeplug/decode_all.py IMAGE` (parts `partA_decode.py`, `partB_decode.py`, `partC_decode.py`).

---------------------------------------------------------------------------------------------------

## 0. Channel index map: one index n for the flags, records and names arrays (H)

| n | what | flag byte 2 (group) | shown as |
|---|---|---|---|
| 0..999 | ordinary memories | 0..29 | 000..999 |
| 1000..1099 | program scan limits, **Lk = 1000+2k, Uk = 1001+2k**, k = 0..49 | 0x1E | L0..L49 / U0..U49 |
| 1100 | priority channel | 0x1F | Pri |
| 1101..1110 | K market: weather channels | 0x20 | A01..A10 |
| 1101..1130 | J market: 30 extra "T" channels (the K market leaves 1111..1130 empty; other markets leave all of 1101..1130 empty) | 0x21 | T01..T30 |
| 1131..1136 | call channels: 144 FM, 144 DV, 220 FM, 220 DV, 430 FM, 430 DV | 0x22 | CALL Ch List |

`flags = 0x2000 + 4n` (n ≤ 1136), `record = 0x4000 + (n/6)*0x100 + (n%6)*0x28`, `name = 0x10000 + 16n` (n ≤ 1130).
The call-channel names are stored separately at `0x14700 + 16*(n-1131)`.
Formatter `c002bf88` / `c0035bd0`, CAT parser `c002c038`, reset `c00421ac`, call-channel writer `c001f7a0(dv, band)`.

## 1. Region table 0x00000..0x4FFFF

| range | content | kind | conf |
|---|---|---|---|
| 00000 | model byte (must match the firmware's model, else full reset at boot) | system, never write | H |
| 00001-0003F | system/state bytes (0x01, 0x03, 0x04, 0x0A-0x12, 0x20, 0x21) + 0x25-byte block 0x0B-0x2F; 0x38-0x47 holds an unexplained copy of 0x00-0x0F in all images | system/runtime | L |
| 00040-000DF | DTMF memory codes 10 x 16 (corrected 2026-12-18: codes here, names at 0x100) | codeplug | H |
| 000E0-000FF | FF | unused | H |
| 00100-0019F | DTMF memory names 10 x 16 | codeplug | H |
| 001A0-001FF | FF | unused | H |
| 00200-0024F | EchoLink memory codes 10 x 8 | codeplug | H |
| 00250-0029F | EchoLink memory names 10 x 8 | codeplug | H |
| 002A0-002AF | FF | unused | H |
| 002B0-002F8 | D-STAR MY callsign selector + 6 x (8+4) | codeplug | H |
| 002F9-002FF | FF | unused | H |
| 00300-003B7 | operating state (working records A/B, per-band mode/channel/VFO index, menu position 0x38C) | runtime | M |
| 003B8-003FF | stale data, no accessor found | unknown | L |
| 00400-00687 | 13 band-range VFO records (table 0xC0163450; stale bytes between them) | codeplug-ish (VFO state) | H |
| 00690-006B7 | DR-mode working record | runtime-ish | M |
| 00700-0074D | band-B sub-range mode table 39 x u16 | settings | L |
| 00750-00767 | programmable VFO limits, band A, 3 x {lo,hi} | settings | H |
| 00768-00FFF | FF | unused | H |
| 01000-010E3 | menu settings block 1 (menu map); inside it: 0x1080 (3 B), 0x10A0 group link 30 B, 0x10C0 power-on message 16, 0x10D0 Bluetooth device name 19 | settings | H/M |
| 010E4-010FF | OpenD74: 0x10E4 pager RIC / DMR CC, 0x10EC trim/hotspot, 0x10F0 DMR ID, 0x10F8 NXDN ID / P25 NAC | OpenD74 | H |
| 01100-011C4 | menu settings block (0x1100..); 0x1120 My Position memories 5 x 32; 0x11C0 position selector | settings | M |
| 01200-012EF | APRS: my call 0x1200, status texts 1-4 + TX rates | settings | H |
| 01300-013EB | status text 5 (0x1300) + rate 0x132A; APRS menu singles 0x1360-0x1379; path ABBR 0x137A; path texts 0x1380 / 0x13CF | settings | M |
| 01400-014FD | path text 0x1400; singles; ALTNET 0x1461; reply text 0x14B2; reply-to 0x14F5 | settings | M |
| 01500-0177F | APRS user phrases 20 x 32 | codeplug | H |
| 01780-017FF | FF | unused | H |
| 01800-018DA | group codes 0x1800 / 0x183B, special call 0x1860, NAVITRA group 0x1872 + messages 0x1875 (5 x 20), singles | settings | H/M |
| 01900-019C3 | APRS objects 3 x 64 | codeplug | M |
| 01A00-01AC4 | D-STAR/digital menu block; 0x1A60 TX message selector, 0x1A61 TX messages 5 x 20 | settings | H |
| 01AC5-01AFF | FF | unused | H |
| 01B00-01B3F | OpenD74 APRS digipeater settings (dmr/arm/digi.c) | OpenD74 | H |
| 01B40-01FFF | FF | unused | H |
| 02000-031C3 | channel flags 1137 x 4 | codeplug | H |
| 031C4-03FFF | FF | unused | H |
| 04000-0FDFF | channel records 1137 x 40 (6 per 256-byte block, last 16 bytes of each block FF) | codeplug | H |
| 0FE00-0FFFF | FF | unused | H |
| 10000-146AF | channel names 0..1130 x 16 | codeplug | H |
| 146B0-146FF | name slots of 1131..1135, unused (00) | unused | H |
| 14700-1475F | call channel names 6 x 16 | codeplug | H |
| 14760-147FF | FF | unused | H |
| 14800-149DF | memory group names 30 x 16 | codeplug | H |
| 149E0-149EF | shared name of group 0x20/0x21 (WX / Train) | codeplug | H |
| 149F0-14FFF | FF | unused | H |
| 15000-15063 | APRS station list order index (100) | runtime log | H |
| 15080-150E3 | APRS message list order index (100) | runtime log | H |
| 150E4 | next APRS message number | runtime | H |
| 15100-1B4FF | APRS station list 100 x 256 | runtime log | M |
| 1B500-1BFFF | FF | unused | H |
| 1C000-1F1FF | APRS message list 100 x 128 | runtime log | H/M |
| 1F200-1FAFF | FF | unused | H |
| 1FB00-1FFFF | D-STAR TX history 20 x 64 | runtime log | M |
| 20000-231FF | D-STAR RX history 100 x 128 | runtime log | M |
| 23200-23227 | DR recent UR calls 5 x 8 | runtime | M |
| 23228-233FF | FF | unused | H |
| 23400-24CFF | RX history GPS/D-PRS part 100 x 64 | runtime log | M |
| 24D00-24FFF | FF | unused | H |
| 25000-29AFF | D-STAR callsign list 300 x 64 (linked list) | codeplug | H |
| 29B00-29FFF | FF | unused | H |
| 2A000-493EF | D-STAR repeater list 1500 x 80 (3 per block; linked list) | codeplug | H |
| 493F0-493F7 | repeater list head/tail, callsign list head/tail (4 x u16) | codeplug | H |
| 493F8-49FFF | FF | unused | H |
| 4A000-4A0FF | repeater continent names 6 (16 slots) x 16 | codeplug | H |
| 4A100-4AA5F | repeater country names 150 x 16 | codeplug | H |
| 4AA60-4AAFF | unused | unused | H |
| 4AB00-4BDBF | repeater area names 300 x 16 | codeplug | H |
| 4BDC0-4BFFF | FF | unused | H |
| 4C000-4CC7F | GPS position memory 100 x 32 | codeplug | M |
| 4CC80-4CCFF | FF | unused | H |
| 4CD00-4CDEF | FM radio memories 10 x 24 | codeplug | H |
| 4CE00-4CE7F | voice message slot settings 4 x 32 (the audio is not stored here) | settings | H |
| 4CF00-4CF63 | position memory order index (100) | codeplug | H |
| 4D000-4D16B | Bluetooth paired devices 10 x 36 + count | runtime BT | M |
| 4D200-4D341 | Bluetooth link keys 10 x 32 + count | **secret**, runtime | M |
| 4D3DE-4D3FF | single link-key store + count | **secret**, runtime | M |
| 4D400-4DA9F | Bluetooth stack NV blob | runtime | M |
| 4DAA0-4DFFF | FF | reserved | H |
| 4E000-4E075, 4E200-4E253, 4E3E0-4E3EF | factory calibration + service counters | **factory, never write** | M |
| 4E400-4FEFF | FF | unknown/unused | — |
| 4FF00-4FFDF | factory option / tuning / hardware bytes | **factory, never write** | M |
| 4FFE0-4FFEA | market / destination code | **factory, never write** | H |
| 4FFFF | init marker 0x27 (FF -> full factory init at boot) | **never write** | H |

**Unidentified used ranges:** 0x0001..0x003F (the meaning of most system bytes, and the 0x38..0x47 copy),
0x03B8..0x03FF (stale), and fields inside records (listed per structure below). Everything else that holds data has
been identified.

## 2. Write hazards (all parts)

1. **No checksums.** Writing changed 256-byte pages is enough; the radio flushes per page.
2. **Boot checks:** byte **0x0000** must equal the radio's model code (`c001ce18` -> kind 6 = full reset).
   **0x4FFFF** must stay 0x27 (0xFF -> kind 5 = full factory init). The u16 at **0x0323** must not be 0xFFFF
   (kind 7 = settings reset). VFO 0 freq (0x400) and the working records must be valid (kind 8 = VFO reset).
   Never write 0x4E000..0x4E3FF or 0x4FF00..0x4FFFF (calibration, market code). An image cloned to another radio
   must also exclude these, and also the Bluetooth area 0x4D000..0x4DFFF, which holds pairing secrets.
3. **Channel arrays:** flag byte 0 (0xFF = empty) is what decides whether a channel exists. When you clear a channel,
   also set its record to FF and its name to 00. Flag byte 0 must be the band-range index for the frequency
   (table 0xC0027E54; band-A codes 0-2 for 136-174 / 216-260 / 410-470 MHz, else 3-12). Groups 0x1E..0x22 are
   reserved for the special channels, so never put an ordinary memory in them. The call channels need flag byte 0 =
   band 0/1/2, which the radio's own writer sets. The last 16 bytes of every record block stay FF.
4. **Repeater list (0x2A000) and callsign list (0x25000) are doubly linked lists**, with head/tail words at
   0x493F0/2 and 0x493F4/6. The chain must cover exactly the used records:
   * repeater: status bit4 = 0 means used, and free records keep bit4 = 1;
   * callsign list: byte 0x3B = 00 means used;
   * no cycles, and every link must be below the count.
   If either rule fails, the radio shows an empty repeater list, or **erases the whole callsign list**.
   The list order is the link order; the radio does not sort it. UR calls in the callsign list must be unique and non-blank.
   Repeater continent/country/area indexes must point at named entries in 0x4A000/0x4A100/0x4AB00.
5. **Index arrays** (100 bytes, 0xFF-terminated, each used slot exactly once, slots < 100): APRS station list 0x15000,
   APRS messages 0x15080, position memory 0x4CF00. Counters: Bluetooth 0x4D168 (≤ 10) and 0x4D340;
   next message number 0x150E4.
6. **Voice message** byte +0x11 (recorded length) must reflect a real recording.
7. Runtime logs (station list, messages, D-STAR RX/TX history, DR UR list, operating state 0x300, 0x690) change on their
   own. An editor should treat them as read-only, or limit itself to clearing them, and should not write back stale
   copies (`editor/codeplug.py` already writes only changed bytes in mixed blocks).
8. The settings reset (`c001d190`, boot kind 7) rewrites:
   * the menu blocks 0x1000..0x1AC4 (including all the APRS/D-STAR texts above);
   * the MY calls;
   * the D-STAR TX history, RX history and DR UR list;
   * the **callsign list**;
   * the Bluetooth pairings (0x4D000..0x4D3FF).

   The full reset (`c001d14c`, kinds 5/6) also rewrites the channels, group/call names, the 0x0040..0x02F8 lists,
   the APRS station and message lists, the position memory, the FM radio and voice slots, and the Bluetooth blob.
   **Neither reset touches the repeater list or its name tables.**

---------------------------------------------------------------------------------------------------

# Part C: 0x00000..0x149FF (memories, VFOs, system bytes, DTMF/EchoLink, D-STAR/APRS texts)

## C1. Memory channel arrays: flags / records / names (0x02000, 0x04000, 0x10000)

All three arrays are indexed by the same **channel index n = 0..1136**:

| n | what | flag group byte at reset | display / CAT name | confidence |
|---|---|---|---|---|
| 0..999 | ordinary memories | n/100 (0..9), user may set 0..29 | 000..999 | H |
| 1000..1099 | program scan limits: **Lk = 1000+2k, Uk = 1001+2k, k = 0..49** | 0x1E | L0..L49 / U0..U49 (c002bf88: `(n-1000)/2`, odd = U) | H |
| 1100 | priority channel | 0x1F | "Pri" | H |
| 1101..1130 | K market: weather channels A01..A10 (1101..1110), 1111..1130 absent; J market: T01..T30 (30 "Train" channels); E/other: all absent | K 0x20 (first 10) / J 0x21 / else 0xFF | 'A'nn when model in {2,3,4}, 'T'nn when model in {0,1}; nn = n-1100 (CAT parser c002c038) | H |
| 1131..1136 | **call channels**: 1131 144 FM, 1132 144 DV, 1133 220 FM, 1134 220 DV, 1135 430 FM, 1136 430 DV | 0x22 | CALL Ch List (menu 204) | H |

Factory reset `c00421ac` writes flags for 0..0x470 (1136), 0x471..0x47F = FF; records 0x4000..0xFDFF = FF and calls
`c001d7e4(n)` (default record) for n < 0x44D; names 0x10000..0x146FF = 00. K market: `c0028c24` writes records 1101..1110,
flags 0x3134.. and names 0x144D0 (10 x 16, "WX  1".."WX 10"); J: `c0028d84` writes 30 records/flags and 30 names from ROM.

### Flags: 0x02000 + 4*n, n = 0..1136 (0x2000..0x31C3); 0x31C4..0x31FF FF (H)
RAM mirror 0xC2334D9C (loaded whole by `c001d820`, read 0x2000 len 0x11C4). Writer `c001eb9e(n)` (4 bytes).

| off | len | name | encoding |
|---|---|---|---|
| 0 | 1 | band / in-use | **0xFF = empty**. Else the radio's band-range index (same numbering as the 13 VFOs, table 0xC0027E54 + `c0027d..`): 0 A-144 (136-174), 1 A-220 (216-260), 2 A-430 (410-470), 3 B <1.71 MHz, 4 B 1.71-29.7, 5 B 29.7-76, 6 B 76-108, 7 B 108-136, 8 B 136-174, 9 B 174-216, 10 B 216-410, 11 B 410-470, 12 B 470+. Seen in images: 0,1,2,5,7,11,12. `c001eae0`: 0xFF = no channel. |
| 1 | 1 | lockout | bit0 = scan lockout (ME p23, `c001ea8c`/`c001210a`). 0xFF on "absent" WX/T channels |
| 2 | 1 | group | 0..29 memory group; 0x1E scan limit, 0x1F priority, 0x20 WX, 0x21 T, 0x22 call (`c001eab0`/`c001eaa0`) |
| 3 | 1 | unknown | 0xFF after reset; 0x00 seen on a few channels written by the radio. No reader found (L) |

### Records: 0x04000 + (n/6)*0x100 + (n%6)*0x28, 40 bytes, n = 0..1136 (H)
Six records per 256-byte block; the last 16 bytes of every block (0x..F0-0x..FF) are unused (FF in all images).
Last record (1136) at 0xFD50; 0xFD78..0xFDFF FF. Reader `c001ebb2`, writer `c001ec50`, CAT ME formatter `c0029ec8`
(field order below is the ME reply order).

| off | len | name | encoding / range |
|---|---|---|---|
| 0 | 4 | rx freq | u32 LE Hz. 0xFFFFFFFF = empty record |
| 4 | 4 | offset / tx freq | u32 LE Hz: shift offset, or the TX frequency when odd-split (byte 10 bit2) |
| 8 | 1 | steps | hi nibble = step index (ME p4: 5, 6.25, 8.33, 9, 10, 12.5, 15, 20, 25, 30, 50, 100 kHz); lo nibble = TX/split step (p5) |
| 9 | 1 | mode | bits 4-7 mode (p6: 0 FM, 1 DV, 2 AM, 3 LSB, 4 USB, 5 CW, 6 NFM, 7 DR); bit3 narrow? (editor sets it for NFM, L); bit2 fine mode (p7); bits 0-1 fine step (p8) |
| 10 | 1 | tone/shift | bit7 Tone (p9), bit6 CTCSS (p10), bit5 DCS (p11), bit4 Cross (p12), bit3 Reverse (p13), bit2 odd split (p14), bits 0-1 shift 0 simplex / 1 + / 2 - (p15) |
| 11 | 1 | tone idx | 0..41 (p16, 67.0..254.1 Hz) |
| 12 | 1 | CTCSS idx | 0..41 (p17) |
| 13 | 1 | DCS idx | 0..103 (p18) |
| 14 | 1 | cross / DV squelch | bits 4-5 (hi nibble) cross type (p19: DCS/Off, Tone/DCS, DCS/CTCSS, Tone/CTCSS); bits 0-1 D-STAR squelch type (p21); bits 2-3 unknown (0x0C analog / 0x08 digital observed, L) |
| 15 | 8 | UR call | ASCII, NUL/space padded (p20) |
| 23 | 8 | RPT1 | ASCII 7 chars + module letter (DR) |
| 31 | 8 | RPT2 | ASCII 7 chars + 'G' (DR) |
| 39 | 1 | DV code | D-STAR digital squelch code 0..99 (p22) |

### Names: 0x10000 + 16*n, n = 0..1130 (H)
16 bytes ASCII, NUL padded, 00 = no name (reset fills 0x10000..0x146FF with 00). Getter `c0035c7c`, setter `c001ecc0`
(string editor id 2). Names of 1131..1135 (0x146B0..0x146FF) are unused; **call channel names live at 0x14700 + 16*k**
(k = n-1131, editable via string editor id 4, setter `c003506c` with table 0xC003608C (K/E) / 0xC00360D4 (J)).
Program-scan limits and priority have no names in practice.

## C2. Band-range VFOs (0x0400..0x0687) (H)
13 records of 0x28 bytes (record layout = C1 records), one per band-range index (same numbering as flag byte 0),
at the addresses of table **0xC0163450**: 0x400, 0x430, 0x460, 0x490, 0x4C0, **0x500**, 0x530, 0x560, 0x590, 0x5C0,
**0x600**, 0x630, 0x660 (not a constant stride: 0x4C0→0x500 and 0x5C0→0x600). Reader `c00132d8(k)`, writer
`c001327a/c00132c0`; loaded at boot by `c0011a14`. The 8..0x18 bytes between records hold stale data (not used).
`c0011c2c` reads 0x400 len 0x208 only to test `freq == 0xFFFFFFFF` (= VFOs never initialised -> reset kind 8);
`c0012918` invalidates them. Empty: freq 0xFFFFFFFF.

## C3. Other per-band records
* **0x0690 (0x28) DR-mode working record** (H for address, M for meaning): saved by `c0013300` whenever a band in DR
  mode (mode nibble 7) changes (`c001329a`, `c0011bdc`); default `c0011b40` = 144.000 MHz, 600 kHz offset, DR,
  RPT1/RPT2 zero. Loaded with `c0013310` at boot.
* **0x0700 (0x4E) band-B sub-range table** (M): 39 x u16 `{u8 a, u8 mode}` indexed by `c0024898()` (sub-range of the
  band-B band-range); `c001201c` writes one entry then `c00119f4` saves all. Defaults from ROM 0xC013EE78 + 0x4E*market.
  Byte 1 = remembered mode (7 = do not change); byte 0 = remembered value (step/filter?) (L).
* **0x0750 (0x18) Programmable VFO limits for band A** (H): 3 x {u32 lower Hz, u32 upper Hz} for 144 / 220 / 430
  (defaults 136-174, 216-260, 410-470 MHz). RAM 0xC235BA04, `c0011b8c` (write) / `c0011b9c` (read). Menu 100.

## C4. Operating state block 0x0300..0x03B7 (RAM 0xC235AB20, 0xB8 bytes) — runtime, not codeplug (M)
Read `c001cee0`, written `c001cf9c`/`c001cbee`. Two 0x28 working records (+0x00 band A, +0x28 band B = what is on
the display), then per band b at +0x50+0x10*b (0x350 A, 0x360 B):

| off (per band) | len | meaning |
|---|---|---|
| +0 | 2 | current memory channel index (u16) (`c001cc64`) |
| +2 | 1 | call-channel related (`c001cd2e`) (L) |
| +3 | 1 | band mode: 0 VFO, 1 memory, 2 DR (cee0 reloads VFO when 0/2), others (call/WX?) L |
| +4 | 1 | current band-range VFO index 0..12 (`c001cc78`) |
| +6, +7, +9, +B, +C, +D | 1 | misc per-band state (`c001cd98`, `c001cda2`, `c001cc6e` (min 2 if ...), `c001cc20`, `c001cc36`, `c001cd42`) L |

Plus 0x370.. u16[] (`c001cca0`), **0x38C u16 = current menu item** (menu_notes), 0x3B2..0x3B5 (`c004f7c4`),
0x3A4 (6 B, `c006e9cc`), 0x3AC..0x3B7 misc. `c001ce18`: if u16 at +0x23 (0x323) == 0xFFFF -> reset kind 7.
0x3B8..0x3FF contain stale RAM-like words in the image (pointer values) — not read by anything found (unknown).

## C5. System bytes 0x0000..0x003F (M/L)
* **0x0000 model byte** (H): compared with `c0027a00()` at boot (`c001ce18`); mismatch -> **full reset (kind 6)**.
  Never change it. 0x0001 (`c00624e8`/`c00624f6`), 0x0003/0x0004 (`c0041c74`, `c0096ef4`), 0x000A (`c001ceac`,
  `c00b5fe8`), 0x000B (`c0063ae0`), 0x000C (`c003a7d4`), 0x000D (`c0066692`, APRS msg related), 0x000E/0x000F
  (`c007c004`, station list related), 0x0010 (`c001aa74`), 0x0011/0x0012 (`c004ed04`), 0x0020 (APRS message list
  pointer/count, `c006afe2`/`c006ae9c`), 0x0021 (`c0039de2`): single state bytes, meaning not established (L).
* 0x000B..0x002F (0x25 B, RAM 0xC235D2B0) block read at boot by `c001d1f2`, defaults from ROM 0xC001D348 (`c001d1e0`). L.
* 0x0030..0x003F: FF after reset; the image has 16 bytes at 0x0038..0x0047 that look like a copy of 0x0000..0x000F
  (origin unknown; same in all 13 backups). This overlaps DTMF memory 0's name (C6) — treat non-printable as empty.

## C6. DTMF and EchoLink memories (0x0040..0x029F) (H for layout, from table 0xC0052B94 / 0xC0063058)
Table entries `{u32 name_addr, u32 code_addr, u16 name_len, u16 code_len}` (12 B), used by `c00529e4`/`c0052b60`
(list + string editors ids 6/7) and `c0062df4`/`c0062e10`/`c0062e64` (TX).

| structure | count | name | code | empty |
|---|---|---|---|---|
| DTMF memory | 10 | 0x040 + 16*n, 16 chars | 0x100 + 16*n, 16 digits | 00 (reset zeroes 0x40..0xDF, 0x100..0x19F) |
| EchoLink memory | 10 | 0x200 + 8*n, 8 chars | 0x250 + 8*n, 8 digits | 00 (0x200..0x29F zeroed) |

Codes are ASCII DTMF characters (0-9 A-D * #) NUL padded (M for the exact alphabet).
0x00A0..0x00FF, 0x01A0..0x01FF, 0x02A0..0x02AF: FF/unused.

## C7. D-STAR MY callsign list and TX messages (H)
* 0x02B0: selected MY call 0..5. 0x02B1 + 12*n (n = 0..5): **8-char callsign + 4-char extension** (table 0xC003B0A0:
  call 0x2B1/0x2BD/0x2C9/0x2D5/0x2E1/0x2ED, ext 0x2B9/...). Empty = 00 (reset zeroes 0x2B1..0x2F8). Editor ids 27/28.
* 0x1A60: TX message select (0 = off, 1..5); 0x1A61 + 20*n (n = 0..4): **TX message 20 chars** (table 0xC003B0FC; editor
  id 29). Empty 00.

## C8. APRS texts and lists inside 0x1100..0x19FF (M-H)
(The single-value APRS menu settings in these blocks are mapped by the menu agent; only multi-byte / list items here.)

| addr | len | what | editor id / funcs | conf |
|---|---|---|---|---|
| 0x1120 + 0x20*n, n=0..4 | 0x20 | **My Position memories 1..5**: +0 u32 (unknown, 0 in unused), +4 u8 lat deg, +5 u8 lat min, +6 u16 lat min/100(?), +8 u8 lon deg, +9 u8 lon min, +A u16 lon frac, +C flags (bits0-1, 2, 3, 4: N/S, E/W ... ), +E 8-char name, +16..+1F FF | `c005ba28`, `c005c22c`/`c005c2f8`, `c00376c8`, `c0037640`, field table 0xC00482F4; editor id 40 (name) | M |
| 0x11C0 | 1 | (menu: My Position selector GPS/1..5) | `c0015cee` | M |
| 0x1200 | 6+3 | APRS My Callsign (6 chars + "-SSID" 3) | id 8, `c00104f8`/`c0010564` | H |
| 0x1230/0x1260/0x1290/0x12C0/0x1300 | 42 | **status texts 1..5** | id 12, table 0xC00A67D8 `{menu item 0x166.., rate addr, text addr}` | H |
| 0x125A/0x128A/0x12BA/0x12EA/0x132A | 1 | status text TX rate (0 off, 1..8 = 1/1..1/8, default 4) | same table | M |
| 0x137A | 5 | packet path ABBR (Region) | id 24, RAM 0xC2359F71, `c008789c` | M |
| 0x1380 | 79 | packet path text (Others) | id 21, `c00878d4` | M |
| 0x13CF, 0x1400 | 29 each | further packet path texts (Others 2/3?) | ids 22/23 | L |
| 0x1461 | 6 | Network ALTNET code | id 13, `c00a5e78` | L |
| 0x14B2 | 0x43 (50 used) | reply message text | id 16 (menu 564) | H |
| 0x14F5 | 9 | reply-to callsign | id 15 (menu 562) | H |
| 0x1500 + 0x20*n, n=0..19 | 32 | **user phrases 1..20** | id 14, table 0xC00A58F0, `c00a53ae`/`c00a53c2` | H |
| 0x1800 | 59 | message group codes "ALL,QST,CQ,KWD" (6 x 9 comma-separated) | id 17 (menu 584) | H |
| 0x183B | 35 | bulletin group codes (6 x 5 comma-separated) | id 18 (menu 585) | H |
| 0x1860 | 9 | special call | id 11 (menu 572) | H |
| 0x1872 | 3 | NAVITRA group code (J models) | id 19 (menu item 112) | M |
| 0x1875 + 0x14*n, n=0..4 | 20 | NAVITRA messages 1..5 (J) | id 20, table 0xC00A5940 | M |
| 0x1900 + 0x40*n, n=0..2 | 0x40 | **APRS objects 1..3**: +0..+7 lat/lon (as My Position), +8 flags (default 0x0B), +9 name 9 chars, +0x13 type/method (default 1), +0x14 symbol table+code 2 chars (default "/E"), +0x16 comment 42 chars | ids 25/26, `c0088a84`/`c0088ab4`/`c0088dfa`, `c004caa6..c004cbdc` | M |
| 0x10A0 + i, i=0..29 | 1 | **memory group link** list: group 0..29, >29 = end/empty (0xFF) | `c0024534`, `c006bf44` | M |
| 0x10C0 | 16 | power-on message | id 1 (menu 9xx) | H |
| 0x10D0 | 19 | Bluetooth device name (empty -> "TH-D74") | id 46, `c00a07ac`, `c006db94` | M |
| 0x1080 | 3 | 3 bytes kept across a settings reset (`c0041cd6`), default from ROM 0xC0042CF4 | — | L |

0x1700..0x177F belong to user phrases 16..19 (reset: FF then zero); 0x1780..0x17FF FF.

---------------------------------------------------------------------------------------------------

# Part A: 0x1C000..0x4BFFF (D-STAR repeater / callsign lists, histories, APRS messages)

Sources: `research/scratch_codeplug/calls.txt` (all accessor calls), `research/scratch_arm/all2_annot.c` via `fn.py`,
T1 UI string table at 0xc0003d88 + 0x28*n (read by `c0003d54`), checked against
`backups/editor/before-write-2026-12-18-110443.od74`. Decoder: `partA_decode.py` (counts only).
Confidence: H = read in code and matches the image, M = strong inference, L = guess.
All multi-byte numbers little-endian. "Text" = ASCII, NUL padded (0x20 padded for D-STAR callsigns).

Nothing in this range has a checksum or CRC (none found in the readers / writers); persistence is the normal
256-byte page flush. Consistency is held by **linked lists with head/tail words** (repeater list, callsign list)
and an **index array** (APRS messages, index outside this range at 0x15080).

---------------------------------------------------------------------------------------------------

## 1. D-STAR repeater list — 0x2A000..0x493EF (H)

* 1500 records (0x5DC, the bound in `c0084882`, `c0089b40`, `c0085ae0`), 0x50 bytes, **3 per 256-byte block**:
  `addr(n) = 0x2A000 + (n/3)*0x100 + (n%3)*0x50`. The last 16 bytes of each block (0x..F0..0x..FF) are padding (FF),
  except in block 499 (0x493F0) where the list head/tail live.
* **Head** u16 @ **0x493F0** = first record in list order, **tail** u16 @ **0x493F2** = last; 0xFFFF = empty list.
* Doubly linked list in display order (prev @+0x4C, next @+0x4E). The radio's order is the link order, *not*
  the index order and not sorted by anything (new entries are linked in after the current cursor, `c008395c`;
  "move" re-links, `c0085044`). In the image list order == index order 0..1463.

| off | len | name | encoding / range |
|---|---|---|---|
| 0x00 | 16 | name | text (repeater name, e.g. town) |
| 0x10 | 16 | sub_name | text (shown as 2nd line / area) |
| 0x20 | 8 | callsign | D-STAR repeater call incl. module letter, space padded; must not be all blank (`c0089b40`); search key (`c0085a40`, `c0083a34`) |
| 0x28 | 8 | gateway | gateway call ("xxxxxx G"), space padded; may be blank; also a search key |
| 0x30 | 4 | freq | u32 Hz; 0xFFFFFFFF = invalid (save refused); image range 144.000–1299.000 MHz |
| 0x34 | 4 | offset | u32 Hz (absolute shift amount); 0xFFFFFFFF refused |
| 0x38 | 1 | lat_deg | 0..90; 0xFF when accuracy = Invalid |
| 0x39 | 1 | lat_min | 0..59 |
| 0x3A | 2 | lat_min_frac | u16 = fractional minutes x 10000 (UI shows 2 or 3 decimals; `c0089092`/`c00890d8`, depends on `c000fb50()`) |
| 0x3C | 1 | lon_deg | 0..180 |
| 0x3D | 1 | lon_min | 0..59 |
| 0x3E | 2 | lon_min_frac | u16, as lat |
| 0x40 | 1 | flags | bit2 = South, bit3 = West; other bits 1 (0xF3 = N/E, 0xFB = N/W, 0xF7 = S/E, 0xFF = S/W); on Invalid the editor clears bits 2-3 |
| 0x41 | 1 | position_accuracy | 0 Invalid (lat/lon hidden, items 10/11 disabled `c0089e1e`), 1 Approximate, 2 Exact (T1 strings 0x254..0x256) |
| 0x42 | 1 | utc_offset | 15-minute units, 0x38 = UTC±0 (value 0x5C = +9:00); `c0066c1e` formats "UTC +hh:mm" |
| 0x43 | 1 | duplex | 0 Off/simplex, 1 Minus, 2 Plus (`c00898da`, T1 0x4F/0x4E) |
| 0x44 | 2 | unknown | always FF FF in the image (L: reserved) |
| 0x46 | 1 | continent | index into 0x4A000 names (0..5, loop bound 6 in `c0084930`/`c0085938`) |
| 0x47 | 1 | country | index into 0x4A100 names (0..149) |
| 0x48 | 2 | area | u16 index into 0x4AB00 names (0..299) |
| 0x4A | 1 | unknown | 0 in all records (L) |
| 0x4B | 1 | status | bit0 = **skip** (repeater-scan/“lockout”, toggled `c00856b0`, set per continent/country/area `c0085770/c00857fc/c0085898`, shown Off/On `c00898b8`); bit4 = **free slot** (1 = not in list, set by delete `c00854c0`, cleared by add `c0089b40`; list builder `c0084882` skips it); bits 1-3,5-7 normally 1 (0xEE), one user-edited record has 0xE8 (bits 1-2 meaning unknown, L) |
| 0x4C | 2 | prev | u16 record index, 0xFFFF = first |
| 0x4E | 2 | next | u16 record index, 0xFFFF = last |

* Empty/free slot (as left by the factory image): bytes 0x00..0x2F = 00, freq/offset = FFFFFFFF, lat/lon = 00,
  0x40 = 0xFB, 0x41..0x49 = FF, 0x4A = 00, **0x4B = 0xF0** (bit4 set), links FFFF. A never-written all-FF record
  also reads as free (bit4 set).
* Firmware: list build `c0084882` (RAM order array 0xc2342b84, count at 0xc235c654+0x3c), add/save `c0089b40`,
  delete `c00854c0`, move `c0085044`, skip toggles `c00856b0`/`c0085770`/`c00857fc`/`c0085898`, group availability
  `c0084930`/`c0085938`, search by call/gateway `c0085a40`, `c0083a34`; record → edit buffer 0xc235c42c
  (`c0088ec0`, screens 0x28/0x29), field formatters `c0089004..c0089976`; DR / nearby-repeater users
  `c005c6b2`, `c005ce12`, `c005cec4`, `c0042e1c`, `c0011860`, `c0068694`, `c00b6788/c00b6838`.
* Image: 1464 used, linked 0→1463, 0 skipped, 1462 with gateway, accuracy 1428 approx / 33 exact / 3 invalid,
  duplex 601 plus / 776 minus / 87 simplex, 6 continents, 36 countries, 67 areas referenced.
* **Write hazards**: (1) head/tail words and every prev/next must form one consistent chain covering exactly
  the records with bit4 = 0; `c0084882` stops and reports an **empty list** if a link is >= 1500 or the chain
  is longer than 1500 (cycle). (2) Free records must keep bit4 = 1 (an all-zero record would count as used).
  (3) freq/offset 0xFFFFFFFF or a blank callsign make the radio's editor refuse the record. (4) continent/
  country/area indexes must point at named entries or the group screens show blank names. (5) The settings
  reset (`c001d190`) does **not** touch the repeater list or its name tables (they come from MCP/factory data).

## 2. Repeater list group name tables — 0x4A000..0x4BDBF (H)

| table | addr | count | stride | notes |
|---|---|---|---|---|
| continent names | 0x4A000 | 6 used by code (room for 16 to 0x4A0FF) | 16 | text, NUL padded; slots 6..15 = FF |
| country names | 0x4A100 | 150 (0x96, `c0085938`) → ends 0x4AA5F | 16 | text; unused = all 00 (or FF); 0x4AA60..0x4AAFF FF |
| area names | 0x4AB00 | 300 (`c0084b48`, `c0085938`) → ends 0x4BDBF | 16 | text; unused = all 00; 0x4BDC0..0x4BFFF FF |

* Indexes are global (not per parent); the hierarchy continent → country → area exists only through the
  repeater records' 0x46/0x47/0x48 fields (`c0085938` marks which names have non-skipped repeaters).
* Readers: `c005ce12`, `c00845ec`/`c0084600`/`c0084612`, `c008988a`, `c00b7bd2`/`c00b7c62`/`c00b7cda`.
  No firmware writer (MCP / SD import only).
* Image: 6 continents, 36 named countries (highest 72), 67 named areas (highest 146).

## 3. D-STAR callsign list ("Callsign List", UR call memory) — 0x25000..0x29AFF (H)

* 300 records x 0x40 (`c0082f68` bound 299 / 300, reset `c0042900` writes 300), **head u16 @ 0x493F4,
  tail u16 @ 0x493F6** (0xFFFF = empty).

| off | len | name | encoding / range |
|---|---|---|---|
| 0x00 | 16 | name | text (`c0083096`, edit buffer 0xc235ca10) |
| 0x10 | 8 | callsign | UR call, space padded (reflector link "REF001CL" style allowed); must not be blank; **unique** (add/edit refuse a duplicate, `c00830ec`, `c0083734`) |
| 0x18 | 32 | comment | text (location / note; edit buffer +0x18, len 0x20) |
| 0x38 | 3 | unknown | FF FF FF in all used records (L: reserved) |
| 0x3B | 1 | free | 0x00 = in use, 0xFF = free (`c0082f68`, `c00830ec`) |
| 0x3C | 2 | prev | u16, 0xFFFF = first |
| 0x3E | 2 | next | u16, 0xFFFF = last |

* Empty record = flash default 0xc008342c: 0x00..0x3A = 00, 0x3B..0x3F = FF.
* Order = link order (add appends at the tail, `c00830ec`; reorder `c0083288`/`c00833b4`/`c008346c`).
* Firmware: build `c0082f68` (RAM array 0xc23524d0), reset `c0082ff4`/`c0042900`, add/edit `c00830ec`, lookup by
  call `c0083734`, name lookup `c0082458` (used by RX history display), `c0082e2c`/`c0082e52`, `c0083060`.
* **Write hazard**: if `c0082f68` meets a link > 299 or more than 300 steps it calls `c0082ff4` and **erases the
  whole callsign list** (all 300 records + head/tail). Keep the chain exact.
* Image: 18 used, linked 0→17, all with a comment.

## 4. APRS message list — 0x1C000..0x1F1FF (H layout, M field meanings) — runtime log

* 100 slots x 0x80. Display order is the **index array at 0x15080** (100 bytes, slot numbers newest first,
  0xFF-terminated; RAM copy 0xc235a748, written by `c007cc6a`, read `c007cc5c`). 0x150E4 = next APRS message number
  (`c007ca1a`/`c007cf6e`, see part B). Reset: `c0042534` fills 0x1C000..0x1F0FF from flash 0xc0042564.

| off | len | name | encoding |
|---|---|---|---|
| 0x00 | 1 | kind | 0xFF empty; 0x19 received, unread (counted as unread `c007ccc0`); 0x1C received, read; 0x1D sent (icon choice `c005b752`) |
| 0x01 | 9 | station | sender (RX) / addressee (TX) callsign-SSID, NUL padded |
| 0x0A | 8 | msg_id | APRS message number, ASCII, NUL padded (ack match `c007c97e`) |
| 0x12 | 1 | state | TX: 1..5 = retries pending, '*' = acked, 0 = done/no ack; RX: type letter ('M' message, 'B' bulletin, 'G' group seen) (M) |
| 0x13 | 5 | time | YY MM DD hh mm, binary (`c005b752` shows hh:mm if today else date) |
| 0x18 | 9 | group | bulletin / group addressee, space padded (empty = 00) (M) |
| 0x21 | 67 | text | message text, NUL terminated (APRS max 67) (M) |
| 0x64.. | — | rest | 00 / FF |

* Write hazard: the index at 0x15080 must list exactly the used slots; an entry pointing at an empty slot shows a
  blank message. Treat as a log (not codeplug); editing it is not useful.
* Image: 13 used (7 unread RX, 5 read RX, 1 TX), index has 13 entries.

## 5. D-STAR TX history — 0x1FB00..0x1FFFF (M) — runtime log

* 20 slots x 0x40 (`c00189f0` writes only if slot < 0x14; delete/compact `c0086788` shifts 0x1FB40.. down and
  blanks 0x1FFC0). One entry per UR destination (dedupe by UR, `c0019de4`). Reset `c0042664` (0x1FB00..0x1FEFF
  from flash 0xc00426c0).

| off | len | name | encoding |
|---|---|---|---|
| 0x00 | 1 | used | 0x7F = used, 0xFF = empty |
| 0x02 | 2 | unknown | 0 |
| 0x04 | 4 | tx_freq | u32 Hz (TX frequency, freq ± offset) |
| 0x08 | 8 | my | MY callsign used |
| 0x10 | 8 | ur | UR |
| 0x18 | 8 | rpt1 | RPT1 |
| 0x20 | 8 | rpt2 | RPT2 |
| 0x28 | 6 | time | YY MM DD hh mm ss |
| 0x2E | 4 | freq | u32 Hz (channel RX freq, memory-record bytes 0..3) |
| 0x32 | 4 | offset | u32 Hz (memory-record bytes 4..7) |
| 0x36 | 1 | rec8 | copy of memory-record byte 8 (step etc.) |
| 0x37 | 1 | mode_shift | (record[10] & 0x0F) \| (record[9] & 0xF0): shift/split bits + mode nibble |
| 0x38 | 8 | — | 00 |

## 6. D-STAR RX history — 0x20000..0x231FF + GPS part 0x23400..0x24CFF (M) — runtime log

* 100 slots, two parallel arrays: 0x20000 + n*0x80 (header part) and 0x23400 + n*0x40 (D-PRS/GPS part). Slot
  order is not chronological (dedupe by caller, `c0019e3c`); display order is built in RAM (0xc235bef4).
  Delete compacts both arrays (`c005aa80`, `c005ab5c`). Reset `c00427c0` (flash 0xc00427e4) / `c00428e4`.

Header part (0x80):

| off | len | name | encoding |
|---|---|---|---|
| 0x00 | 1 | used | 0x7F used / 0xFF empty |
| 0x02 | 2 | unknown | 0 |
| 0x04 | 4 | freq | u32 Hz RX frequency (UI shows "----" if >= 1e9, `c005a294`) |
| 0x08 | 8 | my | caller MY |
| 0x10 | 4 | my_ext | caller suffix |
| 0x14 | 8 | ur | UR (resolved to callsign-list / repeater-list names, `c005a1f4`) |
| 0x1C | 8 | rpt1 | RPT1 |
| 0x24 | 8 | rpt2 | RPT2 |
| 0x2C | 6 | time | YY MM DD hh mm ss |
| 0x32 | 20 | message | D-STAR TX message text |
| 0x46 | 7 | flags | bytes from the RX state 0xc235bc94 (+0x11,+0x10,0,+0x12,+0x13,+0x14,+0x16); meaning unknown (L) |
| 0x4D.. | — | — | 00 |

GPS part (0x40, default from flash 0xc00403cc: `41 42 0F 00` + FF…):

| off | len | name | encoding |
|---|---|---|---|
| 0x00 | 4 | altitude | u32 (default 0x000F4241; probably metres + 1 000 000 offset, L) |
| 0x04 | 4 | lat | deg, min, u16 min x 10000 (FF = none) |
| 0x08 | 4 | lon | as lat |
| 0x0C | 2 | course | u16 (FFFF none) (M) |
| 0x0E | 2 | speed | u16 (FFFF none) (M) |
| 0x10 | 1 | flags | bit5 South, bit4 West |
| 0x11 | 6 | locator | Maidenhead grid text (`c008b590`) |
| 0x17 | 3 | date? | (L) |
| 0x1A | 3 | time? | (L) |
| 0x1D | 20 | gps_message | D-PRS / GPS message text |
| 0x31.. | — | — | FF |

## 7. DR recent-UR list — 0x23200..0x23227 (M) — runtime

* 5 x 8-byte callsigns, most recent first (`c0018cf4` updates when transmitting in DR mode, `c0018658` loads,
  `c008a592` lists for the UI). Empty = first byte 0x00. Reset `c0042664`: 0x23200..0x232FF = FF, then the 5
  entries zeroed. 0x23228..0x232FF unused (FF).

---------------------------------------------------------------------------------------------------

## Region table 0x1C000..0x4BFFF

| range | content |
|---|---|
| 0x1C000-0x1F1FF | APRS message list, 100 x 0x80 (index at 0x15080, next msg number 0x150E4) |
| 0x1F200-0x1FAFF | unused (FF) |
| 0x1FB00-0x1FFFF | D-STAR TX history, 20 x 0x40 |
| 0x20000-0x231FF | D-STAR RX history, 100 x 0x80 |
| 0x23200-0x23227 | DR recent UR calls, 5 x 8 |
| 0x23228-0x233FF | unused (FF) |
| 0x23400-0x24CFF | RX history GPS part, 100 x 0x40 |
| 0x24D00-0x24FFF | unused (FF) |
| 0x25000-0x29AFF | callsign list, 300 x 0x40 |
| 0x29B00-0x29FFF | unused (FF) |
| 0x2A000-0x493EF | repeater list, 1500 x 0x50 (3 per block + 16 B pad) |
| 0x493F0-0x493F7 | repeater head/tail, callsign-list head/tail (u16 x 4) |
| 0x493F8-0x493FF | unused (FF) |
| 0x49400-0x49FFF | unused (FF) |
| 0x4A000-0x4A05F | continent names 6 x 16 (0x4A060-0x4A0FF spare, FF) |
| 0x4A100-0x4AA5F | country names 150 x 16 |
| 0x4AA60-0x4AAFF | unused |
| 0x4AB00-0x4BDBF | area names 300 x 16 |
| 0x4BDC0-0x4BFFF | unused (FF) |

**Unidentified in this range:** none as ranges; only fields: repeater 0x44-0x45, 0x4A, 0x4B bits 1-3/5-7;
callsign-list 0x38-0x3A; RX-history 0x46-0x4C flags, GPS-part 0x17-0x1C; the u16 at +2 of
both history records.

---------------------------------------------------------------------------------------------------

# Part B: 0x14400..0x1BFFF and 0x4C000..0x4FFFF (group names, APRS logs, position/FM/voice, Bluetooth, factory)

Sources: `calls.txt` (accessor calls), `all2_annot.c` decompile, factory init `c001d14c` / `c001d190` /
`c001cb68`, the manual, and the image `backups/editor/before-write-2026-12-18-110443.od74`
(checked with `partB_decode.py`; only counts are reported here). Confidence: H = read in code and matches the
image, M = strong inference, L = guess.

## Overview

| range | what | kind | conf |
|---|---|---|---|
| 14400-146FF | part of the memory **name** array (0x10000 + 16*idx): idx 1088..1135. 0x144D0.. = names of idx 1101..1110 ("WX 1".."WX 10" in K market) | codeplug (part A) | H |
| 14700-1475F | 6 call channel names (editable) | codeplug | H |
| 14760-147FF | FF (init) | unused | H |
| 14800-149DF | 30 memory group names | codeplug | H |
| 149E0-149EF | shared name of group 0x20 (WX) / 0x21 (J "Train") | codeplug | H |
| 149F0-14FFF | FF | unused | H |
| 15000-15063 | APRS station list order index (100) | runtime | H |
| 15080-150E3 | APRS message list order index (100) | runtime | H |
| 150E4 | next APRS TX message number | runtime | H |
| 15100-1B4FF | APRS station list records, 100 x 256 | runtime | M |
| 1B500-1BFFF | FF | unused | H |
| (1C000-1F1FF) | APRS message records 100 x 128 (index at 0x15080) | runtime | M |
| 4C000-4CC7F | Position memory 100 x 32 | codeplug | M |
| 4CC80-4CCFF | FF | unused | H |
| 4CD00-4CDEF | FM radio memories 10 x 24 | codeplug | H |
| 4CE00-4CE7F | Voice message slot properties 4 x 32 | codeplug-ish (audio not here) | H |
| 4CF00-4CF63 | Position memory order index (100) | codeplug | H |
| 4D000-4D16B | Bluetooth paired device list (10 x 36 + count) | runtime BT state | M |
| 4D200-4D341 | Bluetooth link keys (10 x 32) + u16 count | runtime BT secrets | M |
| 4D3DE-4D3FF | single-entry link-key store + u16 count | runtime BT secrets | M |
| 4D400-4DA9F | Bluetooth stack NV blob (0x6A0) | runtime | M |
| 4DAA0-4DFFF | FF (0x4D400..0x4DCFF erased by init) | reserved | H |
| 4E000-4E075, 4E200-4E253 | factory calibration tables | **factory, never write** | M |
| 4E3E0-4E3EF | service counters (FF here) | factory | M |
| 4E400-4FEFF | FF | unknown/unused | — |
| 4FF00-4FF9F | factory option / tuning bytes (FF = default) | **factory, never write** | M |
| 4FFA0-4FFDF | hardware option bytes (all FF here) | **factory, never write** | M |
| 4FFE0-4FFEA | market / destination code | **factory, never write** | H |
| 4FFFF | init marker 0x27 | **never write** | H |

## Memory group names — 0x14800, 30 x 16 B (H)

| off | len | field | encoding |
|---|---|---|---|
| 0 | 16 | name | ASCII, NUL padded; first byte 0x00 = firmware shows `GRP-<n>` |

Group number = byte [2] of the memory flag record (0x2000 + 4*idx). Read `c0034e0c`, write `c006076c` (name
editor, which also writes `GRP-n` back when the entry is empty). Factory init `c004235c` writes 0x14800..0x149EF from
RAM 0xc2213a00. Image: 30/30 set (25 still `GRP-n`). This confirms `codeplug.py GROUP_NAMES = 0x10000 + 1152*16`.

### 0x149E0 — special group name (H)
One 16-byte name for group **0x20** (WX channels, K market) **and** 0x21 (J market's 30 extra channels). Empty →
"Weather" / "Train". Same functions. (Groups 0x1E = program scan, 0x1F = priority, 0x22 = call have no name.)

## Call channel names — 0x14700, 6 x 16 B (H)
ASCII names, factory defaults `Call VHF (FM)`, `Call VHF (DV)`, `Call 220M (FM)`, `Call 220M (DV)`, `Call UHF (FM)`,
`Call UHF (DV)` (init `c00423ec` from RAM c2214758). Editable from the CALL Ch List (string editor id 4, setter
`c003506c`). Tables **0xC003608C** (models 2..4) / **0xC00360D4** (models 0/1, J: entries k = 0, 1, 4, 5 only),
entries `{u32 id 0x8000+k, u32 record_addr, u32 name_addr}` (getter `c0035fbc` indexes the name word at +8):

| k | name | record | channel idx | band / mode |
|---|---|---|---|---|
| 0 | 0x14700 | 0xFC78 | 1131 | 144 FM |
| 1 | 0x14710 | 0xFCA0 | 1132 | 144 DV |
| 2 | 0x14720 | 0xFCC8 | 1133 | 220 FM |
| 3 | 0x14730 | 0xFD00 | 1134 | 220 DV |
| 4 | 0x14740 | 0xFD28 | 1135 | 430 FM |
| 5 | 0x14750 | 0xFD50 | 1136 | 430 DV |

(Checked against the call-channel writer `c001f7a0(dv, band)`, the boot loader `c001f400` and the image's record
frequencies/modes.) `c001fb88` copies one of these names into a memory name (call -> memory). The call channels'
own slots in the 0x10000 name array are zero.

## APRS station list — index 0x15000 (100), records 0x15100 + 0x100*slot (runtime log)

Index: list position → slot (0..99), 0xFF = end; position 0 = newest. RAM copy 0xc235a814 (bytes 100..199 are
RAM-only "new" flags). Read `c007c406`, write `c007c3f6`, insert `c007c228` (drops oldest when full), sort by time
`c007c70c`, record builder `c007f304`, list row `c0056708`. Image: 100 used, unique, all timestamps valid.

| off | len | field | encoding | conf |
|---|---|---|---|---|
| 0x00 | 9 | callsign / object name | ASCII NUL padded | H |
| 0x09 | 6 | heard time | u8 Y(20xx) M D h m s | H |
| 0x0F | 1 | ? (FF) | | L |
| 0x10 | 0x15 | ? (mixed FF/00/u16s) | | L |
| 0x25 | 1 | packet type 1..0x26 (5, 0x16, 0x19, 0x1A use +0xAA as source) | u8 | M |
| 0x26 | 1 | flags (bit7 → "F" in list) | | M |
| 0x28 | 2 | symbol table + code | ASCII | M |
| 0x2A | 4 | PHG / data digits or FF | ASCII | L |
| 0x2F | 1 | position flags (bits 0-1 cleared for type 7) | | L |
| 0x30 | 4 | latitude: deg u8, min u8, u16 LE min/10000 | | M |
| 0x34 | 4 | longitude: same | | M |
| 0x38 | 0x2A | comment / status (42) | ASCII | M |
| 0x62 | 0x3F | path, 7 x 9-byte calls | ASCII | M |
| 0xA1 | 9 | heard-via / igate call | ASCII | L |
| 0xAA | 9 | originating station (objects/items) | ASCII | M |
| 0xB3 | 1 | 0xFF | | M |

Empty: slot not referenced by the index (init `c0042400`: index FF, records from template 0xc0042434).
Editor: treat as read-only log; "clear" = index all 0xFF.

## APRS message list — index 0x15080 (100), records 0x1C000 + 0x80*slot (runtime log)
(Records lie outside part B's range; included because their index is here.)
Index as above (RAM 0xc235a748; RAM-only +100 new flags, +200 count, +0xC9/+0xCA counters). R `c007cc5c`,
W `c007cc6a`, insert `c007c868` (refuses to evict an unread type-0x19 'M' entry), sent-message builder `c007de88`,
ack match `c007c97e`, duplicate check `c007c904`. Image: 13 used (types 0x19 x7, 0x1C x5, 0x1D x1).

| off | len | field | encoding | conf |
|---|---|---|---|---|
| 0x00 | 1 | type: 0x1D = sent by us; 0x19 / 0x1C = received kinds | u8 | H (0x1D), M |
| 0x01 | 9 | to / from callsign | ASCII | H |
| 0x0A | 8 | message ID "NN" or "NN}rr" (FF = no ack) | ASCII | H |
| 0x12 | 1 | sent: retries left (5..1), `*` = acked; received: class `B`/`G`/`M` | | M |
| 0x13 | 5 | time Y M D h m | u8 | H |
| 0x18 | 9 | group / bulletin code (or 0) | ASCII | M |
| 0x21 | 0x43 | text (67) | ASCII | H |
| 0x64 | 0x1C | 0x00 (sent) / 0xFF (received) | | M |

### 0x150E4 — next TX message number (H)
u8 0..99, wraps; written by `c007ca1a` after each sent message, read `c007cf6e`.

## Position memory — records 0x4C000 + 0x20*slot (100), index 0x4CF00 (100) (M)
MARK key / "Position Memory List" (manual 13-4, up to 100 points). Write `c006b5e8` (from GPS or edit), `c006b58c`,
`c006b520`; list `c006afe2` (also reads setting 0x20); sort by time `c006b834` (rewrites the index).

| off | len | field | encoding | conf |
|---|---|---|---|---|
| 0x00 | 9 | name (8 chars + NUL) | ASCII | H |
| 0x09 | 6 | time Y M D h m s (default 16-01-01 00:00:00) | u8 | H |
| 0x0F | 1 | flags (bit0 = set from GPS/valid; hemisphere/format bits 2-7); `(flags & 3) == 3` = protected | | M |
| 0x10 | 1 | lat deg | u8 | M |
| 0x11 | 1 | lat min | u8 | M |
| 0x12 | 2 | lat min fraction (/10000) | u16 LE | M |
| 0x14 | 1 | lon deg | u8 | M |
| 0x15 | 1 | lon min | u8 | M |
| 0x16 | 2 | lon min fraction | u16 LE | M |
| 0x18 | 4 | altitude | s32 LE, unit unknown | L |
| 0x1C | 2 | symbol table, code (default `\K`) | ASCII | M |
| 0x1E | 2 | FF | | H |

Index 0x4CF00: user position number → slot, 0xFF = free. A record is in use only if an index byte points to it;
each used slot must appear exactly once. Init `c0042a4c`: records FF with 9 zero bytes, index FF.
Image: 0 used.

## FM radio memories — 0x4CD00 + 0x18*n, 10 (H)
"FM Radio List" (manual 21).

| off | len | field | encoding |
|---|---|---|---|
| 0x00 | 4 | frequency | u32 LE Hz (76..108 MHz); 0xFFFFFFFF = empty |
| 0x04 | 1 | ? always written 0 | (L) |
| 0x05 | 16 | name | ASCII NUL padded |
| 0x15 | 3 | FF | |

Store `c001e818` (current FM freq, +4 = 0), clear `c001e890` (freq FFFFFFFF, name zeroed), read `c001ec32`,
name write `c0060720`; boot check `c001d290` (selected memory < 10 and not empty). Init `c0042a8c`. Image: 0 used.

## Voice message slots — 0x4CE00 + 0x20*n, 4 (H)
Menu 310; the audio is stored elsewhere (not in this memory).

| off | len | field | encoding |
|---|---|---|---|
| 0x00 | 15 | name | ASCII NUL padded |
| 0x0F | 1 | repeat | 0 off / 1 on (other → off) |
| 0x10 | 1 | repeat interval | u8 s 0..60 (> 60 → 10) |
| 0x11 | 1 | recorded length | u8 s; 0xFF = empty (list shows `--`) |
| 0x12 | 14 | FF | |

Functions `c005e3d0`, `c005e18e`, `c005e252`, `c005e1f8`, `c005dc6e` (+0x0F), `c005dcaa` / `c005dcde` (+0x10),
`c0044e60` (+0x11), `c0081126` (playback reads all 4). Hazard: setting +0x11 claims a recording that does not exist.

## Bluetooth — 0x4D000..0x4DA9F (runtime state, M)
* **Paired devices** 0x4D000, 10 x 36 B: +0x00 device name (20), +0x14 BD_ADDR (6), +0x1A pad, +0x1C class of
  device (u32), +0x20 4 B 0. Count u8 at **0x4D168** (> 10 → list wiped). R `c006e204`, W `c006e254`. Image: 2.
* **Link keys** 0x4D200, 10 x 32 B: +0 BD_ADDR, +8 u32, +0x0C 16-byte link key, +0x1C 4 B key info. Count u16
  at **0x4D340** (image: 2, but 4 non-zero entries — stale entries beyond the count). Alternative single store
  0x4D3E0 (32 B) + count u16 0x4D3DE when `c0036a88() == 1`. R `c00b0e4c`, W `c00b0ed8`.
* **Stack NV blob** 0x4D400, 0x6A0 B (+0x69C.. state, +0x69F != FF = valid); R `c00bb00a`, W `c00bb06e`
  (also zeroes 0x4DA94..0x4DA9F). Init `c0042b10` erases 0x4D400..0x4DCFF; `c0042af0` erases 0x4D000..0x4D3FF on
  settings reset.
Editor: do not edit; copying these to another radio clones pairing secrets — they should be excluded / left alone.

## Factory area — 0x4E000..0x4E3FF and 0x4FF00..0x4FFFF (never write)
* 0x4E000 (0x76) and 0x4E200 (0x52..0x54): calibration tables (RAM c235a67c / +0x78), handled by service command
  `c0064e54` / `c00651e0` / `c008f738`; 0x4E218 (16) read by `c00a73cc`. 0x4E3E0..0x4E3EF: 3 x u32 + 4 x u8
  reported by `c0064c3a` (service counters; FF here).
* 0x4FF00..0x4FF9F: option/tuning bytes, FF = firmware default; rewritten from RAM c22143f8 by `c0042b34` when the
  init marker is missing. 0x4FF00/01/02 flags, 0x4FF03/13/23 3 x 16-byte RAM patches (`c010b9aa`, non-FF bytes
  patched into 0xc220a51c/550/584), 0x4FF33 BT test, 0x4FF34 debug, 0x4FF40 memory self-test, 0x4FF43,
  0x4FF44 (15) / 0x4FF53 (30) hardware tuning bytes (default 0x18) copied to 0x8000042C/43C, 0x4FF96 u16.
* 0x4FFA1..0x4FFB3, 0x4FFC2 (10), 0x4FFCC/CD, 0x4FFF0: hardware option bytes (all FF in the image).
* **0x4FFE0..0x4FFEA: market/destination code** (8 + 3 ASCII; the letter at 0x4FFE8 is the market, K here),
  only written by service command (`FUN_c0010980(..., 0x110)`).
* **0x4FFFF: init marker 0x27**. 0xFF → boot does a full factory initialisation (`c001ce18` kind 5 → `c001cb68`).
  Together with byte 0x0000 (model check, kind 6) these decide reset at boot.

## Write hazards (summary)
1. Index tables must stay consistent with records: 0x15000/0x15100, 0x15080/0x1C000, 0x4CF00/0x4C000 —
   each used slot exactly once, 0xFF-terminated, slots < 100.
2. Counters: BT device count 0x4D168 (≤ 10), link-key count 0x4D340, TX message number 0x150E4.
3. Never write 0x4E000..0x4E3FF or 0x4FF00..0x4FFFF (calibration, market code, init marker). Writing the image back
   to another radio must exclude these (and ideally the BT area).
4. Voice message +0x11 must reflect a real recording.
5. Station/message lists are logs; editing them gains nothing.

## Still unidentified in part B ranges
* Station record 0x0F..0x24, 0x2A..0x2F exact meaning (L).
* FM memory +0x04 (always 0).
* Position memory flag bits / altitude unit.
* BT link-key +0x08 and +0x1C; BT blob internals.
* Individual meanings of most 0x4FFxx option bytes (all treated as factory).
* 0x4E400..0x4FEFF, 0x149F0..0x14FFF, 0x1B500..0x1BFFF, 0x4CC80..0x4CCFF: FF, no accessor found → unused.
