# Band mode icons (FM/DR/DV) — draw path, image format, and how to show our own icons

TH-D74 V1.11 ARM firmware, loaded at 0xC0000000. Static analysis only; nothing here has been tried on a radio.
Confidence: **H** = read from code and data, **M** = inferred from code, **L** = guess.

## TL;DR

* **Draw chain (H):** `0xc0054158(band)` → `0xc0037f18(side, icon, variant)` posts display event **0x00600051**
  (payload +12 icon, +13 variant, +14 side) to the **display task (task 6)**. If the caller already is task 6, the event
  is handled directly (`0xc007833e`). The handler is `0xc0072ca0`, then `0xc00764c4(side, icon, phase, desc_out)`.
  That function reads the geometry, **reads the icon→image-id table 0xc0132d5c** at `0xc0076542`, and calls
  `0xc0078498(desc, 0)` to restore the background. If phase == 1 it then calls `0xc0078498(desc, 1)` to draw the
  image with palette 5. The mode-1 draw calls `0xc00778bc(id, w, h, 0)` at `0xc0078536`, which returns the
  **decoded 8-bit index bitmap** from a per-id cache. The bitmap goes to the blitter `0xc0078be2`, which maps it
  through the palette into the RGB565 frame buffer 0xc22c7818. Colour **0xF81F counts as transparent**.
  **The side (= band, 0 A / 1 B) is r0 of `0xc00764c4`**, so it is known exactly where the image is picked.
* **Variant (H):** 0 = off (clear only), 1 = on, 2 = **blink**, 3 = forced off (stored as 0, so it is never skipped as
  "unchanged"). Blinking uses display timer **0xa6**. `0xc0076442` starts the timer and sets `0xc235ded8 = 0x5f`. On
  expiry, `0xc0073766` increments the phase counter `0xc235ded9`, and `0xc0075670` redraws every icon with
  variant 2. The phase comes from `0xc007588c()`: bit 0 of `0xc235ded9`, or forced by `0xc235deda`. Phase 0 only
  restores the background, so the icon disappears.
* **The handler draws only when the variant changes (H).** It compares with the per-icon state u16 at
  `0xc235a324 + side*0x6e + icon*2`: bit 0 = hidden, bits 1..2 = variant. Re-posting the same (icon, variant) does nothing.
  **To force a redraw of one band's mode icon:** `0xc0037f18(side, 10, 3)` and then `0xc0054158(band)`. The variant-3
  post clears the state of every mode icon in that 24×12 rectangle (they share the same geometry) and restores the
  background. The stock function then re-posts the right icon/variant, and that post is drawn because the state is now 0.
* **IMAGE_DATA (H):** this corrects the earlier note in `arm_modes_ui.md`. Each record is a **plain PNG**: 8-bit
  **greyscale** (colour type 0), IHDR+IDAT+IEND, padded to 4 bytes. The grey value is a **palette index**. Mode icons
  7..15 are **24×12**, index **2 = background**, which palette 5 maps to 0xF81F (transparent), and index **13 = text**
  (0xF79E white in theme 0, 0x2104 black in theme 1). Blinking and inverted variants are **not** separate images:
  blinking = draw/clear, and the theme switches the palette. Header: `+0x20` used size **0x57800**, `+0x28` = 0x30
  (offset of the id→offset table, 0x350 u32 LE entries), `+0x2c` = 0x56c74 (palette table: 18 u32 offsets, 9 palettes ×
  2 themes, 21 RGB565 entries each). Free space: 0x57800..0x60000 = **34 816 bytes of 0xFF**.
* **New image ids cannot be added (H):** `0xc00778bc` asserts id < **0x350** (error 0x00602011). The decode-cache
  arrays (`0xc233ee4c[0x350]` buffer pointers, `0xc2351334[0x350]` decoded flags) and the per-id decode buffers
  (allocated at init, `0xc00791c0` → `0xc007924e`) have fixed sizes. Appending images to IMAGE_DATA would also
  mean re-flashing a second segment (`flashseg --segment IMAGE_DATA` is supported, $CA = sum16le). **Not recommended.**
* **Recommended design (H for the hook points, M overall):** keep IMAGE_DATA stock. Put our five 24×12 icons as **raw
  288-byte index arrays** (values 2/13) in the ARM patch. **Retarget the 4 BLs to `0xc00764c4`**
  (`0xc0072dfe`, `0xc0073002`, `0xc007307a`, `0xc00756f6`) to a C wrapper `mode_icon_draw(side, icon, phase, out)`. For
  icons 7..10, the wrapper asks our per-band decision. If it gets an override, it calls the stock `0xc00764c4(side, icon, 0, out)`,
  which fills `out` and restores the background, and then blits our pixels with `0xc0078be2` (palette 5). Otherwise it
  tail-calls the stock function. No PNG, no decoder, no IMAGE_DATA flash. Blinking, layouts, single/dual display and
  the white/black theme keep working.

The icons were decoded and the candidates drawn with throwaway scripts (not kept); the icons in use are the C arrays
in `dmr/arm/modeicon.c`.

---------------------------------------------------------------------------------------------------

## 1. Draw path

### 1.1 Posting (any task)

`0xc0054158(band)`: side = `band != 0`. It switches on the display mode `0xc002f788(band)`: 0 FM→7, 1 NFM→8, 2 DR→9,
3 DV→10. In DV, if byte 2 of the 8-byte state copied by `0xc002fbc8` (0xc235db38) is 2, it uses icon 7 with variant 2
instead (blinking FM, "FM auto-detect on DV"). The other modes are 0xb LSB, 0xc USB, 0xd CW, 0xe AM, 0xf WFM. The
default variant is 1. The function then calls `0xc0037f18(side, icon, variant)` (H).

`0xc0037f18`: asserts side<2, icon<0x37, variant<4 (error 0x00600005). It builds a 16-byte message: [0] = own task id,
[2] = 6, [4] = event **0x00600051**, [10] = 4, [12] icon, [13] variant, [14] side. `0xc003965a` drops the message when
`0xc235e2fa == 2`, which looks like display suspended (M). Otherwise `0xc007833e` either sends it to **task 6** or,
if the current task is 6, handles it directly through `0xc00782f2` (H).

Callers of `0xc0054158` (H): `0xc005401a` in `0xc005400a` (band section full draw), `0xc0054060` in `0xc0054050`
(second band-section variant), and `0xc00540ae` in `0xc00540aa`. These are reached through the screen function
tables 0xc0053958/64/7c/88 → `0xc0053fc0/cc/d8/e4` (band = `0xc002ea2c()`, byte 0xc235dff2) and 0xc0053b7c/88 →
`0xc0053ff0/fc` (band = `0xc002ea32()`, byte 0xc235dff3). They run whenever the UI redraws a band section. That
happens on mode change, VFO/MR, screen changes, and the redraw-request bits in 0xC235E1A0 set via `0xc00259bc(n)`.
The bit map is n: 0 → all (0xffff), 1 → 0x1, 2 → 0x80, 3 → 0x2, 4 → 0x100, 5 → 0x4, 6 → 0x200, 7 → 0x8, 8 → 0x400,
9 → 0x10, 10 → 0x20, 11 → 0x40, 12 → 0x800 (H for the bit map, M for which bit means which band). Because the
handler skips unchanged variants (1.2), these periodic re-posts cost nothing and do **not** undo our override.

`0xc0037f18` has 52 call sites (e.g. 0xc00342a2.., 0xc0053bee..). Most of them set or clear other icons in the same
icon set (ids < 0x37).

### 1.2 Display task: event 0x00600051 → `0xc0072ca0` (H)

Display-task event table at 0xc014fe7c.. ({event, handler} pairs):

| event | handler | meaning |
|---|---|---|
| 0x600051 | `0xc0072ca0` | set band icon (side, icon, variant) |
| 0x600061 | `0xc0072e20` | status-bar icon state |
| 0x600071 | `0xc0072ebc` | show/hide all status icons |
| 0x600081 | `0xc0072fa4` | show/hide all band icons of a side (redraws visible ones via `0xc00764c4`) |
| 0x600091 | `0xc0072f38` | show/hide one status icon |
| 0x6000a1 | `0xc0073020` | show/hide one band icon (via `0xc00764c4`) |
| 0x6000b1 | `0xc007308c` | … |

`0xc0072ca0`:
1. Loop over all 0x37 icons. For every other icon whose geometry (6 bytes, `0xc00105c4`) equals the target icon's,
   it clears that icon's variant bits (state & 0xfff9). All mode icons 7..15 share one rectangle, so posting any
   of them resets the others.
2. Geometry table: `0xc01316c8 + layout*0x370 + side*0x1b8 + icon*8` (layout = byte 0xc235e2f8). Alternatives are
   `0xc0131da8` when 0xc235e1c0[side] ∈ {4,5} and `0xc0132488` when it is ∈ {6,7}. If 0xc235e1c0[side] == 1, nothing
   is drawn (band hidden). Mode icons are 24×12 at (52,20) for side A, and at (52,119) for side B in layout 0 or
   (52,78) in layout 1, in every table.
3. State `s = 0xc235a324 + side*0x6e + icon*2`. **If ((s>>1)&3) == variant, return**: no redraw. A variant of 3 is
   stored as 0. If the variant is 2, `0xc007588c()` supplies the current blink phase, and the blink timer is started
   if it is not running.
4. Drawing happens only if s bit 0 (hidden) is clear and 0xc235e2fc (screen mode) ∈ {0, 6}. The handler calls
   `0xc00764c4(side, icon, phase, desc)` and then **`0xc0075990(side, desc)`**, which marks the rectangle dirty for
   the LCD flush.

### 1.3 `0xc00764c4(side, icon, phase, desc_out)` — the image-id lookup (H)

This builds a 16-byte draw descriptor:
`{u16 x, u16 y, u16 w, u16 h, u16 8, u16 0, u16 image_id = *(u16*)(0xc0132d5c + icon*2), u16 0xffff}`.
It then calls `0xc0078498(desc, 0)` (restore background). **If phase == 1**, it sets desc[8] = 5 (palette 5) and
calls `0xc0078498(desc, 1)`. **This is the only place the icon→image table is used for drawing.** The only other
reference, 0xc00793d8, is init code that allocates the decode buffers. It runs in the display task with `side` as
an argument.

Table 0xc0132d5c (u16 × 0x37): 0..0x17 identity, then 0x86 0x87 0x88 0x18 0x19 0x1a 0x1b 0x1c 0x85 0x1d 0x1e 0x64
0x61 0x62 0x63 0x8e 0x8f 0x92 0x91 0x13 0x94 0x8b 0x8c 0x8d 0x93 0x1f..0x24. Mode icons 7..15 → images 7..15.

Its 4 callers, all BL (H): **0xc0072dfe** (event 0x600051), **0xc0073002** (0x600081, show all), **0xc007307a**
(0x6000a1, show one), **0xc00756f6** (blink tick `0xc0075670`).

### 1.4 `0xc0078498(desc, mode)` and the pixels (H)

* mode 0: copies the background rectangle from the base layer `0xc0079210(y, x, 0xc235e2fc)` (8-bit indices,
  stride 240) through palette 8 into the frame buffer (`0xc00788c2(y,x)` = 0xc22c7818 + y*480 + x*2, 240×180
  RGB565).
* mode 1 with desc+12 != 0xffff: `src = 0xc00778bc(id, w, h, 0)` (BL at **0xc0078536**), then it fills a blit
  struct and calls **`0xc0078be2(&blit)`**. Blit struct, 0x24 bytes:

```
+0  u32 src        (w*h bytes, 1 byte/pixel palette index, row stride = +8)
+4  u32 0
+8  u16 src_stride (= w)     +10 u16 src_h (= h)
+12 u16 src_x = 0            +14 u16 src_y = 0
+16 u16 w                    +18 u16 h
+20 u32 dst = 0xc00788c2(0,0)  (frame buffer base 0xc22c7818)
+24 u16 x                    +26 u16 y
+28 u16 240 (dst stride, pixels)   +30 u16 180
+32 u8 0   +33 u8 1 (palette path)   +34 u8 palette id (= desc[8] = 5)
```

  `0xc0078be2`, path [33]==1/[32]==0: `pal = 0xc00788d2(pal_id)`, which picks the palette through theme byte
  0xc235e2fd. For each pixel, `c = pal[src[i]]`, and the pixel is written only if `c != 0xF81F`, which makes that
  colour transparent.
* desc+14 (here 0xffff) is a second id that goes through the RGB565 decode path (flag 1) at 0xc00784d8. Mode icons
  do not use it.

### 1.5 `0xc00778bc(id, w, h, flag)` — image cache (H)

* `id >= 0x350` → fatal `0xc001adac(id, 0x00602011)`.
* `buf = *(u32*)(0xc233ee4c + id*4)`. These per-id RAM buffers are assigned once at init by `0xc00791c0`
  (→ `0xc0079336` for the 0x37 icon images, buffers from `0xc007a4b0(icon)` in 0xc0d00000..).
* If `*(u8*)(0xc2351334 + id) != 0xff`: `blob = 0xc0077894(id)` = 0xc0400000 + offset_table[id], where the table
  pointer is `*(0xc235e1d8)` = 0xc0400000 + *(u32*)0xc0400028. The function then decodes with
  `0xc0078990 → 0xc0078d28`, an embedded libpng (`0xc00b2f00`..), into `buf` (w×h, 1 byte/pixel, the grey value
  copied unchanged, `0xc0078e96`), and sets the flag to 0xff. Decoding is **lazy and cached**.
* It returns `buf`. IMAGE_DATA (flash 0x600000) is read from **0xC0400000**, a RAM copy made at boot (M: the copy
  itself was not traced).

## 2. Redraw from an ARM hook

Use stock functions (Thumb addresses +1):

```c
#define ICON_POST  ((void (*)(int side, int icon, int variant))0xc0037f19u)
#define MODE_ICON  ((void (*)(int band))0xc0054159u)

static void mode_icon_refresh(int band)        /* call after our per-band decision changed */
{
    ICON_POST(band ? 1 : 0, 10, 3);   /* variant 3: clears the state of all icons at that rect + restores bg */
    MODE_ICON(band);                  /* stock re-posts the right icon/variant -> drawn (state was 0) */
}
```

Both are posts to task 6 and are handled in order (H for the mechanism, M that ordering is FIFO). They are safe
from the UI task. From other tasks, `0xc007833e` copies the message into a task-6 message (M: same as other
display posts). The variant-3 post shows a blank icon for one display cycle at most. Calling it only on a decision
change is enough: stock mode changes (DV↔DR↔FM) change the icon/variant, so they redraw through our wrapper
anyway.

## 3. IMAGE_DATA segment (01_IMAGE_DATA_00600000.bin, 0x60000 bytes)

| offset | content |
|---|---|
| 0x00 | "1.00.01.00\0", then 0xFF |
| 0x20 | u32 0x00057800: used size |
| 0x24 | u32 1 |
| 0x28 | u32 0x30: offset of the image offset table (`0xc0077870` stores 0xc0400000 + this at 0xc235e1d8) |
| 0x2c | u32 0x56c74: offset of the palette table (`0xc0079218`) |
| 0x30..0xd70 | 0x350 × u32 LE image offsets (segment-relative), ascending; id 0 at 0xd70, id 0x34f at 0x56bfc |
| 0xd70.. | image records: plain PNG files, each padded with 0x00 to a multiple of 4 |
| 0x56c74 | 18 × u32 palette offsets: [0..8] theme 0, [9..17] theme 1 → copied as pairs into 0xc235c730 |
| 0x56cbc..~0x57800 | palettes: RGB565 LE; the mode-icon palette has 21 entries |
| 0x57800..0x60000 | 0xFF: **34 816 bytes free** |

Record format (H, decoded and re-encoded): `89 50 4E 47 0D 0A 1A 0A`, IHDR (w, h, bit depth 8, **colour type 0
greyscale**, no interlace), one IDAT (zlib), IEND. No PLTE or tRNS. The pixel value is a palette index. The earlier
note "u8 0xA9, u32be len, 'IDAT'" was a misreading of the middle of this PNG.

Mode icons (all **24×12**, palette 5, only indices 2 and 13 used):

| id | text | offset | bytes |
|---|---|---|---|
| 7 | FM | 0x109c | 132 |
| 8 | NFM | 0x1120 | 136 |
| 9 | DR | 0x11a8 | 136 |
| 10 | DV | 0x1230 | 136 |
| 11 | LSB | 0x12b8 | 136 |
| 12 | USB | 0x1340 | 136 |
| 13 | CW | 0x13c8 | 136 |
| 14 | AM | 0x1450 | 136 |
| 15 | WFM | 0x14d8 | 136 |

Glyphs are 10 rows high (rows 1..10), with 2-pixel strokes and 1-pixel gaps. Row 0 and row 11 are empty.

Palette 5 (`0xc00788e4` case 5 → `0xc235c730[theme]`), first entries: theme 0 = `0000 FFFF F81F 3D1B 4DE0 FFDE
FEC1 EB00 D940 C618 528A 85B9 6D17 F79E 2104 …` and theme 1 = `… F81F … 8DDB 2104 F79E …`. Index 2 = F81F
(transparent) in both themes. Index 13 = F79E (white text) in theme 0 and 2104 (black text) in theme 1. So **the
"inverted" look is a palette switch, not a separate image**, and **blink is draw/clear**. There are no separate
blink or inverted images (H).

Extending: ids are limited to < 0x350, and the tables and decode buffers have fixed sizes (§1.5). A new image
could only **replace** an existing id, and its w×h must not exceed that id's preallocated buffer. That would also
change the stock icon. Flashing IMAGE_DATA is supported by `tools/thd74flash.py flashseg --segment IMAGE_DATA`
(segment id 0, $CA = sum16le of the data, computed by the tool). The 2 CHECKBYTES (15 BC) are a constant overlay
sent with every flash, not a checksum over IMAGE_DATA (H from the tool; not tested on a radio for this segment).

## 4. Recommended patch

### 4.1 Hooks (arm_patch.py `--bl`, all verified as `bl 0xc00764c4`)

```
ICON_PATCHES = --bl c0072dfe=mode_icon_draw:c00764c4 --bl c0073002=mode_icon_draw:c00764c4 \
               --bl c007307a=mode_icon_draw:c00764c4 --bl c00756f6=mode_icon_draw:c00764c4
```

None of these addresses is patched by `dmr/arm/Makefile` today.

### 4.2 C

```c
#define ICON_DRAW_STOCK ((void (*)(uint32_t, uint32_t, uint32_t, uint16_t *))0xc00764c5u)
#define FB_PIXEL        ((uint8_t *(*)(uint32_t y, uint32_t x))0xc00788c3u)
#define BLIT            ((int (*)(void *))0xc0078be3u)

struct blit {                 /* layout used by 0xc0078498 -> 0xc0078be2 */
    const uint8_t *src; uint32_t z0;
    uint16_t sstride, sh, sx, sy, w, h;
    uint8_t *dst; uint16_t x, y, dstride, dh;
    uint8_t z1, mode, pal, pad;
};

/* returns 288 bytes (24x12, values 2 = transparent / 13 = text) or 0 for stock */
extern const uint8_t *od74_mode_icon(uint32_t band, uint32_t icon);

void mode_icon_draw(uint32_t side, uint32_t icon, uint32_t phase, uint16_t *out)
{
    const uint8_t *px = (icon >= 7 && icon <= 10) ? od74_mode_icon(side, icon) : 0;
    if (!px) { ICON_DRAW_STOCK(side, icon, phase, out); return; }
    ICON_DRAW_STOCK(side, icon, 0, out);          /* fills out[0..7], restores the background */
    if (phase != 1 || out[2] != 24 || out[3] != 12) return;
    struct blit b = { px, 0, 24, 12, 0, 0, 24, 12, FB_PIXEL(0, 0), out[0], out[1], 240, 180, 0, 1, 5, 0 };
    BLIT(&b);
}
```

* The caller's `0xc0075990(side, out)` and `0xc0075a94(out, 0)` flush `out` afterwards. `out` is filled by the stock
  phase-0 call, so the flush covers our rectangle.
* Icons 7..10 are handled: FM, NFM, DR, DV, including the blinking FM-auto-detect case. `od74_mode_icon` decides
  per band, e.g. only when BAND_CLASS(band) ∈ {2,3} and our mode is DMR/YSF/…. Returning a pointer for icon 7 with
  variant 2 also makes our icon blink, because the phase is honoured.
* `side` in this path is the band index (side = band != 0 in `0xc0054158`) (H).
* Runs in the display task. `od74_mode_icon` must only read our state (volatile globals), and must not block or post.
* After the decision changes, call `mode_icon_refresh(band)` (§2).

### 4.3 Encoder recipe

* **For the recommended hook:** raw `uint8_t[24*12]`, row-major, 2 = background/transparent, 13 = foreground. Text
  rows 1..10, 2-pixel strokes, 1-pixel gaps between glyphs (stock style).
* **For an IMAGE_DATA record (only if you ever replace a stock id):** PNG signature + IHDR(24, 12, 8, type 0, 0, 0, 0)
  + IDAT(zlib of rows, each row prefixed with filter byte 0) + IEND, with standard CRCs, padded with 0x00 to a
  multiple of 4. Update the offset table entry at `0x30 + 4*id` and the used size at 0x20. Then re-flash the whole
  segment. The size must not exceed the original image's w×h (decode buffer).

Candidate glyphs (DMR 22 px wide; YSF, NXD, M17, P25 20 px wide, centred), as generated by
a throwaway script (now the arrays in `dmr/arm/modeicon.c`):

```
DMR                       YSF                       NXD
.#####..##....##.#####..  ..##..##..####..######..  ..##..##.##..##.#####...
.######.##....##.######.  ..##..##.######.######..  ..##..##.##..##.######..
.##..##.###..###.##..##.  ..##..##.##..##.##......  ..###.##..####..##..##..
.##..##.########.##..##.  ...####..##.....##......  ..###.##..####..##..##..
.##..##.########.######.  ...####..#####..######..  ..######...##...##..##..
.##..##.##.##.##.#####..  ....##....#####.######..  ..######...##...##..##..
.##..##.##.##.##.##.##..  ....##.......##.##......  ..##.###..####..##..##..
.##..##.##.##.##.##..##.  ....##...##..##.##......  ..##.###..####..##..##..
.######.##....##.##..##.  ....##...######.##......  ..##..##.##..##.######..
.#####..##....##.##..##.  ....##....####..##......  ..##..##.##..##.#####...
```
(rows 1..10 shown; rows 0 and 11 are empty)

### 4.4 Rejected alternatives

* Patching table 0xc0132d5c at runtime to point the DV icon at another image: global for both bands, the image must
  exist in IMAGE_DATA, and the firmware image region must be writable.
* Overwriting the decoded DV buffer `*(0xc233ee4c + 10*4)`: global for both bands, and it only works after the
  first decode.
* Hooking `0xc00778bc` at 0xc0078536 for private ids: works with a "current side" global set by the
  `0xc00764c4` wrapper, but needs one more redirect and still needs that wrapper. The direct blit is simpler.

## Files

* The mode icons in use: `dmr/arm/modeicon.c` (24×12, palette 5: index 2 transparent, 13 text).
* The stock icon records stay in IMAGE_DATA (plain greyscale PNGs, values 2/13); the decoding scripts were throwaway.
