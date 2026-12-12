# TH-D74 V1.11 ARM: main VFO/MR screen layout (display task 6)

Source: `re/v111/00_FIRMWARE_00200000.bin` (base 0xC0000000). Tools: raw Thumb objdump and headless Ghidra
(the existing project opened read-only; scripts `LitUsers.java` and `DecompContaining.java` are in the session
scratchpad). Live RAM was checked on the radio with `thd74dbg.py peek`, and the screen state was confirmed with
`key ab` / `key f ab` plus screenshots. The radio was left in dual mode with band A active.

(H) marks a hypothesis or something not verified on hardware. All screen coordinates are framebuffer pixels
(240x180). The screenshots in `captures/` are scaled 2x.

Builds on: `lcd_notes.md` (framebuffer, flush, task 6), `arm_disp_region.txt`, and `dmr/arm/callerid.c`
(widget API).

---------------------------------------------------------------------------------------------------------
## 0. Key state bytes (RAM)

| addr | meaning | writer |
|---|---|---|
| 0xC235E2FC `DISP_MODE` | display screen mode. 0 = main VFO/MR, 6 = main-screen variant (H, set by `c0033a0e`/`c0033c88`), 0x24 = boot; other values are menus and lists | `c00706c0` (msg 0x600031, sender `c0037d78(mode)`) |
| 0xC235E2F8 `DISP_SEL` | active band shown on screen (0 = A, 1 = B) | `c0073d0c` (msg 0x6000d1, sender `c0037e24(band)`) |
| 0xC235E1C0/1 `LAYOUT_A/B` | layout index per side (0..7, see §1.3) | `c0073da0` (msg 0x6001a1, sender `c0037e6c(A,B)`; 0 means "keep") |
| 0xC235E2FF | single-band pane type currently shown (0 = none, 1/2 = GPS compass pane, 3 = date pane, 4 = text) | `c0071920` (msg 0x6001e1) |
| 0xC235ABB6 | **single-band flag** (1 = single, 0 = dual). **Verified on HW** by toggling | UI (`c001cc8c()` returns this pointer) |
| 0xC235DFEF | UI "active-band kind" (0..0x14) | `c002e5b0` (called from `c002e368`) |
| 0xC235DFF0 | UI "inactive-band kind" (1..9 normal, 0x0A..0x14 = band hidden) | `c002e920` (called from `c002e47c`) |
| 0xC235DFF2/3 | active band index, inactive band index | `c002e342` |
| 0xC235E1A0 (u16) | UI redraw-request bits (`c00259bc(n)` sets them; `c0025abc` processes them) | UI |
| 0xC235E1D0 (u32) | display-task **dirty bits** (consumed by the 0x600021 refresh) | display handlers |
| 0xC235D3C8 + band*0x14 + 2 | band modulation class: 0 = FM/analogue, 3 = DV, 2 = DR (H, from layout mapping; A = 3 DV and B = 0 FM on HW) | |
| 0xC235AB20 + band*0x28 | current channel record: +0 RX freq (u32 Hz), +4 offset, …, +0xF "CQCQCQ", +0x17 "DIRECT"… (H) | |

Live values (dual, A = DV VFO, B = FM VFO): LAYOUT = 04 02, DISP_SEL = 0, DISP_MODE = 0, active kind 3,
inactive kind 1.

* Single mode with A active: LAYOUT = 04 01, pane type 2, inactive kind **0x0C**.
* Single mode with B active: LAYOUT = 01 02, DISP_SEL = 1.

---------------------------------------------------------------------------------------------------------
## 1. Region (text-widget) tables: `FUN_c00789c8` = REGION(type)

### 1.1 Literal pool (all are data words in RAM, so they can be patched)

| literal | value | use |
|---|---|---|
| 0xC0078B98 | 0xC235E2FC | &DISP_MODE |
| 0xC0078B9C | 0xC235E1C0 | &LAYOUT_A (LAYOUT_B = +1) |
| 0xC0078BA0 | 0xC235E2F8 | &DISP_SEL |
| **0xC0078BA4** | **0xC013DB54** | ACTIVE-side layout tables (mode 0) |
| **0xC0078BA8** | **0xC013DB94** | INACTIVE-side layout tables (mode 0) |
| 0xC0078BAC | 0xC013DBD4 | mode-6 tables (side A only, layouts 2/3) |
| 0xC0078BB0 | 0xC013DAC8 | other DISP_MODEs (indexed by mode; 1..0x21) |

### 1.2 Lookup in mode 0

* Widget types 0..2 map to side A, idx 0..2. Types 3..5 map to side B, idx 0..2.
* Types 6..9 map to side A, idx 3..6. Types 10..16 map to side B, idx 3..9. Index 9 at most.
* Table choice: `side == DISP_SEL` uses ACTIVE, otherwise INACTIVE.
* `tbl = *(base + side*0x20 + LAYOUT[side]*4)` (8 layout slots per side). It returns `tbl[idx]` (10 pointers,
  0x28 bytes), or NULL.

Mode 6: `*(0xC013DBD4 + LAYOUT_A*4)[type]`, types 0..2 only.

Note: the display-side caches and flush only cover **types 0..13**: `c00755d8`, `c0075df8` loop over 0..0xD,
and `c0073da0` resets 0,1,2,6..9 (A) / 3,4,5,10..13 (B). Avoid types 14..16 (H).

Glyph set (`c0077924`): in modes 0/6, types 0/2/3/5 use the **frequency glyph set** 0xC012DCFC. That set has
fonts 1..3 only and a limited character set (" #*-.0-9:ABCDEFHLMPRTUirz"). All other types use the full ASCII
set 0xC0128E1C (fonts 0, 1, 4).

### 1.3 Region descriptor (12 bytes)

| off | field |
|---|---|
| +0 u16 | x |
| +2 u16 | y |
| +4 u8 | rows (>1 means a multi-row widget with per-row cache) |
| +5 u8 | cols (the last column is not rendered, as seen on HW) |
| +6 u8 | char gap (x pitch = glyphW + gap) |
| +7 u8 | line gap |
| +8 u8 | 0 (unused?) |
| +9 u8 | number of half-width chars ('.' in frequencies; width reduced by glyphW/2 each, or by glyphW-4 for font 4) |
| +10 u8 | 0 |
| +11 u8 | font: 0 = 8x16, 1 = 12x24, 2 = 16x32, 3 = 24x48, 4 = 6x12 |

Widths and heights come from `c0077c16(font)` / `c0077c4c(font)`.

### 1.4 What selects the layout index (UI side, `c002ea38`, sends 0x6001a1)

* `c002e368` computes the active-band kind (0xC235DFEF) from:
  * band class `c002f788(band)` (byte at 0xC235D3C8 + band*0x14 + 2);
  * memory/VFO/CALL state.

  It uses the table at 0xC002E468:

  | | VFO | MR | CALL |
  |---|---|---|---|
  | FM | 0 | 1 | 2 |
  | FM, alt | 11 | 12 | 2 |
  | DV (3) | 3 | 4 | 5 |
  | DV, alt | 3 | 12 | 5 |
  | DR (2) | 6 | 7 | 8 |
  | DR, alt | 6 | 12 | 8 |

  There are special kinds 9, 0x11, 0x13, 0x14, 0x15. "alt" means `local_20`: a channel with a name or a
  frequency-only display (H).
* `c002e47c` computes the inactive-band kind (0xC235DFF0):

  | condition | kind |
  |---|---|
  | `c0033c12()==1` | 0xE/0xF |
  | `c000de1c()` | 0x15 |
  | `c000d8fe()` | 0x10 |
  | `c002fa34()==0` | 0xF |
  | `c004fca4()==3` | 0x11 |
  | `c000d43e()` 1 / 2 | 0x13 / 0x14 |
  | **single-band flag 0xC235ABB6 != 0** | **0x0A..0x0D**, from the "single band display" setting `c000f360()`: 0 → 0xA (off), 1 → 0xB (GPS alt), 2 → 0xC (GPS speed, the current setting), 3 → 0xD (date). Branch: `c002e4fe..c002e504 bne c002e578`. |
  | otherwise, by class | FM: 1/2/3; DV: 4/5/6; DR: 7/8/9 (tables 0xC002E5A4 / A7 / AA) |
* Mapping kind to layout (`c002ea38`):

  | kind | layout |
  |---|---|
  | active 0, 9, 0xB, 0x10, default | 2 |
  | active 1, 2, 0xC, 0x11 | 3 |
  | active 3 | 4 |
  | active 4, 5 | 5 |
  | active 6 | 6 |
  | active 7, 8 | 7 |
  | active 0xA | 4 if the band is DV, else 2 |
  | inactive 1 | 2 |
  | inactive 2, 3 | 3 |
  | inactive 4 | 4 |
  | inactive 5, 6 | 5 |
  | inactive 7 | 6 |
  | inactive 8, 9 | 7 |
  | inactive 0xA..0xD, 0xF, 0x13, 0x14 | **1 (hidden)** |
  | inactive other | 0 |

  The inactive switch is a byte-offset jump table at **0xC002EAA8[kind]**: case bodies `movs r5,#n` at
  0xC002EABC (2), C0 (3), C4 (5), C8 (4), CC (7), D0 (6), D4 (1), D8 (0). The active jump table is at
  0xC002EA50.
* The result goes to `c0037e6c(active, inactive)`, or to `(inactive, active)` when B is active.

Layout meaning (H, from contents and screenshots):

| layout | used for |
|---|---|
| 0 | unused / nothing |
| 1 | band hidden (single band, or the other band busy with something else) |
| 2 | FM VFO |
| 3 | FM memory/CALL (freq + name line + channel number) |
| 4 | DV VFO (UR call line next to the person icon) |
| 5 | DV memory |
| 6 | DR VFO |
| 7 | DR memory |

### 1.5 Full dump, mode 0 (x, y, rows, cols, gap, lgap, b8, half, b10, font)

The ACTIVE table is at 0xC013DB54 (A layouts 0..7 at +0..+0x1C, B at +0x20..+0x3C).

| table | idx | desc @ | x | y | r | c | b9 | font | raw |
|---|---|---|---|---|---|---|---|---|---|
| **ACT A L2** (c013d324) | 0 | c013c904 | 4 | 44 | 1 | 10 | 2 | 3 | 04002c00010a000000020003 |
| | 1 | c013c910 | 4 | 92 | 1 | 29 | 0 | 0 | 04005c00011d000000000000 |
| **ACT A L3** (c013d34c) | 0 | c013c91c | 4 | 46 | 1 | 10 | 2 | 2 | 04002e00010a000000020002 |
| | 1 | c013c928 | 4 | 80 | 1 | 16 | 0 | 1 | 040050000110000000000001 |
| | 2 | c013c934 | 188 | 46 | 1 | 3 | 0 | 2 | bc002e000103000000000002 |
| **ACT A L4** (c013d374) | 0 | c013c940 | 27 | 84 | 1 | 11 | 2 | 2 | 1b005400010b000000020002 |
| | 3 | c013c94c | 36 | 45 | 1 | 16 | 0 | 1 | 24002d000110000000000001 |
| | 5 | c013c958 | 36 | 69 | 1 | 16 | 0 | 4 | 240045000110000000000004 |
| **ACT A L5** (c013d39c) | 0 | c013c964 | 4 | 46 | 1 | 10 | 2 | 2 | 04002e00010a000000020002 |
| | 2 | c013c970 | 188 | 46 | 1 | 3 | 0 | 2 | bc002e000103000000000002 |
| | 3 | c013c97c | 36 | 80 | 1 | 16 | 0 | 1 | 240050000110000000000001 |
| | 5 | c013c988 | 36 | 104 | 1 | 16 | 0 | 4 | 240068000110000000000004 |
| **ACT A L6** (c013d3c4) | 0 | c013c994 | 36 | 106 | 1 | 17 | 1 | 4 | 24006a000111000000010004 |
| | 3 | c013c9a0 | 36 | 45 | 1 | 16 | 0 | 1 | 24002d000110000000000001 |
| | 4 | c013c9b8 | 36 | 82 | 1 | 16 | 0 | 1 | 240052000110000000000001 |
| | 5 | c013c9ac | 36 | 69 | 1 | 16 | 0 | 4 | 240045000110000000000004 |
| | 6 | c013c9c4 | 140 | 106 | 1 | 16 | 0 | 4 | 8c006a000110000000000004 |
| **ACT A L7** (c013d3ec) | 0 | c013c9d0 | 4 | 46 | 1 | 10 | 2 | 2 | 04002e00010a000000020002 |
| | 2 | c013c9dc | 188 | 46 | 1 | 3 | 0 | 2 | bc002e000103000000000002 |
| | 3 | c013c9e8 | 36 | 80 | 1 | 16 | 0 | 1 | 240050000110000000000001 |
| | 5 | c013c9f4 | 36 | 104 | 1 | 16 | 0 | 4 | 240068000110000000000004 |
| | 6 | c013ca00 | 140 | 104 | 1 | 16 | 0 | 4 | 8c0068000110000000000004 |
| **ACT B L2** (c013d504) | 0 | c013ca60 | 4 | 102 | 1 | 10 | 2 | 3 | 04006600010a000000020003 |
| | 1 | c013ca6c | 4 | 150 | 1 | 29 | 0 | 0 | 04009600011d000000000000 |
| **ACT B L3** (c013d52c) | 0 | c013ca78 | 4 | 104 | 1 | 10 | 2 | 2 | 04006800010a000000020002 |
| | 1 | c013ca84 | 4 | 138 | 1 | 16 | 0 | 1 | 04008a000110000000000001 |
| | 2 | c013ca90 | 188 | 104 | 1 | 3 | 0 | 2 | bc0068000103000000000002 |
| **ACT B L4** (c013d554) | 0 | c013ca9c | 28 | 144 | 1 | 11 | 2 | 2 | 1c009000010b000000020002 |
| | 3 | c013caa8 | 36 | 105 | 1 | 16 | 0 | 1 | 240069000110000000000001 |
| | 5 | c013cab4 | 36 | 129 | 1 | 16 | 0 | 4 | 240081000110000000000004 |
| **ACT B L5** (c013d57c) | 0 | c013cac0 | 4 | 104 | 1 | 10 | 2 | 2 | 04006800010a000000020002 |
| | 2 | c013cacc | 188 | 104 | 1 | 3 | 0 | 2 | bc0068000103000000000002 |
| | 3 | c013cad8 | 36 | 138 | 1 | 16 | 0 | 1 | 24008a000110000000000001 |
| | 5 | c013cae4 | 36 | 162 | 1 | 16 | 0 | 4 | 2400a2000110000000000004 |
| **ACT B L6** (c013d5a4) | 0 | c013caf0 | 36 | 164 | 1 | 17 | 1 | 4 | 2400a4000111000000010004 |
| | 3 | c013cafc | 36 | 103 | 1 | 16 | 0 | 1 | 240067000110000000000001 |
| | 4 | c013cb08 | 36 | 140 | 1 | 16 | 0 | 1 | 24008c000110000000000001 |
| | 5 | c013cb14 | 36 | 127 | 1 | 16 | 0 | 4 | 24007f000110000000000004 |
| | 6 | c013cb20 | 140 | 164 | 1 | 16 | 0 | 4 | 8c00a4000110000000000004 |
| **ACT B L7** (c013d5cc) | 0 | c013cb2c | 4 | 104 | 1 | 10 | 2 | 2 | 04006800010a000000020002 |
| | 2 | c013cb38 | 188 | 104 | 1 | 3 | 0 | 2 | bc0068000103000000000002 |
| | 3 | c013cb44 | 36 | 138 | 1 | 16 | 0 | 1 | 24008a000110000000000001 |
| | 5 | c013cb50 | 36 | 162 | 1 | 16 | 0 | 4 | 2400a2000110000000000004 |
| | 6 | c013cb5c | 140 | 162 | 1 | 16 | 0 | 4 | 8c00a2000110000000000004 |

The INACTIVE table is at 0xC013DB94.

| table | idx | desc @ | x | y | r | c | b9 | font |
|---|---|---|---|---|---|---|---|---|
| INA A L2 (c013d414) | 0 | c013ca0c | 4 | 46 | 1 | 10 | 2 | 2 |
| INA A L3 (c013d43c) | 0 | c013c91c | 4 | 46 | 1 | 10 | 2 | 2 |
| | 2 | c013c934 | 188 | 46 | 1 | 3 | 0 | 2 |
| INA A L4 (c013d464) | 0 | c013ca18 | 28 | 45 | 1 | 11 | 2 | 2 |
| INA A L5 (c013d48c) | 0 | c013ca24 | 4 | 46 | 1 | 10 | 2 | 2 |
| | 2 | c013ca30 | 188 | 46 | 1 | 3 | 0 | 2 |
| INA A L6 (c013d4b4) | 4 | c013ca3c | 36 | 48 | 1 | 16 | 0 | 1 |
| INA A L7 (c013d4dc) | 0 | c013ca48 | 4 | 46 | 1 | 10 | 2 | 2 |
| | 2 | c013ca54 | 188 | 46 | 1 | 3 | 0 | 2 |
| INA B L2 (c013d5f4) | 0 | c013cb68 | 4 | 144 | 1 | 10 | 2 | 2 |
| INA B L3 (c013d61c) | 0 | c013cb68 | 4 | 144 | 1 | 10 | 2 | 2 |
| | 2 | c013cb74 | 188 | 144 | 1 | 3 | 0 | 2 |
| INA B L4 (c013d644) | 0 | c013cb80 | 28 | 144 | 1 | 11 | 2 | 2 |
| INA B L5 (c013d66c) | 0 | c013cb8c | 4 | 144 | 1 | 10 | 2 | 2 |
| | 2 | c013cb98 | 188 | 144 | 1 | 3 | 0 | 2 |
| INA B L6 (c013d694) | 4 | c013cba4 | 36 | 147 | 1 | 16 | 0 | 1 |
| INA B L7 (c013d6bc) | 0 | c013cbb0 | 4 | 144 | 1 | 10 | 2 | 2 |
| | 2 | c013cbbc | 188 | 144 | 1 | 3 | 0 | 2 |

* Layouts 0 and 1 are NULL in both tables. **Free table slots:**
  * INACT A L1: **0xC013DB98**; INACT B L1: **0xC013DBB8**;
  * INACT L0: 0xC013DB94 and 0xC013DBB4;
  * ACTIVE L0/L1: 0xC013DB54/58 and 0xC013DB74/78.
* Free idx slots in existing tables: for example ACT A L2 idx 2..9, ACT A L3 idx 3..9.
* Mode 6 (0xC013DBD4): A L2 = {c013d1b0 (4,44) 7 cols font 3; c013c910}, A L3 = {c013d1bc (36,46) 7 cols
  font 2; c013d1c8 (36,80) 16 cols font 1; c013c934}.

Widget index meanings (H):

| idx | meaning |
|---|---|
| 0 | frequency |
| 1 | FM: memory name / message line |
| 2 | memory channel number (3 chars at x=188). The 24x32 "channel" icon at x=164 is drawn with it by `c00766f8`. |
| 3 | DV/DR: UR call (next to the person icon) |
| 4 | DR: second call line |
| 5 | DV/DR: small 6x12 info line (D-STAR message, H) |
| 6 | DR: second small line |

Text is drawn by `c00744dc(widget, region)`, the 0x6000f1 handler `c00732e0` (checks fit and dispatches).

---------------------------------------------------------------------------------------------------------
## 2. Elements that are not region text widgets

All of them use `c0078498(desc16, op)`:

* desc is {x, y, w, h, kind, 0, img, img2/colour};
* op 0 erases the rect to the background layer (8-bpp `c0079210(y, x, DISP_MODE)` through palette
  `c00788d2(8)`);
* op 1 blends image id `desc[6]` (or `desc[7]`) from the image cache `c00778bc`.

Dirty rectangles are accumulated by `c007632e(rect)` into the bounding box at 0xC235E05C, or flushed through
the dirty bits.

### 2.1 Top status bar (rows 0..20)

* Status icons:
  * msg 0x600041 → `c0072ba4` → `c0076476(slot)`;
  * positions in table **0xC0131558** (8 bytes: x, y, w, h), all y = 4, 19x16;
  * images in table 0xC0132C64;
  * state is in 0xC235D45C[slot] (u16: bits 1-2 = 0 off / 1 on / 2 blink, bit 0 = suppressed).

  | slot(s) | x |
  |---|---|
  | 5, 7, 17 | 4 |
  | 6, 15 | 23 |
  | 0 | 42 |
  | 2-4, 16 | 61 |
  | 12, 14 | 80 |
  | 1 | 141 |
  | 8, 9 | 160 |
  | 10, 11 | 179 (SD) |
  | 13 | 198 |
  | 18-25 | 217 (battery; the icon index is in the high byte of 0xC235E1C4, msgs 0x600041 with idx ≥ 0x12 and 0x6000b1 → `c007308c`) |
* Clock: `c0076578`.
  * Area (99, 4, 42x16) is erased first.
  * 5 digit images at x = 99, 107, 115, 123, 131 (y = 4, 8x16), images from 0xC0132C4C. Coordinates are
    immediate constants.
  * Triggered by msg 0x600141 (`c0073144`) → `c0074188`. The date pane uses `c007425e`.
* Title line for menu screens: msg 0x6001c1 `c0070970`, region 0xC013D120 (4, 4, 29 cols font 0). It clears
  (0, 0, 240, 20).

### 2.2 Per-band status rows (icons): msg 0x600051 → `c0072ca0` → `c00764c4`

* The UI sends `c0037f18(side, icon, state)` (state 3 = off; `c0053bdc` clears all of them).
* Position table, chosen by the side's LAYOUT:

  | layouts | table | literals |
  |---|---|---|
  | 2/3 (and others) | **0xC01316C8** | 0xC00766F0, 0xC0072F34 |
  | 4/5 | 0xC0131DA8 | 0xC00767AC, 0xC0072F9C |
  | 6/7 | 0xC0132488 | 0xC00767B0, 0xC0072FA0 |

  Entry address = table + DISP_SEL*0x370 + side*0x1B8 + icon*8 → {x16, y16, w8, h8}.
* 55 icons (0x37), images from 0xC0132D5C[icon]. State is in 0xC235A324 + side*0x6E + icon*2.
* Icons with x == 0 are skipped. **LAYOUT == 1 means icons are not drawn** (check in `c0072ca0`).
* Rows:
  * side A: y = 20 (row 1) and y = 32 (row 2);
  * side B: y = 119/131 when A is active, y = 78/90 when B is active.
* Columns, same for all rows:

  | slots | x | width | content |
  |---|---|---|---|
  | 0-2 | 4 | 30 | PTT/CTRL marker |
  | 3-6 | 34 | 18 | power H/M/L/EL |
  | 7-16 | 52 | 24 | mode FM/DV/AM… |
  | 17-28 | 76 | 26 | tone/CTCSS/DCS; NULL in the DV/DR tables |
  | 29-32 | 102 | 12 | shift '-' / '+' (H) |
  | 33-34 | 114 | 12 | |
  | 35 | 126 | 24 | ATT |
  | 36-38 | 150 / 174 / 210, row 2 (y = 32) | | |
  | 39-48 | unused (0, 0) | | |
  | 49-54 | 166 | 70 | APRS/GPS beacon area (the APRS icon in the screenshots) |
* Group flush (dirty bits 3/4 → `c007626a(side)`): rect table **0xC01316A8** [DISP_SEL*16 + side*8] =
  (4, 20 | 119 | 78, 232, 24).
* `c0072fa4` (0x600081) / `c0073020` (0x6000a1) redraw all icons or one icon of a side. Blink is handled in
  `c0075670`.

### 2.3 S-meter / second-row strip (H: S-meter)

* msg 0x600061 → `c0072e20` → `c0076678`.
* An image of 146x12 at table **0xC0132B68** [DISP_SEL*8 + side*4]: A (4, 32); B (4, 131) when A is active
  or (4, 90) when B is active.
* Image = 0xC0132CD8[level*3 + variant] (images 37..62).
* State is in 0xC235E1C8[side]. Flush: dirty bits 1/2 → `c00762c4`.

### 2.4 D-STAR person icon and DR icons: msg 0x600271 → `c0071f1c`

* Drawn only for the **active** side and only when its LAYOUT is in 4..7.
* 30x36 image at 0xC0132BBC [(LAYOUT-4)*0x10 + side*4]:

  | layout | A | B |
  |---|---|---|
  | L4 | (4, 45) | (4, 105) |
  | L5 | (4, 80) | (4, 138) |
  | L6 | (4, 45) | (4, 103) |
  | L7 | (4, 80) | (4, 138) |

  Image = 0xC0133318[msg byte].
* DR layout 6 extra icon: table 0xC0132BFC; A (4, 82) 30x36 image 0x1AE, or (4, 48) 30x24 image 0x1B0; B (4, 140)
  or (4, 147).
* Flush: dirty bits 14/15 (`c0075c94`, `c0075d14`). Blink: `c007707e` / `c0077136`.

### 2.5 24x32 memory-channel icon

* `c00766f8`, called from the widget renderer for types 2 and 5 (widget byte 0x11 = icon, image 0x65 + n).
* Table 0xC0132BAC: A (164, 46) / B (164, 105) when active, (164, 144) when inactive.
* Flush: bits 12/13 → `c0075c22`.

### 2.6 Bottom 74x16 label pair (H: key-guide)

* msg 0x6000e1 → `c0073232`.
* Rects at 0xC0132B9C: (4, 164, 74x16) and (162, 164, 74x16). Images 0xC0132FF8[n] (n = 0x44 erase,
  0x45 skip).
* In mode 0/6 it only sets dirty bit 7 → `c0076224`, which flushes from row 164.

### 2.7 Single-band pane (GPS/compass, date, …)

* The pane origin is indexed by DISP_SEL. Index 0 (A active) places the pane at the bottom, index 1 places it
  at the top.

  | table | contents | used by |
  |---|---|---|
  | **0xC013DC58** | (4, 118, 232, 58) / (4, 20, 232, 58) | `c0071920`, `c0071dd4`, `c007425e`, `c0075d98` flush, `c0076bfc`. Literals at 0xC0071B60, 0xC0071F0C, 0xC00744A4, 0xC0075F98, 0xC0076F90. |
  | 0xC013DC68 | same | `c0071b68` (literal 0xC0071DCC) |
  | 0xC013DC78 | (4, 119, 232, 56) / (4, 21, …) | `c0071dd4` frame |
  | 0xC013DC88 | (4, 20, 232, 56) / (4, 120, …) | `c007218c` (msg 0x600291) |
* msg **0x6001e1** → `c0071920` (open or close the pane):
  * sets 0xC235E2FF = type;
  * erases (0, pane.y, 240, 8 or pane.h);
  * type 3: date (`c007425e`);
  * type 4: text;
  * types 1/2: GPS text rows at region 0xC013D144 (56, 9, 3 rows x 22 cols, font 0) relative to the pane, plus
    a 52x56 compass image at pane + (0, 1) (image 0xC01331B0[dir]) and the 'N' marker image 0x152;
  * type 0: erase only.

  The UI senders are in `c0065xxx` (`c0065c20`, which sends type 1/2) and `c002efb8` (type 3), through
  `c00390ac`.
* msg **0x6001f1** → `c0071b68`: GPS update (lat/lon text 0xC013D150 / 0xC013D15C plus the compass rose
  `c00767c0`). Sender `c0039128`, called from `c00657b0` and `c00659fa`.
* msgs 0x600211 (`c0071dd4`) and 0x600291 (`c007218c`) are other pane kinds.
* All pane handlers set dirty bit 8 → `c0075d98` flushes the 0xC013DC58[DISP_SEL] rect.

### 2.8 Other mode-0 handlers seen (for completeness)

| msg | handler | what |
|---|---|---|
| 0x600201 | `c0070da4` | full-area overlay (0, 22, 240, 138) |
| 0x600221 | `c0070ee8` | (0, 119, 240, 36) band |
| 0x600241 | `c0070f38` | (0, 44, 240, 120) graphic |
| 0x600301 | `c00738f8` | 57-px band at y 20 or 119 |
| 0x600101 / 0x600191 / 0x600251 | `c00733f4` / `c0073588` / `c0071040` | lists |

These are pop-ups, scopes and lists (H). The `<< Tuned >>` pop-up is widget type 1 (callerid notes).

---------------------------------------------------------------------------------------------------------
## 3. Redraw flow

UI task (the layout logic and redraw requests):

1. On a band switch (`c002e320` / `c0026502`):
   * `c0037e24(band)` sends **0x6000d1**;
   * then `c002e342()`. It stores active/inactive band, computes the active kind (`c002e368`) and inactive
     kind (`c002e47c`), maps them to layouts (`c002ea38`, which sends **0x6001a1**), and calls `c00259bc(0)`,
     which sets all redraw bits in 0xC235E1A0.

   On a mode or screen change (`c0033c2c` etc.), `c0037d78(mode)` sends 0x600031 first.
2. `c0025abc` (UI loop): if 0xC235E1A0 != 0, it runs `c002eb7c`:
   * `c002ec0c`: active-kind dispatch table **0xC002EC2C** (stride 12); kinds 0..20 → `c00537f9` (draws the
     active band's elements, bits 0..6);
   * `c002ed28`: inactive-kind dispatch table **0xC002ED44** (stride 12):

     | kind | handler |
     |---|---|
     | 0 | `c002ef39` |
     | 1..9 | `c0053aa9` (draws the inactive band, bits 7..10) |
     | **0xA** | `c002ef3b` (single, Off: posts pane type 0 = erase) |
     | **0xB** | `c002ef75` (GPS pane alt: `c0065a14(0)`) |
     | **0xC** | `c002ef97` (GPS pane speed: `c0065a14(1)`) |
     | **0xD** | `c002efb9` (date pane, type 3) |
     | 0xE | `c0033c11` |
     | 0xF | `c002f037` (`c0065718`) |
     | 0x10 | `c0036c1b` |
     | 0x11 | `c004fc4d` |
     | 0x12 | `c002f057` |
     | 0x13 / 0x14 | `c002f077` / `c002f0cb` (text pane type 4) |

     Entry addresses: kind k is at 0xC002ED44 + 12k, so **0xA = 0xC002EDBC, 0xB = 0xC002EDC8,
     0xC = 0xC002EDD4, 0xD = 0xC002EDE0**.
   * `c002ee40`: a third table at 0xC002EEA8 (bit 11).

   Each element then posts its own widget (0x6000f1), icon (0x600051), and so on. Finally `c0037d4c` sends
   **0x600021** (refresh).

Display task 6 (`c003957c` dispatch, msg table 0xC014FE7C):

* **0x6000d1** `c0073d0c` (DISP_SEL change):
  * reset every widget and icon cache (`c007558c`, `c0075962`, `c0075a00`, `c0075a14`);
  * **erase (0, 20, 240, 160)**, then dirty bit 0x20. This is the full redraw on a band switch.
* **0x6001a1** `c0073da0` (layout change). For each side whose LAYOUT changed:
  * reset that side's widget caches (A: types 0,1,2,6..9; B: 3,4,5,10..13), icon states, the S-meter and the
    person icon;
  * erase the band rect from **0xC013DC38** [side*16 + (active ? 0 : 8)]:

    | side | active | inactive |
    |---|---|---|
    | A | (4, 44, 236, 74) | (4, 44, 236, 34) |
    | B | (4, 102, 236, 74) | (4, 143, 236, 34) |

    The literals are at 0xC0074160 (`c0073da0`) and 0xC0075DF4 (`c0075bb4` flush);
  * set dirty bit 0x400 (A) or 0x800 (B).

  Toggling dual and single changes only the hidden side's layout, so only that side is erased. The pane
  (0x6001e1) then clears 0xC013DC58[sel].
* **0x600021** `c0070478` (refresh): in mode 0/6, flush to the LCD by the dirty bits at 0xC235E1D0. Each flush
  is a `c007907e` async rect blit of the framebuffer.

  | bit | flush | rect |
  |---|---|---|
  | 0 | `c0075af4` | whole screen |
  | 5 | `c0075b6c` | from y = 20 |
  | 1/2 | `c00762c4` | S-meter strip |
  | 3/4 | `c007626a` | status rows |
  | 6 | `c0075df8` | every live widget region of types 0..13 |
  | 7 | `c0076224` | from y = 164 |
  | 8 | `c0075d98` | pane |
  | 10/11 | `c0075bb4(side)` | band rect |
  | 12/13 | `c0075c22` | channel icon |
  | 14/15 | `c0075c94` / `c0075d14` | person / DR icon |
  | 16 | `c00763b2` | accumulated bbox 0xC235E05C |

  Then blink handling (`c0075670`).

---------------------------------------------------------------------------------------------------------
## 4. Patch strategy for the redesign

Goal:

* **Dual mode**: stock.
* **Single mode**: the active band fills most of the screen, and the other band appears as a one-line strip
  (frequency + mode), at the bottom when A is active and at the top when B is active. This strip replaces the
  GPS pane.
* Room for our own DMR lines.

### 4.1 Recommended: reuse the stock pane lifecycle, layout 1 regions, and stock widget posting

In single mode the stock code already:

* hides the inactive band (LAYOUT = 1, its icons are suppressed);
* reserves and erases the pane area 0xC013DC58[DISP_SEL]: (4, 118, 232, 58) when A is active, (4, 20, 232, 58)
  when B is active;
* re-runs the inactive-kind handler (kinds 0xA..0xD) on every full redraw (band switch, single toggle, mode
  change).

So:

1. **Strip regions (data only).** Put two new 10-pointer region tables in the patch area:
   * `STRIP_A` for side A hidden (B active, top);
   * `STRIP_B` for side B hidden (A active, bottom).

   Write their addresses into the empty INACT layout-1 slots: **0xC013DB98 = STRIP_A**,
   **0xC013DBB8 = STRIP_B**.

   Example descriptors:
   * B strip, A active: idx0 freq {x=40, y=152, 1, 10, 0, 0, 0, 2, 0, font 1} (12x24 frequency glyphs);
     idx1 mode text {x=4, y=156, 1, 5, 0, 0, 0, 0, 0, font 0} ("FM"/"DV"/"DMR", type 4 = full ASCII).
   * A strip, B active: the same at y = 21..44.

   Stock never posts widgets for a hidden side, so these slots are harmless to stock. They also become valid
   targets for WIDGET_POST types 3/4 (strip B) and 0/1 (strip A).

   * Use idx0 / type 0 or 3 for the frequency (frequency glyph set).
   * Use idx1 / type 1 or 4 for text.
   * Do not use type 1 while the `<< Tuned >>` / callerid pop-up uses it. Prefer idx 3..6 (types 6..9 /
     10..13, full ASCII) for text.
2. **Replace the pane with the strip (UI side, 4 data words plus a small function).** Point the inactive-kind
   redraw entries **0xC002EDBC / C8 / D4 / E0** (kinds 0xA..0xD) at our Thumb function `single_strip()`.
   * Like stock, it acts only if bit 7 of 0xC235E1A0 is set.
   * It calls stock `c002ef3b` (posts pane type 0, which erases the pane rect and clears stale dual-mode
     B-status icons at y = 119..143).
   * It then posts the inactive band's frequency. Option (a): call stock `c0053e7a(inactive_band)`, which
     formats with stock code and posts a type 0/3 widget into the layout-1 region (it calls `c0053f10` instead
     if `c002f888(1)`). Option (b): format it from 0xC235AB20 + band*0x28 (H).
   * It then posts the mode text (from 0xC235D3C8 + band*0x14 + 2, or our DMR state) via WIDGET_INIT/POST.
   * Inactive band index: byte 0xC235DFF3.

   With the GPS pane gone, 0x6001f1 is never sent. If anything else posts 0x6001e1/1f1, it would draw over
   the strip. To be safe, also point msg-table handler words **0xC014FF68 (0x6001e1)** and
   **0xC014FF70 (0x6001f1)** at wrappers that drop pane types 1/2 when 0xC235ABB6 != 0.
3. **DMR lines in the active band.**
   * Dual mode: add descriptors to the free idx slots of the ACTIVE tables for FM layouts 2/3. A L2/L3 idx 3..6
     (types 6..9), B L2/L3 idx 3..6 (types 10..13). Patch the table words at c013d324/c013d34c + 4*idx (A) and
     c013d504/c013d52c + 4*idx (B).
     * A L2: shrink the 24x48 frequency (idx0 → font 2 at y = 46, as in L3) to free y = 80..118. That gives
       one 12x24 line at y = 80 plus one or two 6x12 lines at y = 104.
     * B L2: the same shifted +58 (y = 104 → 138/162).
   * Single mode: the pane area left after the strip (A active: y = 118..150; B active: y = 46..78) can hold
     two more lines. Put them in the same INACT layout-1 tables at idx 3..6 (types 10..13 for strip B, 6..9
     for strip A). They are "other side" types, which is fine because they are only slots. `callerid.c`
     `pick()` then chooses the type from (single = 0xC235ABB6, DISP_SEL).
4. **Bigger active band in single mode (optional, phase 2).** Wrap msg 0x6001a1: point handler word
   **0xC014FF48** at `layout_wrap()`, which:
   * reads the new LAYOUT bytes (msg +0xC / +0xE) and the single flag 0xC235ABB6;
   * writes **0xC0078BA4** (the REGION ACTIVE base) = single ? `ACTIVE_SINGLE` (a 0x40-byte copy of the
     0xC013DB54 table with taller descriptors) : 0xC013DB54;
   * if needed, also writes 0xC0074160 and 0xC0075DF4 (band clear/flush rects, a copy of 0xC013DC38 with a
     taller active rect);
   * zeroes the old LAYOUT of the active side, so stock `c0073da1` sees a change and erases or resets it;
   * tail-calls `c0073da1`.

   The UI follows with `c00259bc(0)` and a full redraw, so the new positions are populated. The literal-pool
   words are ordinary RAM data, so there is no I-cache issue.

   Icons and the person icon keep their stock positions: rows y = 20/32 for A, and 78/90 or 119/131 for B. If
   the active-band status rows also have to move, swap the icon-table literals (0xC00766F0, 0xC00767AC,
   0xC00767B0 and 0xC0072F34, 0xC0072F9C, 0xC0072FA0, as a set) and 0xC0132B68 / 0xC01316A8 the same way.

### 4.2 Alternatives considered

* Making single mode look like dual to the UI: NOP the single branch at **0xC002E504** (`d138` → `46c0`), so
  the inactive kind stays 1..9 and stock posts the inactive band's frequency and icons. The display side would
  then need hooks on REGION (`c00789c8`) and `c00764c4` (icon positions) keyed on 0xC235ABB6, otherwise the
  result is simply dual mode. This is more invasive (code hooks in hot paths). It gives free live updates of
  the inactive band (BUSY, S-meter), which matter little because the other band does not receive in single
  mode (H).
* A new layout index (≥ 8): the 0x20 per-side stride makes 8..15 collide with side B. Using 16..23 needs a
  relocated 0x80-byte table, and it breaks the consumers of `(LAYOUT-4)` (person icon table 0xC0132BBC,
  `c0075c94`). Not recommended.

### 4.3 Patch address summary

| what | address | stock value |
|---|---|---|
| REGION active base | 0xC0078BA4 | 0xC013DB54 |
| REGION inactive base | 0xC0078BA8 | 0xC013DB94 |
| INACT A layout-1 slot (strip A) | 0xC013DB98 | 0 |
| INACT B layout-1 slot (strip B) | 0xC013DBB8 | 0 |
| ACT A L2 / L3 idx 3..9 | 0xC013D330.. / 0xC013D358.. | 0 |
| ACT B L2 / L3 idx 3..9 | 0xC013D510.. / 0xC013D538.. | 0 |
| UI inactive-kind redraw entries, kinds 0xA..0xD | 0xC002EDBC / C8 / D4 / E0 | c002ef3b / c002ef75 / c002ef97 / c002efb9 |
| msg 0x6001a1 handler | 0xC014FF48 | c0073da1 |
| msg 0x6001e1 handler | 0xC014FF68 | c0071921 |
| msg 0x6001f1 handler | 0xC014FF70 | c0071b69 |
| msg 0x600021 handler | 0xC014FE88 | c0070479 |
| band rect table literals | 0xC0074160, 0xC0075DF4 | 0xC013DC38 |
| pane origin literals | 0xC0071B60, 0xC0071F0C, 0xC00744A4, 0xC0075F98, 0xC0076F90, 0xC0071DCC | 0xC013DC58 / 0xC013DC68 |
| single-mode branch (UI) | 0xC002E504 | `d138` (bne c002e578) |
| inactive layout jump table | 0xC002EAA8[kind] (byte offsets) | |

Useful stock calls (Thumb |1) for our code:

| call | does |
|---|---|
| `c00304ed` | WIDGET_INIT |
| `c0038265` | WIDGET_POST (0x6000f1) |
| `c0037d4d` | refresh (0x600021) |
| `c0037f19(side, icon, state)` | icon |
| `c00390ad` | pane message |
| `c002ef3b` | pane erase |
| `c0053e7b(band)` | post the stock frequency widget |
| `c00789c9` | REGION |

Display-task primitives:

| call | does |
|---|---|
| `c0078499(desc, 0/1)` | erase / draw an image |
| `c0075217(region12, colour, attr, charset, text, 0)` | draw text at a region |
| `c007632f(rect)` | dirty bbox; flush with bit 16 |
