# TH-D74A V1.11 ARM side — operating modes, TX sequencing, D-STAR/APRS UI, menus/CAT

Static analysis only (no radio access, no existing file modified). Firmware `re/v111/00_FIRMWARE_00200000.bin` @ `0xC0000000`
(Thumb). Date: 2026-11-24.

Confidence tags: **H** = read directly from decompile/data, **M** = strong inference, **L** = guess / unverified.

## How this was produced (re-usable tooling)

* `research/scratch_arm/DumpAll2.java` — headless, `-readOnly` Ghidra script (changes discarded). The stored project only had
  6,947 functions; the script first disassembles/creates functions at every Thumb BL target hit ≥2× or starting with `push`
  and at every code pointer whose target starts with `push` (`missing.txt`, from `bltargets.py`), then decompiles **all 13,019
  functions** in parallel → `all2_decomp.c` + callers index `callers2.txt`. Runtime ≈ 1 min.
* `annot.py` → `all2_annot.c` (every `DAT_xxxxxxxx` annotated with its literal value, e.g. `DAT_c00c2b70/*=0xc235cb10*/`).
* `fn.py <addr>...` prints a function (or the one containing the address); `callers.py <addr>` lists call sites;
  `findword.py <value>` finds 32-bit literals; `sm_dump.py <states> <handlers> <n>` dumps the event state machines
  (`sm_dsptask.txt` = DSP-control task); `reach.py` lists which IPC facades a handler reaches.
* `ipc_table.txt` / `facade.txt` / `ipc_builders.c`: complete ARM→DSP command and shared-RAM map. `rf_region.c`: sub-MPU (RF)
  command builders. `tx_region.c`: TX sequencer. `str_tables.txt`: all bilingual string tables.

Command to regenerate:
```sh
G=$(ls -d /opt/homebrew/Cellar/ghidra/*/libexec | head -1); S=$PWD/research/scratch_arm
$G/support/analyzeHeadless $PWD/re/ghidra_proj THD74_V111 -process -noanalysis -readOnly -scriptPath $S \
   -postScript DumpAll2.java $S/all2_decomp.c $S/callers2.txt 12 $S/missing.txt && python3 $S/annot.py
```

## Executive summary

1. **Architecture.** Three ARM tasks matter: the **radio task** (mailbox 0xe, `FUN_c00aa8f4`) owns channel/mode/TX-frequency
   state and per-mode "modules" (FM `0xc0162ee8`, DV `0xc0162f78`); the **DSP-control task** (mailbox 0xf, `FUN_c00c2930`,
   event state machine `0xc0119e94`/`0xc0119ee8`) talks to the DSP and drives the RF; the **UI task** (0x1a/0x10) draws.
   **The RF hardware (PLLs, IF ICs, PA switching) is not programmed by the ARM directly** — it sends short ASCII commands over
   **UART0 to the sub-MPU IC661** (`'E'`+10-digit Hz, `'N'`/`'B'`/`'A'` 24-bit words, `'K'`/`'G'`/`'I'` 16-bit, `'D'` PA byte …).
2. **Modes.** Four enums (CAT/storage, UI-display, radio-task R, DSP code D). In DV and DR the DSP gets **D = 2**; FM = 0,
   NFM = 1, AM/SSB/CW/WFM = 3..8. Per mode the ARM only (a) sends D to the DSP (class 4/5 cmd 0, shm `0x80000c00`/`0x80001000`)
   and (b) writes band-B IF-IC word `'K'` that selects the FM vs. 10.8 kHz AM/SSB IF path. **Pre-/de-emphasis, filters,
   deviation and DV GMSK are all DSP functions; the modulator is two-point (VCO+TCXO), i.e. DC-flat.**
3. **Feasibility.** "DSP owns the modulator and generates 4FSK while the ARM keys like D-STAR" is **feasible by repurposing DV
   mode**: the ARM-side TX sequence is identical for FM and DV, DV sends TX class 2 with no tones, and nothing on the ARM shapes
   the modulation. A DSP patch keyed on class 0 cmd 0x12 = 1 with shm `0x80000624` == 2 can replace GMSK/AMBE with 4FSK.
   A brand-new mode value is possible but touches ~30 switch sites plus UI enums — not recommended.
4. **TX hook points.** TX request event `0x00f20521` → `FUN_c00c33c8`; TX on `FUN_c00c5610` (PLL/`'E'` freq, GPIO 50, DSP
   cmd 0/0x12=1); PA on `FUN_c00c5700` (`'D'`); modulation enable `FUN_c00c5738` (DSP 2/4); release `0x00f20721` →
   `FUN_c00c341e` … `FUN_c00c5898` (`'D'`=4, DSP 0/0x12=0). Frame/EOT timing lives in the DSP.
5. **Callsign/text UI.** Received D-STAR data is posted as event `0x00ED0102` (band, kind, MY, sfx, RPT1, RPT2, UR, 20-char
   msg) to task 0x10 — posting the same event (plus `0xED0002`/`0xED0302` start/end) gives YSF/M17/NXDN callsigns full
   D-STAR treatment incl. RX history; or call `0xc00250a1(rec40)` for display only.
6. **Paging.** APRS message add = `c007c868(rec80)` + `c007ca08` (unread/envelope) + UI event `0x2102ae01` (pop-up, wakes
   backlight) + `c0043518(0x24)` (beep). Watch the global message-builder pointer `0xc235e1b4` (not task-safe).
7. **Mode indicator** is a 24×12 **bitmap** (icons 7–15, table `0xc0132d5c`, images in IMAGE_DATA @ `0xc0400000`), not text;
   "DMR/YSF/M17/NXDN" requires new images (IMAGE_DATA has ~34 KB free).
8. **Configuration path.** CAT dispatcher `c002a798` (linear search, bound `cmp r4,#53` @ `0xc002a7d6`, table via
   `adr` @ `0xc002a7dc`) can be relocated/extended to add a custom command; rarely-used menu "Meter Type" (setting `0x1064`)
   is the best repurpose candidate.

## Q1. Operating modes: representation, RF programming, DSP commands

### 1.1 Mode enums (four different ones)

| Where | Enum | Evidence | Confidence |
|---|---|---|---|
| Stored channel/VFO record (40-byte packed record; current VFO per band at `0xc235c1a0 + band*0x28`, memory channels at `0xc2354d2c + idx*0x28`) | **byte 9 bits 6..4** = CAT `MD` enum: 0 FM, 1 DV, 2 AM, 3 LSB, 4 USB, 5 CW, 6 NFM, 7 DR, 8 WFM (R-CW = CW + setting `0x1026`==1). Byte 9 bit 3 = narrow, bit 2 = fine mode, bits 1..0 = fine step | CAT `MD` read `FUN_c002bb8c` (`local_37>>4`, 5+`0x1026`→9); unpacker `FUN_c0013b74` (packed→unpacked, mode→unpacked `+0xd`); packer `FUN_c0013c36`; `FUN_c001329a` tests `>>4 == 7` (DR) | high |
| UI display-mode (per band `0xc235d3c8 + band*0x14 + 2`, setter `FUN_c002f77a`) | 0 FM, 1 NFM, 2 DR, 3 DV, 4 LSB, 5 USB, 6 CW, 7 AM, 8 WFM | `FUN_c002f728` converts CAT→UI (`switch(mode)`), `FUN_c003f868` toggles 0/1 (FM/NFM), `FUN_c008ad7e` sets 3/2 (DV/DR) | high |
| Radio(RF)-task internal mode `R` (task 0xe; per band `0xc2356730 + band*0x24 + 0xa9`, alt. bank `+0x139` when `FUN_c00c8dfa()==2`; `+0xa8`==1 forces R=10); getter `FUN_c00c8826` | R1 = FM, R3 = DV, R4 = DR are certain (R3/R4 share the DV "digital module" vtable `0xc0162f78` and map to the same DSP mode); R2 = NFM likely; R5..R10 = AM/LSB/USB/CW/…/WFM-ish (all use the band-B AM/SSB IF path) | `FUN_c00cc710`, `FUN_c00c7f64`, `FUN_c00c86f8`, `FUN_c00cc134` | R1/R3/R4 high, rest medium/low |
| **DSP mode code `D`** (sent to DSP; stored by DSP-control task at `0xc235c6a0 + band*0x18 + 8`) | `D = {R0,R1→0, R2→1, R3,R4→2, R5→3, R6→4, R7→5, R8→6, R9→7, R10→8}` → **D0 = FM, D1 = NFM, D2 = D-STAR (DV and DR), D3..D8 = AM/SSB/CW/WFM family** | `FUN_c00cc134` (and identical switch in `FUN_c00cc3a8`) | D2 = DV high; others medium |

`FUN_c00c86f8` is the **TX modulation class** sent with a TX request: `R1→0, R2→1, R3/R4→2, R8→6`, anything else → error `0xe0301d` (no TX).

### 1.2 Who applies the mode (task/message flow)

```
UI / CAT  ──msg──►  radio task (task id 0xe, loop FUN_c00aa8f4, state 0xc235d88c)
                     FUN_c00ca458 "set mode" (payload[1]→+0xa8, payload[2]→+0xa9)
                     FUN_c00cc710: selects per-band "analog module" / "digital module" vtables
                         FM module  0xc0162ee8 (R1, R9)   DV module 0xc0162f78 (R3, R4)   null module 0xc0162f30
                     FUN_c00cc134: event 0x00f266x1 (x=1 band A, x=2 band B), payload[0] = D  ──►
DSP-control task (mailbox 0xf; FUN_c00c2930, state machine tables 0xc0119e94 / handlers 0xc0119ee8,
                  dump in research/scratch_arm/sm_dsptask.txt)
   ev 0x00f26601 → handler[204] FUN_c00c3cd0 → FUN_c00c4b8c(band, D):
        0xc235c6a0[band].+8 = D
        FUN_c006326c → FUN_c00ac2d8 (RF shadow: band-A 0xc235da60+8 / band-B 0xc235bbbc+0xc = D)
        FUN_c0063200 → FUN_c00abc7c   (band A: 5×'I' IF-IC regs from table by D;  band B: 4×'B' regs, FUN_c00ac4bc tables @0xc00ac508.. by D)
        FUN_c0063218 → FUN_c00abcde   (band A: 'J' reg; band B: 'K' reg = table 0xc00ac880[class(D)][rangeIdx][p2])
        FUN_c0060dc6 → shm 0x80000c00 (band A) / 0x80001000 (band B) byte0 = D ; DSP cmd class 4/5, cmd 0x00
```
Full band (re)initialisation (`FUN_c00c5052`, called by `FUN_c00c4fd4` from several handlers) does the same plus `FUN_c0060da8` (shm +0 = D, +1 = `0xc235c6a0[band].+0x15`, class 4/5 cmd 0), tone-squelch (`FUN_c00c4bf8` → shm +4, cmd 0x10), `FUN_c00c4c2c` (shm +8, cmd 0x11), `FUN_c00c518c` (class 3 cmd 0, shm 0x80000a00..02).

### 1.3 What the ARM programs into the RF hardware

**The RF section is not programmed directly.** All PLL / IF-IC / PA control goes as ASCII commands over **UART0 to the sub-MPU IC661** (service manual: "frequency program transfer to the PLL and IF IC control"). Builders (all queue a message to task 7 = UART TX driver `FUN_c00d7ed8`, port 0, via `FUN_c00b2328(0xf, buf, len, …)` / `FUN_c00b22c0`):

| Builder | Frame | Used for (inferred) |
|---|---|---|
| `FUN_c00aae76(hz)` | `'E'` + 10 decimal digits + CR | TX/VCO frequency in Hz (called from `FUN_c00ac994`, TX setup) |
| `FUN_c00aaf68` | `'O'` + 10 digits + d + 2 digits + d + CR | frequency + parameters |
| `FUN_c00ab0c6(n)` | `'P'` + digit | sub-unit / band-C (FM-radio) state |
| `FUN_c00ab11c(hz)` | `'Q'` + 4 nibbles (hz/10000) | FM broadcast tuner frequency |
| `FUN_c00ab0a4(n)` | `` '`' `` + digit | per-band common setting (`FUN_c00ac332`) |
| `FUN_c00ab06c(c)` | single char + CR, e.g. `'T'` (`FUN_c00ac348`) | |
| `FUN_c00aad7c(c,b)` | c + 2 nibbles | `'F'` band-A reg, `'J'` band-A IF reg, `'D'` **TX/PA control byte** |
| `FUN_c00aadc8(c,w)` | c + 4 nibbles | `'G'` band-B reg, `'K'` **band-B IF-IC mode/filter reg** |
| `FUN_c00ab6cc(c,w)` | c + 4 hex | `'I'` band-A IF-IC regs (5 words, `FUN_c00ac71c`) |
| `FUN_c00aae26(c,l)` | c + 6 hex (24-bit word) | `'A'`/`'B'` band-A/B IF-IC / PLL serial words, `'N'` TX PLL word |
| `FUN_c00ab71a(c,w)` | c + 3 nibbles | `'a'` (`FUN_c00ab17c`) |

Nibble encoding is `'0'+n` (so 10..15 become `:;<=>?`) except `FUN_c00ab8f4` (real hex). Replies come back to the radio task (task 0xe) and are forwarded to the DSP-control task as event `0x00f90602` (payload[1] = step code; `6` = "ready" used by the TX sequencer).

Per-mode RF programming is therefore small:
* **Band B** `'K'` word: `0xc00ac880[ class*0x20 + rangeIdx*4 + p2*2 ]`, class = `0xc00ac8c0[D]` = `00 00 00 01 01 01 01 01 01 00 00` → **D0–D2 (FM/NFM/DV) use the FM IF path, D3–D8 use the AM/SSB/CW 10.8 kHz IF path (bit 0x0100)**. rangeIdx = `0xc235bbbc+0x10` (frequency-range index from `FUN_c006331a`), p2 = `0xc235c6a0[band].+0x11` / `+0x29`. Values for class 0: `0x0090,0x0091 / 0x0090,0x0092 / 0x0090,0x0090 / 0x0080,0x0080 / 0x00a4 / 0x00a8 / 0x00c0 / 0`.
* **Band A** `'J'`: table `0xc00ac964[0xc235da60+0xc]` (`1b 1d 11`), `'I'`×5 tables `0xc00ac424..0xc00ac474` indexed by D (`FUN_c00ac3f8`).
* **IF filter width / "FM Narrow" / wide-narrow**: there is no separate IF-filter switch per mode on the ARM side beyond the above register words; NFM is a different **DSP** mode (D1). The menu filter widths (`SH` CAT, "RX Filter" menu) are DSP "IF-DSP" filters (shm blocks below). *Confidence medium.*
* **Pre-/de-emphasis, deviation, TX audio filtering**: done in the **DSP** (service manual 2.1.7.2: mic → codec → DSP pre-emphasis / tone / DTMF / packet → codec → IC720 → two-point modulation: VCO (`VCO_MOD` via DAC IC671) **and** TCXO (`TCXO_VCON`)). The two-point modulator (factory-balanced "Balance TCXO"/"Balance VCO" adjustments) is what makes D-STAR GMSK possible — it is effectively flat down to very low frequencies. The ARM only passes calibration/level blocks: shm `0x80000400` (16 B from setting `0x4e218`, `FUN_c00a73cc`, at boot), `0x80000420` (8 B, `FUN_c00a70b8`, class 1 cmd 4), `0x80000468` (16 B from settings `0x1072/0x1074/0x1075/0x1066` via tables `0xc0163c70..88`, class 1 cmd 7).

### 1.4 ARM→DSP command interface (complete list)

Mechanism: `FUN_c00a6b38(&payload, class, cmd, len)` builds a 4-byte header `[len:8][seq:8][cmd:8][..:4|class:4]` in the static buffer `0xc235d988+4` and returns payload ptr (`+8`); `FUN_c00a6b94()` sends it (mailbox `0x80000000`, 20-byte ring of 20 slots if busy; `FUN_c00a6bfc` sets bit 7 + CHIPSIG). Bulk parameters are written beforehand with **`FUN_c00a6ad2(shm_addr, len, src)` (= memcpy into shared RAM)**; `FUN_c00a6aac` reads back. Both are wrapped by thin "facade" functions `0xc0060c40–0xc00613fc` which are what the tasks call. Full table: `research/scratch_arm/ipc_table.txt` + `facade.txt`.

| class/cmd | shm block written first | facade (caller) | meaning (inferred) |
|---|---|---|---|
| 0/0x10 | `0x8000012c` (4) | `FUN_c00610bc` (`c0093c36…`) | system |
| 0/0x11 | `0x80000135/6/7/8/9/3a` (1 each) | `FUN_c00610e8/f4/1100/110c` | per-band audio/system switches |
| **0/0x12** [1 B: 0/1] | `0x80000624` (1) = TX class, `0x80000628` (3), `0x8000062c` (1) (tone type/idx) | `FUN_c0060c7a(struct,1)` / `FUN_c0060d9e` (=0) | **TX on (1) / RX (0) + TX tone** (called from TX sequencer and tone update) |
| 1/1 [2 B] | – | `FUN_c0060ce8` (`c0091d70`) | |
| 1/4 | `0x80000420` (8) | `FUN_c0061004…109c` | audio/TX parameters |
| 1/5 | `0x80000428` (4) | `FUN_c0061118` | |
| 1/6 | `0x8000045c` (12) | `FUN_c0061136/115c` | |
| 1/7 | `0x80000468` (16) | `FUN_c0060f1e…0fe8` | audio levels (from menu settings) |
| 1/8 | `0x80000478..7b` | `FUN_c0060cd0/cdc` | |
| 1/9 | `0x8000047c` (4) | `FUN_c0061180/11b8` | |
| 1/0x10 [1] | `0x80000480` (0x84) | `FUN_c00611f8/1206` | |
| 1/0x11 [1] | `0x80000504` (0x28) | `FUN_c0060efc` (`c00e7b14`) | |
| 1/0x12 [1] | `0x80000550` (0x50) | `FUN_c0061210/121e` | |
| 1/0x14, 1/0x15 [1] | – | `FUN_c0061228..` / `FUN_c006124e..` | |
| 1/0x16 | `0x80000548` (4) | `FUN_c006127e/129c` | |
| 2/0 | `0x80000600` (32) | `FUN_c00612d2/1300/1328` | TX audio/modulation config |
| 2/1..6, 2/0x10 (`0x80000631` 7 B), 2/0x11 [4], 2/0x20, 2/0x22 | | `FUN_c0060f0e, c0060d00..d18, c0060e8c, c0060eb2, c0061384, c006138c` | TX-side functions (DTMF/tone/…); **2/4 [1] sent as the last step of TX ramp-up** (`FUN_c00c5738`) |
| (no cmd) | **`0x80000644` (41) = D-STAR TX header**, `0x8000066d` (20) = TX message, `0x80000681..` GPS/slow data, `0x80000638` (12) | `FUN_c0061364` (`FUN_c00ecfe8` builds header flags + RPT2/RPT1/UR + MY(8)+sfx(4) from settings `0x2b0..0x2f5`), `FUN_c006136c` (`FUN_c00ed26c`), `FUN_c0061374` | D-STAR TX data consumed by the DSP |
| 3/0 | `0x80000a00..a08` (1 each) | `FUN_c0060d20..d7c` | per-band audio routing/volume |
| 3/1, 3/0x10, 3/0x20 | `0x80000a20`, `0x80000a28` | | |
| **4|5 / 0** | `+0` = D (mode), `+1` = sub-param | `FUN_c0060dc6`, `FUN_c0060da8` | **per-band RX mode** (4 = band A, 5 = band B) |
| 4|5 / 0x10 | `+4` (4) | `FUN_c0060dd6` | tone squelch decode (type/idx) |
| 4|5 / 0x11 | `+8` (4) | `FUN_c0060dea` | |
| 4|5 / 1, 0x12, 0x20 | `+0x34`, – | `FUN_c0060e72, c0060dfe, c0060e06` | |
| (DSP→ARM data) | `+0x10` (41 B RX D-STAR header), `+0x39` (20 B slow-data message), `+0x4d` (0xd0), `+0x11d`, `+0x120` (12), `+0x12c` | read by `FUN_c0060e0e..e36` from `FUN_c00eee4c` | D-STAR RX data (see Q3) |

Per-band shm blocks: band A = `0x80000c00..0x80000d37`, band B = `0x80001000..0x80001137`.

### 1.5 Feasibility of a "4FSK digital mode" (answer to the key question)

* In **DV/DR mode** the ARM sets DSP mode **D = 2** for the band, the radio task installs the **DV module** (`0xc0162f78`), and a PTT produces a TX request with **TX class 2 and no tone** (`FUN_c00ede54`). The DSP then owns the modulator output; the ARM does nothing mode-specific to the RF side except the band-B `'K'` word (FM IF path, same as FM) and the PA/PLL sequence, which is identical for FM and DV.
* The modulation path is **two-point (VCO + TCXO), DC-flat** in hardware, and pre-emphasis is a DSP function, so **"DSP owns the modulator, generates 4FSK, ARM keys like D-STAR" is feasible by repurposing DV mode**: a DSP patch replaces the GMSK/AMBE TX generator for D2 with a 4FSK generator (deviation scaled to ±(600/1800) Hz C4FM or ±(1050/3150) Hz M17/YSF wide), and the ARM needs no changes to key the transmitter. Caveats: (1) DV TX level calibration (shm `0x80000400` block) is tuned for GMSK ±1.2 kHz-ish; the DSP patch must apply its own scale; (2) the stock DSP D-STAR TX will want to send header/AMBE — the patch must suppress it; (3) D-STAR TX "end" handling (EOT) is in the DSP — our generator must finish its own EOT before the ARM drops PA (see 2.3 timers, ~tens of ms).
* A **brand-new mode** (new R/D code) is possible but much more invasive: R values are switch-tabled in ~30 radio-task functions (callers of `FUN_c00c8826`), D is mapped in `FUN_c00cc134`/`FUN_c00cc3a8`, `FUN_c00c86f8` refuses TX for unknown R, the IF-path table `0xc00ac8c0` only has 11 entries, and the UI enums (CAT, display) would all need extending. **Recommendation: keep R3 (DV) and signal "digital sub-mode = YSF/M17/NXDN/DMR" to the DSP through a free shm byte** (e.g. reuse unused bytes in the DV TX header block `0x80000644`, or a private block in free shared RAM) plus a custom class-0 command (like our cmd 0x5A in the other direction).

Best hook points for mode/sub-mode signalling:
* `FUN_c00c4b8c` (DSP-ctrl "set D for band") — wrap to also send our sub-mode; or patch facade `FUN_c0060dc6`.
* `FUN_c00cc134` (radio task, R→D mapping) — central place if a new D value is wanted.
* Handler table entry for event `0x00f26601` (handler index 204 → `0xc00c3cd1`) in `0xc0119ee8` (state 6; also index 205 for 0x00f26701).

## Q2. TX sequencing

### 2.1 Tasks and events

* **Radio task** (mailbox 0xe, `FUN_c00aa8f4`): owns per-band channel state (`0xc2356730 + band*0x24`: `+0xa0` RX Hz, **`+0xa4` TX Hz (offset already applied)**, `+0xa8/+0xa9` mode); mode modules: FM `0xc0162ee8` (tone struct `0xc235c140 + band*0x14`), DV `0xc0162f78` (D-STAR struct `0xc2358220 + band*0x44`: `+4` UR, `+0xc` RPT1, `+0x14` RPT2, `+0x24` TX message …).
* **PTT start**: FM module `FUN_c00ec290` / DV module `FUN_c00ed874` → if not inhibited (`0xc235d6b4[band*8+4] != 1`) send **event `0x00f20521`** (to mailbox 0xf, band flag 0x20) built by `FUN_c00ec684` (FM: tone type/idx from `0xc235c140`) or **`FUN_c00ede54` (DV: tones 0)**: payload `+0` TX Hz (`FUN_c00c8a28` = `+0xa4`), `+5` TX class (`FUN_c00c86f8`), `+6` = `0xc235d6b4[band*8+3]`, `+8..+0xc` tone. Also `FUN_c00e9fec(1)` and `FUN_c00c7ae6(2)` (event 0x300401 to task 3 = UI notification "TX").
* **PTT release**: `FUN_c00ec57a` (FM) / `FUN_c00ed91e` (DV) → `FUN_c00c7c28` → **event `0x00f20721`**.
* **DSP-control task** (mailbox 0xf): state 2 (RX) + `0x00f20501` → handler 17 `FUN_c00c33c8` → state 7 (TX). TX sub-state byte **`0xc235d940 + 0x15`**; TX parameter struct `0xc235d940` (`+0` TX Hz, `+5` TX class, `+6` band/power, `+8..+0xb` tone); global RX/TX flag `0xc235d574 + 0xc` (1 = RX, 2 = TX).

### 2.2 Key-up sequence (FM and DV identical on the ARM side)

| Step | Function | Action |
|---|---|---|
| request | `FUN_c00c33c8` (ev 0xf20501) | stops timers, `FUN_c00417d2(0x4e)`, `FUN_c009216c(0..2)`, → `FUN_c00c55de` |
| prepare | `FUN_c00c55de` | `FUN_c00ab664(1,1)` (sub-MPU link), `FUN_c00632a8(txHz, class)` → `FUN_c00ab974(…,1,…)` band-B `'G'` + `FUN_c00abde4(1)` `'K'`; sub-state = 6; `FUN_c006328c(1)` (TX PLL word select `0x11ffff00`); timer (`FUN_c00c58be(1,3)`) |
| sub-MPU ack (ev `0x00f90602`, payload[1]==6) | `FUN_c00c398c`/`FUN_c00c39c8` → `FUN_c00c56c8` dispatch on sub-state | |
| state 6 → 7 | **`FUN_c00c5610`** | `'G'|=1`; **`FUN_c00ac994(txHz,band)`: `'N'` (24-bit TX PLL word), `'E'`+10-digit TX Hz, `'G'` word**; `FUN_c00abe20`: 4× `'B'` words; start timer `0x4b` (10); **GPIO logical 50 (GP7[13]) = 1**; `FUN_c008f83e` (cancel beeps/sounds via `FUN_c009007c`); **DSP class 0 cmd 0x12 = 1 with shm `0x80000624` = TX class** (`FUN_c0060c7a`); `0xc235d574+0xc = 2` |
| timer 0x4b expiry (ev `0x00540202`) | `FUN_c00c316e` → `FUN_c00c5680` | state 8 |
| state 8 → 9 | `FUN_c00c5700` → `FUN_c00ac9f0` | **`'D'` = PA/power byte from table `0xc00acb38[power*8+range]`** (PA on) |
| 9 → 10 | `FUN_c00c5716` | APC loop start (`FUN_c0092ed8/c009348e/c0092f54/c0092ec8`, struct `0xc235dff4`, `0xc235d854`) |
| 10 | `FUN_c00c5738` | **DSP class 2 cmd 4 = 1** (modulation/TX audio enable) — TX is now live |

### 2.3 Key-down

ev `0x00f20701` → `FUN_c00c341e` → `FUN_c00c57e0` (stop timers 0x4c/0x58, APC stop `FUN_c0092f0a/c00934c4/c0092fa8`) → state 0xc → 0xd → `FUN_c00c585a` (`'D' |= 4`, APC reset) state 0xe → `FUN_c00c5898`: **`'D' = 4` (TX off, `FUN_c00aca24`)**, `0xc235d574+0xc = 1`, **DSP class 0 cmd 0x12 = 0**. Steps are paced by `FUN_c00c58be(1,n)` timers (n = 4, 6, 4 units). D-STAR frame timing/EOT is **not** on the ARM: the ARM only waits these fixed delays, so a custom DSP generator gets the same window.

### 2.4 TX inhibit / limits
* `0xc235d6b4 + band*8 + 4` (`FUN_c00e9f52`) == 1 blocks the TX request in both modules.
* `FUN_c00c86f8` raises error `0xe0301d` (no TX) for modes other than FM/NFM/DV/DR(/R8).
* Band-edge / TX-inhibit menu checks happen in the radio task before the module call (not traced further).

### 2.5 Hook points for a custom digital TX
1. **Least invasive**: run in DV mode; detect "custom TX" in the **DSP** (class 0 cmd 0x12 = 1 with `0x80000624` == 2) and generate 4FSK there. ARM unchanged except for sub-mode signalling.
2. ARM-side start/stop notification: wrap `FUN_c00c5610` (TX on) and `FUN_c00c5898` (back to RX) — both are only called from the DSP-control task (call sites `0xc00c56e2`, `0xc00c582c`) → patch the BL or the handler table entries (state-machine table `0xc0119ee8`: handler 17 = `0xc00c33c9` TX request, handlers 43/95 = TX release `0xc00c341f/0xc00c3443`).
3. For data bursts initiated by the ARM (e.g. a beacon), post event `0x00f20521` with a DV-style payload exactly like `FUN_c00ede54`, then `0x00f20721`.
4. Do not touch: the `'D'` PA byte, `'N'/'E'` PLL commands, GPIO 50, APC loop — reuse the stock sequence.

Sources: full decompile `research/scratch_arm/all2_annot.c` (13,019 functions; DAT_ literals annotated),
`fn.py <addr>`, `callers2.txt`. Confidence: **H** = read directly in decompile/data, **M** = strong inference,
**L** = guess.

## Message / task plumbing (needed for every hook below)

All of these subsystems talk by OS messages; payload pointer = msg + 12.

| Function | Signature (inferred) | Notes |
|---|---|---|
| `0xc001c612(src_pool, size, &msg)` | allocate message (size = 12 + len) | H |
| `0xc001c4e4(dest_task, msg)` | send/post | H |
| `0xc00c7a92(&payload, event, dest_task, len)` | alloc wrapper, src id 0x0e (D-STAR protocol code) | H |
| `0xc00c7b16(payload, dest_task)` | send wrapper | H |
| `0xc0093afe / 0xc0093b32` | same pair used by the DSP-message task (src id 0x0f); `b32` also logs via `0xc0093b64` | H |
| `0xc0030404(evt>>20, evt, len)`, `0xc0030474(&payload,0)`, `0xc0030480(dest)` | UI-side alloc/get-payload/send | H |

Header: `+0 u16 src, +2 u16 dest, +4 u32 event, +10 u16 len`, payload at +12 (H).
Event IDs look like `0x00TTCCxy` (TT = subsystem, CC = command, x = band 1/2 for A/B, y = kind). Event→handler routing
tables are `{u32 event, u32 flags(1..3), u32 entry}` triplets (e.g. 0xc0129e18..0xc012a6f4); `entry` points to
`{u32 cond(0), u32 handler|1}` pairs in 0xc01600d4.. (H). Thumb thunks at 0xc0044104.. just BL into the real handlers.

## Q3 — D-STAR header / slow-data / callsign display / RX history

### Data flow (H)

```
DSP/shared RAM ──► D-STAR protocol code 0xc00ee000-0xc00f0400 (task with src id 0x0e)
   header read  0xc0060e0e(band, hdr41)   slow-data msg 0xc0060e16(band, msg20)
   data/GPS     0xc0060e1e / 0xc0060e26
   └─► event 0x00ED0102 (len 0x3E) to task 0x10  (sites 0xc00ef2d4/0xc00ef630 literals; code ≈0xc00ef0e0-0xc00ef6d0)
         payload: [0]=band(1=A,2=B, from 0xc00aaa7e) [1]=subtype
                  [2..9]=MY call  [10..13]=MY suffix  [0x0e..0x15]=RPT1  [0x16..0x1d]=RPT2
                  [0x1e..0x25]=UR   [0x26..0x39]=20-char slow-data message
                  [0x3a]=? [0x3b]=0 if hdr flag1 bit3 else 0x5F  [0x3c]=0 if bit5 else 0x5F  [0x3d]=flag1&7
         subtype: 1 = header (from raw 41-byte header: MY=hdr+0x1b, sfx=+0x23, RPT1=+0x0b, RPT2=+0x03, UR=+0x13)
                  2 = slow-data text message (only [0x26..] valid)
                  4 = (DR/ID) misc, 8 = header after repeater/gateway lookup (DR mode), 4 w/o data = "lost"
       other events to task 0x10: 0xED0002 (RX start/sync?), 0xED0302 (RX end), 0xED0402, 0xED0202 (GPS/data
       0xD4 bytes), 0xED0502, 0xED0702, 0xED0D02, 0xE30002, 0xE00902
```

Task 0x10 handlers (event → thunk → handler), table 0xc0129ed8.. (H):

| event | handler | role |
|---|---|---|
| 0x00ED0002 | 0xc00173e8 | RX start |
| **0x00ED0102** | **0xc0017422** | header / message received |
| 0x00ED0D02 | 0xc0017504 | |
| **0x00ED0302** | **0xc0017524** | RX end → RX history + log |
| 0x00ED0402 | 0xc001756e | |
| 0x00ED0202 | 0xc001759c | DPRS/GPS data |
| 0x00ED0502 | 0xc0017648 | |
| 0x00ED0702 | 0xc0017738 | |

`0xc0017422` (H, excerpt):
```c
iVar7 = *param_1;            // msg; band at +0xc, subtype +0xd, payload as above shifted by 12
if (sub == 2)  FUN_c001870e(iVar7+0x32);           // msg text -> 0xc235d9e8 (20 B), flag @+0x14
if (sub == 4) { st[0x14] = iVar7[0x46]; st[0x19]=1; }
if (sub == 1 || sub == 8) {
   FUN_c00186c0(iVar7+0xe, +0x16, +0x1a, +0x22, +0x2a);   // MY, sfx, RPT1, RPT2, UR -> state
   st[0x1a]=1; FUN_c0018724(flags...); FUN_c001a01e(band,0);
}
... if (show) FUN_c0019192(band, 1);                // build+post the "last heard" record
```

D-STAR RX state block **0xc235bc94** (H): `+0x44 MY[8], +0x4c sfx[4], +0x50 RPT1[8], +0x58 RPT2[8], +0x60 UR[8]`,
flags `+0x10..+0x1b`; TX side at `+0x00..+0x3c`. Received slow-data message: **0xc235d9e8** (20 chars + valid flag
at +0x14). Writer: `0xc00186c0` (memcpy into those fields, then `0xc00400c2(MY)` — callsign-list lookup).

### Display of a received call (H)

`0xc0019192(band, 1)` builds a 0x40-byte "callsign record" and calls **`0xc00250a0(rec)`**, which sends event
**0x21028001** (len 0x40) to the UI task (0x1a). UI table entry 0xc014f8f8 → **`0xc0026c42`** → `0xc004fb5c(rec)`:

* copies rec to **0xc235cad0**, state byte **0xc235d510** (0 none / 1 scroll-line / 2 / 3 interrupt pop-ups),
* chooses state from rec[1] and the screen/setting (`0xc00503e8`, `0xc000ef88/ef46`), then calls the state's
  show function from table **0xc004fc68** (12-byte entries {show, hide, update}):
  * 1: `0xc004fd48 / 0xc004fd98 / 0xc004fdb0` — **scrolling text on the band line**: builds `" RPT?" / " UR?" +
    MY/SFX` (via `0xc00506e8`) and posts it with **`0xc0038448(w,1)`** (display event 0x006001C1 = scroll text);
  * 2: `0xc004fe88 / 0xc004ff08 / 0xc004ff34` — full-screen "interrupt" pop-up (8 text lines, `0xc0038930`);
  * 3: `0xc005009e / 0xc00500fe / 0xc0050124` — compact pop-up variant.
* hold time from setting via `0xc000f010` (3/5/10/20/30/60 s) using timer 0x9E (`0xc004fcc4`; `0xc004fd1c` cancels).
* every show calls `FUN_c003975c(0)` (backlight wake) when lamp is off.
* Setting "RX callsign display" is read with `0xc0010824(0x1a0d, 1, &v)` (`0xc0024244`, values 0..3) (M).

Callsign record layout (0x40 B, what `0xc00250a0` expects) (H from `0xc0019192` stack layout):

| off | len | content |
|---|---|---|
| 0 | 1 | 0 = RX record (1 = clear/none, 2 = hide) |
| 1 | 1 | 0x5F normally, 0 if "called to me" (UR == my call) → selects interrupt pop-up |
| 2 | 1 | 0 if header flag "emergency/…" (`st+0x10`) else 0x5F |
| 3 | 1 | `0xc001a0f4()` (route/“is repeater”) |
| 4 | 8 | MY callsign |
| 0x0c | 4 | MY suffix |
| 0x10 | 8 | RPT1 |
| 0x18 | 8 | RPT2 |
| 0x20 | 8 | UR |
| 0x28 | 20 | message text |
| 0x3c | 1 | `0xc001a1b8()` route kind |
| 0x3d | 1 | 1 → prefix "RPT?", 2 → "UR?", else none |
| 0x3e | 1 | 0/0x5F (DR "ID" flag) |

### RX history / log (H)

* `0xc0017524` (RX end) → `0xc0018b38()` → **RX history in the settings store**: 100 entries × 0x80 B at
  virtual address `0x20000 + idx*0x80`, accessed with `0xc0010824(addr,len,buf)` (read) / `0xc00108da(addr,len,buf)`
  (write); entry: `[0]=0x7F valid, [4..7] freq/channel word (0xc0011bc4), [8] MY, [0x10] sfx, [0x14] UR, [0x1c] RPT1,
  [0x24] RPT2, [0x2c] 6-byte date/time (0xc001a89e), [0x32] 20-char msg, [0x46..] flags`; index chosen by
  `0xc0019e3c`; then `0xc00250fc(new, idx)` notifies the UI. Duplicate callsigns update in place.
* `0xc0018ed4` → `0xc00400dc` (adds DPRS GPS fields) → `0xc0045172(vfo, 1, rec)` + `0xc0045288(...)` = **TX/RX log
  to SD card** (CSV header string 0xc0045628 "TX/RX,Date,Frequency,Mode,My Latitude,…,Caller,Memo,Called,RPT1,RPT2,
  Message,…"). TX equivalent `0xc0018db0`.
* "CQCQCQ": 0xc001a1b0 (compare in `0xc0019b1c`, D-STAR module), 0xc0028378, 0xc0068a14.

### Hook points for YSF / M17 / NXDN callsign + text (recommendations)

1. **Simplest, display-only (M-H):** from our DSP-message wrapper (dmr/arm/callerid.c, task 0x0f context) build a
   0x40-byte record (rec[0]=0, rec[1]=0x5F, rec[2]=0x5F, MY = source callsign padded with spaces to 8, sfx = "YSF "/
   "M17 "/"NXDN" or 4 spaces, UR="CQCQCQ  " or dest, msg = 20 chars of YSF DT / M17 meta text, rec[0x3d]=0) and call
   **`0xc00250a0(rec)`** (Thumb `0xc00250a1`). It copies the record into its own message, so a stack buffer is fine.
   This reuses the stock scrolling-callsign line / interrupt pop-up, hold timer and backlight wake, and works in any
   mode **provided `0xc004fb5c`'s screen checks pass** (`0xc0031610()==0` = normal frequency screen). Unknown: whether
   the band-line scroll widget region exists for the non-DV band in all layouts (same issue as caller-ID v1-v3 —
   check `0xc00789c8` for the scroll widget type).
2. **Full D-STAR treatment (adds RX history + SD log):** post event **0x00ED0102** (len 0x3E, subtype 1, layout
   above) to task **0x10**, then **0x00ED0302** (len 4, payload[0]=band) at end of transmission. Caveats (M): the
   task-0x10 handlers consult the band's mode (`0xc0011f18(vfo)` = channel byte +9 >>4, 1 = DV, 7 = DR) and DR
   routing; in FM mode the record is still built (`0xc0019192(band,1)` builds unconditionally when flag=1, posts
   only if `0xc0019bde(MY)` accepts the callsign — keep it D-STAR-callsign-like: A-Z0-9, space padded). RX history
   write is unconditional in `0xc0018b38` when `0xc0019bde` passes. Also sends to SD log if logging is on. Test on HW.
3. Slow-data-style text only: subtype 2 of 0xED0102 (20 chars at payload+0x26) or write 20 chars to 0xc235d9e8 and
   set +0x14 = 1 before posting (1).

## Q6 — mode indicator, DV squelch/audio

### Mode storage and display mapping (H)

* Channel/VFO records: **0xc235c1a0 + vfo*0x28**, mode = byte +9 >> 4 (`0xc0011f18`; `0xc00115ac(vfo,buf)` copies
  the record). Enum = CAT `MD`: 0 FM, 1 DV, 2 AM, 3 LSB, 4 USB, 5 CW, 6 NFM, 7 DR, 8 WFM, 9 R-CW (M for 9).
* Display-side mode code: **0xc235d3c8 + band*0x14 + 2** (`0xc002f788` get / `0xc002f77a` set), computed in
  `0xc002f728`: FM→0, NFM→1, DR→2, DV→3, LSB→4, USB→5, CW→6, AM→7, WFM→8 (FM/NFM toggled also by `0xc003f868`).
  `0xc002f788(band) == 2 || == 3` is the firmware-wide "digital (DR/DV) band" test (e.g. `0xc004fb5c`, `0xc0054526`).
* Mode **icon** (not text!): `0xc0054158(band)` → `FUN_c0037f18(side, icon, variant)` (display event 0x00600051,
  handler `0xc0072ca0`): icon 7 = FM (variant 2 when DV + "FM auto-detect on DV" detected FM: byte 2 of 0xc235db38 == 2),
  8 NFM, 9 DR, 10 DV, 0xb LSB, 0xc USB, 0xd CW, 0xe AM, 0xf WFM. Icon geometry per layout at 0xc01316c8
  (8 B/icon: x16,y16,w,h — mode icons are 24×12 at (0x34,0x14) on side A), icon→image-id table **0xc0132d5c** (u16 ×
  0x37; ids 7..15 = images 7..15). Draw: `0xc00764c4` → `0xc0078498` → `0xc00778bc(image_id,…)` → image blob
  **0xc0400000** (= IMAGE_DATA segment, flash 0x600000, 384 KB), offset table at segment+0x2c (`[id+1]`).
* Image format in IMAGE_DATA (H, decoded): `u8 palette/kind (0xA9), u32be len, "IDAT", zlib(PNG-filtered 8-bit
  indexed rows)`, 24×12 for mode icons. Decoded ids 7..15 render "FM","NFM","DR","DV","LSB","USB","CW","AM","WFM".
* The " FM\0 DV\0 AM\0LSB\0USB\0 CW\0NFM\0 DR\0WFM\0" table at 0xc0147058 has **no code reference** (only a
  stray unaligned match inside data at 0xc016db2a); it sits after a screen-object struct at 0xc0147040 used by a
  factory/test screen (`0xc00989c0`, `0xc009ab08`). It is **not** the main-screen mode indicator (H that it isn't
  referenced; L what used it).

**Showing DMR/YSF/M17/NXDN:** needs new 24×12 bitmaps. Options:
(a) append 4 images to IMAGE_DATA (segment has ~34 KB free: header says 0x57800 used of 0x60000; image ids < 0x350)
and, from an ARM hook, temporarily rewrite the icon→image u16 at `0xc0132d5c + 2*7` (FM icon) to the new image id
while a digital call is active, then re-post `FUN_c0037f18(side, 7, 1)` and restore afterwards (M: assumes the
firmware image region is writable RAM at runtime — it is SDRAM, MMU attrs unverified); or
(b) hook `0xc0054158` (called by band-section redraw `0xc005400a`) to substitute an icon id for which we swapped the
image (e.g. reuse WFM slot 0xf's image entry). Also must set `*(0xc235e1a0) |= 2/0x100` (`0xc00259bc(3/4)`) to force
the band section redraw. Re-encoding images = zlib + PNG filter 0 with the same palette indices (easy).

### DV squelch / mute / audio routing (partial, M/L)

* DSP→ARM class 4/5 (band A/B) events are forwarded by the DSP-message task to task 0x0e as `0x00F6ccxy`
  (handlers 0xc0093730..0xc0093a20): cmd 0xA0→0xF602 (two variants, payload byte), 0xA1→0xF604, 0xA2→0xF605,
  0xA3/0xA4→0xF603 (payload: [0] = (cmd != 0xA3), [1] = value — likely busy/squelch open/close), 0xAB→0xF606,
  0xAC→0xF611, 0xAA→0xF60F, 0xAD (0xc00939ee), 0xAF→0xF610, 0xA7 (0xc00938e4: stores u16 per band at 0xc235de9c,
  S-meter-like, calls `0xc0063398/0xc00633a0`) (H for the mapping, L for meanings). 0xF60302 is routed to tasks 0x0e
  and 0x10 (tables 0xc014c9e4 / 0xc0153534).
* "FM Auto Det. on DV": state in 0xc235db38 (8 bytes, `0xc002fbc8` copy); byte 2 == 2 ⇒ FM detected while in DV ⇒
  FM icon variant 2 — the stock DV RX path already supports switching to analog audio when no DV sync is found;
  our DMR-in-FM approach does not need ARM changes for audio (DSP-side volume path already works).
* Not traced (remaining unknowns): which ARM function mutes the AF amp on DV squelch close / digital squelch
  (code/callsign squelch), and the ARM→DSP command that selects GMSK/AMBE vs FM demod per band. Start points:
  handlers of 0x00F603xy in task 0x0e, and `0xc00417d2(n)`/`0xc0041766` (timer start/stop, used with ids 0x4c, 0x4d,
  0x4f, 0x9e, 0xa0).

Static analysis only. Sources: full-program decompile `research/scratch_arm/all2_annot.c`
(13,019 functions, literal-pool values annotated), raw image `re/v111/00_FIRMWARE_00200000.bin` @ 0xC0000000.
Confidence: **H** = read from code + data, **M** = inferred from code, unverified on hardware, **L** = guess.

---------------------------------------------------------------------------------------------------

## Q4 — APRS message list, the new-message pop-up, beep, backlight → POCSAG injection

### 4.1 APRS RX path (H)

```
TNC/KISS task  ──(event msg, handler table 0xc01600c8.., entry 0xc01601b4 = c004416d)──►
  c004416c → c003a1f0(msg**, ctx)          copies the TNC2 text packet "SRC>DST,PATH:info\r" to
                                             buffer 0xc2335f60 (max 0x1003 B), sets parse ptrs
                                             (+0x1028 = info-field ptr), then
  c007e9c8(buf, ctx)                        header parse (from-call → 0xc235d060), then
  c007f12c(buf, ctx)                        info-field type switch: '!','=','@','/',';',')','$','T','_','`',''' ,'>','?'
     case ':'  (message):  c0027b88(0xc235b70c, template 0xc007f284, 0x80)   // fresh 0x80-byte record
                           memcpy(rec+1, from_call(0xc235d060), 9)
                           c007cfa4(buf, rec, ctx)  → "BLN" bulletin  c007d548
                                                    → "NWS-"          c007d624
                                                    → else            c007d6ac (normal message)
                           returns 3
  back in c007e9c8 for result 3:  c007f438(...) ; c007f7f4(rec) (timestamp → rec+0x13..0x17)
                                  c007d11c(rec, msgclass, ctx) = c007da20(rec,cls) ; c007da74(rec,ctx)
```

`c007d6ac` (normal message): `c004c998` = my callsign, `c007d8a8(mycall, addressee)` → 0 not for us,
1 = to me, 3 = group/bulletin-group code match. Sets `rec[0]=0x19` (received-message record),
`rec[0x12]='M'` ('G' for group), handles "ack"/"rej" (`c007d7a4`/`c007d7e4`), copies msg-id
(after '{', ≤5 chars → rec+10) and text (≤0x43 = 67 chars → rec+0x21) via `c007d828`.
Return = message class (10 = to me with msg-id → auto-ACK, 4 = to me w/o id, 5 = group, 9 = not for us, …).

### 4.2 Store + notify (H)

`c007da20(rec, cls)` — stores (`*(0xc235e094+4)=cls`):
* `c007c904(rec)` duplicate check over the list (from, msg-id, kind, text) → 1 = duplicate
* `c007c868(rec)` **add to message list** (returns 0 ok / 0x7f full-and-locked)
* `c007ca08(c007ca02()+1)` new/unread-message counter **0xc235a811** + `c007ce08` → `c002548c(3, flag)`
  (UI event **0x2102af01** = status-icon update, the envelope icon).

`c007da74(rec, ctx)` — notification, by class:
```c
case 1,2,3,5:  if dup  { c007de26(rec,7); c0043518(0x2b); }
               else if (*(0xc235e094+6)) { c007de26(rec,9); c0043518(0x2b); c007dba4(0x52,..) /*REJ*/ }
               else { if (c004c520()==2 /*Display Area = One Line*/) c007de26(rec,6); else c007dddc(rec,6);
                      if (c0023414()==0) c0043518(0x24); }          // <- normal "new message" path
case 4,10:     ... c007dddc(rec,6); c007dd70(rec+1) /*reply/beep 0x20|0x26*/; if (cls==10) c007dba4(0x41,..) /*send ACK*/
case 6: c007de26(rec,0xb)+beep 0x2b;  7: c007dddc(rec,10)+beep 0x21;  8: c007dddc(rec,9)+0x21;  9: c007de26(rec,8)+0x2b
```

**Message list storage (H):** settings-memory (RAM mirror base **0xC0C00000**, accessor
`c0010824(addr,len,dst)` read / `c00108da(addr,len,src)` write+schedule-save):
* records: **0x1c000 + slot*0x80**, 100 slots (`c007cd80` read, `c007cd96` write)
* order index: RAM **0xc235a748[0..99]** (slot numbers, newest first, 0xFF = empty), saved to
  settings **0x15080** (100 B, `c007cc6a`); `[100+slot]` = slot-used flag, `[200]` = count,
  `[0xc9]`/`[0xca]` = counters of outgoing/pending messages (rebuilt by `c007ccc0`).
* `c007cd62()` = first free slot (`[100+i]==0xFF`).

**Record layout (0x80 B)** (from c007dddc / c00516cc / c007c904 / c007d6ac):
| off | size | meaning |
|---|---|---|
| 0x00 | 1 | type: 0x19 received message, 0x1d sent message |
| 0x01 | 9 | from callsign (ASCII, space/0 padded) |
| 0x0a | 8 | msg-id ("{xxxxx") / for sent msgs: dest |
| 0x12 | 1 | kind 'M' (0x4d) message, 'G' (0x47) group/bulletin |
| 0x13 | 5 | timestamp from `c003b328` (`c007f7f4`) |
| 0x18 | 9 | group / bulletin name |
| 0x21 | 0x43 | message text (67 chars) |

### 4.3 Pop-up ("interrupt display") (H)

`c007dddc(rec, 6)` → `c00253f4(6, rec80)`: posts **UI event 0x2102ae01**, payload `[0, 5, kind]` +
0x50 B: `{rec[0], rec[1..9] from, rec[0x12], rec[0x16], rec[0x17], rec[0x21..0x63] text}`, to task 0x1a.
Sibling senders (same event, subtype = payload[1]): `c0025280` (0, position/station, 0x4c B),
`c00252cc` (1), `c0025314` (2), `c0025360` (3), `c00253ac` (4, 0xc B), `c00253f4` (5, message),
`c0025440` (6, callsign-only one-line, 0x14 B).

UI task event table **0xc014f800..0xc014fb48** ({u32 event, handler}): `0x2102ae01 → c0026e41`
→ `c005088c` (payload[0]==0) → `c00514cc` (per-subtype copy; subtype 5 = `c00516cc` → record into
**0xc235b80c**) → state table **0xc00509a8** (12-B entries; state 1 = `c0050a7b`) → `c00509d4`
starts timer 0xa4 with the **Interrupt Time** setting (`c000e928`, settings 0x186a: 3/5/10/20/30/60 s/∞).
State-1 draw `c0050a7a`: `c002ea18(5)` (pop-up screen) and **`if (!c00396f0()) c003975c(0)`** —
i.e. the pop-up itself wakes the backlight (H).

Beep: `c0043518(id)` posts event 0xd10001 to task 0xd (beep/audio); worker `c009f21a(id<0x2f)` plays
pattern table **0xc0147e78** (12 B/entry) and gates on settings 0x1071, **0x185e (APRS RX Beep:
Off/Message Only/Mine/All New/All)**, 0x185f (TX Beep), 0x1a12. IDs seen: 0x24 = new message to me,
0x2b = dup/other, 0x21 = ack/rej, 0x20/0x26 = reply related. (M for the id meanings.)

D-STAR equivalent (for Q3 cross-ref): `c00250a0(rec40)` posts UI event **0x21028001** (0x40-B record,
[0]=1 RX header / 0 end / 2 clear, +4 MYCALL[8], +0xc suffix[4], +0x10.. UR/RPT calls) from
`c0019192`/`c0019174`; handled by `c0026c42` → `c004fb5c` (record → 0xc235cad0, uses Display Method
0x1a0d, Single/Dual Display Size 0x1a0e/0x1a0f, Hold Time 0x1a10). Header source struct 0xc235bc94
(+0x44 my call, +0x4c suffix, +0x50, +0x58). (H for path, M for field names.)

### 4.4 POCSAG injection recipe

**Option A (lowest risk, M):** make the page look like an APRS message to "me" and feed it through
the stock code *in the APRS task*: build `"POCSAG>APZPOC::<MYCALL padded to 9>:<text>\r"` in
0xc2335f60, set up the parse block like `c003a1f0` does (length at buf+0x1004, ptrs at +0x1008/
+0x100c../+0x1028, the 0x32 handler-ptr slots = 0xc003a2e0), and call `c007e9c8(buf, ctx)`. Gets dup
check, storage, unread icon, pop-up, beep, backlight for free. Caveats: no "{id" so no ACK is
transmitted (class 4 path), but `c007dd70` may still do reply logic → verify; must run in the APRS task
(shared globals 0xc235d060, 0xc235b70c, 0xc2359a6c), e.g. by posting the same event the TNC uses to
that task (table 0xc01600c8; event id not yet resolved).

**Option B (direct, from our DSP-message hook, M):**
```c
uint8_t rec[0x80];  memset(rec, 0, 0x80);          // or c0027b88(rec, 0xc007f284, 0x80) = stock template
rec[0] = 0x19; memcpy(rec+1, "POCSAG   ", 9);       // or RIC as text
rec[0x12] = 'M';  c007f7f4(rec);                    // timestamp
strncpy(rec+0x21, text, 0x43);
if (!c007c904(rec) && c007c868(rec) == 0) {         // not dup, stored
    c007ca08(c007ca02() + 1);                       // unread counter + envelope icon
}
post_ui_event(0x2102ae01, {0,5,6} + 0x50-byte record);   // pop-up + backlight (see below)
c0043518(0x24);                                      // "message" beep (honours APRS RX Beep)
```
Thread-safety: `c00253f4`/`c002548c`/`c0043518` use the *global* message-builder pointer
**0xc235e1b4** (`c0030404` alloc → `c0030474` field ptr → `c0030480` send). Calling them from a
different task can corrupt a message being built by the UI/APRS task (pre-emption). Safer: allocate
our own block with `c001c648(0x1a, len+0xc, &p)` (UI-pool; `c001c612(0x10,…)` other pool), write
header `{u16 0x10, u16 dest(0x210), u32 event, u16 ?, u16 len}` like `c0030404`, payload at p+0xc,
then `c001c4f2(0x1a, p)` (UI task, no-wait) / `c001c4e4(dest,p)`. `c00108da` (settings write) is
lock-protected (`c001c570/c001c568`) and posts a save request (0x400061) — usable from any task (M).
Alternatively, add the paging message to the list only and use the proven widget path
(`c00304ec`/`c0038264` + `c003975c(0,0)`) for the visible alert.

---------------------------------------------------------------------------------------------------

## Q5 — strings, menus, settings, CAT

### 5.1 Fixed-stride bilingual string tables (H)
All are `{char en[n/2]; char jp[n/2];}` arrays; getter = `f(dst, idx)`: `memcpy(dst, base + idx*stride
+ (c000fd58()==1 /*Japanese*/)*stride/2, stride/2)`. Index is passed as int but every table-driven
caller loads it with **ldrsh** (signed 16-bit), so indices ≤ 32767.

| table | base | stride | getter | content |
|---|---|---|---|---|
| T0 labels | 0xc000026c | 0x28 | **c0000238** (111 callers) | menu/item labels (377 entries, `re/localization_v111.txt`) |
| T1 options | 0xc0003d88 | 0x28 | **c0003d54** (52 callers) | option values ("Off","On","High",…; ~573) |
| TS titles | 0xc0009bf4 | 0x3c | **c0009bc0** (55) | screen titles ("Message List"=0x12) |
| T2 dialogs | 0xc000b938 | 0x28 | **c000b904** (14) | pop-up/dialog text |
| T3 | 0xc00c6ef8 | 0x28 | c00c6e4c | MCP-mode/error dialog text |
Full dump: `research/scratch_arm/str_tables.txt`. The mode strings " FM"," DV"," AM","LSB","USB",
" CW","NFM"," DR","WFM" are a separate 4-byte table at 0xc0147058 (no direct pointer found).

### 5.2 Menu item table (H)
**0xc012f138**, 201 entries × 16 B, index = internal menu item number (0 = Programmable VFO,
2 = Detect Out Select, 197 = DV/DR, 200 = Reset):
`{s16 T0 label idx; u8 editor kind; u8 flags(0x7f=hidden in some mode); u8; u8 (0x7f = A-model-only?);
 u16 0; u32 enable/check fn (or 0); u32 enter/edit fn}` — kind 0 = list editor (`c003dea0`/`c003de2c`),
1 numeric, 2 … (dispatch in `c012e798`). Current item = `*(u16*)0xc235abac` (`c001cc9c`).

List editor: item → editor id via `{u16 item, u16 editor}` table **0xc003decc** (115 pairs, 0xFFFF end);
editor descriptors **0xc003ed5c**, 20 B: `{u8 min, u8 max, u8 default, u8 0x5f; getter(); setter(v);
extra/validate fn; s16 *T1 option list}`. Option text shown by `c003e0a2`:
`c0003d54(dst, opts[getter()])`. (Full decoded list in the fork log: e.g. item 2 → ed 2, get c000d43f,
set c000d411, opts {Off(AF), IF, Detect}.)

Settings live in settings memory (`c0010824/c00108da`, RAM mirror 0xC0C00000+addr; same addresses as
the MCP memory map): Beat Shift 0x1000, Detect Out 0x1002, MW/SW Ant 0x1005, Meter Type 0x1064,
Background Color 0x1065, APRS RX Beep 0x185e, Display Area 0x1869, Interrupt Time 0x186a,
D-STAR Display Method 0x1a0d.

**Repurposing for "Digital mode" (M):** best candidate **item 155 "Meter Type"** (editor 86, desc at
0xc003ed5c+86*20 = 0xc003f1c4, byte 0x1064 read only by getter c000f3c6, which is used by 4 cosmetic
callers c0033aee/c0050436/c005477e/c0054814). Patch: descriptor max → N-1, getter/setter → ours,
option list → our s16 list; relabel by overwriting the EN text of T0[0xcc] at 0xc00022cc ("Meter Type"
→ "Digital Mode", ≤19 chars). New option strings: T1 indices can't reach the 0xC0170000 padding
(s16 × 40 B), so either (a) overwrite unused T1 EN strings in place, or (b) **hook c0003d54**:
it is word-aligned, replace its first 8 bytes with `ldr r3,[pc,#0]; bx r3; .word my_t1|1`
(r3 is scratch) and re-implement it (idx ≥ e.g. 0x7000 → our strings, else original formula).
Same trick works for c0000238 (labels). Neutralise the meter consumers or keep values 0..2 meaning
the old styles. Item ↔ manual menu number mapping not resolved (item 2 = menu 102 matches).

### 5.3 CAT dispatcher (H)
Standard: **c002a798** (called from c00636a0 CAT RX loop and c016325a). Upper-cases the 2 chars,
linear search **`cmp r4,#53` @ 0xc002a7d6**, table via **`adr r0,0xc002a82c` (0xa013) @ 0xc002a7dc**,
entries `{u32 handler|1; char name[4]}` (53 × 8 B, 0xc002a82c..0xc002a9d3, code follows — no terminator,
cannot grow in place). Handler ABI: `handler(char *cmd, int len /*incl. terminator*/, u8 *res)`, reply
with `c002c134("XX", payload, n)` (sends "XX payload\r"), error `c002bf68()` ("?\r"), set `*res=2`
(`res[1]==1` → c0023852). Not found → `c002bf68` + return 2.
Service mode: **c0064f08**, `cmp r4,#32` @ 0xc0064f3c, `adr r0,0xc0064f74` @ 0xc0064f40, same format.

**Adding a custom command (H for mechanics):**
1. *Relocate*: copy the 53 entries + ours into padding (0xC017xxxx); change 0xc002a7dc `a013` →
   `4813` (`ldr r0,[pc,#76]`, same offset → literal at 0xc002a82c), write the new table address into
   0xc002a82c (old entry 0 becomes dead), and set the bound imm8 at 0xc002a7d6 (`2c35` → `2cNN`).
   4 bytes of code + 1 word.
2. *Or* rename/redirect one rarely used entry (name field is plain data, e.g. turn an entry into "ZZ"
   and point it at a wrapper that falls through to the original for its old name).
3. *Or* hook the not-found path: replace `bl c002bf68` @ 0xc002a81c with a BL to an asm shim
   (`mov r0,r6` = cmd struct) that handles unknown commands.

---------------------------------------------------------------------------------------------------

## Key addresses (hook list)
| what | addr |
|---|---|
| APRS info-field dispatch | c007f12c |
| message parse / class | c007cfa4, c007d6ac |
| add message to list | **c007c868(rec)** (dup check c007c904) |
| unread counter / icon | c007ca02 / **c007ca08(n)**, c002548c(3,flag) |
| pop-up post (message) | **c00253f4(kind, rec80)** via c007dddc(rec, 6) |
| pop-up UI handler | c0026e40 → c005088c → c00514cc/c00516cc, draw c0050a7a (+backlight) |
| beep post | **c0043518(id)**, 0x24 = new message |
| backlight | c003975c(0,0) (or automatic via pop-up) |
| global msg builder (not reentrant) | c0030404/c0030474/c0030480, ptr 0xc235e1b4 |
| UI event table | 0xc014f800 |
| T1 option getter (hook) | c0003d54; T0 label getter c0000238 |
| list-editor descriptors | 0xc003ed5c (20 B), item→editor 0xc003decc |
| menu item table | 0xc012f138 (16 B × 201) |
| CAT std dispatcher / bound / table | c002a798 / c002a7d6 / adr @ c002a7dc → 0xc002a82c |
| CAT service dispatcher | c0064f08 / c0064f3c / 0xc0064f74 |

Open: event id the TNC posts to the APRS task (for Option A); exact beep-id semantics; whether
`c007dd70` sends anything for an id-less message to me; item → displayed menu number table.

## Additional findings / side notes

* **Sound/beep dispatcher** `FUN_c009007c(id, arg)` → table `0xc013fcb8` (0x88 entries, grouped: 0x01–0x03, 0x04–0x27,
  0x28–0x30, 0x31–0x39, 0x3a–0x42 (writes shm `0x80000620` → DSP tone generator), 0x4c–0x4e, 0x4f–0x57, 0x58–0x62).
  TX-on calls `FUN_c008f83e` (ids 0x28/0x31/0x3a/1) to cancel sounds; mode change calls `FUN_c008f806`. (M)
* **GPIO**: logical pin table `0xc0067c34` = `{u16 bit, u16 bank}`; 44 = GP7[6] backlight (known), **49/50/51 = GP7[12]/[13]/[14]**.
  Pin 50 is set to 1 only in `FUN_c00c5610` (TX on) and cleared at power-down (`FUN_c00620a0`) — probably TX-section power. (L)
* **DSP-control task events** (full dump `sm_dsptask.txt`): `0x00f2xx01` from radio task (0x0501 TX req, 0x0701 TX release,
  0x6601 set D, 0x6701/0x7001 re-tune, 0x0001 band init …), `0x00f3xx01` UI/audio settings → class 1/2/3 commands,
  `0x00f7xx01` tone/TX-signalling config, `0x00f90602` sub-MPU acks, `0x00540202` timer expiry, `0x00fe0002` DSP message
  (handler 92, our caller-ID hook). Event low byte bits 4–5 = band (0x10 A, 0x20 B, 0x30 C), masked by `& 0xffffffcf`.
* **TX power** is an ARM APC loop (struct `0xc235d854`/`0xc235dff4`, functions `c0092e..c0093602`) via ADC IC725 / DAC IC671 on
  SPI0, started at TX state 9→10.

## What remains unknown / next steps

1. Exact meaning of radio-task modes R2, R5–R10 and of `+0xa8` (forces R=10); `0x80000624` values other than 0/2 (FM/DV).
2. DSP side of class 0 cmd 0x12 / class 2 cmd 4 / the DV TX generator — needed to place the 4FSK generator (DSP RE, not ARM).
3. Semantics of most class 1/2/3 commands (audio levels, DTMF, filters); which shm block carries the RX "IF-DSP" filter width.
4. Which ARM function mutes the AF amp on DV/digital squelch close (start at task 0xe handlers for events `0xF603xy`).
5. The TNC→APRS-task event (for POCSAG injection option A); the menu item → displayed menu number table.
6. Whether firmware tables (icon table `0xc0132d5c`, CAT table) are writable at runtime (image is copied to SDRAM, so
   probably yes, but MMU attributes were not checked) — patching the flash image works regardless.
