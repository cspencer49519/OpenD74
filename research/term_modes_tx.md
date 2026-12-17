# MMDVM terminal mode TX for our modes (DMR, YSF, NXDN, P25): framer -> host

Static code research, 2026-12-14. No build, no radio, and no source edits. M17 is out of scope.
Sources: `dmr/dmr_tx.c`, `dmr/ysf_tx.c`, `dmr/nxdn_tx.c`, `dmr/p25_tx.c`, `dmr/dsp/hook.c`, `dmr/arm/mmdvm.c` (including the
**uncommitted 0x65/0x66 receiver** another session is writing), `dmr/arm/ui.c`, `ref/MMDVM_HS`, and `ref/MMDVMHost` (read only).
Confidence: **H** = read in code, **M** = strong inference, **L** = guess / must be tested.

## 0. Summary

* All four framers already build a **complete on-air frame in an MMDVM-compatible bit layout** (MSB first per byte,
  sync included, whitening/scrambling applied) before the symbols are rendered. DMR, YSF and NXDN need no conversion
  apart from the control byte. P25 needs one: status symbols must be inserted. **H**
* The frames can be tapped from `hook.c` **after the render call by watching the framers' counters**, with no change to
  the framers. One small optional field in `dmr_tx_t` removes a heuristic. **H**
* Keep rendering in terminal mode. The PA is off, and the renderer gives the correct real-time cadence for free.
  Terminal key-ups must skip the wake-up, the walk (`tx_align`), the preambles and the long header runs.
  `term_tx_tap` (D-STAR) must be gated off while one of our modes is active. **H**
* Transport: the ARM receiver for cmd 0x65 `{mmdvm cmd, len, 14 B}` / 0x66 `{offset, 15 B}` already exists (WIP
  `mmdvm.c:213-232`). The worst case is about 90 mailbox messages/s (YSF) against 250 opportunities/s at the
  current 4 ms `hs_tick` cadence. That should work (**M**); measure it. New DSP code is about 2 KB of DDR,
  0 B of L2.

## 1. Q1: where each complete frame is produced, and how it maps to MMDVM

All four framers use the same packers (`putb`/`wr`, `p[i>>3] |= 0x80 >> (i&7)`), so **bit 0 is the MSB of byte 0**. This
matches MMDVM_HS `bitsToBytes` / `WRITE_BIT1` (BIT_MASK_TABLE 0x80..0x01). **H**

| mode | built in | buffer | MMDVM cmd / payload | conversion |
|---|---|---|---|---|
| DMR | `dmr_tx_next_burst` `dmr_tx.c:284-345`, called from `next_sym` `dmr_tx.c:358` at the start of a 30 ms unit (`unit_dup == 0`) | `dtx.burst[33]` | `0x1A` DMR_DATA2: ctl + 33 B | none. Layout as MMDVM: info 0..97, slot type 98..107, sync/EMB 108..155, slot type 156..165, info 166..263 (`slot_type` l.40, `emb` l.50, `put_bits(b,108,SYNC_MS_*)` l.316/331). MS-sourced sync, as a DMO radio sends it. **H** |
| YSF | `ysf_tx_next_frame` `ysf_tx.c:124-156`, called from `next_sym` `ysf_tx.c:178` (out = 0) | `ytx.frame[120]` | `0x20` YSF_DATA: ctl + 120 B | none: sync `D4 71 C9 63 4D` (l.11) + FICH 25 B (l.80) + payload 90 B, whitened as on air. Same as `YSFDefines.h:23-31`. **H** |
| NXDN | `nxdn_tx_next_frame` `nxdn_tx.c:107-151`, called from `next_sym` `nxdn_tx.c:165` | `ntx.frame[48]` | `0x40` NXDN_DATA: ctl + 48 B | none: FSW `CD F5 9x` at bit 0 (l.94-99). The whole frame is scrambled (l.148, `nxdn_scrambler`, which is byte-identical to MMDVMHost `NXDNControl.cpp:31` SCRAMBLER and is 0 over the FSW). MMDVMHost descrambles it itself (`scrambler(data + 2U)`). The preamble (l.157-162) is not a frame and is not sent. **H** |
| P25 | `build_du` `p25_tx.c:120-154` (called from `next_du` l.170, inside `p25_tx_next_dibit` l.198). The LDU voice slots are filled **later**, by `fill_slot` at l.202 as each slot's first symbol goes out | `ptx.D[210]`: sync + NID + body **without status symbols** | HDU `0x30` P25_HDR: ctl + 99 B. LDU1/LDU2 `0x31` P25_LDU: ctl + 216 B. TDU `0x31`: ctl + 18 B | Insert a status dibit after every 35 data dibits. On-air dibit `s` = `2` (status "10", `STATUS_DIBIT` l.23) if `s % 36 == 35`, else data bits `k = 2*(s - s/36)`, `k+1` (exactly l.203-205). Bytes = `nsym/4`: 396 -> 99, 864 -> 216, 72 -> 18. **H** |

**P25 frame delimiting** (no change to `p25_tx.c` needed):
* `ptx.duid` is the DU being sent: -1 = preamble (skip), 0 = HDU, 5 = LDU1, 0xA = LDU2, 3 = TDU. `ptx.nsym` is 396, 864 or 72.
  `ptx.n_frames` increments once per DU in `build_du` (l.153). **H**
* A DU is **complete** once `ptx.slot == 9`. `build_du` sets `slot = 9` for HDU/TDU and `slot = 0` for LDUs (l.126, l.149).
  The ninth `fill_slot` (slot 8, `imbe_base[8] = 1536` -> symbol `sym_of(1536) = 789`) leaves `slot == 9` about 75 symbols
  (15.6 ms, about 31 blocks) before the LDU ends at 864. HDU/TDU are complete for their whole 396/72 symbols (at least 15 ms).
  A per-block poll `duid >= 0 && slot == 9 && n_frames != seen` therefore cannot miss a DU, and it sees the
  final D[]. **H**
* Do **not** tap at `sym >= nsym`: `next_du`/`build_du` (which zeroes D, l.123) can run inside the same 24-sample render
  call that sent the last dibit. **H**
* The control byte is `0x01` for HDR and every LDU/TDU. MMDVM_HS sends 0x01 for "sync seen in this frame"
  (`P25RX.cpp:124`, `:174`, where the lost counter is reset at each sync). MMDVMHost **requires** `data[1] == 0x01` while it is
  LISTENING (`P25Control.cpp:170, 210`). **H**
* TDU length: MMDVM_HS actually emits a TDU as a **216-byte P25_LDU** (`processLdu` always writes at
  `P25_LDU_FRAME_LENGTH_BITS`, `P25RX.cpp:164-197`). MMDVMHost only decodes the NID and then regenerates the 18 bytes
  (`P25Control.cpp:558-570`), so 18 B is enough for MMDVMHost. Whether ReflectorLink checks the length is unknown
  (**M**, see the open items).
* The host compares the NID against its own NAC (`P25NID.cpp:105-134`, precomputed NIDs), so **our NAC must equal
  the host's**. **H**

**Control bytes for YSF/NXDN**: MMDVM_HS sends `0x01` when the frame's sync was found and `0x00` for a flywheel frame
(`YSFRX.cpp:115`, `NXDNRX.cpp:115`). Our frames are perfect, so always send **0x01**. MMDVMHost reads the frame at `data + 2`
(FICH, LICH). **H**

## 2. Q2: DMR control byte and which bursts go to the host

The bursts our framer produces, in order (`dmr_tx.c:229, 284-345`):

| phase | count (current RF defaults) | burst | data type | MMDVM ctl | terminal mode |
|---|---|---|---|---|---|
| WAKE | `n_wake` = TX_WAKE 40 / TX_B_WAKE / walk 1000 (hook.c:2658, 1705) | CSBK 0x38 BS_Dwn_Act (or 0x3D) | 3 | 0x43 | **do not produce** (`n_wake = 0`); skip 0x43 defensively |
| HDR | `n_hdr` = TX_NHDR 10 | Voice LC header, RS(12,9) mask 0x96 | 1 | **0x41** | send. Use **2** headers (repeats are ignored in AUDIO state, `DMRSlot.cpp:243`) |
| VOICE | until stop | A: MS voice sync; B..E: EMB + embedded LC (LCSS 1,3,3,2); F: EMB, LCSS 0, null | - | A **0x20**, B..F **0x01..0x05** | send all |
| TERM | `n_term` = 2 | Terminator with LC, mask 0x99 | 2 | **0x42** | send both (the second is ignored by the host) |

The control byte follows `DMRDMORX.cpp:97-185`: data sync gives `0x40 | dataType` (CC-filtered, l.108); voice sync gives `0x20`
(and m_n = 0); and the following bursts give `++m_n`, i.e. 1..5. MMDVMHost: `dataSync = data[1] & 0x40`, `dataType = data[1] & 0x0F`,
audio sequence = `data[1] & 0x0F` (`DMRSlot.cpp:231-236, 697`). Modem.cpp turns ctl `0x42` into TAG_EOT (`Modem.cpp:717`). **H**

How to derive it from our state:
* **Preferred**: one line in `dmr_tx_next_burst` that stores the control byte in a new field `uint8_t ctl` of `dmr_tx_t`:
  WAKE `0x43`, HDR `0x41`, TERM `0x42`, VOICE `v ? v : 0x20` with `v` = the burst index before the increment (l.324).
  This is DDR code, a few bytes. **H**
* Hook-only alternative: once `dtx.n_bursts` changes, test `dtx.burst[14..18] == 5D 7F 77 FD 75` (MS data sync at bit 108).
  If it matches, ctl = `0x40 | ((b[12] & 3) << 2 | b[13] >> 6)` (data type = bits 102..105). Otherwise
  `v = (dtx.vburst + 5) % 6`, giving `v ? v : 0x20`. **H** (A 40-bit compare, so an embedded LC cannot alias it in practice.)

Slot: always **DMR_DATA2 (0x1A) / LOST2 (0x1B)**. A DMO MMDVM_HS writes slot 2 (`DMRDMORX.cpp:180`, `writeDMRData(true…)`).
The DMR burst itself carries no TS bit, so a UR `/1` is irrelevant in terminal mode. **H**

**Colour code**: today it is our own. The ARM publishes CC **1** fixed (`ui.c:200`, `1u << 24`). The DSP uses it only if it is
non-zero (`hook.c:2646`), with a default of 1 (`hook.c:2599`). The CC ends up in the slot type (headers/terminators) and in the EMB (B..F).
* MMDVM_HS drops data bursts whose slot-type CC is not the configured one (`DMRDMORX.cpp:108`). We are the modem, so
  emulating MMDVM_HS means encoding the **host's** CC.
* MMDVMHost does not check the CC on the header path (it re-encodes, `DMRSlot.cpp:239`), but it **does** check the EMB CC on late
  entry (`DMRSlot.cpp:882-883`). ReflectorLink may check either.
* So use the host's `SET_CONFIG` colour code: v1 payload byte **6** (`MMDVM_HS SerialPort.cpp:281`, MMDVMHost
  `Modem.cpp:2343` buffer[9]). The WIP `mmdvm.c:327` still only ACKs SET_CONFIG. The ARM must store it and publish it in txcfg.
  CC 0 cannot be expressed today (0 = "default"), so add a flag bit: DMR mode word bits 28..30 are free.
  Proposal: `mode |= 1u << 28 | cc << 24` when `mmdvm_term` and a SET_CONFIG has been seen. **M**

## 3. Q3: pacing and what must change in tx_common

**Keep rendering. H.** RF-off comes from the ARM (`term_tx_prep` keeps `rf_inhibit`, no PLL/PA/APC,
`mmdvm.c:356-391`), independent of what the DSP renders. It was proven for D-STAR with a HackRF. The framers are pulled at air rate by
their renderers, so tapping at build time gives exactly the cadence an MMDVM_HS receiver delivers:
* DMR with `TX_DUP=1` (Makefile `-DTX_DUP=1`): `next_sym` builds a burst only on `unit_dup == 0` (`dmr_tx.c:357`). The other
  30 ms unit is carrier only (l.361), giving **one burst per 60 ms**, 3 AMBE frames per burst, the DMO cadence. `pre_syms`/`hold`/
  `shift_syms` only insert silence (l.356, l.303). Terminal mode sets them to 0. **H**
* YSF: one 120 B frame / 100 ms. NXDN: one 48 B frame / 80 ms. P25: HDU 82.5 ms, LDU 180 ms, TDU 15 ms. **H**
* Rendering costs nothing new (it is the same cycles as on air). Skipping the render would save cycles, but it would need a symbol
  clock replacement. It is not worth it.

Changes in `tx_common` (`hook.c:2580-2880`) for a **terminal key-up of our modes** (`term_our = dv && t_mode == 1 && tx_on`
and `tx_kind` in {1, 2, 3, 5}):
1. **Gate the D-STAR tap.** `term_tx_tap` (`hook.c:1903`) is called on every DV block (`hook.c:2679`), whatever the
   `tx_kind`. It would forward the stock generator's D-STAR frames, and the ARM would send DSTAR_HEADER + DATA to the host
   (`mmdvm.c` `mmdvm_tx_frame`). Add `|| tx_on` to its early return (`tx_on` is decided at the key-up block before the call,
   and is 0 for UR targets that stay D-STAR). **H**
2. **No wake-up and no walk.** With `WALK` (default 1 on the DSP), `tx_align()` (`hook.c:2724`, `1668-1725`) turns a due wake-up into a
   walk (`walk_st = W_WAKE`, `n_wake = 1000`). `walk_tick` then makes the ARM (walk.c) inject PTT release/press. That would be
   fatal for a terminal key-up. txcfg bit 31 (no walk) is set only for menu 997 = *DMR Simplex* (`ui.c:211`, `trim.c:146`),
   **not** for MMDVM Terminal. So skip `tx_align()` in terminal mode, set `dtx.n_wake = 0; pre_syms = 0; shift_syms = 0`, and
   force `walk_st = W_OFF` (a stale `W_TALK` would make `walk_tick` send WOP_TALK, `hook.c:1772`). **H**
3. **Clear `own_ok`** at a terminal key-up. Otherwise `hook.c:2729-2732` keeps refreshing `own_end_ms` from a previous *RF* DMR call.
   An RF key-up within 1 s after leaving terminal mode would then take `tx_align` case (3) (no wake-up, stale phase). **M**
4. **Short starts.** Headers and preambles only delay speech. The xq FIFO holds 4 frames until voice flows (`xq_cap`,
   `hook.c:2187-2201`), so the speech that arrives during 10 headers is dropped. Terminal mode: DMR `n_hdr = 2`, YSF `n_hdr = 2`,
   NXDN `n_pre = 0, n_hdr = 2`, P25 `n_pre = 0` (`next_du` goes straight to the HDU when `n_pre == 0`, `p25_tx.c:173-176`; NXDN starts in HDR,
   `nxdn_tx.c:195`). **H**
5. **TX_PRE wait** (`hook.c:2716`: 100 ms of stock D-STAR, plus `tx_peak >= 200` or 1 s). This is harmless in terminal mode (the
   stock generator runs as usual, so tx_peak rises). It only sets the amplitude, which does not matter here. Keep it, or shorten it to ~20 blocks.
   The first voice frames arrive only after the stock D-STAR header anyway (~150 ms). **M**
6. **Release/hold.** Keep `tx_rel` / `tx_rel_back` (`hook.c:2777-2811`) as they are. They keep the DSP's DV chain alive until our
   terminators are built (DMR 2 x 60 ms; YSF current frame + 1; NXDN current + 2; P25 current LDU + 2 TDU <= ~210 ms, all
   < `TX_HOLD_MAX` 300 ms). Frames are tapped at build time, and sending them continues in `hs_tick` after TX ends. If the cap or an abort
   (TOT, etc.) cuts the call short, the end-of-call LOST marker (§6) covers it. **H/M**
7. **Tap** after the render calls (`hook.c:2818-2822`): `if (dv && term_our) term_our_tap();` (§6). **H**
8. **Colour code**: as in Q2, at the key-up, when txcfg bit 28 is set. **M**

## 4. Q4: transport DSP -> ARM

**Protocol (already implemented on the ARM, WIP, `mmdvm.c:189-232`, dispatch in `callerid.c:291-292`):**
* `0x65` start `{mmdvm cmd, len, data[0..13]}`: `len` = MMDVM payload length **including the control byte** (max 217).
  `len == 0` = a LOST marker (`E0 03 cmd`).
* `0x66` continuation `{offset, data[0..14]}`: `offset` = payload bytes already delivered. On a mismatch the ARM drops the
  frame (`mq_cnt[4]`). Both are <= 16 B payload, as `mb_send` requires (`hook.c:733-750`). The ARM `tx_out` buffer is now 256 B. **H**

**Messages per frame** (14 + 15 per message): DMR 34 B -> 3 per 60 ms = **50/s**; NXDN 49 B -> 4 per 80 ms = **50/s**;
YSF 121 B -> 9 per 100 ms = **90/s**; P25 LDU 217 B -> 15 per 180 ms = **83/s** (HDR 100 B -> 7, TDU 19 B -> 2).
For comparison, D-STAR terminal mode is 50/s ungated (`term_tx_send`), and the RX hotspot is 50/s gated on `ipc_quiet >= 2` (`hr_send`).

**Cadence:** `hs_tick` returns early on 7 of 8 blocks (`hook.c:2118`). That gives one send attempt per **4 ms = 250/s**: 2.8x the
YSF need, if the ARM consumes each message within one tick. At one attempt per 4 ms an LDU takes >= 60 ms (period 180 ms)
and a YSF frame >= 36 ms (period 100 ms), so a **4-frame DSP queue** absorbs a 2x slower ARM. **M**
* If measurements show backlog, send our queue on every 2nd block, *before* the `hs_poll & 7` gate. But `mb_send` does a
  **global** L1D writeback-invalidate before it even checks the valid bit (`hook.c:739-743`), and paying that on every failed attempt
  costs cycles. Pre-check the mailbox header with a single-line **writeback**-invalidate (L1DWIBAR 0x01844030 /
  L1DWIWC 0x01844034 on C674x). Do not use a plain invalidate: a dirty stock line would be lost. **M/L**
* `ipc_quiet`: `term_tx_send` ignores it, while `hr_send` waits for `>= 2` (`hook.c:2087`). A higher message rate raises the chance
  of the stock DSP sender finding the mailbox busy (behaviour unknown: wait or drop). Start like `term_tx_send` (proven at
  50/s), log `ipc_quiet` during an RF-off key-up (status word bits 16..23, `hook.c:586`), and gate if stock traffic is
  sparse. **L**
* The ARM side cost is fine: chunk copies, plus one `PORT_OUT` per frame (<= 5.6 frames/s, 1.2 KB/s), well within USB/BT SPP. **M**

**Memory** (nm on the current `dmr/dsp/dmr_hook.elf`, Dec 14 01:58; `dmr_hook.map` is stale (Nov 24)):
`__l2_end = 0x1183FF88`, L2FREE ends at 0x11840000, so **120 B L2 free**. `__ddr_end = 0xC209DBD0`, DDRFREE ends at 0xC209FFE0,
so **9232 B DDR free** (`link.ld`). Note `link.ld` puts **all of `hook.o(.text .text.*)` in L2**: every new function in hook.c
**must** be `COLD` (`.ddrtext`, noinline) and ideally `SMALL` (-Os). Data goes in `DDRBSS` (plain `.bss` also lands in DDR, `link.ld:33`).
Framers (`dmr_tx.o`, `ysf_tx.o`, …) are DDR-linked already. Estimate: queue 4 x 220 B = 880 B, code ~0.8-1.2 KB at -Os,
so about **2 KB DDR, 0 B L2**. Nothing new in the per-block L2 hot path: `tx_common`, `hs_tick` and the tap are all COLD already.

**Cycle spikes:** copying a frame at tap time is <= 216 B (about 1-2 k cycles). P25 status-symbol insertion over 864 dibits in a
single block could cost ~15-25 k cycles in cold -Os DDR code. That is too close to the ~117 k worst case plus our TX work. So
**store the P25 DU without status symbols (210 B) and insert them per chunk at send time** (60 dibits per message).
Byte loops: use a `volatile` destination, as in `hr_push` (`hook.c:2032`); a variable-length byte loop there gets an SPLOOP that the assembler rejects. **M**

## 5. Q5: what else could break

* **WALK**: the biggest hazard. See Q3.2. **H**
* **M17** (`tx_kind 4`): `tx_on` stays 1, so with gate Q3.1 neither D-STAR nor anything else reaches the host. The key-up renders
  M17 into the off PA. Decide whether that is acceptable or whether to force `tx_on = 0` in terminal mode (the host then gets D-STAR with
  UR "M17…"). `m17_tx_hold()` (decoder pause) is unchanged. **H**
* **P25/NXDN without IDs**: `tx_on = 0` (`hook.c:2622, 2636`), so the key-up falls back to D-STAR to the host. That is acceptable. **H**
* **txcfg CC**: see Q2. **NXDN RAN** comes from UR `NXnnn/ran` (`ui.c:166-171`, txcfg bits 24..29). MMDVMHost accepts the RAN only if it is
  0 or its own (`NXDNControl.cpp:203`). **P25 NAC** comes from menu 998 (Auto learns from RF only). It must match the host's NAC,
  and SET_CONFIG v1 carries no NAC. **H**
* **TX_MEASURE** builds force CSBK 0x3D x 1e6 (`hook.c:2659-2663`), so terminal mode would send nothing. Wrap the terminal
  overrides in `#ifndef TX_MEASURE`, or never combine the two. **H**
* **TX_DUP=2** builds: the tap counts `n_bursts`, so each burst is sent once. The stop-time rebuild in the other unit (`dmr_tx.c:357`)
  is a real new burst. Fine. **H**
* **ARM**: `term_tx_prep` forces RF off only when `TXP[5] == 2` (DV/DR). Our modes key in DV, so this is fine. The ARM accepts 0x65/0x66 only while
  `mmdvm_term` (WIP l.215/227). If the DSP's `t_mode` lags by <= 4 ms (`hs_tick`), only a key-up that straddles a menu change is affected.
  SET_MODE: MMDVM_HS drops RX frames whose mode is not the current one or IDLE (`SerialPort.cpp:1100`). We forward regardless.
  Check how ReflectorLink reacts to a DMR frame while it is in another mode. **M**
* **Host-side RX of our modes** (WIP `mq`, host -> DSP) and the 0x61 refill requests share the same mailbox and tick. There is one message
  per tick in total, and simplex means it is rarely concurrent. **M**
* **HOST simulation**: `t_mode`, `term_tx_tap` and the HS block are under `#ifndef HOST` (`hook.c:1811-2160`). The new tap code needs
  stubs there (or `#ifndef HOST` around the sends only, so hook_sim can unit-test the tap and chunking with a fake `mb_send`). **H**

## 6. Recommended implementation (hook.c style sketches)

Optional framer field (preferred for DMR): in `dmr_tx.h` add `uint8_t ctl;` (the MMDVM control byte of `burst`) to the state, and set it in
`dmr_tx_next_burst` (DDR code):
```c
    case DMR_TX_WAKE:  ... t->ctl = 0x43; ...                          /* CSBK (data type 3) */
    case DMR_TX_HDR / DMR_TX_TERM: ... t->ctl = (uint8_t)(0x40 | dt); ...   /* 0x41 / 0x42 */
    case DMR_TX_VOICE: ... t->ctl = (uint8_t)(v ? v : 0x20); ...       /* v = local burst index, l.324 */
```

DSP queue, tap and sender (all in DDR, inside the `#ifndef HOST` MMDVM block after `term_tx_send`):
```c
/* Terminal mode, our modes: every frame our framer builds during an RF-off key-up goes to the host as the MMDVM frame an
   MMDVM_HS receiver would deliver (ctl + raw channel bytes), in chunks: class 0 cmd 0x65 {cmd, len, 14 B}, 0x66 {offset,
   15 B}; len 0 = LOST marker (ARM: mmdvm.c mmdvm_frame_start / _more). P25 DUs are queued without status symbols. */
#define TF_N 4
typedef struct { uint8_t cmd, ctl, len, p25; uint8_t d[216]; } tf_t;   /* len: payload incl. ctl */
static tf_t tfq[TF_N] DDRBSS;
static uint8_t tfq_w DDRBSS, tfq_r DDRBSS, tf_off DDRBSS, tf_lost DDRBSS, term_our DDRBSS;
static uint32_t tf_seen DDRBSS;
uint32_t term_tf_stat[4] DDRBSS;                 /* debug: frames tapped, messages sent, queue drops, LOST sent */

COLD SMALL static void tf_push(uint8_t cmd, uint8_t ctl, const uint8_t *s, int n, int outlen, int p25)
{
    volatile uint8_t *q;                         /* volatile: see hr_push (SPLOOP) */
    tf_t *e;
    int i;
    if ((uint8_t)(tfq_w - tfq_r) >= TF_N) { term_tf_stat[2]++; return; }
    e = &tfq[tfq_w % TF_N];
    e->cmd = cmd; e->ctl = ctl; e->len = (uint8_t)(1 + outlen); e->p25 = (uint8_t)p25;
    q = e->d;
    for (i = 0; i < n; i++) q[i] = s[i];
    tfq_w++; term_tf_stat[0]++;
}
/* after the render, every DV block of a terminal key-up in our modes */
COLD SMALL static void term_our_tap(void)
{
    if (tx_kind == 1 && dtx.n_bursts != tf_seen) {
        tf_seen = dtx.n_bursts;
        if (dtx.ctl != 0x43) tf_push(0x1A, dtx.ctl, dtx.burst, 33, 33, 0);   /* no CSBKs */
    } else if (tx_kind == 2 && ytx.n_frames != tf_seen) {
        tf_seen = ytx.n_frames; tf_push(0x20, 0x01, ytx.frame, 120, 120, 0);
    } else if (tx_kind == 3 && ntx.n_frames != tf_seen) {
        tf_seen = ntx.n_frames; tf_push(0x40, 0x01, ntx.frame, 48, 48, 0);      /* scrambled, FSW first */
    } else if (tx_kind == 5 && ptx.duid >= 0 && ptx.slot == 9 && ptx.n_frames != tf_seen) {
        tf_seen = ptx.n_frames;                                                 /* DU complete (last IMBE slot filled) */
        tf_push(ptx.duid == 0 ? 0x30 : 0x31, 0x01, ptx.D, 210, ptx.nsym / 4, 1);
    }
    tf_lost = tx_kind == 1 ? 0x1B : tx_kind == 2 ? 0x21 : tx_kind == 3 ? 0x41 : 0x32;   /* after the last frame */
}
/* P25: on-air byte j of the DU (4 dibits, status symbol "10" after every 35 data dibits) */
COLD SMALL static uint8_t p25_air(const uint8_t *D, int j)
{
    int s, v = 0, k, d;
    for (s = 4 * j; s < 4 * j + 4; s++) {
        if (s % 36 == 35) d = 2;
        else { k = 2 * (s - s / 36); d = ((D[k >> 3] >> (7 - (k & 7))) & 1) << 1 | ((D[(k + 1) >> 3] >> (7 - ((k + 1) & 7))) & 1); }
        v = v << 2 | d;
    }
    return (uint8_t)v;
}
COLD SMALL static uint8_t tf_byte(const tf_t *e, int i)   /* MMDVM payload byte i (0 = control) */
{
    return i == 0 ? e->ctl : e->p25 ? p25_air(e->d, i - 1) : e->d[i - 1];
}
COLD SMALL static void tf_send(void)               /* from hs_tick: one mailbox message per call */
{
    uint8_t c[16];
    const tf_t *e;
    int i, n;
    if (tfq_r == tfq_w) {                          /* drained: LOST once the transmission is over (covers aborts) */
        if (tf_lost && read_tsc() - tx_last_tsc > TX_GAP_CYC) {
            c[0] = tf_lost; c[1] = 0;
            if (mb_send(0x65, c, 2)) { tf_lost = 0; term_tf_stat[3]++; }
        }
        return;
    }
    e = &tfq[tfq_r % TF_N];
    if (tf_off == 0) {
        n = e->len < 14 ? e->len : 14;
        c[0] = e->cmd; c[1] = e->len;
        for (i = 0; i < n; i++) c[2 + i] = tf_byte(e, i);
        if (!mb_send(0x65, c, 2 + n)) return;
    } else {
        n = e->len - tf_off; if (n > 15) n = 15;
        c[0] = tf_off;
        for (i = 0; i < n; i++) c[1 + i] = tf_byte(e, tf_off + i);
        if (!mb_send(0x66, c, 1 + n)) return;
    }
    term_tf_stat[1]++;
    tf_off = (uint8_t)(tf_off + n);
    if (tf_off >= e->len) { tfq_r++; tf_off = 0; }
}
```
`hs_tick` (`hook.c:2125`): `if (t_txq_r != t_txq_w || t_tx) term_tx_send(); else if (tfq_r != tfq_w || tf_lost) tf_send();
else if (hrq_r != hrq_w) hr_send();`. Terminal mode only ever has one of the first two active per key-up.

`term_tx_tap` (`hook.c:1906`): `if (t_mode != 1 || !dv || tx_on) { t_tx_last_r = -1; return; }`.

`tx_common` key-up, after the `if (tx_on) { dtx.dup = …; dtx.n_wake = TX_WAKE; … }` block (`hook.c:2656-2672`):
```c
#ifndef TX_MEASURE
        term_our = dv && tx_on && t_mode == 1 && tx_kind != 4;     /* M17: see open items */
        if (term_our) {                            /* MMDVM terminal: frames go to the host, RF is off */
            dtx.n_wake = 0; dtx.pre_syms = 0; dtx.shift_syms = 0; dtx.n_hdr = TX_TERM_NHDR;   /* 2 */
            if (tx_kind == 1 && (txcfg.mode >> 28 & 1)) dtx.cc = (int)((txcfg.mode >> 24) & 0xF);   /* host CC */
            ytx.n_hdr = TX_TERM_NHDR; ntx.n_pre = 0; ntx.n_hdr = TX_TERM_NHDR; ptx.n_pre = 0;
            own_ok = 0;
#if WALK
            walk_st = W_OFF;
#endif
            tf_seen = 0; tf_lost = 0;              /* (a LOST still pending from the previous key-up is dropped) */
        }
#endif
```
Framer start (`hook.c:2724`): `else { if (!term_our) tx_align(); dmr_tx_start(&dtx); }`.
After the renders (`hook.c:2822`): `if (dv && term_our) term_our_tap();`.
The HOST branch needs `static uint8_t t_mode, term_our;` and an empty `term_our_tap`, or a sim version with a fake `mb_send`.

ARM (small, outside this note's scope): parse SET_CONFIG `p[6]` (`n >= 7`) into `host_cc`. In `publish_txcfg`, for DMR,
when `mmdvm_term`: `mode = (mode & ~0x1F000000u) | host_cc << 24 | 1u << 28`.

## 7. Open items / to test

1. **ARM consume rate**: count the `term_tf_stat[1]` attempts against successes and `mq_cnt[3]`/`[4]` on the ARM over a 10 s YSF and a P25 key-up.
   If the queue backs up, use the per-block sender with the L1DWIBAR pre-check (§4). (M)
2. **ipc_quiet during RF-off DV TX**: decide whether to gate `tf_send` like `hr_send`. Check that stock DSP->ARM messages
   (TX done/live) are never starved at 90 msg/s. (L)
3. **ReflectorLink specifics**: TDU length 18 vs 216, use of the control byte for YSF/NXDN, a CC check on headers or EMB, a NAC check,
   whether it accepts frames of a mode other than the current SET_MODE, and whether the trailing LOST after a terminator is
   tolerated (it is harmless for MMDVMHost: it acts on LOST only in AUDIO/DATA state, `DMRSlot.cpp:166, 190`). (M)
4. **CC source**: confirm that the host sends SET_CONFIG v1 with the CC at payload[6]. If not, keep CC 1 / the menu. (M)
5. **M17 in terminal mode**: leave it silent (frames go nowhere), fall back to D-STAR, or add M17 framing for M17-aware hosts. User decision.
6. **Header count**: confirm that 2 LC headers / 2 YSF headers / 2 NXDN headers are enough for ReflectorLink. With a lossless
   link 1 would do, but 2 protects against a dropped chunk frame (the ARM drops a frame on an offset mismatch). (M)
7. Verify on the host with `MMDVMHost` trace (`RX DMR Data 2` dumps) that ctl bytes and bursts match what an MMDVM_HS
   in DMO mode delivers for the same radio key-up: header 0x41 x2, 0x20, 0x01..0x05, …, 0x42 x2. (H once seen)
