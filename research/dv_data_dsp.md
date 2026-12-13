# Stock DSP: D-STAR slow data and DV Fast Data (TX and RX)

Static RE only (V1.11). Sources: `re/dsp_objdump.txt` (L2), `re/dsp_shram_objdump.txt` (shared RAM 0x8000xxxx),
the ARM image for the shared-RAM slot writers (0xc00a7840..0xc00a7930), and the image's jump tables. Builds on `research/dstar_eot.md`.
Confidence: **H** = read directly from code, **M** = inferred, **L** = guess.

Notation: `obj` = TX generator object 0x11827774. `D` = DV-TX sub-object 0x11827750 (= TX object 0x11827448 + 776; obj = D + 0x24).

## 0. Key numbers

| | value | conf |
|---|---|---|
| Fast-data block, mid-superframe | 2 frames (40 ms): 4 bytes in slow data + 2 x 8 in voice = **20 bytes**, header 0x80+n | H |
| Fast-data block at superframe start | 3 frames (frame 0 sync frame + 1 + 2): 4 + 3 x 8 = **28 bytes**, header 0x80+n (max 0x9C) | H |
| Per superframe (420 ms) | 28 + 9 x 20 = **208 bytes** (= the 208-byte payload buffer); 180 if DSQ is on | H |
| Throughput | 208 B / 0.42 s = 495 B/s = **3.96 kbit/s** gross (3.43 kbit/s with DSQ) | H/M |
| Payload unit from the ARM | up to 208 bytes per cmd (cls2 cmd 0x20); double-buffered | H |

## 1. TX, fast data (mode 4)

### 1.1 Selection (H)
- TX init 0x11804240 reads five enable bytes through 0x11819700: obj+0x2BB..0x2BF = cfg 0x118209EE..0x118209F2.
  - **obj+0x2BE = cfg 0x118209F1 = fast-data enable.**
  - If it is set: mode obj+0x2BA = 4, CF=1. The payload is loaded (len = cfg 0x11820B05, data = cfg 0x11820A35 → obj+0x83F), then B0D=0 and event 0x1181ce20.
  - Init then calls the **fast-data block builder 0x11802240** once and sets the slow-data pointer obj+0x950 to obj+0xA92.
- If the TX message is also enabled (0x2BC), it overrides this for the first superframe: mode 2, D0=1. During that superframe, state 4 in fast-data mode sends the constant 0x11832238 as voice: `77 43 85 13 42 76 4a 8a c3`, which is the bit-reversed form of the scrambled null AMBE `EE C2 A1 C8 42 6E 52 51 C3`.
- Data starts at the next superframe. At the wrap, mode goes 2→4 (GPS 0x2BD takes priority → mode 3 instead).
- The block built at init stays in the buffers, so no data is lost.
- In state 6, the 6-byte slow-data boundary calls 0x11809020 in mode 3 and **0x11802240 in mode 4** (0x11801a78..0x11801a94).

### 1.2 Generator: where the bits come from (H)
- **State 4 (voice, 0x11801d04):** if obj+0x2BE==1:
  - D0==1: the byte is `0x11832238[byte]` (null);
  - otherwise: the byte is `obj+0x95D + 9*frame_no + byte` (**fast-data voice buffer 0x118280D1, 21 x 9 bytes**).
  - The bytes go out MSB-first. Unlike voice, they bypass the AMBE ring (obj+0x91A) and its per-frame FEC/interleave call (0x11819580).
- **State 6 (slow data):** sends `*(obj+0x950)[idx]`; in mode 3/4 that is obj+0xA92 (0x11828206, 60 bytes, one per superframe position).

### 1.3 Block builder 0x11802240 (H unless marked)
Runs at each 6-byte slow-data boundary. Writes the next block's 6 slow-data bytes (at obj+0xA92 + B0A) and its 2 or 3 voice frames (obj+0x95D + 9*B0B):

```
n  = min(B0F, cap)        cap = 28 at superframe start (idx 0/60), else 20
B0F -= n ; if B0F == 0 -> B15 = 1 (last chunk);  if n == 0 -> B0F = 0
buf[0..cap) = payload[B0C .. B0C+n) padded with 0x66 ; B0C += n (reset at 208)
slow[6]  = { 0x80+n, buf0, buf1, 0x80+n, buf2, buf3 }   (header repeated at byte 3; RX checks it there too)
20-byte block:  frame f   = buf4..7  0x02 buf8..11     frame f+1 = buf12..15 0x02 buf16..19
28-byte block:  frame f   = buf20..23 0x02 buf24..27   (the sync frame's voice field: carries the TAIL)
                frame f+1 = buf4..7  0x02 buf8..11     frame f+2 = buf12..15 0x02 buf16..19
then: slow bytes  -> 0x11816380 (XOR 70 4F 93 + bit-reverse, M)
      each voice frame -> 0x11817ae0 (XOR all 9 bytes with 70 4F 93 40 64 74 6D 30 2B @0x11832258, then bit-reverse each byte)
```

Other cases inside the builder:
- **No payload left** (B0F==0): the slow-data bytes are `0x66 x6` and the voice is null AMBE `9E 8D 32 88 26 1A 3F 61 E8` (0x11832248). After scrambling these are exactly the on-air null frame (`EE C2 A1…` / `16 29 F5`).
- **DSQ:** at superframe start, if obj+0x2BF (cfg 0x118209F2) == 1, the first block is instead `C2 cc cc 00 00 00` (0x1181e880, cc = obj+0x2C0 = cfg 0x118209F4) with null voice, and it carries no data (M: that this is DSQ).
- **Test mode:** if obj+0xB10==1, the voice comes from a PN table at 0x11831C90 indexed by B13 (BER test, M).
- **The 9th "fixed" byte (0x02):** byte 4 of each voice frame is constant 0x02 before scrambling (0x66 after). Each frame therefore carries 8 data bytes (H for the code; ICOM rationale unknown).
- **Header flag:** there is no "fast data" bit set by the DSP. The ARM supplies the 41-byte header (flag byte 1 bit 7 "data", M). The DSP signals fast data only through the 0x8n/0x9n slow-data headers.

### 1.4 Buffers and flow control (H)

| addr | field |
|---|---|
| 0x11827FB3 (obj+0x83F) | active payload (copy being sent) |
| 0x11828280 B0C | byte offset into the active payload |
| 0x11828281 B0D | **new payload pending** (set from D+0 bit1 by 0x1180d620 each block) |
| 0x11828282 B0E | active length |
| 0x11828283 B0F | bytes still to send |
| 0x11828289 B15 | last chunk placed |
| 0x1182827E / 7F | B0A slow position / B0B frame index (builder cursors) |
| 0x11820A35 / 0x11820B05 | pending payload (208 bytes) / its length (DSP copy of the shared-RAM slot) |

Refill protocol:
1. The ARM writes data to shared RAM 0x80000681 and the length to 0x80000751, then sends **cls2 cmd 0x20**.
2. The DSP handler 0x80003760 memcpy's 208+1 bytes to 0x11820A35/0x11820B05. Its deferred callback sets D+0 bit1, which becomes B0D=1.
3. At the next 6-byte boundary where **B0F==0**, the DSP reloads: obj+0x83F ← cfg, B0E=B0F=len, B0C=0, B0D=0. It then fires **0x1181ce20 → DSP→ARM class 2, id 0xA1 ("payload taken; send next")**.
4. If no reload is pending and D0==0, CF is cleared and EOT follows (see dstar_eot.md).

So the ARM can keep exactly one 208-byte chunk queued. CF stays 1 as long as chunks keep arriving at superframe wraps (0x11801bb8).

## 2. ARM→DSP commands and config layout (H unless marked)

All D-STAR TX config lives in the shared-RAM cls2 area. It mirrors 1:1 into L2: `0x80000600+x ↔ 0x118209B4+x`. The ARM-side writers are at 0xc00a7866..0xc00a7924 (helper c00a6ad2(dst,len,src)).

| shared RAM | L2 copy | len | content | copied by |
|---|---|---|---|---|
| 0x80000600 | 0x118209B4 | 32 | ? | cls2 cmd 0x00 (0x800038e0) |
| 0x80000620..2F | 0x118209D4..E3 | 4 x 4 | ? | cls2 cmd 0x02 (first u32); **cls0 cmd 0x12** (all) |
| 0x80000630 | 0x118209E4 | 8 | RX/general params (→ 0x1181FEC0+75.., not TX) | cls2 cmd 0x10 (0x800052e0) |
| **0x80000638** | **0x118209EC** | **12** | +0,+1: unknown mode bytes (→obj[0],[1]); +2 **0x2BB slow-data header enable** (M); +3 **0x2BC TX message enable**; +4 **0x2BD GPS/D-PRS enable** (M); +5 **0x2BE FAST DATA enable**; +6 0x2BF DSQ enable (M); +8 u16 DSQ code → obj+0x2C0 (M); +10 u16 preamble bits | cls0 cmd 0x12 |
| 0x80000644 | 0x118209F8 | 41 | TX header | cls0 cmd 0x12 |
| 0x8000066D | 0x11820A21 | 20 | TX message | cls0 cmd 0x12 |
| 0x80000681 | 0x11820A35 | 208 | slow-data / fast-data payload | cls0 cmd 0x12 (initial); **cls2 cmd 0x20** (refill) |
| 0x80000751 | 0x11820B05 | 1 | payload length | same |
| 0x80000754 | 0x11820B08 | 2 | DSP→ARM status u16 | DSP writes (0x800066e0 / 0x80006160) |

Commands (the ARM-side senders are in re/dsp_cmds2.txt, e.g. FUN_c00a6b38(&p, cls, cmd, len)):
- **cls0 cmd 0x12, 1-byte param** (FUN_c00a709c), handler 0x80002a00: the bulk copy above (0x80000620..0x80000753 except 0x630..0x637), then 0x1181e2c0(param) → byte 0x11827440 = min(param, 2), and the deferred 0x1181e280 sets bit2 of 0x11827430. This is the D-STAR TX setup/commit before PTT (M for the semantics).
- **cls2 cmd 0x20, no inline payload** (FUN_c00a7a88): payload refill, see 1.4.
- **cls2 cmd 0x22** (FUN_c00a7a9c): sets D+0 bit0 → CE (0x118280CE) = 1, which ends the TX.

DSP→ARM, class 2:

| id | event | posted from |
|---|---|---|
| 0xA0 | TX started | 0x1181ce40, end of TX init |
| 0xA1 | payload taken | 0x1181ce20 |
| 0xA2 | TX done | 0x1181ce00, generator state 8 |

All three have no payload.

## 3. RX side (H unless marked)

### 3.1 Slow-data parser
The parser sits in 0x11800480..0x11801200; RX object = a10, band byte at +0x14FC.
- It descrambles each 24-bit slow-data word with 0x704F93 (0x11800654..0x11800674).
- It then dispatches on the header type nibble:
  - first half of a 6-byte block: table 0x11833338, types 3..9;
  - second half: table 0x11833354, types 3..12.

| type | 1st half | 2nd half |
|---|---|---|
| 3 GPS | 0x11800aa4 | 0x11800fc0 |
| 4 message | 0x11800ba8 | 0x118010e4 |
| 5 header | 0x11800b30 | 0x11800f00 |
| **8 fast data (n≤15)** | **0x118008d0** | **0x11800d60** |
| **9 fast data (n 16..28)** | **0x118006d8** | **0x11800ca4** |
| 0xC squelch | n/a | 0x118010b2 |

- **Fast data:** the handlers take the 2 data bytes of each slow-data half plus the voice-frame bytes (0x11816420 copies them out of the 84-byte-per-frame RX frame store) and append them to **RX obj+0xD3D** at write index obj+0xE15. Other fields: obj+0xE14 = block count (≤10), obj+0xE16 = "fast-data unit ready". Exact skipping of the 0x02 byte and of the header: M.
- **GPS/D-PRS:** buffer obj+0xCE2, length obj+0xE0E, ready flag obj+0xE17.
- **Reporting:** at 0x11800438..0x11800470 and again at 0x11801800..0x11801830 (sync/superframe boundary and end of stream, M), it calls **0x11812a00(kind, src, len, band)**.

### 3.2 0x11812a00: copy to the ARM-visible struct and post the event
Band A struct is at 0x11820B54; band B is the same layout at 0x11820C8C.

| kind | meaning | copied to (A) | shared-RAM slot (A / B) |
|---|---|---|---|
| 0 | RF header (from 0x118115cc) | 0x11820B58, 41 B | 0x80000C10 / 0x80001010 |
| **1** | **fast data** (RX obj+0xD3D) | 0x11820B95, len → 0x11820C65 | **0x80000C4D**, len 0x80000D1D / 0x8000104D, 0x8000111D |
| 2 | GPS/D-PRS slow data (obj+0xCE2) | same 208-byte area | same |
| 3 | TX message, 20 B | 0x11820B81 | 0x80000C39 / 0x80001039 |
| 4 | header received in slow data, 41 B | 0x11820B58 | 0x80000C10 / 0x80001010 |

Event path:
- 0x1181fd80 (band A) or 0x1181fd60 (band B) → 0x80002be0 / 0x80002c80. These post a deferred callback through 0x80004540, with a 16-byte argument whose byte 0 = kind.
- The callback (header 0x80003b80, payload 0x80003260, message 0x80003a00) memcpy's the L2 struct field into the slot.
- It then sets the mailbox **0x80000080**: [0] = class (**4 = RX band A, 5 = band B**), [1] = **0xA4**, [3] = 1 (payload length).
- The queue runner 0x11806618..0x118066a0 calls the callback, then copies the 16 argument bytes to **0x80000084**, so **payload[0] = kind**. It finishes with 0x1181fe00 (L1D writeback) and 0x1181fde0 (sequence byte, valid bit, CHIPSIG).

Other RX messages:
- **0xAA** (0x80003360): 4 x u16 from 0x11820C68.. → 0x80000D20 (written by 0x11812b00(kind 0..3, value, post)).
- **0xA3** (0x80003ac0): u16 struct+0 → 0x80000C0C.
- Their meaning (sync/BER/status) is not traced (L).

## 4. Assessment for a general data pipe

**RX injection: feasible, low effort (M).** To deliver bytes to the ARM as "received D-STAR fast data":
- Call the stock **0x11812a00(a4=1, b4=src, a6=len≤208, b6=band)** from the hook. It copies to 0x11820B95 and runs the normal post path, so the ARM gets class 4/5, id 0xA4, kind 1, with data in 0x80000C4D and the length in 0x80000D1D.
- The stock D-STAR RX calls it from the same Swi, so the context matches.
- Call it at most about once per 420 ms. Do not overlap with our `mb_send`: the queue runner writes the same 0x80000080/84 mailbox, so keep our "quiet" check.
- Probably send kind 0 (a 41-byte header with the data flag) first. Whether the ARM accepts kind 1 without a stock-decoded D-STAR call in progress, and how it forwards it (USB/BT, the "Fast Data" log column), is on the ARM side (other agent).
- Kind 2 (GPS) uses the same slot. Kind 1 is the one to fake.

**TX capture: feasible (M).** Keep the band in DV mode with fast data enabled (cfg byte 0x8000063D = 1), so the stock generator keeps running and pacing. Our hook already overwrites the modulator output. Tap the bytes in one of two ways:
- (a) On each B0D 1→0 transition (= 0xA1 event), read **obj+0x83F (0x11827FB3), length B0E (0x11828282)**. That is the whole chunk the ARM just handed over.
- (b) Read the pending copy at 0x11820A35/0x11820B05 when B0D (0x11828281) becomes 1.

Flow control then stays stock: the ARM gets 0xA1 when the generator takes the next chunk, at about 3.96 kbit/s.
- If our mode is slower, hold back the refill. Keep B0F (0x11828283) non-zero, or delay clearing B0D, until our modulator has drained the chunk.
- If our mode is faster, nothing is needed.

End of TX: cls2 cmd 0x22 → CE → stock EOT/0xA2 path. The fast-drop trick in dstar_eot.md applies.

**Intercept points summary:**

| purpose | address |
|---|---|
| config bytes | 0x118209EC..F7, especially 0x118209F1 = fast data |
| payload in / pending | 0x11820A35 / 0x11820B05 / B0D 0x11828281 |
| active payload | 0x11827FB3, len 0x11828282 |
| on-air fast-data voice buffer | 0x118280D1 (21 x 9) |
| on-air slow-data buffer | 0x11828206 (60 bytes) |
| TX events | 0x1181ce20 (0xA1), 0x1181ce00 (0xA2), 0x1181ce40 (0xA0) |
| RX inject | 0x11812a00 |
| mailbox | 0x80000080 / 0x80000084 |

Open: the ARM's handling of 0xA4 kind 1 and the USB/BT forwarding (ARM agent). Absolute address of the RX object (only its offsets were traced). Exact byte order of the RX reassembly into obj+0xD3D.
