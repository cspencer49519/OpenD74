# TH-D74 V1.11 ARM: menu system, editors, settings storage → adding a "DMR ID" item

Sources: `research/scratch_arm/all2_annot.c` (full decompile, via `fn.py` / `callers.py`), raw Thumb disassembly
of `re/v111/00_FIRMWARE_00200000.bin` (base 0xC0000000), table dumps with small Python scripts, and a short
read-only browse on the radio (screenshots + peeks; no value was changed).
Confidence: **H** = read in code/data or seen on hardware, **M** = strong inference, **L** = guess.

---------------------------------------------------------------------------------------------------

## 1. Menu hierarchy

### 1.1 Three-level structure (H)

```
groups   0xc012f07c   9 x 12 B   {u16 first_item; s16 T0 label; u8 nsub; u8 pad[3]; subgrp *sub}
subgrp   (per group)  nsub x 8 B {u16 first_item; s16 T0 label; u8 nitems; u8 pad[3]}
items    0xc012f138   201 x 16 B (below)
```
**Item index = subgroup.first_item + cursor**, so the items of a subgroup must be **contiguous** in the
item table, and subgroups/groups are ordered by item index.

| grp | label (T0) | nsub | sub array | menu nos. / items |
|---|---|---|---|---|
| 0 | TX/RX (1) | 9 | 0xc01502bc | 10x..18x, items 0..35 |
| 1 | Memory (2) | 3 | 0xc0150304 | 20x..22x, 36..42 |
| 2 | Audio File (3) | 2 | 0xc015031c | 30x..31x, 43..48 |
| 3 | GPS (4) | 2 | 0xc015032c | 40x..41x, 49..60 |
| 4 | APRS (5) | 9 | 0xc015033c | 50x..58x, 61..113 |
| 5 | Digital (6) | 5 | 0xc0150384 | 60x..64x, 114..135 |
| 6 | FM Broadcasting (7) | 2 | 0xc01503ac | 70x..71x, 136..138 |
| 7 | SD Card (8) | 5 | 0xc01503bc | 80x..84x, 139..149 |
| 8 | Configuration (9, shown "Config (MOD)" in our build) | **10 (full)** | 0xc01503e4 | 90x..99x, 150..200 |

Configuration subgroups: 90 Display(150..156) 91 Audio(157..165) 92 Battery(166..168) 93 Bluetooth(169..175)
94 Auxiliary(176..182) 95 Date&Time(183) 96 Lock(184..187) 97 Units(188..192) 98 Interface(193..197)
**99 System: entry @0xc015042c = `c6 00 35 00 03 00 00 00` → items 198 Language, 199 Version, 200 Reset.**
Other groups' subgroups are listed in `research/arm_modes_ui.md`-style dumps; regenerate with a 20-line script
over 0xc012f07c (all item indices are contiguous 0..200, no gaps, no unused items).

### 1.2 Item record, 0xc012f138 + 16*i (H unless noted)
```
+0  s16  T0 label index (row label + editor title)
+2  u8   kind (editor type, dispatch c012e798)
+3  u8   0x7f = visible only when model c0027a00() in {2,3,4}         (c012ec5c / c012ecb4 / c012ed20)
+4  u8   0x7f = visible only when model in {0,1} (NAVITRA items 110..113 = Japan)
+5  u8   0x7f = refused (error beep) while c000de1c()==1               (c012e766)
+6  u16  0
+8  fn   enable check () -> 1 ok (0 = refused), or 0                   (c012e766)
+C  fn   row value formatter (item, char *dst) for the list's 2nd line, or 0 (c012f100)
         stock: c013014f list, c013015f numeric, c013016f string (calls the string getter)
```

### 1.3 Who derives what (H)
* Current item `*(u16*)0xc235abac` (`c001cc9c` returns the pointer), persisted at **settings 0x38C** (`c0041cbc`).
* Current group `*(u8*)0xc235e332` (`c01301ec`). **`c01301fa` derives the group from the item**: the largest
  g (8..0) with `groups[g].first_item <= item`.
* Menu state `0xc235de43`: [0] subgroup, [1] subgroup-list top row, [2] item cursor, [3] item-list top row,
  [4] 0x5f = subgroup level / 0 = item level (seen with peeks while browsing).
* `c012e2ee`: subgroup from item = largest s with `sub[s].first <= item` (within the current group); cursor = item - first.
* Menu number (top right) `c012edea`: `'1'+group, '0'+sub, '0'+cursor`; **item 200 is hard-coded as "999"**
  (`cmp r2,#200` @ c012ee3e). Voice guidance `c013b06e` has the same special case. Seen on HW: 990 Language, 999 Reset.
  **OpenD74:** Reset's entry moved to item 207 (the last System slot) and the DMR Color Code took item 200, so System
  reads 990..999 in order; both compares patched to `#207` (c012ee3e, c013b0ce), list editor 207 -> stock's for 200
  (trim.c le_lookup). Digit entry `c012ea98` needs nothing: in System a 9 selects the last item.
* Model-only items: c012ecb4 hides an item when [3] = 0x7f and the model is not 2..4, or [4] = 0x7f and the model is
  not 0 / 1 (Japanese radios). Hidden on A/E radios: 105 WX Alert, 136 Auto Weather Scan ([3]); 586 Beacon Type,
  587 NAVITRA Group Mode, 588 NAVITRA Group Code, 589 NAVITRA Message ([4]); 946 Secret Access Code ([3]).
  **OpenD74** clears [4] of 586..589 in its copy of the table (menu.c), so APRS > Others reads 580..589 on every model.
* Programmable VFO (item 0) is enabled only for band A (`c012fe3e`: `*(*(0xc235dbac))` == 0, the band not DR, and
  two per-band flags at 0xC235AB72 / 73 clear). In its editor (0x600231) the typed number opens it on the low end; ENT
  moves to the high end, UP / DOWN change the value (past a band edge they wrap to the other), RIGHT on the high end
  saves, MODE cancels.
* Item list (3 rows: label + value) `c012ef30`: row1 = current item, rows 2/3 = `c012ed20(prev)` = next visible
  item **globally**, with wrap: loop bound `cmp r5,#201` @ **c012ed3c**, wrap max `movs r2,#200` @ **c012ed42**.
* Row label `c012f0e8` (`adr r1,0xc012f138` @ **c012f0f0**), row value `c012f100`: `if (item >= 201) item = 0`
  (`cmp r5,#201` @ **c012f106**), then `item.fmt(item, dst)` via `adr r0,0xc012f138` @ **c012f118**.
* Visible count / scrolling within a subgroup: `c012ecb4`, `c012ea30`; digit entry of a menu number: `c012ea98`
  (digit must be `<= nitems-1`, item must be visible).
* Dispatch on ENT: `c012e798` → `c012e766` (enable) → switch(kind).

Capacity: a menu number has one digit per level, so **max 10 subgroups per group and 10 items per subgroup**.
Configuration already has 10 subgroups; its last subgroup "System" has 3 items (room for 990..998).
There is no terminator in any of these tables: counts are the `nsub`/`nitems` bytes, plus the hard-coded
201/200 bounds above.

### 1.4 All references to the tables (H, full image scan for literal words + PC-relative adr/ldr)
* item table 0xc012f138: literal words at **c003ed58, c005f150, c0069a7c, c0088034, c012ea2c, c012ef2c**;
  `adr` at **c012f0f0, c012f118**. Code follows the table at 0xc012fdc8 → it cannot grow in place.
* group table 0xc012f07c: literals c012e580, c012e794, c012ecb0, c012eda0, c01304ac, c01307e4 (+ c01307ec/f0/f4 =
  &groups[6..8]); `adr` at c012edc0, c012ee9c, c012f02c. (Only its contents need changing, in place.)
* subgroup arrays: only via the group entries' pointers (0xc012f084 + 12*g).

## 2. Editors (kinds)

| kind | opener (c012e798) | used by | notes |
|---|---|---|---|
| 0 | `c003dea0(item)` → `c003de2c(ed)` | most items | list editor; item→ed map 0xc003decc, desc 0xc003ed5c (20 B), see arm_modes_ui.md §5.2 |
| 1 | c0087988 / c0087978 | LED Control, Sentence, APRS Lock, Filter Type, TX/RX EQ, Keys Lock Type | multi-option sub-list (M) |
| 2 | `c00690c8(item)` → `c00690b8(id)` (screen 5) | SSB High Cut, Offset Freq, Backlight Timer, … | numeric spinner |
| 3 | `c005e5e8(item)` → `c005e558(id)` (screen 8) | 61 APRS My Callsign, 95, 97, 100, 108, 109, 112, 153 Power-on Msg | **character entry** |
| 4 | c006a6f0 / c006a6dc | Battery Level, Version, Memory Size | info view |
| 5 | c0031514(0x3f) | Programmable VFO | dedicated frequency-range screen, not reusable |
| 0x18/0x19 | c003acc8(0/1) | 115 D-STAR My Callsign (6-slot list) | list screen that opens string editor ids 0x15..0x17 (c00600c8 validator) (M) |
| others | screens / functions | lists, BT, SD, … | — |

### 2.1 Numeric editor (kind 2) — not suitable (H)
item→id map inline at **0xc00690f4** (`{u16 item,u16 id}` x24, 0xFFFF end); descriptors **0xc0069a84**, 28 B
`{u16 min, u16 max, u16 dflt?, …, +0xc getter, +0x10 setter, +0x14 post, +0x18 formatter}`. Values are u16
fields and setters get `value & 0xff` (`c00696aa`). Cannot hold a 24-bit DMR ID.

### 2.2 String / character editor (kind 3) — the one to use (H)
* item→id map inline at **0xc005e614**: `(153,1) (61,8) (95,15) (97,16) (100,11) (108,17) (109,18) (112,19)`, then
  0xFFFF. Lookup `c005e5e8` walks it via `nop; adr r3,0xc005e614` @ **c005e5f6/c005e5f8**.
  **Not found → returns 1** (= descriptor 1 = the 16-char editor whose getter reads settings 0x10C0, i.e.
  the Power-on Message). So a kind-3 item without a map entry edits the power-on message.
* Descriptors **0xc0060240**, 20 B, 47 slots (0..46):
  `{u8 maxlen; u8 jpflag; u8 jp2; u8 0; void get(char *buf); void set(char *buf); keymap_pages *cs1; charset_pages *cs2}`
  e.g. id 8 (APRS My Callsign) `{9,7f,7f,0, c0060871 (→c0010564), c0060879 (→c00104f8,c002de08), c011f7bc, c011ff90}`
  with charset "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-".
  **Slots 41, 42, 43 (0xc0060574, 0xc0060588, 0xc006059c) are empty** (`00 7f 7f 00` + NULLs, like slot 0); no
  `c005e558(0x29..0x2b)` call exists and no id-specific code tests 0x29..0x2b → free to use.
* `cs1` = 6 page pointers → **keymap: 11 keys x 19 B** (multi-tap char lists, NUL-terminated; keys 0..9, then the
  extra key, order from `c005fb1c`); 0xd1 bytes are copied (`c005f5c8`). Example 0xc011f1d8: key0 "0", key1 "1",
  key2 "ABC2", …, key9 "WXYZ9", key10 "-". Empty page = 0xc011ea70 (zeros).
* `cs2` = 6 pages x 8 B `{char *chars; u16 count; u16 first_char}` (page 1 = ASCII, used for A/E); dial scrolling uses
  it (`c005f520` scans the page-1 string up to '~' or NUL); `first_char` (0x41 'A' in stock) is the start char of
  an empty cell. Empty page = `{0xc011f87c, 0, 0}`.
* Editor state `0xc2214c1a`: [0] id, [1] entry state (2 = multi-tap pending), [2] page, [3] cursor, [5] len, [7] last key;
  buffer `0xc235a8dc` (chars [0..99], page per char [100..199], zeroed before `get`).
* Open: `c005e558(id)`: zero buffer, `desc.get(buf)`, draw, screen 8. Title = item label via `c005ef68`
  (default case: `c0000238(dst, items[cur].label)`, literal c005f150).
* **Commit `c005eb46`**: `bl c005fea0` @ **c005eb48** (validator; switch on id, **default returns 1**) → if OK
  `desc.set(buf)` then `c005fac0()`; else error beep (`c003aa30(10)`) and stay in the editor.
* Multi-tap (`c005f5c8`): pressing the same key again cycles inside its list **in the same cell**; a single-char list
  (stock keys 0 and 1) therefore does not advance; a different key advances. I found no auto-advance timer, so typing
  a repeated digit ("33") probably needs [Right] between them, as with stock "0"/"1" (M, check on HW).
* `c0060204` (cosmetic): checks whether page 1 contains ' '.
* Kind-3 row formatter `c013016f(item,dst)` = `c005e6f0(c005e5e8(item), dst)` = runs `get()` into a temp buffer and
  copies 0x1c bytes → a kind-3 item gets its menu-row value for free.

## 3. Persistent storage

### 3.1 Accessors (H)
* `c0010824(addr, len, dst)` read, `c00108da(addr, len, src)` write. Region 0 = the MCP memory map 0x00000..0x4FFFF,
  **RAM mirror 0xC0C00000 + addr** (`c001c374`, bounds 0xC0C00000..0xC0C50000; lock `c001c570/c001c568`).
  `c00109f6(addr, len, fill)` = memset.
* `c00108da` also posts **ev 0x400061 {addr,len}** to task 4 → `c001c74c` → `c001c7be` → **`c001ca68(0,addr,len)`**:
  for every 256-byte page touched, compare the mirror with flash (`c001d442`) and rewrite if different (`c001d370` →
  `c004b87e`). No range restriction → **any address in the map persists** (M for flash internals).
* No code reads the mirror directly (only bitmap-like constants fall in 0xC0C0xxxx), so a gap seen as 0xFF is
  really unused.

### 3.2 Gap (H)
Constant-address scan of all accessor calls + the reset code: page 0x1000 is used up to **0x10E3** (block default
0x1000+0xE4; highest single uses 0x10D0+19 "TH-D74" name, 0x10C0+16 power-on message, 0x10A0+n). Peeked on the
radio: **0xC0C010E4..0xC0C010FF = FF** (never written). Others: 0x11C1..0x11FF, 0x1AC5..0x1FFF (all FF).
**Recommendation: use 0x10F0..0x10F7 for the DMR ID** = `{u32 id; u32 ~id}` (LE). It shares flash page 0x10 with
the main settings, so it is saved by the normal mechanism. Keep 0x10E4..0x10EF / 0x10F8..0x10FF for later items.

### 3.3 Reset (H for the code paths, M for "nothing else")
Boot dispatcher `c001cb68` (reset kind from `c001ce18`): kind 7 = settings reset `c001d190`, kind 8 = VFO-ish
`c001cf9c`, else full reset `c001d14c` (calls `c001d190` too). `c001d190` writes fixed-size default blocks:
0x1000+0xE4 (defaults 0xc0042c74, `c0041cd6`), 0x1100+0xC4, 0x1200+0xF0, 0x1300+0xEC, 0x1400+0xFE, 0x1500/0x1600
cleared, 0x1700, 0x1800+0xDB, 0x1900+0xC4, 0x1A00+0xC5, … No memset covers 0x10E4..0x10FF → **the DMR ID survives
"Reset" (all kinds)**. MCP-D74 / SD "Config Data" import may overwrite the page with whatever its image holds (L) —
hence the `~id` check (garbage reads as "not set").

## 4. Patch plan

### Option A (recommended, fewest moving parts): Configuration > System > **993 "DMR ID"** = new item 201

Item 201 sits after item 200 (Reset), which is consistent with all the monotonic derivations (group 8, subgroup 9,
cursor 3), so no derivation code needs changing. Display: "993"; Reset stays "999".

New data in padding (e.g. 0xC0172000.., our ELF):
* `menu_items[202][16]`: `.incbin` of the 3216 bytes at file offset 0x12f138 + item 201 =
  `{.label = 0x7F01, .kind = 3, 0,0,0, 0, .chk = 0, .fmt = 0xc013016f}` (stock kind-3 row formatter).
* `str_map[]`: the 8 stock pairs + `{201, 41}` + `{0xFFFF, 0}`.
* `dig_keys[11*19]` (key k = "k\0", key 10 = "\0"); `dig_cs1[6] = {0xc011ea70, dig_keys, 0xc011ea70 x4}`;
  `dig_cs2[6] = {{0xc011f87c,0,0}, {"0123456789",10,'0'}, {0xc011f87c,0,0} x4}`.
* Labels: T0 indices cannot reach the padding (s16 x 0x28 from 0xc000026c only reaches 0xC0140244), so hook
  `c0000238`: our `t0_label(dst, idx)` returns our 20-byte strings for idx >= 0x7F00 ("DMR ID" = 0x7F01, "DMR" =
  0x7F00 for option B), else the stock formula `0xc000026c + idx*0x28 + (c000fd58()==1)*0x14`, memcpy `c00105de(dst, src, 0x14)`.
* Code: `dmrid_get(char *buf)`, `dmrid_set(const char *buf)`, optional `dmrid_validate()`, `dmr_my_id()`.

Binary patches (all `arm_patch.py --word/--ptr/--half`, old values checked; none collide with the current build):

| # | addr | old | new | purpose |
|---|---|---|---|---|
| 1-6 | c003ed58, c005f150, c0069a7c, c0088034, c012ea2c, c012ef2c | word c012f138 | `menu_items` | item-table literals |
| 7 | c012f0f0 | half a111 (adr r1) | **4911** `ldr r1,[pc,#68]` | loads the word at c012f138 |
| 8 | c012f118 | half a007 (adr r0) | **4807** `ldr r0,[pc,#28]` | loads the word at c012f138 |
| 9 | c012f138 | word 00050036 | `menu_items` | (old table is dead after 1-8) |
| 10 | c012f106 | half 2dc9 | **2dca** | row formatter bound 201→202 |
| 11 | c012ed3c | half 2dc9 | **2dca** | next-row loop bound |
| 12 | c012ed42 | half 22c8 | **22c9** | next-row wrap max 200→201 (else the row after Reset shows item 0) |
| 13 | c0150430 | half 0003 | **0004** | System subgroup: 3→4 items |
| 14 | c005e5f8 | half a306 (adr r3) | **4b06** `ldr r3,[pc,#24]` | string map via the word at c005e614 |
| 15 | c005e614 | word 00010099 | `str_map` | (old map dead) |
| 16 | c0060574 | word 007f7f00 | **007f7f08** | desc 41: maxlen 8, no JP pages |
| 17-20 | c0060578 / 57c / 580 / 584 | 0 | `dmrid_get`\|1, `dmrid_set`\|1, `dig_cs1`, `dig_cs2` | desc 41 |
| 21 | c0000238 | `b538 0004` | **4b00 4718** `ldr r3,[pc,#0]; bx r3` | label hook |
| 22 | c000023c | word f00f000d | `t0_label`\|1 | |
| 23 (opt) | c005eb48 | `bl c005fea0` | `bl dmrid_validate` | reject > 16777215 (wrapper tail-calls c005fea0 for other ids) |

Encodings checked with arm-none-eabi-as. `ldr` at c012f0f0: Align(pc)=c012f0f4+68 = c012f138; at c012f118:
c012f11c+28 = c012f138; at c005e5f8: c005e5fc+24 = c005e614; at c0000238: c000023c+0. arm_patch.py needs a small
`--bl ADDR=SYMBOL` option for #23 (or do the range check in the setter and skip #23).

C sketch (Thumb, same style as ui.c):
```c
#define SET_RD   ((int (*)(uint32_t, uint32_t, void *))0xc0010825u)        /* addr, len, dst */
#define SET_WR   ((int (*)(uint32_t, uint32_t, const void *))0xc00108dbu)  /* addr, len, src; posts the flash save */
#define MEMCPY   ((void (*)(void *, const void *, uint32_t))0xc00105dfu)
#define LANG     ((int (*)(void))0xc000fd59u)                              /* 1 = Japanese */
#define VALIDATE ((int (*)(void))0xc005fea1u)
#define ED_ID    (*(volatile uint8_t *)0xc2214c1au)
#define ED_BUF   ((const char *)0xc235a8dcu)
#define DMRID_ADDR 0x10F0u

uint32_t dmr_my_id(void)                 /* 0 = not set; any task */
{
    uint32_t v[2];
    SET_RD(DMRID_ADDR, 8, v);            /* or read *(volatile uint32_t *)0xC0C010F0 / F4 */
    return (v[1] == ~v[0] && v[0] - 1u < 16777215u) ? v[0] : 0;
}
static int parse(const char *b, uint32_t *v) { int n = 0; *v = 0;
    while (n < 8 && b[n] >= '0' && b[n] <= '9') *v = *v * 10u + (uint32_t)(b[n++] - '0'); return n; }
void dmrid_get(char *buf) { uint32_t id = dmr_my_id(); if (id) *put_dec(buf, id) = 0; else buf[0] = 0; }
void dmrid_set(const char *buf) { uint32_t v, w[2]; parse(buf, &v);
    if (v - 1u < 16777215u) { w[0] = v; w[1] = ~v; } else w[0] = w[1] = 0xFFFFFFFFu;   /* empty = not set */
    SET_WR(DMRID_ADDR, 8, w); }
int dmrid_validate(void) { uint32_t v;
    if (ED_ID != 41) return VALIDATE();
    parse(ED_BUF, &v); return v <= 16777215u; }
static const char t0_ext[2][20] = { "DMR", "DMR ID" };
void t0_label(char *dst, int idx) {
    const char *s = (idx >= 0x7F00 && idx < 0x7F02) ? t0_ext[idx - 0x7F00]
                  : (const char *)0xc000026cu + idx * 0x28 + (LANG() == 1 ? 0x14 : 0);
    MEMCPY(dst, s, 0x14);
}
```
Runtime getter for our code: **`dmr_my_id()`** (e.g. publish it in TXCFG[3] for the DSP's DMR source ID).

### Option B (nicer place, extensible): Digital > **65 "DMR"** > **650 "DMR ID"** (same item 201)
Everything in A except #13, plus:
* relocate the Digital subgroup array (5 x 8 B at 0xc0150384) to padding with a 6th entry
  `{first 201, label 0x7F00 "DMR", n 1}`; patch word **0xc012f0c0** (ptr) and byte **0xc012f0bc** 5→6
  (`--half c012f0bc=0006:0005`);
* **hook `c01301fa`** (group from item; would otherwise put item 201 in group 8): reimplement as
  `g = item >= 201 ? 5 : largest g with groups[g].first <= item; *(u8*)0xc235e332 = g; c0037d78(5); c002eb4c(); return 1;`
  (entry is not word-aligned: `ldr r3,[pc,#4]; bx r3; nop; .word` = 10 bytes at c01301fa..c0130203, function is 64 B).
  The subgroup derivation (`c012e2ee`) is already right (largest first <= item).
Room for 651..659 (items 202..210) later: append to `menu_items`, raise `n`, and raise bounds #10-#12 again.

### Option C (no relocation, ugly): repurpose hidden item 113 "NAVITRA Message" (APRS > Others, shown as 589
on A/E radios once +4 is cleared), map entry (112,19) → (113,41) in place. Breaks NAVITRA on Japanese radios.

## 5. To verify on hardware after flashing
1. 993 shows "DMR ID" with an empty value; ENT opens the editor titled "DMR ID"; only digits are offered (keys and dial).
2. Repeated digits: does "3","3" need [Right]? (stock keys 0/1 behave the same).
3. ENT commits → `peek C0C010F0 8` shows id and ~id; row shows the value; survives a power cycle.
4. Cancel (MENU/Back) leaves the value unchanged. Digit entry "9","9","3" jumps to the item.
5. Scrolling from Reset to DMR ID shows the right rows (bounds #10-#12).

## 6. Hardware observations (read-only browse, 2026-12-10)
Main screen → MENU: icon grid, group stored 7 (SD Card), item 0x8b. Right + ENT → "Config (MOD)" subgroup list
"90-"; Up → "System" "99-" (`0xc235de43` = `09 04 00 00 5f`); ENT → item list "990": `<System>` Language/English,
Version/V1.11, Reset; Down x2 → "999" (state `09 04 02 00 00`, item 0xc8). MENU exits straight to the main screen.
Radio left on the main frequency screen (the stored last-menu position is now 200 instead of 139).
