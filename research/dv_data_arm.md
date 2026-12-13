# TH-D74 V1.11 ARM: D-STAR DATA mode / DV fast data, end to end

Static analysis only (`re/v111/00_FIRMWARE_00200000.bin` @ 0xC0000000, `research/scratch_arm/all2_annot.c`, raw table dumps).
Nothing was built, flashed or run on the radio. Confidence: **H** = read in code/data, **M** = strong inference, **L** = guess.
DSP-internal frame layout is out of scope (only the ARM side of the shared-RAM contract is described here).

## 0. One-page picture

```
PC/BT ──USB CDC──► task 10 "Udr" c0150d94 (64 B chunks from 0xC3F10000)          ┐
        BT SPP ──► task 0x13 c00701c4                                             ├─ ev 0x00B00102 {len,port,raw}
                                                                                  ┘   to task 0x0B "Com"
task 0x0B c008f340 → c008f388: owner = 0xC235E2C6[port]   (port 0 = USB, 1 = BT)
      1 = CAT line assembler c00c25e2 ('\r', → 0x110)     2 = KISS c00c266c (FEND)    4 = MCP clone c00c273a
      3 = DV DATA MODE → c008f2cc(0x10, raw, len, port): ev 0x00B00102 to UI task 0x10, bytes untouched
UI task 0x10: ev 0xB00102 → c015f883 → c0016e26 (DV band && DataMode && registered) → c0018312
      → idle: c001985c → c00198c6 = TX request (PTT record, source 6, type 1) → ev 0x00E00501 to radio task 0xE
                        → ≤255-B chunks c00220a2 → ev 0x00ED0601 {band,len,data[256]} to radio task 0xE
      → while a data TX is ending: appended to pending buffer 0xC234DFB4 (≤1 KB), re-sent after TX end
radio task 0xE, DV module SM (0xC235D714+band*8, tables 0xC0153680, handlers 0xC0153698 idx-0x1000):
      e00501 → c00f0920: data TX → substate 5 "TX wait", timer 0x37/0x38 (0.5 s)
      ed0601 → c00f0570 → c00eccf4: append to FIFO 0xC227E434 (300001 B ring, rd/wr = 0xC235DA30+0x10/+0x14)
      timer 0x37 → c00f0304 → c00ece94 (≤208 B → shm 0x80000681, len → 0x80000751) → c00ed874 = key-up (0xF20521)
DSP-ctrl task 0xF ⇄ DSP:   ARM→DSP 2/0x20 "next block ready", 2/0x22 "finish";  DSP→ARM 2/0xA1 "block consumed"
      2/0xA1 → 0xF60822 → radio 0xF60802 → c00f0610: next block, or (FIFO empty) start Data-TX-End timer 0x33/0x34
      timer → 0xED0C02 to UI → c001775e → 0xED0C04 → radio c00f05c0 → 2/0x22 → EOT → UI 0xE00602 {band,2}
RX: DSP 4|5/0xA4 sub 1|2 → 0xF603x2 → radio c00eee4c reads shm band+0x4D (0xD0 B) / len band+0x11D
      → UI ev 0x00ED0202 {band,len,data} → c001759c → menu 618 filter → c00449aa {buf,len,0x10,type 4}
      → port = menu 984 (0x1091) → owner check → USB (task 9, c009413e) or BT (task 0x13, c0036b74), raw bytes
```

## 1. Settings and the Data Mode toggle

| Item | Storage | Values | Readers / writers | Conf |
|---|---|---|---|---|
| **Data Mode** (Digital Function Menu entry 5, label T0 324 "Data Mode") | RAM **`0xC235BC94+0x1D`** (1 = on); persisted at settings **`0x1A22`** (1 B, 1 = on) | 0/1 | Menu entry: `c008acf8` case 5 → `c008adac` → `c002d900` posts UI ev **`0x21028802`** {0 = "turn on" / 0x5F = "turn off"} → `c008e084` (refused while APRS KISS mode is on, `c0039864()==2`) → **`c001787a`**: flag = (payload==0), `c0024144` writes 0x1A22, `c0019ae6` (port owner, §2), `c00193f0` (icon), `c0019428/c001945c/c00194ec/c00197a0` (other DV icons/beeps). Boot restore `c0018488` (reads 0x1A22 via `c002411c`). Cleared by `c0016d2c` (band leaves DV/DR) and `c0016d58` (KISS turned on); reset `c001cf9c`. | H |
| Data Mode "port registered" | RAM `0xC235BC94+0x20` | 0/1 | `c0019ae6`: on = DV/DR operating band (`c001a0a4()!=0`) && Data Mode; change → `c0044960(0x10, 3, on)` = ev **`0x00B00001`** {kind 3, on} to task 0x0B | H |
| Data Mode icon | UI ev **`0x21028101`** {icon 1, state} via `c00250d0`; cache `0xC235E0A4+2` | 0 off, 1 Data Mode, 2 fast data being received (`c001756e`, on RX ev 0xED0402 {band,1}) | `c00193f0` | H (icon bitmap not identified: L) |
| Menu 614 **Data TX End Timing** (item 119, list editor 67) | settings **`0x1A02`** | 0 Off, 1 0.5 s, 2 1 s, 3 1.5 s, 4 2 s | get `c000ec2c` / set `c000ebe0`; consumer **`c00ed3c0`**: 0 → no timer (0x7F), else radio timer **0x33** (band A) / **0x34** (band B) = 50/100/150/200 ticks of 10 ms; armed flag DSTAR struct `+0x39` (0 = running, 0x5F = idle) | H |
| Menu 618 **Data Frame Output** (item 123, editor 70) | settings **`0x1A06`** | 0 All, 1 Related to DSQ, 2 DATA Mode | get `c000ed28`, set `c000ecf4`; consumer `c002418c` ← `c001759c` (RX output, §5) | H |
| Menu 984 **DV/DR** port (item 197, editor 112) | settings **`0x1091`** | 0 USB, 1 Bluetooth | get `c000fd10`, set `c000fcea`; consumer `c008f274(4)`; editor post-fn `c003fd30` (re-registers the owner) | H |
| Siblings 981/982/983 | `0x108E` GPS, `0x108F` APRS, `0x1090` KISS | 0 USB, 1 BT | `c008f274(0/1/3)` | H |
| 611 TX Message | `0x1A60` (0 Off, 1..5), texts 20 B at `0x1A61/0x1A75/0x1A89/0x1A9D/0x1AB1` | | `c00ec8ce` → DSTAR struct `+0x23/+0x24` | H |
| 630 GPS Info in Frame / 631 Sentence / 632 Auto TX | `0x1A0A` / `0x1A0B` (bitmask GGA..VTG, 6 bits) / `0x1A0C` | | `c00ed9d0`, `c00ed520`, `c00ed68c` | H |
| factory flag | `0x4FF34` → `0xC235CC58` | 0 = debug | 0 ⇒ `0xC235BC94+0x1F`=1 (normal RX data output suppressed) and `c00c7d00` dumps every DSP RX/TX event as `"06"+hex+CRLF` straight to USB task 9 | M |

## 2. Host serial input: how bytes become "DV data" rather than CAT

* **USB**: task 10 (`c0150d68` loop, `c0150d94` on self-event `0xA00001`) reads ≤64 B from the CDC driver (`c0150cd4` → `c01463e8`,
  driver object `*0xC235E294`) into **0xC3F10000** and posts **`0x00B00102`** {src 10, u16 len @+0xC, data @+0x10} to task 0x0B
  with `c0044a16(10, buf, len)`. (When factory byte `0x4FF33`==0 it also mirrors the bytes to task 0x11 as `0xA00002`, a sub-MPU test
  bridge.) H
* **Bluetooth SPP**: `c00701c4` (case 2) → `c0044a16(0x13, data, len)`. H
* **Router = task 0x0B "Com" `c008f340`.** `0xB00102` → `c008f388`: port = 0 if src 10, 1 if src 0x13; **owner byte
  `0xC235E2C6[port]`** picks the consumer. H

| owner | set by | consumer | destination |
|---|---|---|---|
| 1 (boot default, `c008f41e`) | — / release of 2,3 | `c00c25e2` CAT line buffer 0xC2346DA4+port*0x400, splits on `\r` | App/UI 0x110 → CAT dispatcher |
| 2 | `0xB00001`{2,on} from `c0039cca` (APRS KISS on) on port `0x1090` | `c00c266c` KISS, frames on 0xC0 (buffer 0xC2324874+port*0x1000) | UI 0x10 (APRS) |
| **3** | **`0xB00001`{3,on} from `c0019ae6` on port `0x1091`** | **none: `c008f2cc(0x10, data, len, port)`** | **UI 0x10, raw chunk as received** |
| 4 | `0xB00001`{4,1} from `c009c7cc` (both ports) | `c00c273a` MCP clone protocol (`R`/`W`/`Z`, ACK 6/NAK 0x15) | 0x110 |

`c008f454`: "on" writes the owner; "off" restores 1 only if the owner is still that kind. **So the decision is purely per port:**
with Data Mode on (and the operating band in DV/DR) every byte on the 984-selected port is DV data and **CAT is not parsed on that
port at all**; the other port stays CAT. There is no escape sequence or separate USB interface. H

UI side (task 0x10): ev 0xB00102 → handler list `0xC0162DC0[0]` = `c015f883` in UI states 1..5 (table entries `0xC0129C80`,
`0xC012A628`, `0xC012AA18`, `0xC012B1EC`, `0xC012B9B4`) → `c0016e26` (DV/DR band && Data Mode && `+0x20`==1) → **`c0018312(msg)`**:
requires Data Mode, DV band, `c00314c0()` (no blocking screen, M); if `0xC234DFB4[0]==1` (a data TX is ending) the bytes are
appended to the pending buffer (`c00187bc`, ≤0x400 B) else **`c001985c(data, len, ctx)`**. Also kicks KISS→APRS (`c007e4a0`) when
APRS KISS is on. H

## 3. Auto-TX, ARM→DSP transfer, flow control and end of TX

**Key-up.** `c001985c` → `c00198c6`: builds a PTT request `{band, 6, 1, 0x32, 0}` + callsign block from `c0017070(buf, band, 0x5F)`
with **byte +0x1E forced to 0** (= "data TX"), calls `c002859a` (same guards/PTT record `0xC235B984` as a key press, `c0028632` →
`c00221b8` posts **`0x00E00501`**). Source **6**, TX type **1**. Result 0 = keyed, 1 + same band = TX already running (OK to append),
else `c0023980(err)` and the data are dropped. Then the data go out in ≤255-B pieces (max 5 pieces = 1275 B per call):
`c00220a2` → **`0x00ED0601` {band, len, data[256]}** to radio task 0xE. H

* UI: TX ack `0xE00503` handler `c0044194` puts sources 6/7/9 into UI state **5** ("TX without held PTT") instead of 4. H
* Radio DV module: PTT record byte +0x1E → DSTAR struct (`0xC2358220 + band*0x44`) **`+0x22` = 0 = data TX** (`c00ed33e`; it also
  forces `+0x21`=0x5F = no GPS); `+1` = TX type 1. H
* `c00f0920` (ev 0xE00501): data TX → `c00eb15c()==1` refuse (reason 1), else timer **0x37/0x38 = 0.5 s** and substate **5**. H
* `0xED0601` in substates 3 and 5 → handler 4133 **`c00f0570`** → `c00eccf4` appends to the **FIFO 0xC227E434** (size 0x493E1,
  rd idx `0xC235DA30+0x10`, wr idx `+0x14`; full → bytes dropped). If the end timer was running (`+0x39`==0, TX idle waiting for more)
  it stops it and immediately pushes the next block (below). H
* Timer 0x37 (`c00f0304`, substate 5): if channel OK, `c00ece94` loads the **first block** then `c00ed874` posts `0xF20521` (normal
  DV key-up, see `research/tx_rekey.md`); substate 3. Else refuse to UI. H

**Shared RAM written before/at key-up** (`c00f0a84`): header 41 B `0x80000644` (`c00ecfe8`), TX message 20 B `0x8000066D`
(`c00ed26c`), **TX config 12 B `0x80000638`** (`c00ecd30` via `c0061354`): byte 3 = TX message present, byte 4 = GPS slow data
(voice with GPS in frame), **byte 5 = 1 for data TX** (fast-data mode), byte 6 + u16 8 = digital-squelch code. H for the writes,
M for the byte names. These match the DSP cfg seen in `dstar_eot.md` with a constant offset DSP = ARM − 0x80000000 + 0x118203B4
(0x8000066D↔0x11820A21 msg, 0x80000751↔0x11820B05 length; bytes 3/4/5 ↔ obj+0x2BC/0x2BD/0x2BE). M

**Data block + commands (the ARM↔DSP data pipe).**

| dir | what | ARM code | conf |
|---|---|---|---|
| ARM→shm | block ≤ **208 B** at **`0x80000681`**, length byte **`0x80000751`** | `c0061374(buf,len)` → `c00a7908` | H |
| ARM→DSP | **class 2 cmd 0x20** (len 0) "next block ready" | radio posts **`0xF60B21`** → DSP-ctrl state 10 (TX live) handler 237 `c00c4184` → `c0061384` → `c00a7a88` | H |
| DSP→ARM | **class 2 cmd 0xA1** "block consumed / send more" | DSP-ctrl state 10 → `c00938a4` → **`0xF60822`** → radio `0xF60802` → handler 4135 **`c00f0610`** | H (meaning M) |
| ARM→DSP | **class 2 cmd 0x22** "finish" (also used at voice PTT release, `c00eecc8`) | **`0xF60921`** → handler 236 `c00c417a` → `c006138c` → `c00a7a9c` | H |
| DSP→ARM | 2/0xA0 → `0xF60722`, 2/0xA2 → `0xF60A23` (no DV-module handler found) | `c0093884`, `c00938c4` | L |

The same block/flow-control is used for the **GPS/NMEA slow data** of voice TX (buffer `0xC234E3B8`: u16 sent, u16 total, 1 KB, built by
`c00ed9d0` from 0x1A0B + callsign; first block `c00ed2bc`, continuation `c00ecef4`, repeat timer 0x3B/0x3C). H

`c00f0610` (2/0xA1 received), data branch (`+0x22`==0): stop the 3-s watchdog (timer 0x45/0x46); FIFO non-empty → `c00ece94` + 2/0x20
+ watchdog; FIFO empty → `+0x3A`=0x5F and **`c00ed3c0(0)`**: start Data-TX-End timer 0x33/0x34, or, if 614 = Off, post
**`0x00ED0C02`** {band} to the UI at once. Timer expiry (`c00f0208`, ids 0x33/0x34) posts the same `0xED0C02`. H

**End.** UI `0xED0C02` (states 4/5, entries `0xC012AF1C`/`0xC012B720`) → `c001775e`: clear pending buffer, set `0xC234DFB4[0]=1`
(later host bytes are queued, not sent), post **`0xED0C04`** to the radio → `c00f05c0`: stop TOT/timers, send **2/0x22**, arm watchdog
0x47/0x48 (4..7 s, `c00ed520`). The DSP sends EOT when the payload is through (`dstar_eot.md`); the stock TX-off path follows and the
radio's end callback `c00ed94a` (pointer @0xC00ECCA4) sends UI **`0xE00602` {band, 2}** for TX type 1 (`c00c7be0(2)`) (H for
c00ed94a; M for the DSP→TX-off link). UI `c00444a0`/`c0044554` → `c00173a8`: if bytes were queued during the end, post
`0x01000902` → in UI state 2 `c001838a` → `c001985c` (new key-up). Watchdogs 0x45/0x46 (3 s, no 2/0xA1) and 0x47/0x48 self-post
`0xE00601` (= release) via `c00c7c08`. H

## 4. Slow-data paths (for comparison)

| Payload | ARM source | shm | DSP mode (dstar_eot.md) | conf |
|---|---|---|---|---|
| TX message 20 chars | settings 0x1A60/0x1A61.. → struct+0x24 (`c00ec8ce`) | `0x8000066D` (= 0x11820A21) | first superframe, D0 | H |
| GPS/NMEA (D-PRS) string | `c00ed9d0` → 0xC234E3B8 | `0x80000681`/`0x80000751` (= 0x11820A35 / 0x11820B05), 2/0x20 + 2/0xA1 | mode 3 (cfg byte 4) | H/M |
| Host fast data | FIFO 0xC227E434 | same block + length | mode 4 (cfg byte 5) | H/M |

So the "GPS string" block **is** the generic DSP data block; the TX-config byte decides slow (mode 3) vs fast (mode 4) framing.
Injection of arbitrary slow data during voice TX = replace the builder `c00ed9d0` (or fill 0xC234E3B8) with "GPS Info in Frame" on;
the existing loop streams up to 1 KB in 208-B blocks. M

## 5. RX: DSP → ARM → USB/BT

* DSP class 4 (band A) / 5 (band B) messages in DSP-ctrl state 6 (RX): **0xA3** and **0xA4** → `c00937ae` → **`0xF603x2`**
  {0 = A3 / 1 = A4, sub} → radio substate 2 handler 4119 **`c00eee4c`**. H
  * A4 sub 0: header 41 B (shm band+0x10) → UI `0xED0102` kind 1 (callsigns, BK/EMR flags). A4 sub 3: 20-char message (band+0x39) →
    `0xED0102` kind 2. A4 sub 4: late-entry header. H
  * **A4 sub 1 and sub 2: data block** — `c0060e1e` reads **0xD0 B at `0x80000C4D`/`0x8000104D`**, `c0060e26` the length at
    **`0x80000D1D`/`0x8000111D`** → UI **`0x00ED0202` {band, len, data[≤208]}** (0xD4 B). Both subs are handled identically
    (only the debug trace tag 0x31/0x32 differs): one is presumably slow-data user bytes, the other fast data. H / which-is-which L
  * A3 sub 1 / sub 0: fast-data RX start / stop (flag via `c00eb914`) → UI `0xED0402` {band, 1|2} → `c001756e`: icon 1 state 2,
    `0xC235BC94+0x12` (probably the RX-history "Fast Data" bit). M
* UI `0xED0202` (state 2, entry `0xC0129F14`) → **`c001759c`**: copy to `0xC235A4D8` (len @+0xD0); if Data Mode off and
  `*0xC235A5A8`, feed the D-PRS/GPS parser `c0040078`; **menu 618**: 0 All → out; 1 DSQ → out only if `c0034ac0(band)==0` (DSQ open);
  2 DATA Mode → out only if Data Mode on; and only if `+0x1F`==0. Output descriptor `{0xC235A4D8, len, src 0x10, type 4, port 0, 0x5F}`
  → **`c00449aa`** → `c00449b6`: type 4 → port = setting 0x1091 (984); sent if owner[port] is 1 (CAT) or 3 (Data Mode)
  (owner 2 needs type 3, owner 4 type 5); port 1 → BT `c0036b74` (task 0x13), else USB `c009413e` (task 9 → USB write `c0146348`). H
* **Format: raw payload bytes, no framing, no CRLF**, one write per DSP block (≤208 B). With owner 1 (Data Mode off, 618 = All) the
  raw bytes are interleaved with CAT replies on the same COM port. H
* Descriptor types used by `c00449b6`: 1 APRS (`c00b9a70`), 2 CAT reply (explicit port), 3 KISS, 4 DV data, 5 explicit port (MCP). M

## 6. Assessment: hook points for a general data pipe

**Transmit (host → our modes).**
1. **Best single funnel: `c001985c(data, len, ctx)`** (UI task). Every host byte in Data Mode passes here (direct and re-sent pending
   data). Wrapping it lets us, when our mode is active, push the bytes into our own TX queue and request TX ourselves; Data Mode
   handles the port takeover (owner 3), so CAT disappears from that port only while the user wants data. H
2. **Keep the stock pipe and change only the DSP:** the ARM already provides key-up without PTT (source 6, TX type 1), a 300 KB FIFO,
   ≤208-B blocks in shm `0x80000681`/`0x80000751` (DSP `0x11820A35`/`0x11820B05`), credit-based flow control (2/0x20 → 2/0xA1),
   Data-TX-End hang time, re-key for late data, watchdogs and a clean `0xE00602{band,2}` end. A DSP mode (DMR/YSF/NXDN/M17/P25) that
   (a) reads cfg byte 5 (0x118209F1) as "data TX", (b) consumes the block on 2/0x20 and (c) answers 2/0xA1 and finishes on 2/0x22,
   gets the whole ARM side for free. Requirement: the operating band is in DV/DR (`c001a0a4`), which our modes already use. M
3. Lower level alternatives: wrap `c00f0570` (radio, 0xED0601) or `c00ece94` (block builder) to reformat blocks; or post
   `0xB00102`/`0xED0601` ourselves to inject data from inside the radio. M
4. Port takeover without Data Mode: write `0xC235E2C6[port]=3` (or post `0xB00001`{3,1}); bytes then reach `c015f883`, which still
   needs the Data Mode flag (`c0016e26`) — so a custom mode must also hook there or set the flag. H

**Receive (our decoders → host).**
1. **Post UI event `0x00ED0202` {band(1/2), len, data[≤208]}** to task 0x10 (radio-task context: `c00c7a92(&p, 0xED0202, 0x10, 0xD4)` +
   `c00c7b16(p, 0x10)`): output then honours menus 618/984, Data Mode and the BT/USB choice exactly like D-STAR. H
2. Direct: `c00449aa({buf, len, 0x10, 4, 0, 0x5F})` from any task (copies into the sender's pool, blocks when it is exhausted —
   see `re/cat_dispatch_notes.md`), bypassing 618 filtering. H
3. Debug only: `c00940e6(src, buf, len, 0x5F)` writes straight to USB task 9 (USB only, no routing). H
4. For APRS-style short text, the existing 20-char message path (`0xED0102` kind 2, `arm_modes_ui.md` Q3) is still the UI hook. H

**Cautions.** Data Mode disables CAT on the selected port (our `debugcat.c` tooling must use the other port or Data Mode off).
`c00ece94` silently returns 0x7F (nothing sent) when struct `+0x22`≠0, i.e. for voice TX. The FIFO drops on overflow; the UI pending
buffer truncates at 1 KB; `c001985c` sends at most 1275 B per host chunk. 0xED0601 is only accepted in DV substates 3/5 (others go to
the default handler `c00f2556`, i.e. dropped).

## Open questions
* Which of DSP RX 4|5/0xA4 sub 1 vs sub 2 is slow vs fast data (DSP agent). L
* Exact DSP→ARM "TX done" chain after 2/0x22 for data TX (2/0x85/0x86 → `0xF27523`/`0xF28022` → radio). M
* Meaning of DSP 2/0xA0 and 2/0xA2 during TX. L
