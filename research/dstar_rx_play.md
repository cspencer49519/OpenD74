# D-STAR terminal-mode playback on band A through the stock receive path (static RE)

Goal: host (BlueDV / MMDVMHost) D-STAR header + AMBE frames, already received by `dmr/arm/mmdvm.c` and staged to the DSP
through the 0x80001F40 ring (`hook.c` `hs_tick` / `hs_deliver`), are played on band A and shown (caller pop-up,
RX history) exactly like an RF call, with no carrier present.

Static analysis only (V1.11 ARM, DSP "Ds1.07.00R00"). Nothing was built, flashed or run.
Confidence: **H** = read in code/data, **M** = structural inference, **L** = guess.
Sources: `re/dsp_objdump.txt` (L2), `re/dsp_shram_objdump.txt`, `re/dsp_ddr_objdump.txt`, the L2 image
`re/v111/02_DATA_00E0_00e00000.bin` (file offset 0 = 0x11800000), the ARM image + `research/scratch_arm/all2_annot.c`,
the capture `dstar_rx_msglog.txt` (scratchpad), and `research/dual_dstar.md`, `dv_data_dsp.md`, `arm_modes_ui.md`, `beep.md`.

## 0. Summary

* **Audio (A):** call the stock decode-post routine **0x1181FE80** (→ 0x8000A620) for band A from `dstar_dec_a`, with our own
  28-byte template whose word 0 points at **72 int16 soft bits** (value 10 = bit 1, 3 = bit 0) in **MSB-first order of the
  MMDVM bytes**. Then run the stock 8 kHz→16 kHz tail (4 calls) and return 1. The vocoder task decodes into band A's PCM ring
  and the stock receiver copies the result into band A's mixer input 0x11820F50. **Bypass the stock 0x118077E0 for band A**
  while terminal mode is active (two callers of 0x8000A620 per block would drain the ring twice as fast). (H, except the
  filter-call argument meaning, which is copied verbatim from stock: H for the sequence)
* **Bit order proof (H):** the stock lost-frame substitute at **0x11830A60** (72 × int16) decodes (10→1, 3→0, MSB first) to
  exactly `9E 8D 32 88 26 1A 3F 61 E8` = MMDVMHost's `NULL_AMBE_DATA_BYTES`. No descrambling, no deinterleave, no bit reversal of
  MMDVM bytes is needed; the DVSI library does FEC/PN/deinterleave. (The stock receiver itself stores on-air bits and then
  reverses each group of 8 with 0x118196A0, which yields the same MSB-first-of-MMDVM-byte order.)
* **Signalling (B):** three stock DSP event posters from the same context: **A0** `0x1181B000(0, 0)` (call start),
  **A4 kind 0** `0x11812A00(0, hdr41, 41, 0)` (header → shm 0x80000C10 → caller pop-up), **A1** `0x1181CBE0(0)` (end → RX history,
  AF close). Optional: A4 kind 3 (20-char message), kind 2 (GPS/D-PRS). (H for the posters and ARM handlers)
* **Speaker (B.3):** the ARM opens band A's AF (audio task 0xd, amp GPIO 0x33 + per-band DSP mute flag) when the DV module's AF
  getter **0xC00EB640** says "open". With **no carrier** (busy byte = 2) it opens as soon as A0 has set the DV-active flag
  (DSQ off or matched). It is **not** gated by S-meter or RF squelch-open; only by busy ≠ 0 (M: should be 2 with no signal).
  A1 with busy == 2 clears DV-active → AF closes. (H for code, M for the runtime busy value)

## A. Audio path

### A.1 Decode post 0x8000A620 (shram; L2 entry 0x1181FE80 = tail jump) (H)

Stock call at 0x118055BC (end of every 0x11805240 call, i.e. every block, both bands):
```
n = 0x1181FE80(a4 tmpl = D+3608, b4 pcm4 = D+5374+band*8, a6 newstream = D[3636], b6 newframe = *(u32*)(D+3640),
               a8 type = 1 (decode), b8 adj = st+22 (s16, time-stretch), a10 band)        // returns 4
C prototype: int post(void *tmpl, int16_t pcm[4], int newstream, int newframe, int type, int adj, int band);
```
Body (channel `ch = 0x80007228 + band*2940`, 9 slots × 324 B, ch[2916+i] status, ch[2925+i] sample count,
ch[2934] write idx, ch[2935] read idx, ch[2938] adj):
1. `newstream == 1` → 0x8000B5E0(band): ring reset (wi = 0, ri = 8, counts 160, status). D[3636] is 1 only on the first
   0x11805240 call after a stream reset (0x11812E00 sets it, 0x118056E4 clears it).
2. `adj != 0` → ch[2938] = adj.
3. `newframe == 1` and ring not full: copy the 7-word template to the stack and post a 32-byte message to the vocoder mailbox
   `*(b14+120)` (0x8000C180 → 0x11813700):

   | msg (handler view) | content |
   |---|---|
   | +0 | tmpl w0: pointer to the 72 soft bits (read later by the vocoder task) |
   | +4 | PCM slot `ch + wi*324` (filled) |
   | +8 | status byte `ch+2916+wi` (vocoder writes 2 = done) |
   | +12 u16 | samples per half = 80 + ch[2938] (adj), ch[2938] then cleared |
   | +16 | tmpl w4 flags: bit31 → c2012140 path + 72-bit table entry; bits 2-3 → decoder flags. Stock = **0x80000000**, set by 0x11812E00 and never cleared (only three refs to D+3608 in L2) → constant for the whole stream (M for meaning, H for value) |
   | +20 | tmpl w5: pointer to a u16 the decoder writes (first FEC output of c2011A2C; quality/error figure, L) |
   | +24 u16 | channel = band (decoder context 0xC2019BA8 + band*4072) |
4. Pull 4 samples (8 kHz) from the ring into `pcm4` (0x8000B440: slot status 3 → copy, else zeros = silence on underrun);
   returns 4.

Stream start (H): the stock stream reset **0x11812E00(D)** (D = st+200 = 0x118224D0 for band A; called from the sync
paths in 0x11807AE0 and 0x1180F974) clears the template, sets w4 = 0x80000000, D[3636] = 1, and posts a **vocoder type-3
message** through 0x1181FD00 → 0x8000BDE0 (7-word body: w0 = flags with bits 0-1 set, w3 high half = 4, w4 low half
(+16) = band). Handler 0xC2024E40: bit1 → decoder state reset of context `band` (c2014BFC(ctx+48), c20121DC(ctx+8));
bit31 → c2024F40. So each stream starts with a decoder reset.

Vocoder decode (type 1, 0xC2024680): if ctx+4 == 1 the input is packed u16 MSB-first (table 0xC20250E0: 4 words + 8 bits);
otherwise (the D-STAR RX case) it copies **72 halfwords** (0x1181A7C0) from msg+0 into ctx+3928 and runs the DVSI soft
decoder; 2 × 80 samples to the slot; status = 2. (H)

### A.2 Frame format (H)
```c
/* f = 9 AMBE bytes as in the MMDVM DSTAR_DATA payload (bytes 0..8) */
for (i = 0; i < 72; i++) soft[i] = (f[i >> 3] >> (7 - (i & 7))) & 1 ? 10 : 3;
```
Equivalent from the stock TX-ring order (bit-reversed bytes): `(ring[i>>3] >> (i&7)) & 1`. 10/3 are the values the stock
uses for its own substitute frame (0x11830A60); real demod values are 0..15 (0x11817960: `round(64.5*(x+0.132))-1`, ≥8 = 1).
Null/silence frame for underruns: `9E 8D 32 88 26 1A 3F 61 E8` (identical to 0x11830A60). Slow-data bytes 9..11 are not
part of the decode.

### A.3 Output tail (copied from 0x118077E0, 0x11807A6C..0x11807AB8) (H)
```
0x1181C8C0(float tA[], const int16_t pcm4[], 4)          // int16 -> float
0x118193A0(float tB[], const float tA[], 2, 4)           // x2 upsample (dst, src, factor, n)
0x1181A940(st + 5648, float tA[], const float tB[])      // interpolation filter; state 0x11823A18 for band A
0x1181AA40(float out[8], const float tA[], 0.70794f /*0x3F353BEF*/, 8)   // gain, out = arg 2 of 0x118077E0
return 1                                                 // receiver 0x1180B9E0 copies out[0..7] -> *(obj+16) = 0x11820F50
```
Stock buffer sizes: tA = 24 floats (sp+8), tB = 24 floats (sp+104). 0x118077E0 returns D[5401] ("voice active"); returning 1
is what makes the receiver replace the FM AF in obj+16. The receiver only calls `dstar_dec_a` when obj+5 == 2 (D-STAR mode)
and 0x1181BC40(0) (byte 0x11827438 == 3, band RX running; not squelch). (H)

### A.4 Minimal hook code (band A, terminal mode)
```c
#define VOC_POST ((int  (*)(void *, int16_t *, int, int, int, int, int))0x1181FE80u)
#define S16TOF   ((void (*)(float *, const int16_t *, int))0x1181C8C0u)
#define UPS2     ((void (*)(float *, const float *, int, int))0x118193A0u)
#define IFILT    ((void (*)(void *, float *, const float *))0x1181A940u)
#define GAINF    ((void (*)(float *, const float *, float, int))0x1181AA40u)
static int16_t t_soft[9][72];          /* ring: the vocoder task reads w0 after the Swi; >= 3 entries needed, 9 = PCM ring */
static uint32_t t_tmpl[7]; static uint16_t t_res;
static int t_w, t_pend, t_new, t_call;  /* hs_deliver(): fill t_soft[t_w], t_pend = 1; call start: t_new = 1 */

/* in dstar_dec_a(), when st == 0x11822408 && terminal active: */
int16_t pcm[4]; float a[24], b[24];
if (t_new) ((void (*)(void *))0x11812E00u)((char *)st + 200);   /* stock stream reset: decoder reset msg (type 3) */
t_tmpl[0] = (uint32_t)t_soft[t_w]; t_tmpl[4] = 0x80000000u; t_tmpl[5] = (uint32_t)&t_res;
VOC_POST(t_tmpl, pcm, t_new, t_pend, 1, 0, 0);       /* exactly ONE 0x8000A620 call per block for band A */
if (t_pend) { t_pend = 0; t_w = (t_w + 1) % 9; }
t_new = 0;
S16TOF(a, pcm, 4); UPS2(b, a, 2, 4); IFILT((char *)st + 5648, a, b); GAINF(out, a, 0.70794f, 8);
return 1;                                            /* outside a call: return 0 (or the stock call when not terminal) */
```
Pacing: one post per 40 blocks (20 ms); `hs_tick` already delivers one frame per 20 ms after a 60 ms prebuffer. Post the null
frame on an underrun so the decoder sees continuous frames. Volume: same as RF D-STAR (stock gain + ARM volume/balance).
Cost: saves the ~12k-cycle 0x118077E0 call; the DVSI decode runs in the vocoder task as for RF.

Hook interplay: `mute_update()` may zero the speaker if band B carries one of our modes while band A (no RF, idle_run high)
counts as squelched; treat band A as "other_on" while a terminal call is active. (H for the hook logic)

## B. ARM signalling

### B.1 The capture, message by message (class 4 = band A; header byte 3 = payload length)

DSP→ARM path: L2 wrapper → L2 trampoline → shram poster (copies ≤2 payload bytes, queues a deferred callback through
0x80004540) → Swi queue runner 0x11806618 → callback writes mailbox 0x80000080 {class, id, seq, len} + payload 0x80000084.
ARM: DSP-control task (0xf) dispatcher c00c2cc8, table `*(0xC011EA40 + class*8)` row (cmd-0x80)*0x54, **column = DSP-task
state** (only column 6 is populated for class 4/5) → handler → event 0xF6xxy2 to radio task 0xe (y = 1 band A, 2 band B) →
radio-task state 2 table (0xC014C8E0, handlers 0xC014CBD0) → `c00cb9d8` → DV module event → **DV sub-SM** (per band
0xC235D714+b*8; states 0xC0153680, handlers 0xC0153698) → then `c00cbcae` re-evaluates the AF (B.3). (H)

| # | msg | DSP sender (L2 wrapper ← call site) | shm | ARM (0xf → 0xe → DV SM) | effect |
|---|---|---|---|---|---|
| 3,8,11,15,34 | A7 len2 u16 (0x0BB8, 0x0BE8) | 0x1181AEC0(val, band) ← 0x1180E804 / 0x118167B8 / 0x118194D0 (inside 0x118077E0) | — | c00938e4: 0xC235DE9C[b] = val, S-meter display (c0063398/c00633a0), F60E11 → c00c98ce (debug only if < 3000) | S-meter; 3000 ≈ floor (M) |
| 4,9 | AD len0 | 0x1181CB60(band) ← 0x11817A20 in 0x118179E0 (D+5410 counter ≥ 4800, latch D[5408]) | — | c00939ee in task 0xf directly: c00c55ce → 0xC235D574[0x1c+b] = 0, c00c51da (DSP-task bookkeeping) | RX timeout/idle housekeeping (L) |
| 10,16,20,23,26,29,31,33 | AA len1 {kind} | 0x11812B00(kind, u16, band, post=1) ← 0x11807C4C.. (sync paths), 0x1180F990, 0x118014D4 | u16 @0x11820C68+2k → 0x80000D20+2k | c00939b4 requires **len 0** → **ignored** (H) | none |
| 12,14 | AC len0 | 0x1181CC20(band) ← 0x11807D90 (sync search fail) / 0x1180F9E0 (no frame sync after header, latch D[39]) | — | c0093780 → F61111 → h 0xd → DV st 0/1: c00eedf4/c00eedce: c00ebbba(1), c00ebd74(0) flags | "not D-STAR / sync failed" (M) |
| 17 | **A0 len1 {01}** | 0x1181B000(v, band). v = 0 ← 0x1180F980 (frame sync before a header); v = 1 ← 0x11807D54 / 0x1180140C (late entry from voice sync) | — | c0093748 → F60212 {v} → h 0xe → DV st 0 c00efd10 / st 1 c00ef894 / st 5 c00efab8 → **state 2** | DV-active 0xC2352A19 = 1, UI E00802 (busy LED) + ED0002 (RX start, c00173e8), timer 0x3D (header wait, 0x14), AF re-eval → **open** |
| 18 | A3 len1 {05} | 0x11819640(kind, u16, band) ← 0x11801334 (slow-data DSQ block `C2 cc cc`) | kind 5: u16 → 0x11820B54 → **0x80000C0C** (callback 0x80003AC0) | c00937ae → F60312 {0, kind} → DV st 2 c00eee4c: kind 5 = code-squelch code check (c00eb794) → E30002/E00902, ED0102 kind 4; kinds 0/1 → ED0402; 2-4 debug only | digital code squelch |
| 19,32 | A4 len1 {03} | 0x11812A00(3, msg, 20, band) ← 0x11800C38/0x11800F70 (message complete), 0x118017D8/0x11801824 (flush) | **0x80000C39** (20 B) | c00eee4c kind 3: only if header received (0xC2352A1E == 0) → ED0102 kind 2 (message) | TX message line (not shown in this capture: no header) |
| 21,24,27 | A4 len1 {02} | 0x11812A00(2, gps, len, band) | **0x80000C4D**, len 0x80000D1D | kind 1/2 → ED0202 {b, len, data} | D-PRS / fast data |
| 35 | **A1 len0** | 0x1181CBE0(band) ← 0x11800498 (end pattern) | — | c00937fa → F60412 → DV st 2 c00eebb0 → state 1 | ED0302 {b,1,..} (end: c0017524 → RX history c0018b38, SD log c0018ed4), E30002 {b,0,1}, busy==2 → DV-active = 0 → AF **close** |
| (—) | A2 len0 | 0x1181CB80(band) ← 0x11801880 (loss) | — | F60512 → c00ee240: same as A1 with reason 2 | end by loss |
| (—) | A4 {00} | 0x11812A00(0, hdr, 41, band) ← 0x118115CC (header CRC OK; CRC fail → AF {2} via 0x1181AF00) | **0x80000C10** (41 B) | c00eee4c kind 0 (only in DV state 2) | caller pop-up (B.2) |

Missing A4 {00} in the capture: the call was caught by late entry (A0 {01}: frame SM synced on voice frames, the header was
lost right after our own TX). Without a header the ARM shows no caller and drops the message (A4 {03}). (M)

### B.2 Header → caller pop-up / RX history (H)
* The header reaches the ARM only as **A4 kind 0** (RF header, slot 0x80000C10) or **A4 kind 4** (header rebuilt from slow
  data, same slot; used only if no RF header was seen, 0xC2352A1E == 0x5F). Layout = MMDVM DSTAR_HEADER: flags[3], RPT2 @3,
  RPT1 @11, UR @19, MY @27, sfx @35, CRC @39. The ARM does not check the CRC.
* c00eee4c kind 0: read 41 B (c0060e0e → c00a7ed2), if 0xC2352A1E == 0x5F: mark header received (c00ebb42(0)), store UR
  (c00ebbf4), post **ED0102 {band, kind 1, MY, sfx, RPT1, RPT2, UR, EMR(flag bit3), BK(bit5), flags&7}** to the UI, run the
  callsign-squelch check c00eb1d8(UR) (→ E30002 open / E00902), stop timer 0x3D.
* UI ED0102 → c0017422: c00186c0 stores the callsigns, c0019192(band, 1) shows the break-in pop-up (subject to the display
  settings). RX history and SD log are written at the end, on ED0302 (A1/A2) → c0017524 → c0018b38 / c0018ed4.
* A4 kind 0 is handled **only in DV state 2**, so it must follow A0 (the stock order: A0 at frame sync, then the 660-bit header).

### B.3 Speaker / AF open and close (H for code, M where marked)
* AF control = radio task → `c00ce4e2(b, ·, af)` (state 0xC235D694 + b*8: +1 current AF, +4 must be nonzero) → `c00ce5f4` →
  open `c00ce6b2` = **0x00D10801 {0x5F|0, band-1}**, close `c00ce6e4` = **0x00D10A01 {band-1}** → audio task 0xd (sources
  3/4/5) → amp power GPIO 0x33, unmute GPIO 1 (timer 0x21 warm-up), per-band DSP mute → cls1 cmd 0x08 → 0x1182088D (beep.md).
* After every DSP event the radio task calls the DV module's AF getter (vtable 0xC0162F78 +8 → **c00eb640**) unless the
  handler set result[1]; A0, A1, A3/A4 handlers leave it 0, so the AF is re-evaluated right after each of them.
* c00eb640 (band index b = 1 for A): busy = byte **0xC235CFA8 + b*0xC + 1** (A: **0xC235CFB5**), written by the squelch event
  F20302 (c00ef634: carrier → 1, no carrier → 2; reset to 0 by c00ea89a on frequency/band change):
  - busy 0 → returns 0 = **no change** (AF stays closed);
  - busy 2 (no carrier) → open iff DV-active (0xC2352A19) == 1 and (EMR byte +7 == 0, or DSQ off, or DSQ matched);
  - busy 1 (carrier) → open iff DV-active and header received (or header-wait expired), DSQ ok;
  - also requires not transmitting (c00c888e) and 0xC235CFA8+b*0xC+9 == 0x5F.
* **So with no carrier the AF opens on A0 alone** (DSQ off). It is not gated by the S-meter. A1 with busy == 2 sets
  DV-active = 0 and the getter returns 2 → close. (H code; **M** that busy is 2, not 0, on an idle channel: the squelch SM
  c009262c reports "closed" once after a reset because 0xC235D958+b*8+3 starts at 0.)
* Fallback if busy is 0 on the radio (peek 0xC235CFB5): write 2 there before posting A0 (benign race with the radio task;
  or set it from task 0xe context). Do not fake F20302 with carrier = 1 (it moves the DV SM to substate 1 and clears
  DV-active).
* DSQ: callsign/code squelch on band A applies as for RF (UR check at A4 kind 0).

### B.4 Minimal ordered sequence (DSP side, from `dstar_dec_a` / `hs_tick`, band = 0)

Precondition: band A in DV (or DR), stock 0x118077E0 bypassed for band A from now until the end, ARM DV SM in state 0/1.

| step | when | call / write |
|---|---|---|
| 0 | ARM, on DSTAR_HEADER | write the 41-byte host header to **0x80000C10** (band-A header slot; the bypassed stock receiver never writes it), then start the call in the HS ring (already `term_header()`) |
| 1 | DSP, new call seen | `0x11812E00(0x118224D0)` (stream/decoder reset, no ARM event), then `0x1181B000(0, 0)` → **A0 {00}** (state 0→2, DV-active, ED0002, AF open) |
| 2 | next block | invalidate 0x80000C10 (41 B), copy to a DSP buffer, `0x11812A00(0, buf, 41, 0)` → **A4 {00}** (copies back to 0x80000C10, caller pop-up, DSQ check) |
| 3 | every block | `VOC_POST(..., newstream = 1 on the first block only, newframe = frame staged, 1, 0, 0)` + tail (A.4), return 1 |
| 4 | optional, per superframe | message: ARM writes 20 chars to **0x80000C39** (descrambled slow data, type 0x4n), DSP `0x11812A00(3, msg, 20, 0)`; GPS: 0x80000C4D/len 0x80000D1D, kind 2 |
| 5 | DSTAR_EOT, after the last frame played | `0x1181CBE0(0)` → **A1** (ED0302 → RX history, AF close). DSTAR_LOST / host timeout: `0x1181CB80(0)` → **A2** |
| 6 | after A1 | return 0 / resume the stock 0x118077E0 for band A |

Alternative (M): the ARM can post the same radio-task events itself after writing the shm slot: **0x00F60212 {0}** (A0, len 4),
**0x00F60312 {1, 0}** (A4 kind 0, len 4), **0x00F60412** (A1, len 0) to task 0xe (private MSG_ALLOC_W, as beep.md B1). The
radio handlers check only `c00c8730() == 2`; the 0xf-task's DSP-state column check is skipped, so only do it while band A is in
normal DV RX.

Do **not** send / do:
* class 2 A0/A1/A2 (TX started / payload taken / TX done; DSP-task state 10 only) — TX state machine.
* AD (DSP-task RX bookkeeping c00c55ce/c00c51da), AC (DV flags), AB (→ ED0702), AF (header CRC status → F610), A3 kinds 0/1
  (→ ED0402) unless the host stream really carries them; A3 kind 5 only for a real DSQ code. AA is ignored anyway.
* A4 kind 0 before A0 (dropped in DV state 0); A1 before the last frame has played (closes the AF).
* Two 0x8000A620 callers for band A in the same block (stock 0x118077E0 + ours): double drain and stock posts from noise.
* 0x11812E00 posts no DSP→ARM event (0x1181FD00 is the vocoder type-3 post), so calling it at call start (decoder reset,
  as stock) and once more before resuming the stock receiver is safe and recommended (M for "needed", H for what it does).
* Mailbox: stock posters are queued (safe from this context). Our direct `mb_send` (0x61 refill requests) bypasses the queue;
  keep it out of blocks in which a stock event was just queued (M risk of clobbering).

## C. Verification plan (peeks; no new code paths)
* Idle band A, no signal: 0xC235CFB5 (busy A) = 2? 0xC235D69D (AF state A) = 2? 0x11827438 = 3?
* During a host call: 0xC2352A19 = 1, 0xC2352A1E = 0 (header), 0xC235D69D = 1, DSP 0x1182088D ≠ 0; `t_res` per frame; band-A
  PCM ring 0x80007228 write/read idx (+2934/+2935) advancing at 50/s.
* Feed the null frame first: must be silent (a wrong order would be noise). Then a parrot/echo stream.
* Regression: plain FM and RF D-STAR on band A after the call (stock 0x118077E0 resumes), and band B D-STAR during a call.

## D. Open points
* Exact meaning of template flag bit31 (FEC-format vs init; stock keeps it set) and of the decoder result u16 (L).
* 0x1181A940 argument roles (out, in) — only copied from stock (sequence H).
* busy byte after power-on/frequency change on a dead channel (M), and behaviour with squelch fully open (busy = 1 → needs
  the header, which we send).
* D75 equivalent (0x80000D38/0x80000D61 + cls4/5 cmd 0/1) was not traced; the D74 cls4 cmd 0x01 (shm 0x80000D34) only sets a
  flag bit in the band's D-STAR state (0x1181CCA0) — not a playback input.
