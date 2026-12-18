# TH-D74 V1.11 ARM: hook points for a standalone APRS digipeater

This is static RE only: no radio, no flashing. The sources are `research/scratch_arm/all2_annot.c`, the raw image
`re/v111/00_FIRMWARE_00200000.bin` @ 0xC0000000, `tools/thumb_dis.py`/`thumb_xref.py`, and the task table and handler
tables dumped from the image.

Confidence: **H** = read in code or data, **M** = inferred from code, **L** = guess.

## 0. Summary

* The AFSK 1200 / GMSK 9600 modem, HDLC and FCS run in the **DSP**. The ARM only sees whole frames, without the FCS,
  in a 4 KB shared-memory ring.
* The single ARM function where a raw, CRC-checked AX.25 frame first exists is **`c010b518(off, len)`**. It runs in the
  **Rp ("radio") task, id 0xE**. It copies the frame to **0xC232254C** and stores the length (u16) at **0xC232354C**.
* TX of a raw frame works by copying it into the DSP TX ring with **`c010b2fc(frame, len)`**. This must run in the Rp task.
  **It does not key the radio by itself.** The DSP asks the ARM to key, and the ARM keys only if the TNC was "armed" by
  a UI PTT request of type 0x33 (`c002859a`). In APRS mode, that same PTT request also makes the stock code build and
  send a *beacon* (`c010ce44`), so we must replace that call for our frame.
* The stock D74 has **no digipeater code**. "Digipeater" appears only as a station-list filter and a packet-filter option.
* Recommended design: 4 BL patches (2 in the Rp task, 2 in the UI/App task) plus our own C code (§7).

## 1. Where the packet modem runs and how RX frames reach the ARM

| Step | Where | What | Conf |
|---|---|---|---|
| Demod, HDLC, FCS check | DSP | No AX.25 bit-level code was found on the ARM. The ARM gets byte frames whose length excludes the FCS: the KISS output sends exactly `len` bytes, and the TNC2 parser accepts 17..335 B (`len-0x11 < 0x13f`, minimum = 7+7+1+1+1 with no FCS). The only CRC-CCITT on the ARM is `c004085a` (≤255 B, D-STAR header). | M |
| DSP → ARM ring | shm | RX ring **0xC3D41000**, 0x1000 B, read by `c0060eaa(off,len,dst)` → `c00a7cce` → `c00a6aac(0xC3D41000+off, …)`. TX ring **0xC3D40000** (`c0060ea2` → `c00a78bc`). | H |
| Notification | Bb task (DSP control, id 0xF) | `c00c5d20` handles DSP IPC class 4 and posts **0x00F704x2** {u16 off, u16 len} (event from table 0xC00C5E3C indexed by unit) to task 0xE. Siblings: `c00c5de4` posts **0xF705x2** {DCD/busy byte from `c0061404`} on change; `c00c5daa` posts **0xF707x2** {1 = DSP wants PTT, 0 = TX done}. | H (code) / M (meaning of 0xF705/0xF707) |
| Rp task dispatch | Rp, id 0xE | The main loop `c00aa8f4` picks the unit from the event's low byte (`c00aac78`: 0x10→1, 0x30→3, else 2). Then the radio layer `c00caf20` forwards (if `c00c8730()==1`) to the TNC state machine `c00f0bb0` (state tables 0xC015EE00 → 0xC015EC3C (state 0), EC B8, ECD4, ED70, ED9C; handlers 0xC015EE14[0..36], index = `0x10NN & 0xFFF`). In state 0, 0xF70402 → handler 5 = `c010b4aa`. | H |
| **First raw frame** | Rp | **`c010b4aa(payload)` → `bl c010b518` at 0xC010B4B0**, with r0 = off, r1 = len. `c010b518` writes len to `*(u16*)0xC232354C` and copies the frame (wrap-aware) to **0xC232254C**. Then it switches on `c00c8a10()` (TNC mode of the unit, `*(u8*)(0xC2356730+unit*0xC+0x1C7)`: 1 = APRS, 2 = KISS). | H |
| APRS mode | Rp | `c010b5ac(buf)` parses into 0xC232254C+0x21A0: dest +0x21A0, src +0x21A7, digis 8×7 from +0x21AE, ndigi u16 +0x2322, ctrl +0x21E6, PID +0x21E7, info +0x21E8 (≤0x138), info len u16 +0x2326. `c010b698` formats the TNC2 text "SRC>DST,DIGI*,…:info" at +0x10D0 (len u16 at +0x20D0). `c010b86c(text, n+1)` posts **0xEE0202** to task 0x10 (pool 0x1D). The raw buffer is left untouched; only the text area is cleared afterwards. | H |
| KISS mode | Rp | `c010b86c(raw, len+1)` posts 0xEE0202 with the raw frame. The App task `c003a1f0` KISS-encodes `len` bytes (`c003a9d8`) behind `C0 00` and sends them to the host (`c003a8a8(3)`). | H |
| App side | App/UI task (id 0x10, entry `c00a03c5`) | UI SM event list {event, state, handler list}: **0xEE0202 → 0xC01601B4 → `c004416c` → `bl c003a1f0` at 0xC004416E**. This exists only in UI states 1 and 2 (0xC012965C, 0xC0129F74), so frames are dropped while the UI is in TX states. `c003a1f0` → `c007e9c8` (header) → `c007f12c` (info type) … (see `arm_modes_ui.md` §4.1). | H |

## 2. How the stock firmware transmits

### 2.1 Primitives (Rp task)
| Function | Args | Does | Conf |
|---|---|---|---|
| **`c010b2fc(frame, len)`** | raw AX.25 (address…ctrl, PID, info), no FCS | Free-space check via `c006137c` (shm 0x80000754). Copies into the TX ring at write offset `*(u16*)0xC235E22A` (wraps at 0x1000; the ring struct is 0xC235E228). Then `c010b800(off,len)` posts **0xF70621** {off,len} to the Bb task. Returns 0 on success, 0x7F if there is no room. **No DCD, no persistence, no PTT.** Uses globals without a lock: call it only from the Rp task. | H |
| `c010b3c4` (handler 1, event **0xEE0A02**) | payload {u8 unit, -, u16 len, -, frame@+5} | `c010b2fc(p+5, len)`. On 0x7F it posts 0xEE0B02 {unit,0x7F}. Accepted in TNC states 0, 3 and 4. | H |
| `c010b3dc` (handler 2, event **0xEE0802** = the PTT request for TX type 0x33) | PTT record (see 2.2); cfg at +0xC | TX config (`c00ebf9c/c00e9f1c/c00ec20c/c00ec198`, tone `c010b2b0`), then **arms** the unit with `c00f0cdc(0x5F)`. **If APRS mode, `bl c010ce44(rec+0xC, ctx)` at 0xC010B416** builds a frame from the cfg text (MYCALL, APK004/Mic-E dest, path from settings) → `c010d0b2` → `c010b2fc`. | H |
| `c010b41e` (handler 3, 0xEE0C02) | cfg+text | "Next packet in the same key-up" (accepted in TNC state 2): tone config + `c010ce44` (call at 0xC010B43E), reply 0xEE0D02. | H |
| `c010b4b8` (handler 6, 0xF70702 from the DSP) | {1/0} | 1 and armed (`c00f0cee()==0x5F`): `c00ec290` → `c00ec684` posts **0xF20521** (TX on, Hz `c00c8a28`, tone from 0xC235C140+unit*0x14) and disarms. 1 and not armed: `c00ec3f0` (0xF70821 to the DSP, no keying). 0: `c010b828` posts **0xEE0902** (TX done) to the App. | H (code) / M (semantics) |

### 2.2 The UI-side TX request (App task)
* **`c002859a(req, cfg, ctx)`** is the common UI PTT request for APRS beacons (`c007ba48`), KISS (`c007e7b4`) and GPS/others.
  It checks `c0023414()` (already TX → 1), `c0028970` (UI busy states), `c0028b48` (data/packet restrictions) and
  `c002884a` (band edge). It then fills the PTT record **0xC235B984** (`c0028614`, `c0028678(type, cfg)` copies cfg to +0xC,
  `c0028632(…)` sets [0] = unit (`c0011562(band)`) and +4 = TX Hz) and posts **0x00E00501** to task 0xE (`c00221b8`).
  It sets `*(u16*)(ctx+4)=3` (UI state 3) and returns 0 on success. (H)
* Rp `c00cb3f8` (PTT press): if the unit's TNC is active (`c00c8730()==1`), the type is 0x33 (`c00c8a5e()`) and the mode
  is 1 or 2, it forwards the record as **0xEE0802** to the TNC (→ `c010b3dc`). (H)
* `req` as built by `c007e7b4` (KISS): `{band, 5, 1, 0x33, 0, …, u32 0 @+8}`. `cfg` (0x68 B): `{kind=1, path=0, tone type
  (1/2/3/5 from channel flags), 3 tone bytes (c0011bc4), power (c004484e(c0012d8c())), len=0, text[0x60]=0}`. (H)
* **KISS TX of a host frame** (`c007e628` → `c007e72c` → `c007e8a4` de-escape → `c007e4ec`): `c007e85c` (busy check),
  `c007e882` (p-persistence: `c00107b8(0xFF)` random ≤ P, or slot time 0), `c007e7b4(ctx)` (TX request as above), then
  **`c0022664(band, len, frame)`** posts 0xEE0A02 to task 0xE. Busy → retry timer `c0043a38(slot)`. The KISS command byte is
  stripped (`c007e628` passes buf+2, len−3). KISS params are kept at **0xC235D674**: [0] TXDELAY, [1] P, [2] SlotTime, [3] TXtail,
  [4] FullDuplex, [5] 9600. `c007e584` sends speed/TXDELAY/TXtail as 0xEE0401 → Rp `c00cae1c` → **0xF70201** to the DSP.
  (H)
* **APRS mode beacons/messages/acks:** `c007ba48` builds cfg with the text (`c007bdcc`, kind = `*(0xC235DD38+1)`), then
  `c002859a`. The text travels in the PTT record and Rp `c010ce44` builds the frame. Extra packets in the same key-up go
  through `c007bb46` → `c00226a8` (0xEE0C02). (H)

### 2.3 Channel access (busy, DCD, TX delay)
* The DSP gets the data speed and **TX delay** (0xF70201; TX Delay setting 0x120F, values 0..7 → 10,15,20,30,40,50,75,100 ×10 ms,
  `c003a528`/`c007e408`) and TXtail. (H)
* **DCD / busy is decided on the App side.** 0xF705x2 → Rp `c010b38a` → **0xEE0702** {unit, 1/0} → App thunk `c0044164` →
  **`bl c003a1d0` at 0xC0044166** → `*(0xC235DE48+5+band)` = flag → `c00398f8` → `c003a848(band, DCD Sense 0x120D)` maintains
  **`*(u8*)(0xC235DE48+7)`: 0 = clear, 1 = busy, 2 = hold-off timer**, read by `c00398ea()`. 0xEE0702 is handled in UI states
  1..5. (H for the code path; M for the meaning of the flag values)
* `c010b2fc` and the DSP ring do no busy check of their own. Whether the DSP adds its own CSMA is unknown (L).
* **Band:** the data band setting **0x120B** (`c004c206()` → 0 = A, 1 = B) is the band of the TX request. The TNC unit
  only receives on the data band. (H)

## 3. Does the stock D74 digipeat? No. (H)
* **T0 304 "Digipeater" (0xC00031EC)** is the station list **<Filter>** item. Table 0xC014E970 = {`c003db85`, 0x130} →
  `c005604c(0); c003aa30(8)`. Its neighbours are 303 "All(Off)" and 305..311 Weather/Mobile/Object/KENWOOD/NAVITRA/QSY/1-Way. (H)
* **T1 550 "Digipeater" (0xC0009378)** is in the s16 option list **0xC0153474** {Weather, Digipeater, Mobile, Object, 355,
  1-Way, Others}, used by the multi-select editor at 0xC0087E9x/EB8. This is the **Packet Filter** menu. (M for the menu name)
* There is no code that rewrites the H-bit of a received frame or sends a received frame back out. The TNC2 formatter only
  *displays* '*' (`c010b698`).
* **Outgoing packet path** (Rp, `c010cfd2` → `c010d966(sel)`), built into 0xC22140B4 (len at +0x50):
  * Path type: settings **0x1375** (`c010d36a`: 0/1 New-N/Relay → pointer tables at 0xC22140B4+0x7C/0x9C/0xBC/0xDC, chosen
    by **0x1376** / **0x1378** (WIDE1-1 / RELAY flags, `c010da18`)). 2 = Region (5 chars from **0x137A** + "n-n"). 3..5 =
    Others1..3 strings at **0x1380** (0x4F B), **0x13CF** (0x1D), **0x1400** (0x1D) (`c010d494`).
  * The ROM path strings are at ≈0xC01605D4 ("WIDE2-1".."WIDE1-1,WIDE6-6", "TRACEn-n", "RELAY,TRACEn-n").
  * T1 378..391 (`[WIDE2-1 ]`..`[WIDE1-1,WIDE6-6]`) are only the menu display strings for these choices.
  * The path text is converted to address fields by `c010d1da` (comma split) + `c010d114`. (H)

## 4. Settings and state to check (SET_RD = `c0010824(addr,len,dst)`; RAM mirror 0xC0C00000+addr)

| Item | Where | Conf |
|---|---|---|
| **APRS My Callsign** (menu item 61, T0 117, editor kind 3; distinct from D-STAR MY, item 115) | settings **0x1200** 6 chars (NUL-padded), then **0x1206** 3 chars of "-SSID" text appended at the first NUL (`c010d44c` Rp, `c004c998` App). Convert to AX.25 with `c010d114(text, out7)` (a pure helper). | H |
| Data Band | 0x120B (0 = A, 1 = B), `c004c206` | H |
| Data Speed | 0x120C (1 = 9600), `c004c1e4` | H (address) / M (value) |
| DCD Sense | 0x120D (0..2), `c004c228`, used by `c003a848` (1 = TNC DCD flag, 0 = `c0034a7e()`, 2 = never busy) | H/M |
| TX Delay | 0x120F (0..7) | H |
| PC Output / KISS port | 0x1216 (PC Output, `c004c558`), 0x108F / 0x1090 (USB/BT routing, items 195/196) | H |
| **TNC mode (APRS/KISS/off)** | App: requested `*(u8*)0xC235DE48`, effective **`*(u8*)(0xC235DE48+4)`** (`c0039864()`: 0 off, 1 APRS, 2 KISS; set by `c0039cca(mode, band)`, forced off unless the data band is FM, `c003a56c`). Rp: **`c00c8a10()`** per unit (1/2). The persistent storage of the TNC key state was not found. | H / L (persistence) |
| Busy | `c00398ea()` = `*(0xC235DE48+7)` (0 = clear) | M |
| UI TX in progress | `c0023414()` == 0xFF | H |

## 5. Address decode and dupe check
* **Decode:** `c010b5ac` (raw → fixed struct at 0xC232254C+0x21A0, see §1). Digis are copied until the extension bit
  (byte6 bit0); the H-bit is byte6 bit7. Format: `c010b77c` (call >>1, skip spaces) + `c010b7b8` ("-N").
  **Encode** from text: `c010d114("CALL-SSID", out7)` (SSID 0..15, keeps bits 0xE1 of byte 6).
  The parse/format helpers use Rp globals, so do not reuse them outside the Rp task. A 7-byte address parser is
  15 lines in our C, so writing our own is simpler. (H)
* **Dupe filtering:** the stock code only has the **message-list** dupe check `c007c904(rec)` (from, msg-id, kind, text) and
  the station-list lookup by callsign `c007c324(call)`. No time-windowed packet dupe filter was found, so we need our own
  (e.g. 32 × {CRC16 of src+dest+info, timestamp}, 30 s). Time source: RTC `TIME_GET` 0xC001A89F (ui.c, 1 s resolution).
  No ms tick was located (open). (M)

## 6. Tasks, stacks, RAM

| Task | idx/id | Entry | Prio | Stack | Checker entry (0xC0095098+idx*8) |
|---|---|---|---|---|---|
| Rp (radio + TNC) | 13 / 0xE | c00aa8f5 | 6 | **0x800** @0xC23475A4 (size word 0xC0151434, base 0xC0151438) | 0xC0095100 {0xC23475A4, 0x0E0E0E0E} |
| Bb (DSP control) | 14 / 0xF | c00c2851 | 4 | 0x400 | – |
| App (UI) | 15 / 0x10 | c00a03c5 | 15 | **0x1000** @0xC233C04C | 0xC0095110 {…, 0x10101010} |

* Rp is 2 KB, and the TNC handlers run several calls deep (loop → `c01646cc` table → `c00caf20` → `c00cb9d8` → `c00f0bb0` →
  handler). Keep the Rp hooks leaf-like: **static buffers only, ≤ ~64 B of stack.** Before release, measure the peak from the
  0x0E0E0E0E fill with debug-CAT peeks. If it is tight, move the stack exactly as was done for Com (patch both 0xC0151434/38
  and 0xC0095100).
* App has 4 KB. `c002859a` + our cfg/req (~0x80 B) fit, but make them static.
* **Free RAM:** our code cave 0xC0170000..0xC01A0000. The current callerid.elf ends its .bss at ≈**0xC0192A38**, which
  leaves ≈54 KB. The digi needs ≈2–3 KB (TX slot ≈340 B, RX queue 2–4 × 340 B, dupe table, settings).
* Settings storage for the digi options: unused bytes in settings page 0x1000 as menu.c does (0x10E4/0x10F0/0x10F8 are
  already taken). A free range must be confirmed (open).

## 7. Recommended hook design

```
Rp task (id 0xE)                                   App/UI task (id 0x10)
---------------------------------------------      -------------------------------------------------
0xC010B4B0  bl c010b518 -> digi_rx_hook(off,len)    0xC004416E  bl c003a1f0 -> digi_app_rx(msg,ctx)
   c010b518(off,len);            // stock first         c003a1f0(msg,ctx); digi_service(ctx);
   if (c00c8a10()==1 && digi_on) // APRS mode only   0xC0044166  bl c003a1d0 -> digi_app_stat(msg,ctx)
      digi_rx(0xC232254C, *(u16*)0xC232354C);           c003a1d0(msg,ctx); digi_service(ctx); // busy changed: retry
      // decide, rewrite path, dupe-check, push to
      // rxq (SPSC ring, Rp writes / App reads)       digi_service(ctx):
                                                        if (!pending && rxq not empty) pending = pop();
0xC010B416  bl c010ce44 -> digi_arm_hook(cfg,ctx)      if (pending && c0039864()==1 && c00398ea()==0
   if (cfg[0]==DIGI_KIND && tx.ready) {                    && c0023414()!=0xFF) {
       if (c010b2fc(tx.buf, tx.len) == 0x7F)              copy pending -> tx.buf/len; tx.ready=1;
           c010b840(0x7F);  // same as c010b3c4           build req/cfg like c007e7b4, cfg[0]=DIGI_KIND, cfg[7]=0;
       tx.ready = 0;                                       if (c002859a(&req,&cfg,ctx)!=0) tx.ready=0; // retry later
   } else c010ce44(cfg,ctx);     // stock beacon          else pending = 0;
                                                        }  // drop pending after ~5-10 s
```
Makefile style: `--bl c010b4b0=digi_rx_hook:c010b518 --bl c010b416=digi_arm_hook:c010ce44 --bl c004416e=digi_app_rx:c003a1f0
--bl c0044166=digi_app_stat:c003a1d0`. All four are plain Thumb BLs. Their targets in the 0xC017xxxx–0xC019xxxx cave are within
±4 MB.

Why it is built this way:
* The raw frame exists only in the Rp task, and only until the next RX. The App task only gets the TNC2 text, which is
  lossy (cut at CR, no PID/ctrl). So capture and decide in Rp, and copy into our queue.
* Keying needs the UI PTT request (`c002859a` → 0xE00501 → 0xEE0802 arms the TNC). Without it, the DSP's PTT request is
  refused (`c010b4b8` → `c00ec3f0`). `c002859a` uses UI globals and the UI ctx, so it runs in the App hooks. Their ctx is a
  UI-SM handler ctx in UI state 1/2, just like the KISS path (`c007e598` → … → `c007e7b4`).
* In APRS mode, `c010b3dc` *always* calls `c010ce44`, which would transmit a beacon built from cfg. Swapping that one call
  for our frame (when `cfg[0]` is our marker) reuses the stock arming, tone, power, TX delay, PTT and TX-end sequence
  unchanged. With the stock kind values (1..6) the beacon path is untouched.
* Digi rules to implement (D75 semantics, ref T0 "UIdigipeat/UIflood/UItrace" in d75_arm.md): only ctrl 0x03 / PID 0xF0.
  Do not repeat own packets (src == MYCALL) or anything with MYCALL already used. The first unused digi must be MYCALL
  (set H) or an alias (WIDE1-1 by default: replace with MYCALL + H). Optional WIDEn-N: decrement N, insert MYCALL* if
  there are < 8 digis, set H when N reaches 0. Dupe window 30 s. KISS mode: no digi.

## 8. Open questions / to verify on hardware
1. The App UI state after `c002859a` from inside the 0xEE0202/0xEE0702 handlers. Check that it returns to idle after
   0xEE0902/0xE00603 the same way as after a beacon or KISS frame, and that no queued beacon is sent instead (state 3 handlers
   were not read).
2. Whether the DSP adds CSMA or DCD of its own after 0xF70621. Whether we should add a random 0..N slot delay (no App timer
   hook yet; retries piggyback on 0xEE0702 busy changes and on the next RX).
3. The exact meaning of the 0xF705x2 byte (DCD vs "TNC busy") and of the DCD Sense values 0..2.
4. Rp stack headroom (measure the 0x0E0E0E0E fill after a digipeat).
5. Free settings bytes for the digi options, the persistence of the TNC mode, and a ms tick source.
6. 9600 GMSK: the same path in principle (the speed goes to the DSP). Untested.
