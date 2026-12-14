# MMDVM modem emulation on the TH-D74 (Reflector Terminal Mode / hotspot)

Static research only. Nothing was built, flashed or run.

Sources:
* `ref/MMDVMHost` (b18e6f9), `ref/MMDVM_HS` (183a03f), read as data.
* The D75 V1.03 ARM image `re/d75/v103/sec_00200000.bin` (@0xC0000000, Thumb). Everything in §2 comes from it.
* Our tree (`dmr/`) and the research notes cited inline.
* Web:
  * the refconnect `PROTOCOL.md` §9–10, which includes a USB capture of BlueDV↔TH-D75: https://github.com/S7R4nG3/refconnect/blob/main/PROTOCOL.md
  * D75Gateway `mmdvm.py`: https://github.com/drzh/D75Gateway
  * the Kenwood TH-D75 IDM §4.5
  * pa7lim.nl

Confidence: **H** = read in code or a capture. **M** = strong inference. **L** = guess.

## 0. Summary

* **The D75 implementation is small and D-STAR-only (H).**
  * It is MMDVM protocol v1, and GET_VERSION returns `E0 12 00 01 "TH-D75 RTM1.00"`.
  * It answers 9 commands. SET_FREQ is ACKed and ignored. SET_CONFIG is ACKed only when the mode-enable byte is exactly 0x01.
  * GET_STATUS returns a constant layout: D-STAR enabled, mode D-STAR, space 127.
  * The radio-to-host frames come from the **DSP in the DV-TX state**: new DSP message class 2 id 0xA3, data in shm 0x80000758. So the D75 runs its vocoder "TX" with RF off.
  * Host-to-radio frames go into **new band-A RX slots at 0x80000D38/D61/D6A**, which the DSP decodes to the speaker.
* **For the D74, the MMDVM side is easy and fully open.** The work is in the radio.
  * The needed pieces exist:
    * the stock DV generator's AMBE ring (already tapped by `xc_block`);
    * the port router (owner byte per port);
    * our mode framers, which already emit whole MMDVM-shaped frames: `dmr_tx_next_burst` 33 B, `ysf_tx_next_frame` 120 B, `nxdn_tx_next_frame` 48 B.
  * The hard parts:
    * **(a) "DV TX with RF off".** The stock D-STAR encoder only runs in DV TX, and terminal mode needs it.
    * **(b) Getting raw D-STAR RX frame bits**, for hotspot mode.
    * **(c) Playing host AMBE on the speaker.** The D74 DSP has no D75-style injection, so we decode it ourselves with mbelib.
* **Recommended order:**
  1. D-STAR terminal mode for BlueDV and MMDVMHost.
  2. D-STAR hotspot.
  3. Our modes in hotspot mode (TX first, since it is frame-queue swaps).
  4. Our modes in terminal mode (framer → host, host frames → our decoders).

## 1. MMDVM serial protocol (what a modem must do)

**Framing (H, MMDVMHost `Modem.cpp:2717 getResponse`, MMDVM_HS `SerialPort.cpp`):**
* A frame is `E0 len cmd payload…`, where `len` counts the whole frame including E0, len and cmd.
* `len == 0` means a long frame: the next byte is length−255 (host side only; MMDVM_HS and the D75 never send it).
* There is no checksum and no escaping.
* MMDVM_HS drops a partial frame after 5 s of silence (`io.getWatchdog() >= 48000`).

**Commands (H, MMDVM_HS `SerialPort.cpp:27-80`):**

| cmd | name | dir | payload |
|---|---|---|---|
| 00 | GET_VERSION | H→M, reply M→H | v1 reply: `[3]=1`, description ASCII (optionally NUL + UDID hex). v2 reply: `[3]=2, [4]=caps1, [5]=caps2, [6]=CPU type, [7..22]=UDID, [23..]=description` (`Modem.cpp:2113`) |
| 01 | GET_STATUS | H→M, reply | see below |
| 02 | SET_CONFIG | H→M | v1: 23 B from MMDVMHost (`setConfig1`, 26-B frame); BlueDV sends 18 B (capture: `E0 15 02 82 01 0A 00 80 80 01 00 80 7E 7E 7E 7E 80 80 80 04 80`). Byte 0 = flags (0x80 simplex, 0x10 debug, 0x01/02/04 rx/tx/ptt invert); byte 1 = mode enables (01 DSTAR, 02 DMR, 04 YSF, 08 P25, 10 NXDN, 20 POCSAG, 40 M17 in MMDVM_HS); byte 2 = txDelay/10 ms; byte 3 = initial state; then levels, DMR colour code @6. v2: 37 B (`setConfig2`, 40-B frame) |
| 03 | SET_MODE | H→M | state: 0 idle, 1 DSTAR, 2 DMR, 3 YSF, 4 P25, 5 NXDN, 6 POCSAG, 7 M17 (MMDVM_HS `Globals.h:38`; upstream MMDVMHost has dropped M17 and uses 10 = FM) |
| 04 | SET_FREQ | H→M | `[0]=0`, rx u32 LE, tx u32 LE, rf level, POCSAG freq. MMDVMHost sends 17 B (12 B if the description starts with "DVMEGA") |
| 0A | SEND_CWID | H→M | text |
| 10/11/12/13 | DSTAR_HEADER / DATA / LOST / EOT | both | header **41 B** (flags 3, RPT2, RPT1, UR, MY, sfx, CRC; no FEC; plain); data **12 B** = 9 AMBE + 3 slow-data bytes, **on-air order, LSB first in each byte, slow data still scrambled**; frame 0 of a superframe carries sync `55 2D 16` in bytes 9..11 (MMDVM_HS `DStarRX.cpp:418-423`, `DStarTX.cpp:407 writeByte`). The modem may append 2 RSSI bytes |
| 18/19/1A/1B | DMR_DATA1/LOST1/DATA2/LOST2 | both | 1 control byte + **33-B raw burst** (with sync/EMB/slot type). Simplex (DMO) uses DATA2 only |
| 1C/1D/1E | DMR_SHORTLC / START / ABORT | H→M | duplex only |
| 20/21 | YSF_DATA / LOST | both | 1 ctl byte + **120-B raw frame** (H→M); M→H also 120 + ctl |
| 30/31/32 | P25_HDR / LDU / LOST | both | 1 ctl + raw 99 B HDR / 216 B LDU (TDU 18 B) |
| 40/41 | NXDN_DATA / LOST | both | 1 ctl + **48-B raw frame** |
| 45..49 | M17 LINK_SETUP / STREAM / PACKET / LOST / EOT | both | 1 ctl + 48-B raw frame (MMDVM_HS only) |
| 50 | POCSAG_DATA | H→M | 17 × u32 batch (TX only; MMDVM has no POCSAG RX) |
| 70 / 7F | ACK `E0 04 70 cmd` / NAK `E0 05 7F cmd err` | M→H | err 1 unknown cmd, 4 bad length/value, 5 no space |
| 80 / 90 / 91 / F1..F5 | serial passthrough / transparent / QSO info / debug | | optional |

**Every MMDVM data frame is raw channel bits.** MMDVMHost does all FEC, interleaving and LC/EMB building for DMR,
YSF, P25, NXDN and M17. The modem only (de)modulates and finds sync. For D-STAR, the modem also does the header FEC and
scrambling, but passes the voice frames raw (H).

**GET_STATUS reply, v1 (H; MMDVM_HS `SerialPort.cpp:127`, MMDVMHost parser `Modem.cpp:908`):**

| byte | content |
|---|---|
| [3] | enabled modes (bits as in SET_CONFIG; M17 = 0x80 in HS) |
| [4] | state |
| [5] | flags: 0x01 TX, 0x02 ADC overflow, 0x04 RX overflow, 0x08 TX overflow, 0x10 lockout, 0x20 DAC overflow, 0x40 CD |
| [6] | D-STAR space |
| [7] / [8] | DMR slot 1 / slot 2 space |
| [9] | YSF space |
| [10] | P25 space |
| [11] | NXDN space |
| [12] | POCSAG space |
| [13] | M17 space (optional; length tells MMDVMHost which are present) |

* v2 moves things up one byte: state at [3], flags at [4], spaces from [6], FM at [13], POCSAG at [14].
* Space units are frames: MMDVM_HS reports D-STAR as `ringspace/13`.
* MMDVMHost sends a D-STAR header only when space > 4, and data or EOT only when space > 1 (`Modem.cpp:1143-1168`).

**Host timing (H, `Modem.cpp`):**
* The host opens the port, waits 2 s, then sends GET_VERSION up to 6 times, with a ~300 ms reply window each and 1.5 s gaps.
* Then SET_FREQ and SET_CONFIG. Each must be ACKed; a NAK aborts the open.
* After that, GET_STATUS every **250 ms**.
* **No status reply for 2 s** → close, then reopen every 5 s.
* The playout timer is 10 ms, so the host sends as fast as reported space allows.
* The MMDVM_HS modem watchdog drops back to idle after 2 s without host traffic (`IO.cpp:115`).
* BlueDV (refconnect capture) opens 115200 8N1 with DTR. Handshake:
  1. GET_VERSION
  2. SET_MODE 0
  3. SET_FREQ (9 B)
  4. SET_CONFIG (18 B)
  5. SET_MODE 1
  6. status polls
* BlueDV TX bursts frames about 5 ms apart, so the modem must buffer. It sends SET_MODE 0 about 5.5 s after EOT. D75Gateway skips the whole handshake over BT and still works.

**Minimal subsets:**

| target | must implement |
|---|---|
| D-STAR only (BlueDV, MMDVMHost D-Star) | 00, 01, 02 (accept any length ≥3, NAK if a non-D-STAR mode is enabled), 03 (0/1), 04 (ACK), 10–13 both directions, ACK/NAK; unknown → NAK. Report real D-STAR space |
| + DMR (simplex) | 1A/1B (DATA2/LOST2), SET_CONFIG colour code, status [7]=10 dummy and [8]=space (MMDVM_HS does this, `SerialPort.cpp:171-181`); 18/1C/1D/1E can NAK or ignore (duplex only) |
| + YSF / NXDN / P25 / M17 | their data + lost commands, status space bytes. M17 needs the MMDVM_HS-style command set (current MMDVMHost has no M17) |
| + POCSAG | 50 = TX pages (we have only POCSAG RX, so skip) |

## 2. What the TH-D75 V1.03 implements (H unless marked)

**Module layout (D75 addresses):**
* UI-task module 0xC002BD6A..0xC002C440.
* State byte **0xC23E5E92**: getter 0xC002C034, setter 0xC002C02A (<10).
* Frames are accepted only in state ≥2 (`c002bd6a`).

| function | what |
|---|---|
| **0xC002BF86** | **command dispatcher**: `cmd = frame[2]` → 00 c002c1b2, 01 c002c1ba, 02 c002c1c2, 03 c002c1dc, 04 c002c1fa, 10 c002c204, 11 c002c21e, 12 c002c24a, 13 c002c25e, else **NAK(cmd, err 2)** (`c002c272`) |
| 0xC002C2D4 | GET_VERSION: reads setting **0x1AD0** (16 B). If it equals "TH-D75" (0xC002C520), it uses "TH-D75 RTM1.00" (0xC002C528). Reply `E0 len 00 01 <desc>` = `E0 12 00 01 54 48 2D 44 37 35 20 52 54 4D 31 2E 30 30` (matches the capture) |
| 0xC002C35C | GET_STATUS: `E0 0A 01 01 01 tx 7F 00 00 00`. Modes = D-STAR, **state always 1**, tx = (state 7..9), **D-STAR space always 0x7F** (no real flow control) |
| c002c1c2 | SET_CONFIG: ACK only if payload[1] (mode enables) **== 0x01**, else NAK(02, 2). Nothing else is read |
| c002c1dc | SET_MODE: ACK for 0 or 1, else NAK(03, 2) |
| c002c1fa | SET_FREQ: ACK, ignored (frequency comes from the radio) |
| c002c27e / c002c2a6 | ACK `E0 04 70 cmd` / NAK `E0 05 7F cmd err` |
| c002c3a2 / c002c3d6 / c002c40e | send DSTAR_HEADER (`E0 2C 10`+41) / DATA (`E0 len+3 11`+n) / EOT (`E0 03 13`) |
| c002c430 | output descriptor `{buf, len, src 0x10, type 6, 0, 0x5F}` → `c004a6f4` (D74 `c00449aa`): type 6 goes to the port in setting **0x1093** (menu 985) only if owner[port] == **5** |

**Host input path:**
1. The Com router `c009e496` (D74 `c008f388`) reads the owner array **0xC23E5D2E** (D74 0xC235E2C6). The new owner **5** → **0xC00D3290** = E0 frame assembler:
   * per-port state 0xC23E5B70[port], buffer 0xC23DC75C + port·255;
   * hunt for E0, then len ≥3, then collect len bytes;
   * max 255; no inter-byte timeout.
2. It posts `c009e3d0(0x10, frame, len, port, kind 5)`.
3. The UI 0xB00102 handler **0xC018DA2E**: kind 5 && state ≥2 → `c002bf86`.

Owner 5 is set by `c009e4fa(5, on)` with port = `c009e368(6)` = setting 0x1093. The port settings are:

| index | setting | use |
|---|---|---|
| 0 | 0x108E | GPS |
| 1 | 0x108F | APRS |
| 3 | 0x1090 | KISS |
| 4 | 0x1091 | DV/DR |
| 6 | 0x1093 | DV Gateway |

**Host → radio (terminal-mode playback):**
* HEADER: `c002c0dc` → `c0024f18` → event **0xED0E01** {1, hdr[41]} to radio task 0xE. State becomes 3.
* DATA: `c002c100`/`c002c11a` → `c0024f58` → **0xED0F01** {1, len≤15, data} (len is clamped to 15).
* EOT and LOST: `c002c148` → `c0024f98` → **0xED1001** {1, 0 = EOT / 1 = lost}. State becomes 5.
* Radio-task handlers (table 0xC017F3xx, handler array idx−0x1000 at 0xC017F604):

| handler idx | address | event |
|---|---|---|
| 0x102E / 0x102F | 0xC0109195 / 0xC0109209 | header |
| 0x1030 / 0x1031 | 0xC010928B / 0xC0109341 | frame |
| 0x1033 / 0x1034 | 0xC01094A5 / 0xC01094ED | end |

* The handlers keep a frame FIFO (`c0103a90` push, `c0103ac4` pop). They write:
  * header 41 B to shm **0x80000D38** (`c00be6a0`);
  * AMBE 9 B to **0x80000D61** (`c00be6ae`);
  * slow data 3 B to **0x80000D6A** (`c00be6c0`; 6 B at 0x80000D6D, `c00be6d8`).
* They then post 0xF61211 to the DSP-ctrl task, which issues class 4/5 (band) DSP commands (`c00be748`/`c00be764`, cmd 0/1) (M).
* These slots sit inside the band-A RX shm block, so the D75 DSP plays the AMBE through its normal RX decoder and speaker path (M).

**Radio → host (mic in terminal mode):**
1. The DSP sends **class 2 id 0xA3** while in the DV-TX states. DSP-ctrl table slots 0xC0142804/08 sit next to 2/0xA0 0xC0142708, 2/0xA1 0xC014275C/60 and 2/0xA2 0xC01427B0 (stride 0x54 = 21 states per id).
2. Handler **0xC00A2690**: payload[0] = 0 → read 41 B from **0x80000758** (`c00bdfb8` reads 64 B), post **0xF61322**. Payload[0] = 1 → 12-B frame at 0x80000758+41, post **0xF61422**.
3. Radio handlers 0x1035/0x1036 (0xC01095B5/0xC01095E7) → UI → `c002bf52`/`c002bf6a` send DSTAR_HEADER/DATA (state 8..9). EOT goes out via `c002bf24`/`c002bf3a` → `c002c1a4`.
4. So the D75 DSP produces ready-made MMDVM D-STAR frames (9 AMBE + 3 slow data) from its encoder in a TX state, with RF off (how the PA is suppressed is not traced, L).

**Other observations:**
* There is no M17/DMR support and no real buffer space.
* Unknown commands get NAK err 2, not 1.
* Long frames (len 0) are not supported.
* The web research found only "Off / Reflector TERM Mode" in the D75 menu. T1 has "Hotspot" at 0xC000A070 next to "Reflector TERM Mode", but no hotspot code path was identified (L).
* The D75 Bluetooth SPP is RFCOMM channel 2 ("/dev/spp/sSerial1" 0xC00C9960, ADR at 0xC00C982C).

## 3. Host apps

| app | requirement | conf |
|---|---|---|
| BlueDV Connect (Android) | Picks the BT device named "TH-D75" (no modem-type selector; the app is "designed for the TH-D75"). Whether it filters on the BT name or checks the version string is unknown. A D74 advertising "TH-D74" may not be listed | H (UI) / L (checks) |
| BlueDV Windows | COM port (USB VCP or BT outgoing COM), "Enable DTR", [SERIAL] + [DSTAR]. D-STAR only via the radio; DMR/YSF/NXDN in BlueDV need an AMBE3000 dongle and never go to the radio | H |
| MMDVMHost / Pi-Star / WPSD | Protocol v1 or v2. GET_VERSION within ~300 ms; ACK SET_FREQ (17 B) and SET_CONFIG (26 B v1); status every 250 ms with a 2 s timeout; any tty works (`/dev/rfcomm0` too, baud ignored). Enabling only D-Star gives SET_CONFIG modes byte 0x01, which is what the D75 accepts. No confirmed D75 + Pi-Star reports | H (code) / L (field) |
| DroidStar | Same handshake as MMDVMHost (GET_VERSION, SET_FREQ, SET_CONFIG, 250 ms status) | M |

For a multi-mode D74 the description string should be our own (e.g. "OpenD74 MMDVM …"). Default to protocol v1 and make a
"TH-D75 RTM1.00" compatibility string a menu option only if BlueDV turns out to require it. v1 makes MMDVMHost assume
every mode is present; v2 would advertise the real caps, but BlueDV's v2 support is unknown.

## 4. Mapping onto the D74

### 4.1 Host port (ARM)

* **Add owner kind 5 to the D74 Com router `c008f388`** (owner array 0xC235E2C6[port], `dv_data_arm.md` §2):
  * wrap the router;
  * when owner == 5, run our own E0 assembler (as in D75 `c00d3290`) in the Com task and hand complete frames to our MMDVM task code.
* Output: `c00449aa` with **type 5 (explicit port)** to skip the 0x1091 lookup. Or write to USB task 9 (`c009413e`) / BT task 0x13 (`c0036b74`) directly.
* Owner write/restore: `c008f454` semantics. Set owner=5 on the selected port when gateway mode turns on; restore 1 (CAT) when it turns off.
* CAT stays on the other port. Our `debugcat.c` must use the other port (same caution as Data Mode).
* Settings: reuse our free settings range (0x10E4..0x10FF) for gateway mode, port and callsign. Add a menu entry via `menu.c`.
* Throughput is trivial:

| mode | data rate |
|---|---|
| D-STAR | 15 B / 20 ms = 750 B/s |
| YSF | 124 B / 100 ms |
| P25 LDU | 220 B / 180 ms |

  USB CDC and SPP both handle this.
* Risks:
  * We must answer GET_STATUS within 2 s even while the UI is busy (do it in the Com task, not the UI task).
  * The BT SPP device name is "TH-D74".
  * Some BlueDV builds may only offer the D75.

### 4.2 D-STAR frames on the D74

**Bit order (H).** Stock DV ring byte = **bit-reverse of the MMDVM byte**:
* `ambe_xcode.c:123-133` bit-reverses each ring byte to get the "air order, LSB-first" bytes that `mbe_decodeDStarDVData` (mbelib-neo `dstar_frame.c`) expects.
* MMDVM uses the same LSB-first air order (`DStarTX.cpp:407`).
* The ring frames are complete 72-bit AMBE-with-FEC frames (xcode Golay-decodes them).

| direction | D74 source / sink | how | conf |
|---|---|---|---|
| **mic → host (terminal), RF → host is §4.3** | stock DV generator ring obj+0x91A (0x1182808E, 6×9 B), read idx 0x1182808C. **Already tapped in `hook.c xc_block` / `TX_VTAP`** | In the hook, on each index change take the 9 B, bit-reverse them, add 3 slow-data bytes, and push to a DSP→ARM queue. Slow data: either our own (ARM-built header/message, scrambled with 70 4F 93, sync `55 2D 16` on frame 0 of each 21) or the stock on-air bytes `*(obj+0x950)[u16 obj+20]` (bit-reversed, already scrambled per `dv_data_dsp.md` §1.3, M). Header: the 41 B the ARM wrote to **0x80000644** (`dv_data_arm.md` §3), sent once at key-up | H (ring) / M (slow data) |
| **host → RF (hotspot TX)** | the same ring | Key up without PTT like Data Mode (`c001985c` → `c00198c6`, PTT source 6, TX type 1) after writing the host header to 0x80000644 (cls0 cmd 0x12). In the hook, overwrite the ring slot the generator will read next with bit-reverse(host AMBE) **after the stock encoder writes it**. Feed slow data by pointing obj+0x950 at our 60-B buffer (bit-reversed host bytes). Underrun → null AMBE `9E 8D 32 88 26 1A 3F 61 E8` (0x11832248, pre-scramble form: check the order). EOT → stock cls2 0x22 + the `dstar_eot.md` fast end (CF/D0 clear) | M |
| **host → speaker (terminal playback)** | no D75-style injection in the D74 DSP | **Decode in our hook:** mbelib-neo `mbe_decodeDStarDVData` → ECC → `ambe3600x2400` synthesis (vendored), then write to the speaker AF slot as our DMR RX does. About 15k cycles/block average (`d75_dsp.md` §2.3). In terminal mode RF RX is off, so our 4FSK front ends can idle and the budget is free. Show the callsign by posting the stock RX events (0xED0102 kind 1 header). Alternative (L): synthesise a GMSK baseband into the band-A discriminator input so the stock receiver and DVSI codec do everything (header display, RX history); this needs our hook to run before 0x1181B5C0 and correct scaling | M |
| **RF → host (hotspot RX)** | the stock receiver decodes the header (kind 0 → 0x80000C10, H) but keeps no tapped per-frame AMBE bits. The "84 B per frame store" read by 0x11816420 is not located | Either (a) locate the 72+24-bit frame buffer in the band-A D-STAR state (obj+4760 = 0x11822408) before 0x118077E0 hands it to the codec (the dual-D-STAR-RX work needs this same tap; share it, do not duplicate), or (b) our own GMSK slicer on the discriminator samples (MMDVM_HS `DStarRX.cpp` is the algorithm: 4800 bps, 10 samples/bit, sync AAB468 / 7650, fuzzy EOT) with the header taken from the stock kind-0 event. Output 12-B frames with sync bytes on frame 0, LOST on sync timeout, EOT on end pattern | M/L |

**"DV TX with RF off" is the key blocker for terminal mode (M).**
* The DVSI encoder runs only while the DSP is in the DV-TX states.
* The D75 does exactly this: its mic frames come from class-2 TX-state message 0xA3.
* On the D74, pressing PTT in gateway mode must start the DSP DV TX (stock cls0 0x12 + key-up `0xF20521`) but keep the PA, T/R switch and PLL unkeyed.
* Candidate: our `trim.c` already owns the TX-on BL **0xC00C561E → 0xC00632C4** and the back-to-RX path 0xC00C5898. Make TX-on skip the RF enable when gateway mode is on.
* The RF enable inside that function still has to be reverse-engineered and verified with a dummy load and a monitor receiver.
* Our own modes use the same stock encoder through the transcoder, so all terminal-mode work depends on this.

### 4.3 Our modes (hotspot and terminal)

**The MMDVM frame equals our internal frame unit for most modes, so the swap points already exist (H, `dmr/*_tx.h`):**

| mode | our TX seam | MMDVM frame | RX change needed |
|---|---|---|---|
| DMR (DMO, slot 2) | `dmr_tx_next_burst(t, out)` (33 B) | DATA2 = ctl + 33 B | `dmr_rx`: after burst sync, emit the 264 raw bits (33 B) + ctl (voice/data sync, seq) before `dmr_voice_cb`; LOST on sync loss |
| YSF | `ysf_tx_next_frame(out[120])` | ctl + 120 B | `ysf_rx`: emit the 120-B frame after FSW |
| NXDN | `nxdn_tx_next_frame(out[48])` | ctl + 48 B | `nxdn_rx`: emit the 48-B frame |
| M17 | `m17_tx_next_frame(int8_t syms[192])` | ctl + 48 B (sync + 368 payload bits) | pack/unpack symbols ↔ bits; `m17_rx` emits frames by sync type (LSF / stream / packet / EOT) |
| P25 | `p25_tx_next_dibit()` | HDR 99 B / LDU 216 B / TDU 18 B | dibit stream from a byte queue (status symbols included in the MMDVM frame); `p25_rx` emits HDU/LDU/TDU raw |

* **Hotspot TX:** replace each `*_next_frame` source with a host queue fed over a new ARM→DSP ring. The renderer, RRC filter, timing and our key-up/rekey logic stay as they are.
* **Hotspot RX:** add a "raw frame" callback in each `*_rx.c` at the sync-locked point, before FEC/decoding.
* **Terminal mode for our modes** (MMDVMHost acting as a network-only "radio" with mic and speaker):
  * TX: run our TX framer as now (D-STAR encoder → xcode → `xq` → framer) with RF off, and send its frames to the host instead of the renderer.
  * RX: push host frames into the decoders at bit level (a new entry that skips the demod), then to the existing vocoder and speaker path.
* **Bit order:** MMDVM packs DMR/YSF/NXDN/P25/M17 MSB-first. Check against our `out` buffers per mode (L until checked).
* **DMR DMO:** MMDVMHost simplex sends MS-sourced sync in DATA2 (L). Our TX must not rewrite sync/CC/EMB in raw mode.
* **SET_CONFIG colour code:** ignore it (raw bursts already carry it).

**ARM↔DSP transport for frames.** Our shram window 0x80001F00..FF is 256 B and already used (TXCFG 0x80001F80, RXCFG
0x80001FC0, walk 0x80001FF0, debug 0x80001F00). That is enough for D-STAR (2 × 12-B frames each way plus indices), but
not for YSF/P25 queues.
* Needs a DDR ring visible to both CPUs. The D75 uses DDR 0xC3D40000 (4 KB) for a similar purpose.
* On the D74, finding a free uncached DDR area is an open item (M/L).
* Flow control: report real queue space in GET_STATUS. Hold at least 5 D-STAR frames (BlueDV bursts) and at least 2 frames for other modes.

## 5. Recommended architecture and phased plan

**Architecture:**
* ARM `mmdvm.c`:
  * port takeover (owner 5) and E0 assembler in the Com task;
  * protocol state machine: version, status, config, mode, ACK/NAK;
  * per-mode queues to and from the DSP over shram/DDR;
  * UI: menu for mode Off/Terminal/Hotspot, port USB/BT, callsign; a status icon.
* DSP `hook.c`: a "gateway" flag that selects, per mode:
  * TX source: stock mic chain or host queue;
  * TX sink: RF renderer or host queue;
  * RX source: demod or host queue;
  * RX sink: decoder or host queue.
* The radio task keeps owning key-up and release through the paths we already use (Data Mode-style PTT source 6, `dstar_eot.md` fast end).

| phase | scope | effort | main risks |
|---|---|---|---|
| 0 | ARM protocol core (§1 minimal D-STAR subset), owner-5 router hook, loopback self-test (echo frames), works with MMDVMHost `Modem` open + 250 ms polls over USB and BT | 1 week | 2-s status deadline; port contention with our debug CAT |
| 1 | **D-STAR terminal mode** (BlueDV Windows, MMDVMHost D-Star): mic → ring tap → host; host → our AMBE 2400 decode → speaker; header/callsign display; **RF-off DV TX** | 3–5 weeks | RF-off TX RE (safety: verify no carrier); DSP cycles of the decode (fine with RF RX idle); BlueDV Connect BT name filtering |
| 2 | **D-STAR hotspot** (MMDVMHost simplex): host → ring injection + slow data + header + keying; RF → host via a frame tap or our GMSK slicer | 3–4 weeks | ring overwrite race with the stock encoder; header CRC (ARM vs DSP); jitter buffer and underrun; coordinate the RX tap with the dual-D-STAR agent |
| 3 | **Our modes, hotspot** (MMDVMHost DMR/YSF/NXDN/P25; M17 needs an M17-aware host): TX queue swap (1 week), RX raw-frame callbacks (1–2 weeks), DDR transport | 3–4 weeks | DDR shared buffer; bit-order per mode; DMR DMO sync/timing vs MMDVMHost expectations; 4FSK RX cycle budget unchanged |
| 4 | **Our modes, terminal** (framer → host, host → bit-level decoder entry) | 2–3 weeks | needs phase 1 RF-off TX; decoders need a bit-level entry |

**Risks:**
* **RF-off TX (safety-critical).** Must be verified with a monitor receiver.
* **CAT port ownership.** The gateway port has no CAT; the D74 needs the other port for our tooling.
* **BT SPP latency.** D75 users report the first connect after power-on sometimes fails on macOS.
* **DSP budget in hotspot mode.** Stock D-STAR RX + our slicer + 4FSK front ends must stay under 139k.
* **Host timing.** MMDVMHost's 2-s inactivity reset; BlueDV's 5-ms TX bursts.
* **Name and version.** Default to our own identity string; offer a D75-compatible string only as an option.

## Open items
* How the D75 keeps the PA off in terminal mode (trace the 0xED0E01 / key-up path to the TX-on function, D75 0xC00D6538 BL).
* D74 location of the per-frame 72-bit RX AMBE buffer (shared with the dual-RX research).
* Free shared DDR for frame queues.
* Whether BlueDV checks the BT name or the version string.
* MMDVMHost behaviour with a v1 modem that NAKs non-D-STAR modes: the user must enable only the modes we support.
