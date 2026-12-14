# D-STAR hotspot mode on band A: DSP side (host AMBE → RF, RF → host)

Static RE only (DSP "Ds1.07.00R00", V1.11 image). Nothing was built, flashed or run.
Sources: `re/dsp_objdump.txt` (L2), `re/dsp_shram_objdump.txt`, L2 image `re/v111/02_DATA_00E0_00e00000.bin`,
`dmr/dsp/hook.c` (tx_common, term_tx_tap, hs_tick, dstar_dec_a), `dmr/arm/mmdvm.c`, and the notes `dstar_eot.md`,
`dv_data_dsp.md`, `dstar_rx_play.md`, `dual_dstar.md`, `mmdvm_modem.md`.
Confidence: **H** = read in code/data, **M** = structural inference, **L** = guess.

Notation: `obj` = DV TX generator object 0x11827774; `Dt` = DV-TX sub-object 0x11827750 (= obj − 0x24, arg a4 of
0x1180D620); `D` = RX frame/bit object (band A 0x118224D0, band B 0x11824F98; = st + 200).

## 0. Summary

* **The AMBE ring is not written by the encoder (H).** The vocoder task writes the DVSI encoder output into a separate
  **10-entry FIFO at obj+0xB22 (0x11828296)**. The **generator itself** copies FIFO[rk] into ring[idx] at each voice-frame
  boundary, bit-reversing every byte (0x11819580). The ring is a one-frame staging buffer.
* **Injection point (H): write the host frame into FIFO[rk] (rk = byte 0x11828295) from `tx_common`, every block.** At
  the next frame boundary the stock copy puts it on air. The encoder writes about 3 slots ahead of rk, so there is no race.
  Optionally switch the stock encoder off (u32 0x11828324 = 0): then nothing else writes the FIFO at all.
  FIFO byte order = **MMDVM order** (null = `9E 8D 32 88 26 1A 3F 61 E8`, 0x11832248). Ring order is the bit-reverse
  (`79 B1 4C 11 64 58 FC 86 17`).
* **Slow data (H):** state 6 sends `*(obj+0x950)[obj+20]` MSB-first, with no scrambling. Point obj+0x950 at our own
  60-byte buffer every block, filled with `brev8(host byte)`; the host bytes are already scrambled. The generator inserts
  the sync `AA B4 68` (= brev of `55 2D 16`) itself after frame 0 (state 5). The frame number u16 obj+30 is ours to set.
* **End (H):** set CE=1 when the last host frame is loaded, and hold CF=D0=0. EOT follows that frame's voice
  (`dstar_eot.md`). The stock state-8 event 0xA2 then reaches the ARM.
* **RX tap (H/M), no new patch needed for voice and slow data:** poll band A in `dstar_dec_a` around the stock 0x118077E0
  call:
  * frame-ready u32 D+3640 (0x11823308) gives the 72 soft bits at `*(int16**)(D+3608)`;
  * slow-data word u32 at `D+0x8BC+84*D[1729]+4*D[1718]` (descrambled in place by stock, so re-XOR 0x704F93);
  * D[1718]==0 marks the sync frame.
  Header, end and loss: three single-site CALLPs, **0x118115CC / 0x11800498 / 0x11801880**, band in arg b6 / a4 / a4.

## 1. Q1: host AMBE → RF

### 1.1 Data flow in the stock DV TX (H unless marked)
Per 0.5-ms block, `0x1180BBE0` → CALLP @0x1180BD78 (**our `dmr_txmod_dv` → `dmr_txmod_dv_c`**) → stock `0x1180D620(Dt,out,in)`.
Then `tx_common(out,1)` runs, i.e. **after** the generator for that block.

Inside 0x1180D620:

1. Mic: decimate 16→8 kHz, 4 samples per block.
2. **`0x1181FDA0` → shram `0x8000B1A0(tmpl=Dt+2996, pcm, newstream=Dt[3024], enable=*(u32*)(Dt+3028))`.** It accumulates 160
   samples. When the frame is full and enable==1, it posts a **type-2 (encode) message** to the vocoder mailbox
   (0x8000C180). The message is the 7-word template; template +4 = output pointer, +8 = status-byte pointer.
3. If a post happened, it advances **wi = obj+0xB20 (0x11828294)** mod 10. It then sets template +4 = `obj+0xB22+10*wi` and
   +8 = `obj+0xB86+wi` for the next post (0x1180D72C..0x1180D780).
4. `0x11812C00(obj)` runs the bit generator `0x118018A0` once per bit (10 samples).

| item | address | conf |
|---|---|---|
| encoder FIFO, 10 entries × 10 B: entry k = 5 × u16, AMBE byte 2i = high byte of word i, byte 2i+1 = low byte, byte 8 = high byte of word 4 | obj+0xB22 = **0x11828296** | H |
| FIFO write index wi (encoder) / read index **rk** (generator) | 0x11828294 / **0x11828295** | H |
| encode template (TX init: +4 = FIFO slot 0, +8 = 0x118282FA, +12 = 80, +16 flags) | Dt+2996 = 0x11828304 | H |
| newstream byte / **encoder enable u32** | 0x11828320 / **0x11828324** | H |
| ring 6 × 9 B / ring index | 0x1182808E / 0x1182808C | H |

**Encoder start (H):** TX init 0x11804240 clears wi, rk, the ring index and enable. Generator state 3 (header) sets
newstream=1 and **enable=1 when 288 header bits remain** (0x11801FA4..0x11801FC2), i.e. 60 ms before the first voice
frame. By header end about 3 frames have been posted: **wi ≈ rk + 3** from then on (M for the exact phase, ±1 block).

**Ring fill (H), done by the generator, not the vocoder.**
* Sites:
  * end of every voice frame, after the 9th byte: 0x11801DC8 idx++ mod 6, fill 0x11801DF0..0x11801F08;
  * header end: 0x11801FC4..0x118020F0, before the first voice frame.
* For i = 0..3: `ring[9*idx+2i] = brev8(hi(word i))`, `ring[9*idx+2i+1] = brev8(lo(word i))`; `ring[9*idx+8] = brev8(hi(word 4))`;
  then rk++ mod 10.
* Both sites are skipped when fast data is on (obj+0x2BE = 0x11827A32 == 1). State 4 then sends 0x118280D1 instead.
* State 4 (0x11801D04) re-reads `ring[9*idx + obj+16]` for **every bit** and sends it MSB-first (`>> obj+14`).
* Same callback, after the fill (0x11801F0C..0x11801F78):
  `state = (CE==1 && CF==0 && D0==0) ? 7 : (obj+30 != 0 ? 6 : 5); obj+30 = (obj+30+1) % 21`.
  So when `tx_common` sees the index change, **obj+30 = frame number of the frame now in the ring** (H; `term_tx_tap` relies on this).

### 1.2 Timing windows (H)
* Normal frame: the ring is filled at the end of voice frame N−1. The 24 data/sync bits follow (5 ms = 10 blocks), then
  frame N is sent. Overwriting `ring[idx]` from `tx_common` in the block that detects the change is therefore safe.
* **First frame after the header:** the fill and the first voice bit can fall in the **same block**. A late ring overwrite
  can lose bit 7 (and maybe bit 6) of byte 0. That is why we write the FIFO, not the ring.
* **FIFO[rk] window:** the generator reads it at the next boundary (≤ 20 ms ahead). The vocoder last wrote that slot about
  20-40 ms earlier: it writes slot wi−1 ≈ rk+2. Rewriting FIFO[rk] in **every** block always leaves our data there when
  the copy runs. The copy runs inside the Swi, and the vocoder task cannot pre-empt it.
* **Encoder lag (M):** a race would need the encoder to lag by more than 20 ms. To remove it, write `*(u32*)0x11828324 = 0` every block after the stock call.
  * Our write happens after the generator set enable=1 and before the next block's 0x1181FDA0. So no encode is ever posted, and the
    vocoder never touches the FIFO (H for the mechanism).
  * Side effects: no mic encoding (wanted in hotspot mode) and less vocoder-task load. No other reader of the
    enable word was found (M).

### 1.3 Byte orders (H)
* FIFO = MMDVM order: `fifo16[5k+i] = m[2i]<<8 | m[2i+1]`, `fifo16[5k+4] = m[8]<<8`.
* Ring = `brev8(MMDVM)`. This matches `xc_warmup`'s ring-order silence `79 B1 4C …` and the `term_tx_tap` brev.
* Underrun null: `9E 8D 32 88 26 1A 3F 61 E8` (0x11832248) into the FIFO.
* Do **not** use 0x11832238 (`77 43 85 …`). That is the scrambled and bit-reversed fast-data null, sent outside the ring.

### 1.4 Ending right after the last host frame (H for the mechanism, M for the ARM reaction)
* In the block where the generator loads the last host frame (rk change), write **CE 0x118280CE = 1**. Then hold
  **CF 0x118280CF = 0, D0 0x118280D0 = 0** every block while state 0x1182777C is in 1..6.
* At that frame's voice end the generator goes to state 7: EOT `aa aa aa aa 13 5e` = brev of MMDVM `55 55 55 55 C8 7A`.
  That frame's 3 slow-data bytes are dropped (stock does the same).
* State 8 then sends the 20-bit tail and calls 0x1181CE00, which sends **class 2 id 0xA2 "TX done"** to the ARM.
* CE is what cls2 cmd 0x22 sets (Dt+0 bit0 → Dt[0x97E] = CE in 0x1180D620). Writing it from the DSP is equivalent, and a
  later ARM 0x22 is harmless.
* Tell the ARM (our 0x61 `end` flag) so it runs its normal release path. Whether the ARM accepts a 0xA2 it did not ask
  for is untested (L), so let the ARM send 0x22 anyway.
* If the host EOT arrives after a null was already committed, EOT follows that null frame (+20 ms).

## 2. Q2: host slow data → RF (H unless marked)
* **State 6 (0x11801974):**
  * u16 obj+18 counts bits from 8 down; u16 **obj+20 = byte index 0..59** (0x11827788).
  * The bit is `(*(u8**)(obj+0x950))[obj+20] >> (cnt-1) & 1`, i.e. MSB-first. There is **no XOR**: the buffer must already be
    scrambled. The pointer is re-read on every bit.
  * After 3 bytes the next state is 4. At 6-byte boundaries it runs the CF/D0/payload logic, and in mode 3/4 the builders
    plus **pointer := obj+0xA92**. At idx 60 it wraps to 0 and may switch the pointer to A1A/A56/A92.
* **Sync is inserted by the generator (H):** state 5 (0x11801C94) sends table 0x11832330 `aa b4 68` from its own counters
  (obj+22/24) and **does not advance obj+20**. The 60-byte buffer therefore holds frames 1..20 (3 B each); host bytes for
  frame 0 are ignored.
* **Form:** buffer byte = `brev8(MMDVM byte)`. MMDVM bytes are on-air order, LSB-first and still scrambled, so no
  descramble is needed. Stock's own builder does plain → XOR `70 4F 93` → brev (`dv_data_dsp.md` §1.3), which is consistent.
* **Ownership:** write `*(u32*)0x118280C4 = (u32)hs_sd` every block from `tx_common`.
  * Stock re-points it only at a 6-byte boundary or the idx-60 wrap, i.e. right after the 3rd data byte. The next state-6
    read is ≥ 72 bits (15 ms) later, so our per-block rewrite always wins (H).
  * Keep fast data off (cfg 0x8000063D = 0, assert byte 0x11827A32 == 0). Turning off TX message/GPS (0x8000063B/C) is
    optional; we force CF/D0 at the end anyway.
* **Placement rule (H):**
  * While **state == 4** (voice of the frame now in the ring), obj+20 is exactly the index where *this* frame's data will
    be read. Write `hs_sd[obj+20 + j] = brev8(sd[j])` during state 4 only.
  * In the block of the rk change the generator is already in state 5/6 sending the *previous* frame's data, so writing
    then would clobber it.
* **Superframe alignment (H):** u16 obj+30 (0x11827792) is read only at voice end (plus fast-data voice indexing).
  * At each rk change, overwrite it with the host frame number of the frame now in the ring: 0 when the host frame carries
    `55 2D 16`, else previous+1 mod 21; nulls inserted on underrun count too.
  * The generator then sends its sync exactly after the host's frame 0.
  * obj+20 need not be aligned, because we place bytes by the live index.

## 3. Q3: RF → host (band A)

### 3.1 Voice (H for the code, M for completeness)
* `dstar_dec_a` wraps the only caller of 0x118077E0 (CALLP @0x1180BB34). Its bit SM 0x11805240 is called only from
  0x11807A58 inside 0x118077E0, and **not in every block** (there is a branch around it).
* Frame-ready **u32 D+3640** (A: 0x11823308, B: 0x11825DD0):
  * set at bit 72 by 0x11801670/0x1180170C;
  * cleared on 0x11805240 entry (0x11805244);
  * read only by the post at 0x118055BC.
  * These are the only `mvk 3640` sites and there is no absolute reference, so pre-clearing it before the stock call is
    safe. Without that a stale 1 would repeat in blocks where 0x11805240 is skipped.
* After the call, `*(u32*)(D+3640) == 1` means a new frame. The soft bits are `*(int16_t**)(D+3608)` (A: ptr at 0x118232E8),
  72 × int16, ≥8 = 1, already in MSB-first-of-MMDVM-byte order (`dstar_rx_play.md` A.1/A.2):
  `m[j] |= (soft[8j+k] >= 8) << (7-k)`.
* Alternative patch: CALLP @**0x118055BC** (single caller of 0x1181FE80). Args are the 7 C args (a4 tmpl, b4 pcm,
  a6 newstream, b6 newframe, a8 type, b8 adj, a10). **Identify the band by `tmpl`:** 0x118232E8 = A, 0x11825DB0 = B. The
  a10 band argument is not confirmed (M/L).
* Hard bits also exist: `D+1732+252*D[1729]+12*D[1716]`, shifted in by 0x1181C740 (`w = w<<1 | bit`, word = bit>>5), first
  on-air bit high (H). The soft path is the proven one.

### 3.2 Slow data: where the raw 24 bits are (H)
* Correction to `dv_data_dsp.md` §3.1: the "84-byte store" is **per superframe**, 21 × u32 slow-data words at
  **D+0x8BC + 84*D[1729] + 4*D[1718]**. D[1729] ∈ {0,1} double-buffers superframes (voice store D+0x6C4 is 2 × 252 B, soft bits from
  D+0x964: M).
* Each slow-data bit (0x118004C4, taken when D[1713] != 0) shifts into that word via 0x1181C740. **D[1715]** counts 0..24;
  at 24 it is reset to 0 (0x11800568).
  * **D[1718] == 0** (sync position): the low 24 bits are compared with `0x00AAB468` and **left raw**.
  * Otherwise, if D[3] ∈ {2,3} (in-stream; set by the sync paths 0x11807C28/0x1180F958/0x118013F4, M), 0x11800654 runs
    `0x11817860(w,3)` (brev8 of each of the 3 low bytes in place, H), XORs `0x704F93` and **stores it back into the same word**.
    With D[3] ∉ {2,3} the word stays raw.
* Raw MMDVM bytes from a completed word `w`, low 24 bits; bits 31..24 hold stale shifted-out bits, so mask:
  * descrambled (D[3] ∈ {2,3}): `x = (w ^ 0x704F93) & 0xFFFFFF; m9 = x>>16, m10 = x>>8, m11 = x` (scrambled, MMDVM order);
  * raw: `m9..11 = brev8` of bytes 23..16 / 15..8 / 7..0 of w;
  * sync position: emit `55 2D 16`.
* Detect completion by polling:
  1. Before the stock call, note `on = D[1713]`, `n = D[1715]`, `fr = D[1718]` and the slot address.
  2. After the call, `on && D[1715] < n` means the word just completed (at most about 2.4 bits per block).
  3. Read the slot computed before the call (the indices may move at completion).
* Exact alternative: CALLP @**0x11800654** (callp 0x11817860, a4 = raw w, b4 = 3; one of 4 callers, the others are 0x118164xx).
  The return value is the MMDVM bytes before the XOR. It fires only for non-sync frames in-stream. The band is not an
  argument (D is in a10): set a global "band in progress" in `dstar_dec_a`.
* MMDVM frame = voice N + its following 24 bits: emit the 12-byte frame at slow-data completion.

### 3.3 Header / end / loss: patchable CALLP sites (H)

| event | site | callee | band arg | other args |
|---|---|---|---|---|
| header, CRC OK (41 B, MMDVM layout) | **0x118115CC** | 0x11812A00 (A4 kind 0) | **b6** = D[5372] (4th arg) | a4 = 0, b4 = sp+8 (41-B buffer on the caller's stack), a6 = 41 |
| end pattern | **0x11800498** | 0x1181CBE0 (A1) | **a4** = D[5372] | — |
| signal lost | **0x11801880** | 0x1181CB80 (A2) | **a4** = D[5372] | — |

* All three are 32-bit `callp .S2` and the only callers. The band arg is loaded in the parallel/delay slots, so it is
  valid on entry (stock relies on that). 0 = A, 1 = B.
* 0x11812A00 has 6 more callers (kinds 1-4), and only 0x118115CC is kind 0 from RF.
* The wrappers must sit in L2 (CALLP ±4 MB range; DDR is out of range), like `dstar_dec_a`.
* ARM-only alternative (M): the ARM already receives class-4 A4 kind 0 (header in shm 0x80000C10), A1 and A2. It could emit
  DSTAR_HEADER/EOT/LOST itself. The A1/A2 events travel through the stock queue, though, and can overtake our last
  queued frames. The DSP wrappers keep a single ordered channel.

## 4. Q4: cost
* **TX:** `tx_common` already runs every DV TX block from DDR.
  * Added per block: 2 loads, 3-4 stores, 5 FIFO halfword stores, 3 slow-data stores in state 4. That is about 100-200 cycles
    plus a few L1P lines.
  * Per frame (rk change): queue pop, null fill, brev × 3: under 1k.
  * During TX our RX front ends idle, and disabling the stock encoder also frees vocoder-task time. Negligible against 139k (M).
* **RX:** keep the per-block poll inline in L2 `dstar_dec_a`: about 10 loads, 1 store, 2 compares, under 60 cycles.
  * Call COLD (DDR) code only on events (2 per 20 ms: voice pack and slow-data completion), about 2-4k cycles each with L1P misses.
  * `mb_send` (global L1D writeback-invalidate) once per 20 ms, as `term_tx_send` does now.
  * Average well under 1k per block. A COLD call every block would cost L1P misses each block, so avoid it.
  * In hotspot mode the ARM should put band A in D-STAR-only RXCFG: `WANT_FE(0)` false, which saves about half the 56k
    front end (M).
* **Memory:**
  * L2: about +60 B in `dstar_dec_a` and 3 wrappers of about 40-60 B (-Os C), roughly 250 B of the ~0.9 KB free.
  * DDR text: hotspot TX + RX COLD code is about 1-1.5 KB with `SMALL`. DDR text is the tight one (~2.4 KB free, `ROADMAP.md` §5).
  * BSS (DDRBSS): `hs_sd[60]`, about 6 × 12 B TX queue state, 4 × 13 B RX queue, about 200 B.
* **Shared RAM:** the HS ring (0x80001F40, 64 B: 8 B header, 6 × 9 B, byte 62 = mode) has **no room for the 3 slow-data
  bytes** hotspot TX needs.
  * Options: (a) 4 slots × 12 B (offsets 8..55; 80 ms; with the prebuffer this is tight);
    (b) a DDR ring (`mmdvm_modem.md` open item);
    (c) L: the 208-B payload area 0x80000681 (only copied by cls0 0x12 and refilled by cls2 0x20, both unused with fast data off).

## 5. Q5: interactions with existing hooks (H unless marked)
1. **`tx_common`:**
   * At key-up in hotspot mode, force **`tx_on = 0`**, otherwise a txcfg UR target (DMR/YSF/…) would replace the modulator
     output with our 4FSK.
   * With tx_on=0, `xc_block`, TX_VTAP, the CE hold and our fast-end code do not run. The hotspot block must sit before the
     `if (!tx_on) return` (next to `term_tx_tap`).
2. **`term_tx_tap` gates on `t_mode != 0`**, but HS[62] = 2 means hotspot. As written it forwards the ring (our injected
   frames) to the ARM as mic frames (cmd 0x62) in hotspot mode too. Gate it on `t_mode == 1`. The ARM comment already
   says "terminal only".
3. **`hs_tick`:** in hotspot mode a new HS call must feed the TX queue, not `hs_deliver` / `term_call=1`. `term_call`
   makes `dstar_dec_a` bypass the stock band-A decoder, which would kill the RX tap. Terminal and hotspot are exclusive.
   The ARM's `term_header` (writes 0x80000C10) is terminal-only; hotspot writes the host header to 0x80000644 before
   cls0 0x12 / key-up (ARM side; whether the DSP recomputes the header CRC is not checked, L).
4. **`dstar_dec_a` / dual D-STAR:** the RX tap and the three wrappers filter on band A (band arg 0 / D == 0x118224D0).
   Band B stock decode (`dstar_ok[1]`) passes through unchanged. `dstar_ok[0]` must be 1 in hotspot mode (band A RXCFG = D-STAR).
5. **Mailbox:**
   * RX frames (50/s) plus 0x61 refill requests share the direct `mb_send`. Stock events (A0/A4/A1/A7 during an RF call)
     use the queue runner on the same 0x80000080 mailbox.
   * Queue RX frames (4 deep) and send from `hs_tick` when `mb[0]` bit7 is clear and `ipc_quiet >= 2`, as `hs_req` does.
   * Payload ≤ 16 B, so one 13-B frame per message.
6. **`xc_block` / transcoder:** it reads the same ring, but runs only with tx_on. Disabling the stock encoder (0x11828324)
   must be limited to hotspot TX: our DMR/YSF/NXDN/M17/P25 TX depends on that encoder.
7. **dstar_eot fast end:** the same CF/D0 writes. In hotspot mode they are owned by the hotspot block, not the
   `tx_rel_back` logic.
8. **Speaker:** band A RF D-STAR still plays through the stock path during hotspot RX, which is a useful monitor.
   `mute_update` is unchanged.

## 6. Recommended implementation (sketches, hook.c style)

```c
/* ---- hotspot TX: host frames into the stock DV generator (obj 0x11827774) ---- */
#define G_STATE  (*(volatile uint8_t  *)0x1182777Cu)   /* obj+8: 1 pre, 2 sync, 3 hdr, 4 voice, 5 sync, 6 sd, 7 EOT */
#define G_SDIDX  (*(volatile uint16_t *)0x11827788u)   /* obj+20: slow-data byte index 0..59 */
#define G_FN     (*(volatile uint16_t *)0x11827792u)   /* obj+30: frame number of the frame in the ring */
#define G_FAST   (*(volatile uint8_t  *)0x11827A32u)   /* obj+0x2BE: fast data (must be 0) */
#define G_SDPTR  (*(volatile uint32_t *)0x118280C4u)   /* obj+0x950 */
#define G_CE     (*(volatile uint8_t  *)0x118280CEu)
#define G_CF     (*(volatile uint8_t  *)0x118280CFu)
#define G_D0     (*(volatile uint8_t  *)0x118280D0u)
#define G_RK     (*(volatile uint8_t  *)0x11828295u)   /* obj+0xB21: FIFO read index (generator) */
#define G_FIFO   ((volatile uint16_t *)0x11828296u)    /* obj+0xB22: 10 x 5 u16, MMDVM byte order, hi byte first */
#define G_ENC_EN (*(volatile uint32_t *)0x11828324u)   /* Dt+3028: stock encoder posts (1 = on) */
static uint8_t hs_sd[60] DDRBSS;                       /* slow data the generator sends: brev8(host bytes) */
static uint8_t ht_cur[12] DDRBSS, ht_nxt[12] DDRBSS;   /* MMDVM frames: in the ring / next to load */
static uint8_t ht_cur_fn DDRBSS, ht_nxt_fn DDRBSS, ht_nxt_null DDRBSS, ht_end DDRBSS;
static int ht_rk DDRBSS = -1;

COLD static void ht_take_next(void)     /* pop the host queue into ht_nxt, or a null placeholder */
{
    static const uint8_t nul[12] = { 0x9E,0x8D,0x32,0x88,0x26,0x1A,0x3F,0x61,0xE8, 0x16,0x29,0xF5 };
    int i;
    ht_nxt_null = !hq_pop(ht_nxt);                     /* hq_*: 12-byte frames from the HS ring (layout: §4) */
    if (ht_nxt_null) for (i = 0; i < 12; i++) ht_nxt[i] = nul[i];
    ht_nxt_fn = (!ht_nxt_null && ht_nxt[9] == 0x55 && ht_nxt[10] == 0x2D && ht_nxt[11] == 0x16) ? 0
              : (uint8_t)((ht_cur_fn + 1) % 21);
}
/* tx_common(), dv == 1, t_mode == 2 (hotspot), before the tx_on early return; the stock generator ran this block */
COLD static void ht_block(void)
{
    int rk = G_RK, i;
    G_ENC_EN = 0;                                      /* stock encoder off: we are the only FIFO writer */
    G_SDPTR = (uint32_t)hs_sd;                         /* re-assert every block (stock re-points at 6-byte boundaries) */
    if (ht_rk < 0) { ht_cur_fn = 20; ht_take_next(); ht_rk = rk; }   /* key-up: first frame = frame 0 */
    if (rk != ht_rk) {                                 /* the generator just copied FIFO[ht_rk] into the ring */
        for (i = 0; i < 12; i++) ht_cur[i] = ht_nxt[i];
        ht_cur_fn = ht_nxt_fn; G_FN = ht_cur_fn;       /* read at this frame's voice end: 0 -> sync follows */
        if (hq_eot() && hq_empty() && !ht_end) { G_CE = 1; ht_end = 1; hs_req(now_ms(), 1); }
        ht_take_next();
        ht_rk = rk;
    } else if (ht_nxt_null && hq_avail()) ht_take_next();   /* late frame still makes the next boundary */
    {                                                  /* the frame the generator copies at the next boundary */
        volatile uint16_t *w = G_FIFO + 5 * rk;
        for (i = 0; i < 4; i++) w[i] = (uint16_t)(ht_nxt[2*i] << 8 | ht_nxt[2*i+1]);
        w[4] = (uint16_t)(ht_nxt[8] << 8);
    }
    if (G_STATE == 4 && ht_cur_fn != 0) {              /* this frame's data goes out after its voice */
        int j = G_SDIDX;
        if (j <= 57) for (i = 0; i < 3; i++) hs_sd[j + i] = brev8(ht_cur[9 + i]);
    }
    if (ht_end) { uint8_t s = G_STATE; if (s >= 1 && s <= 6) { G_CF = 0; G_D0 = 0; } }
}
/* key-up branch of tx_common: if (t_mode == 2) { tx_on = 0; ht_rk = -1; ht_end = 0; }  and assert G_FAST == 0 */
```

```c
/* ---- hotspot RX: band A taps (L2: dstar_dec_a inline; events -> COLD) ---- */
/* in dstar_dec_a(), band A, hotspot mode, before the stock call: */
    uint8_t *D = (uint8_t *)st + 200;                  /* 0x118224D0 */
    uint8_t on = D[1713], n = D[1715], fr = D[1718];
    volatile uint32_t *sw = (volatile uint32_t *)(D + 0x8BC + 84 * D[1729] + 4 * fr);
    *(volatile uint32_t *)(D + 3640) = 0;              /* frame-ready: 0x11805240 is not called every block */
    r = ((dstar_dec_t)0x118077e0u)(st, out, p28, p32, tmp);
    if (*(volatile uint32_t *)(D + 3640) == 1) hr_voice(*(const int16_t **)(D + 3608));   /* COLD */
    if (on && D[1715] < n) hr_sd(fr, *sw, D[3]);                                           /* COLD */
    return r;

COLD void hr_voice(const int16_t *s)                   /* 72 soft bits, MSB-first per MMDVM byte */
{ int i; for (i = 0; i < 9; i++) hr_amb[i] = 0;
  for (i = 0; i < 72; i++) if (s[i] >= 8) hr_amb[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
  hr_have = 1; }
COLD void hr_sd(int fr, uint32_t w, int d3)            /* emit {flags, 9 AMBE, 3 slow data} as class 0 cmd 0x63 */
{ uint8_t f[13]; uint32_t x; int i;
  if (!hr_have) return;                                /* late entry: no voice yet */
  if (fr == 0) { f[10] = 0x55; f[11] = 0x2D; f[12] = 0x16; }
  else {
      x = (d3 == 2 || d3 == 3) ? (w ^ 0x704F93u) : (uint32_t)brev8(w >> 16) << 16 | (uint32_t)brev8(w >> 8) << 8 | brev8(w);
      f[10] = (uint8_t)(x >> 16); f[11] = (uint8_t)(x >> 8); f[12] = (uint8_t)x;
  }
  f[0] = (uint8_t)(fr == 0 ? 4 : 0);
  for (i = 0; i < 9; i++) f[1 + i] = hr_amb[i];
  hr_q_push(f); hr_have = 0; }                         /* hs_tick drains with mb_send(0x63, ..) when quiet */

/* L2 wrappers: make image ... --callp 118115cc=hr_hdr_w --callp 11800498=hr_end_w --callp 11801880=hr_loss_w */
void hr_hdr_w(int kind, const uint8_t *h, int len, int band)
{ if (!band && hot_rx) { int i; for (i = 0; i < 41; i++) hr_hdr[i] = h[i]; hr_ev |= 1; }
  ((void (*)(int, const void *, int, int))0x11812A00u)(kind, h, len, band); }
void hr_end_w(int band)  { if (!band && hot_rx) hr_ev |= 2; ((void (*)(int))0x1181CBE0u)(band); }
void hr_loss_w(int band) { if (!band && hot_rx) hr_ev |= 4; ((void (*)(int))0x1181CB80u)(band); }
/* hs_tick: header -> 3 x mb_send(0x64, {off, 14 B}) before any frame; end/loss after the queue drained -> 0x63 flags 2/8 */
```

## 7. Open items / how to verify on hardware (peeks and SDR; no new code paths needed for the first checks)
* **Encoder FIFO model:** during a normal stock DV TX, peek wi/rk (0x11828294/95), the FIFO 0x11828296 and the ring
  0x1182808E. Expect ring[idx] == brev8 of FIFO[rk−1] (hi/lo bytes) and wi − rk ≈ 3. This confirms §1.1 before writing anything.
* **Encoder off:** with `G_ENC_EN = 0` forced from tx_common (debug build), wi must stop advancing and TX must still end
  normally (0xA2). Check the ARM shows no error.
* **Injection:** first send a constant frame (e.g. null) and decode on a second radio or an MMDVM RX: silence, no
  warble. Then a parrot stream. Check the **first frame after the header** (bit 7 of byte 0 issue: must be clean with the
  FIFO path).
* **Slow data:** send a host stream with a 20-char message (type 0x4n). The receiving radio must show it. Force a
  misaligned start (drop host frame 0): the receiver must still show it, which proves the obj+30 realignment.
* **End:** measure host EOT → carrier off (expect ≤ 20 ms + 10 ms EOT + tail). Check the ARM handles the DSP-initiated CE
  (0xA2 without its own 0x22). If not, have the ARM send 0x22 on our `end` flag first.
* **RX tap:**
  * Station sends silence: the tapped AMBE must be `9E 8D 32 88 26 1A 3F 61 E8` and the slow data mostly `16 29 F5`.
    Sync frames every 21 frames with fr==0.
  * Compare D[3] during a call (expect 2), to confirm the descrambled-word branch.
  * Check that MMDVMHost logs the RF callsign and that the slow-data text reaches the network.
* **Wrappers:** count hr_ev per call (1 header, 1 end or 1 loss). A band-B call must leave them at 0.
* **Not traced (L):** whether TX init recomputes the header CRC; the ARM keying path for hotspot TX without PTT (Data-Mode
  style, `mmdvm_modem.md` §4.2); the HS ring layout change and free shram/DDR for 12-B frames; meaning of D[3]==1/3 (M).
