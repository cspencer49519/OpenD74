# TH-D75 V1.03 vs TH-D74 V1.11: ARM side (feature delta and OpenD74 port)

Static, read-only comparison. Images: D74 `re/v111/00_FIRMWARE_00200000.bin` (used size 0x16DE24) and D75
`re/d75/v103/sec_00200000.bin` (used size 0x19C345). Both run at DDR 0xC0000000 and have identical loader
descriptors (+0xC0/+0xE0: NOR 0x60200000 -> 0xC0000000; the boot copy length at +0xD0 is 0x300000 in both).
Confidence: **H** = read in the code, or two independent methods agree. **M** = one method, plausible. **L** = guess.
The DSP side is covered separately.

## 0. Method: signature resolver (scratch, not in repo)

`resolve.py` (+ `run_all.py`, `inventory.py`; prototypes kept outside the repo, to be turned into a `tools/` resolver if the port goes ahead):
* **Code:** a 12–48 halfword window at or around the D74 address. BL/BLX pairs are fully wildcarded, LDR-literal
  and ADR imm8 are wildcarded, and pointer-like literal words are wildcarded. The window is searched in the D75 image
  and only a unique hit counts.
* **Cross-check:** map every D74 BL call site of the function, read the BL target in D75, and vote.
* **Data and RAM:** find the D74 LDR instructions whose literal is the address, map those instructions, read the D75
  literal, and vote. Fallback for struct fields: nearest literal base below the address, plus the same offset.
  The base can be unaligned, e.g. 0xC235DFEF.
* **Slots** (handler tables, literal-pool words that we patch): map the function they point to, then find the D75
  word holding it. When there are several, pair them in address order (see the errors below).

Calibration and quality:
* A random sample of 400 of 13,019 Ghidra D74 functions: **366 (91.5 %) map uniquely**. Of 60 cross-checked by
  callers, 57 agree.
* The resolver independently reproduced every D75 address published in `ref/thd75-fw`:
  * CAT dispatchers 0xC002E088/0xC002E154 and table 0xC002E1E8
  * memcpy 0xC00113CA and settings-read wrapper 0xC0011610
  * LCD framebuffer 0xC2349A40

## 1. Feature delta (what D75 has that D74 V1.11 lacks)

Sources:
* String-table diff of T0 (labels, 0xC000026C, stride 40), T1 (options) and TS (screen titles), plus a global
  string diff.
* CAT table diff and task-table diff.
* Kenwood marketing material, which confirms dual D-STAR RX, Reflector Terminal mode and the standalone digipeater.

String tables, D74 -> D75:

| table | D74 | D75 |
|---|---|---|
| T0 | 377 entries | 398 @0xC000026C |
| T1 | 0xC0003D88, 573 entries | 0xC00040D0, 581 entries |
| TS | 0xC0009BF4, 124 entries | 0xC000A2FC, 131 entries |

The menu item table grows from 201 to **221** items (0xC014C1A8; the bound is `cmp #0xDD` at 0xC014BDA8).

| feature (D75 evidence) | what it needs | pure ARM? | back-port to D74 | conf |
|---|---|---|---|---|
| **DV Gateway: "Reflector TERM Mode" and "Hotspot" (access point).** <br>T1 0xC000A070/0xC000A098; T0 "DV Gateway" 0xC00008AC, "DV Gateway Mode"/"My Callsign"/"RPT1"/"RPT2" 0xC00021D4..; TS "TERM Mode TX Setting" 0xC000BB98; Hotspot List screens TS 0xC000AD4C..0xC000AFE0; mode tags ":DV Gateway" 0xC0002C68, ":APRS", ":KISS"; version string "TH-D75 RTM1.00" @0xC002C528; second BT SPP port "/dev/spp/sSerial1" @0xC00C9960 (D74 has only cSerial/sSerial); CAT `GW` 0xC002F369 reads setting 0x1CA0 | ARM: a host serial protocol over USB CDC or BT SPP, UR/RPT routing, menus and lists. **DSP:** raw AMBE + header frames in both directions, bypassing the vocoder. | ARM part yes. DSP part needs a vocoder bypass. | **High, 4–8 weeks.** The D74 hardware is sufficient: micro-USB CDC and BT SPP already exist, and USB-C is irrelevant to the protocol. Whether the DSP passthrough is feasible is a DSP-agent question. | M |
| **Simultaneous D-STAR RX on A and B** (Kenwood: "2 D-STAR signals, one per band") | DSP: 2× GMSK demod + 2× AMBE decode. ARM: per-band DV state. <br>New shared-RAM fields the ARM uses: 0x80000144, 0x8000052C, 0x800005F0/4, 0x80000758, 0x80000890, 0x80000D38..0x80000D6D (D74's per-band blocks at 0x80000C00/0x80001000 exist in both). | No | **Probably not feasible.** The D74 DSP budget is already ~109k/139k with our modes. The B-band IF path also needs checking. | M (ARM evidence) / L (feasibility) |
| **APRS standalone digipeater:** T0 "Digipeat" 0xC00007BC, "Digipeat(MyCall)", "UIcheck", "UIdigipeat", "UIdigi Aliases", "UIflood", "UIflood Alias", "UIfloodSubstitution", "UItrace", "UItrace Alias" (0xC0001D4C..0xC0001E8C) | AX.25 frame rewrite, dupe check, and TX scheduling in the ARM APRS/TNC task | Yes | **Medium, 1–3 weeks.** Hook the ARM APRS RX path and reuse the stock APRS TX. | M |
| Hotspot List and Country & Region select (repeater list) | Menus, a list format, MCP data | Yes | Low–medium | M |
| Voice guidance: "VoiceGuidanceSpeed", "Callsign Readout", "Phonetics(Full/Suffix)" | ARM plus the voice DB. D75 DATA_0160 is 10 MB @NOR 0x1600000 (749 prompts). D74 DATA_0100 is 2 MB @0x1000000. | ARM yes, data no | Medium. Needs NOR space and prompt data (Kenwood content). | M |
| "Info. Backlight", backlight "LCD" / "LCD+Key", "VOL Link", "Level 1..7" | UI and settings | Yes | Low (days each) | M |
| "Charging" (T0 0xC0002774) | USB-C charger hardware | No | N/A | M |
| APRS "Object/Item" (replaces "Object"), "APRS Sentence" with $GPGGA..$GPVTG selection (T1 0xC0009490), tocall APK004 -> APK005 | Yes | Yes | Low–medium | M |
| "USB Out Select" AF/IF/Detect | A rename of D74 "Detect Out Select" Off(AF)/IF/Detect. USB audio exists on both. | n/a | none | H |
| CAT `US` 0xC002F345, `GW` 0xC002F369, `SD` 0xC002F3A9 (table 53 -> 56 entries) | `GW` = gateway-mode read (setting 0x1CA0). `SD` = SD-mounted state. `US` = action with arg 5 (L). | Yes | Low | M/L |
| "Demodulation Mode" Type 1..3 (T1 0xC00086D0) | unknown | ? | ? | L |
| Service adjustments differ: D75 adds "Frequency1", "Frequency2 COARSE/FINE", "MOD Gain", "Calibration"; drops "Balance Vco/Tcxo", "DSTAR Deviation", "Frequency B/S" (0xC00AF590.. vs D74 0xC0098AF4..) | **Different RF/reference hardware.** The TX-frequency path is rewritten: D74 0xC00AC994 vs D75 0xC00C3504 -> new 0xC00E1BA0. | No | N/A (and it matters for our `trim.c`) | H (code) / M (meaning) |

**Task/IPC structure is unchanged (H):**
* Same 25 tasks in the same order with the same names, priorities and stack sizes (Sys, Slp, ..., Fs, Bt, Bts, Btt,
  Km, Sd, I2c, Spi). Only the entry and stack-base addresses moved: table D74 0xC01512BC -> D75 0xC017E674, stride 0x1C.
* The event IDs we use have the same literal counts in both images: 0x600021, 0x6000F1, 0x600261, 0xD10001, 0xF30001,
  0xF30101, 0x2102AF01, 0x2102AE01, 0xF26601. 0xC01202 has 12 in D74 and 13 in D75.
* The DSP-control state machine is index-compatible: handler table 0xC0119EE8 -> **0xC0140224**. Of the first 300
  entries, 234 match by index and 17 are near-misses (tiny stubs).
* The settings-bank API is unchanged. The constants passed to SET_RD/SET_WR are a superset (new 0x1093–0x1097; the
  maximum seen rises from 0x1AB1 to 0x1CF8).

## 2. Port inventory (our dependencies on stock V1.11 addresses)

These are live references; comment-only mentions are excluded. Extracted from `dmr/arm/Makefile`, `*.c` and
`cat_stock.h`.

**245 address references (~230 distinct entities):**
* 120 functions, 53 of them CAT handlers in `cat_stock.h`
* 30 patched code sites (`--half`/`--bl`/`--bytes`)
* 34 patched slots (`--ptr`/`--word`)
* 17 table starts
* 15 image data addresses
* 29 RAM addresses: 0xC22x/0xC235x and the settings mirror 0xC0C0xxxx

By source:

| source | references |
|---|---|
| Makefile | 96 |
| cat_stock.h | 54 |
| ui.c | 35 |
| callerid.c | 25 |
| debugcat.c | 23 |
| menu.c | 18 |
| sdlook.c | 17 |
| trim.c | 14 |
| walk.c | 10 |
| logo.c | 2 |
| version.c | 1 |

Non-address dependencies:
* Settings IDs 0x10E4/0x10EC/0x10F0/0x10F8. D75 code does not reference 0x10E4..0x10FF directly; the 0x10xx range
  grew only to 0x1097. **M/L**: free-looking, but unproven.
* Shared ARM RAM 0x80001F00..0x80001FFF (our DSP mailboxes). Not referenced by any D75 ARM literal. **M**; the DSP
  side must be checked separately.
* Event/task constants. Unchanged, **H**.

**Result: 243 of 245 resolved.** About 211 resolved fully automatically. 32 needed a structural rule:
* slot ordering
* layout-table indexing
* a thunk reached via a mapped BL site

Four automatic answers were **wrong** and were caught by the consistency rules:
* le_desc slot 0xC003E354
* ed_desc slot 0xC005EE5C
* tx_off 0xC00C5898 (off by 2)

So every automatic result still needs the slot-count / expect-value checks below.

Unresolved:
* **0xC003EB28.** The second ADR to the list-editor table has no D75 counterpart: D75 already loads it through literal
  0xC0043C6C, so the patch simply disappears.
* **0xC0C10000.** Memory-name mirror; the settings layout is unverified.

### 2.1 Representative sample (D74 -> D75)

| subsystem | item | D74 V1.11 | D75 V1.03 | how | conf |
|---|---|---|---|---|---|
| menu | item table (16 B × N) | 0xC012F138 (201) | **0xC014C1A8 (221)** | 8/11 literal votes; 6 slots pair 1:1 (0xC0043D7C, 0xC0069704, 0xC00741D4, 0xC00976D4, 0xC014BA4C, 0xC014BF9C) | H |
| menu | count bounds `cmp #0xC9`/`movs #0xC8` | 0xC012ED3C/42, 0xC012F106 | 0xC014BDA8/AE, 0xC014C176 hold `cmp #0xDD`/`#0xDC` | mapped; the expect values change | H |
| menu | table ADRs -> LDR | 0xC012F0F0/0xC012F118 | 0xC014C160/0xC014C188 (same insn) | sig | H |
| menu | System subgroup count | 0xC0150430 | 0xC017D7E8 (same insn `0003`) | sig | H |
| menu | label getter hook | 0xC0000238 | 0xC0000238 (same insn) | sig | H |
| menu | T1 option-text hook | 0xC0003D54 | 0xC000409C | sig, same insn | H |
| menu | text-editor descriptors | 0xC0060240 (+9 slots) | 0xC006A808 (9 slots 0xC0068D18..0xC006A514) | literal x18; slots pair 1:1 | H |
| menu | editor key handler / its only BL | 0xC005F5C8 / 0xC005EBA2 | 0xC0069B7C / 0xC006911A | sig + callers; BL target verified | H |
| menu | list-editor descriptors | 0xC003ED5C (130) | 0xC0043D84 (5 slots + 1 ADR at 0xC0043D18) | literal x7 | H |
| menu | item -> list-editor map | 0xC003DECC (115 pairs, max item 200) | 0xC0042CC8 (127 pairs, max item 220) | sig | H |
| settings | SET_RD / SET_WR / MEMCPY / LANG | 0xC0010824 / 0xC00108DA / 0xC00105DE / 0xC000FD58 | 0xC0011610 / 0xC00116C6 / 0xC00113CA / 0xC0010AD8 | sig + callers (+ thd75-fw docs) | H |
| UR/DV | channel record (UR call +0xF) | 0xC235C1A0 | 0xC23E3700 | 29 literal votes, unanimous | H |
| UR/DV | BAND_CLASS | 0xC235D3C8 | 0xC23E4D9C | literal 40/46 | H |
| UR/DV | MY callsign setting | id 0x2B1 (sel 0x2B0) | id 0x2B1 still used (5 literals) | literal scan | M |
| PTT | key flow control | 0xC0098586 | 0xC00AF022 | sig + callers | H |
| PTT | PTT band getter | 0xC00AAA7E | 0xC00C1274 | sig + callers | H |
| PTT | PTT_STATE / DV_SUB | 0xC235D6B4 / 0xC235D714 | 0xC23E511C / 0xC23E517C | literal 5/5, 13/16 | H |
| PTT | keypad / mic PF post | 0xC00C24C4 / 0xC00C2504 | 0xC00D2EBC / 0xC00D2EFC | sig + callers | H |
| TX | TX-on BL (trim) | 0xC00C561E -> 0xC00632C4 | 0xC00D6538 -> 0xC006DD9C | BL site verified; the thunk target body is new RF code | H (site) / M (semantics) |
| TX | back-to-RX fn / BL | 0xC00C5898 / 0xC00C582C | **0xC00D681C** / 0xC00D67AC | callers (the sig was off by 2) | H |
| DSP IPC | handler table | 0xC0119EE8 | 0xC0140224 | literal + index | H |
| DSP IPC | entry 92 (our hook) | 0xC011A058 = 0xC00C2CC9 | 0xC0140394 = 0xC00D37E1 | unique slot | H |
| DSP IPC | entries 151/152 (beep on/off) | 0xC011A144/8 | 0xC0140480/4 | unique slots | H |
| DSP IPC | DSP-msg struct / header | 0xC235CB10 / 0xC235CB34 | 0xC23E4558 / 0xC23E457C | 31 literal votes / base+off | H / M |
| IPC | MSG_ALLOC / MSG_SEND / TASK_ID / MSG_DONE | 0xC001C612 / 0xC001C4E4 / 0xC001D6A2 / 0xC001ADA0 | 0xC001EC1A / 0xC001EAEC / 0xC001FE76 / 0xC001D3A8 | sig + callers | H |
| IPC | Fs-task dispatcher BL | 0xC01644B8 | 0xC0192884 (target 0xC008D8CC) | BL verified | H |
| LCD | framebuffer | 0xC22C7818 | 0xC2349A40 | literal; equals thd75-fw | H |
| LCD | refresh / widget init / widget post | 0xC0037D4C / 0xC00304EC / 0xC0038264 | 0xC003C180 / 0xC0034320 / 0xC003C694 | sig + callers | H |
| LCD | blit16 / boot-logo BL | 0xC0079056 / 0xC006270E | 0xC0084B36 / 0xC006D19E | sig + BL verified | H |
| LCD | layout tables ACT / INA | 0xC013DB54 / 0xC013DB94 | 0xC016CCEC / 0xC016CD2C (identical shape) | literal | H |
| LCD | empty region slots we fill | 0xC013D384/3AC/564/58C, 0xC013DB98/DBB8 | 0xC016C51C/544/6FC/724, 0xC016CD30/CD50 (all 0 in D75) | table index | M |
| LCD | redraw entries (12 B) | 0xC002ED50..0xC002EDE0 | 0xC0032A30..0xC0032AC0 | order pairing | H |
| LCD | glyph tables norm / freq / small | 0xC0128E1C / 0xC012DCFC / 0xC012E1D8 | 0xC015A5A0 / 0xC015F534 / 0xC015FA10 | literal | H |
| LCD | DISP_SEL / DISP_MODE / LAYOUT_A | 0xC235E2F8 / 0xC235E2FC / 0xC235E1C0 | 0xC23E5E7E / 0xC23E5E82 / 0xC23E5D40 | literal | H |
| LCD | INACTIVE_BAND (base 0xC235DFEF + 4) | 0xC235DFF3 | 0xC23E5B47 | base + offset | M |
| beep | tone on/off handlers | 0xC00C2D20 / 0xC00C2D32 | 0xC00D3838 / 0xC00D384A | sig + slot | H |
| CAT | table / count | 0xC002A82C, 53, `cmp #0x35` | 0xC002E1E8, 56, `cmp #0x38` | **53/53 handlers verified by mnemonic** | H |
| CAT | dispatcher ADR -> LDR sites | 0xC002A720 / 0xC002A7DC | 0xC002E0DC / 0xC002E198 (same insn) | sig | H |
| CAT | reply / raw / ? / N | 0xC002C134 / 0xC002BF1E / 0xC002BF68 / 0xC002BF38 | 0xC002FBD0 / 0xC002F9BA / 0xC002FA04 / 0xC002F9D4 | sig + callers | H |
| SD/FS | open..errno (12 fns), SD power, SD state | 0xC00BA3E0.., 0xC0080954, 0xC235E005 | 0xC00D1854.., 0xC008E330, 0xC23E5B39 | sig + callers / literal | H |
| version | getter / stock copy | 0xC006A72C / 0xC0027A50 | 0xC00751C8 / 0xC002AB10 | sig; BL sites 0xC002EAA6 and 0xC00CDB70 verified | H |
| tasks | task table | 0xC01512BC | 0xC017E674 | slot of the mapped Fs entry | H |

**RAM layout:** there is no uniform shift. The 0xC235xxxx block moved to about 0xC23Exxxx, but the per-variable delta
varies:
* 0xC235C1A0 is +0x87560
* 0xC235E2F8 is +0x87B86
* 0xC2214C1A is −0x68 (ED_STATE)

Neighbouring globals were also reordered: 0xC235C140 maps above 0xC235C1A0. Exact literal hits are H (15). Field
offsets inside a struct (13) are M until each struct is checked.

## 3. Free space, linking and boot/update path

| item | D74 (ours) | D75 | conf |
|---|---|---|---|
| Code cave | Image padding 0xC0170000 (link.ld, 0x30000) + 0xC01A0000 (debugcat.ld, 0x20000); image used to 0xC016DE24 | **0xC0170000 is stock code in D75** (the task table is at 0xC017E674). Padding is **0xC019C348..0xC0280000 (~912 KB, all 0xFF)**, inside the 0x300000 boot copy. Move link.ld to e.g. 0xC01A0000 and debugcat to 0xC01E0000. thd75-fw's Azimuth already runs code at 0xC019D260 and uses 0xC01A0100..0xC01CA480 as RAM buffers on hardware. The stock 0xC01Bxxxx–0xC01Fxxxx "literals" are the same constants as in D74, not pointers. | H (padding) / M (runtime free) |
| `.bss` in the image (arm_patch zeroes it) | works | the same approach works | H |
| Header version field +0xA0 (our version.c) | "V1.11.000" | "V1.03.000" at the same offset; the version-getter hook site 0xC00751C8 has the same insn | H |
| Boot marker FINAL_ZZZ @0x200040 | "ZZzo..(-_- ) EX-4420 2013-04-01" | **"ZZzo..(-_- ) EX-5210 2022-07-20"**. Its role on the D75 boot program is unconfirmed; thd75-fw says so explicitly. | H (bytes) / L (semantics) |
| CHECKBYTES @0x200062 | 15 BC | B0 1D | H |
| Programming mode | PTT+1 at power-on (also marker mismatch, GP2[0]) | PTT+1 is documented. The marker/strap logic is not RE'd: the D75 low NOR is not in our hands (thd75-fw captured it). | H / L |
| NOR layout | FW 0x200000, IMAGE 0x600000, DSP 0xE00000, voice DATA_0100 0x1000000 (2 MB), FONT 0x1500000, settings 0x1400000 | FW/IMAGE/DSP/FONT at the same places; **voice DATA_0160 at 0x1600000 (10 MB, `$VL=0`, so the updater rewrites it every time)**; settings location not checked | H / L |
| Updater protocol | `tools/thd74flash.py`: FPROMOD at 9600, XOR key from the magic (0 -> 0x74), framed `ab ab`, 0x40 setup with checksums, 0x43 chunks of 256 with ACK each | Per thd75-fw FLASHING/FORMAT:<br>• FPROMOD in **cleartext at 576000 baud**, then `12 01`<br>• 256-byte packets, ACK each<br>• BEGIN for every segment, including the `$EL=0` overlays<br>• one END_TRANSFER per segment<br>• LE u32 completion code `#FC=0x1DB0`<br>• the optional serial cipher is a substitution table + XOR + ROL3 with key 0x75 (not the D74 XOR)<br>• the `$CA` 16-bit checksums over `$CS/$CL` are recomputed when patching<br>• USB VID:PID 2166:9023 | H (as documented; not tested by us) |
| Integrity at boot | none (the marker only) | unknown on D75 | L |

**Flasher port:** `thd74flash.py` cannot be reused as is. It needs a D75 transport profile: cleartext 576 k, the
BEGIN/END-per-segment sequencing, the completion code and D75 overlays. thd75-fw implements this, but its hardware
mode admits only 7 hash-pinned artifacts by design, so we would need our own implementation from the documented
protocol. Estimate 3–5 days plus risk. Validate with a stock-image round trip first.

## 4. Porting estimate (ARM side only)

| work | effort |
|---|---|
| Harden the resolver into `tools/` and emit per-model maps:<br>• a header of `#define`s<br>• Makefile patch lists with D75 expect values<br>• slot-count / order checks<br>• the expect-value diff report | 2–3 days |
| Review the ~30 structural items: menu ids 201..206 -> 221..226, text-editor/list-editor ids renumbered (D75 list-editor max id 126 vs 114), CAT table 56 + ours with bound 0x38+N, UI layout regions | 3–4 days |
| RAM struct field verification (13 base+offset items) | 1–2 days |
| `trim.c`: the TX frequency path goes through new RF code (0xC00C3504 -> 0xC00E1BA0), so re-derive and verify on air | 3–5 days |
| Makefile/linker parametrisation per model; new caves | 1–2 days |
| D75 flasher | 3–5 days |
| On-radio bring-up and regression (FM, D-STAR key-ups, menus, CAT debug) | 1–2 weeks |
| **Total ARM side** | **about 4–6 weeks with a D75 on the bench. The DSP side is separate and probably dominant.** |

What can be automated: about 90 % of the functions and code sites, and all exact-literal RAM, image data and table
starts. The 53 CAT handlers pair by mnemonic. Handler-table entries pair by index. Literal-pool slots pair by order
when the counts match (6/6, 9/9 and 5/5 here). Patch sites revalidate their `--half`/`--bl` expect values.

What stays manual:
* count/bound literals that change value (menu 0xC9 -> 0xDD, CAT 0x35 -> 0x38)
* ADR/LDR shape changes (0xC003EB28)
* functions whose body changed (TX_SET)
* settings-space assumptions (0x10E4..0x10FF, the 0xC0C10000 names)

## 5. Reflector Terminal Mode is MMDVM modem emulation (Kenwood IDM, added 2026-12-13)

Kenwood's TH-D75A/E "IDM" document (https://kenwood.com/i/products/info/amateur/pdf/TH-D75AE_IDM.pdf, sections 1
and 4.5) states: "The TH-D75A/E is compliant with MMDVM (Multi-Mode Digital Voice Modem) serial commands, serving as
an MMDVM modem device." Reflector Terminal Mode (band A only, RF off) presents the radio to BlueDV Connect (Android,
Bluetooth) or BlueDV for Windows (USB or Bluetooth) as an MMDVM modem: the radio's own mic/speaker play the RF
side, and the app carries the D-STAR stream to the reflector. Menu 985 "DV Gateway" picks USB or Bluetooth, menu
650 "DV Gateway Mode" picks Reflector TERM Mode or Hotspot. The version string "TH-D75 RTM1.00" (0xC002C528) is most
likely the MMDVM GET_VERSION reply (L; not traced). Hotspot mode is the same modem with RF on (M).

Consequence for the D74: the protocol is open (MMDVMHost / MMDVM firmware, already in ref/ as data), so this needs
our own implementation, not a port of Kenwood code. A D74 MMDVM-modem emulation could cover D-STAR (stock DV
generator ring / RX frames) and our modes (DMR/YSF/NXDN/M17/P25 frames from our TX/RX paths), usable from BlueDV
and from MMDVMHost (Pi-Star/WPSD) over USB CDC or BT SPP. Open: which MMDVM commands and version/capability
replies BlueDV requires (it may check for "TH-D75").
