# Terminal mode, our modes: host DMR / YSF / P25 / NXDN frames played on band A (static research)

Goal: in MMDVM terminal mode (menu 997, `dmr/arm/mmdvm.c`), frames that ReflectorLink / MMDVMHost (simplex) sends for DMR, YSF,
P25 and NXDN are played on band A's speaker, with caller ID, as if they had been received over the air.
This is static analysis only (2026-12-14): nothing was built, flashed or run.
Confidence: **H** = read in code or measured before, **M** = inference, **L** = guess.
Sources: `dmr/dsp/hook.c`, `dmr/{dmr,ysf,nxdn,p25}_{rx,tx}.c`, `dmr/vocoder/voc.c`, `dmr/dsp/link.ld`, `dmr/arm/{mmdvm,ui}.c`
(mmdvm.c includes the uncommitted `mq[]` work from the other session), `research/dstar_rx_play.md`, `ROADMAP.md` §5,
`ref/MMDVM_HS` and `ref/MMDVMHost` (read only), the stock images `re/v111/00_FIRMWARE_00200000.bin` and
`re/v111/02_DATA_00E0_00e00000.bin`, and `research/scratch_dsp/kpairs.py`.
Line numbers refer to the files as committed in d69a83c (hook.c, the receivers, dmr_tx.c). Another session was
editing hook.c, dmr_tx.c, ui.c and mmdvm.c while this was written.

## 0. Summary

* **Recommendation: design B (bit-level entry). Confidence M-H.**
  * YSF, NXDN and P25 need **no receiver changes**. The hook fills the public collection fields (`sv[]` with exact
    ±1/±3 levels, or `dib[]`), sets `ready` (or `active`), and calls the existing `*_rx_service()` stages.
  * DMR needs one new ~25-line function in `dmr_rx.c` (in DDR). `emit_frames` and `decode_lc` are static.
  * Band A's RF front end is off during a host call, which saves about 35k cycles per block.
  * There is no timing, polarity or level estimation, and no false-downlink side effects.
* **Design A works too, but it costs more and has traps:**
  * `dmr_rx` only correlates **BS** syncs, so the host's MS sync field has to be rewritten.
  * The synthetic DMO stream looks like a downlink: its CACH parity passes on the silent guard symbols. That poisons
    `dl_ok` / TX phase and the FOFS TX trim.
  * Each of the four renderers needs a raw-frame source.
  * Band A's front end has to be forced on even when the UR field selects D-STAR.
* **Q1, speaker.**
  * With no carrier, nothing opens band A's AF except the DV module's DV-active flag.
  * Use the stock **A0 (EV_SYNC) / A1 (EV_END)** pair as the D-STAR terminal path does, but skip A4 (no D-STAR header).
  * Route our vocoder's 8 kHz samples through `term_dec()`'s stock tail instead of `spk_override()`. The volume then
    works as for D-STAR. `spk_override`'s gain sqrt(E_af/E_det) is meaningless with no RF.
  * `term_dec` already runs whatever `rxm[0]` / `dstar_ok[0]` say.
* **Q2, shared memory.** Use **shram 0x80001400..0x80001B3F** (64 B header + 8 × 224 B slots), inside the gap
  0x80001138..0x80001EFF. That gap has no reference in the stock ARM or DSP image.
  * ARM: plain stores, as for the HS ring today.
  * DSP: L1D block-invalidate before reading. No L2 operation is needed, because L2 is all SRAM.
* **Q3, memory and CPU.**
  * L2: 120 B free. One ~16 B line in `dmr_process` is advisable (the `busy` gate).
  * DDR: 9232 B free for all sections (`__ddr_end` 0xC209DBD0 vs 0xC209FFE0). Design B is about 3-4 KB.
  * HIBSS has 1.5 KB free for DSP-only bss.

## 1. Host frames as the ARM receives them (H: `ref/MMDVM_HS/SerialPort.cpp`, `*TX.cpp::writeData`)

Every data command's payload is **ctl byte + frame**. MMDVMHost always sends ctl = 0x00 (`DMRSlot.cpp` writes
`data[1U] = 0x00U` on every network-to-RF path). Frames are MSB-first and each byte holds 4 dibits.

| cmd | frame | air period | content |
|---|---|---|---|
| 0x1A DMR_DATA2 | 33 B burst | 60 ms (DMO, one slot) | simplex host: **MS** sync (`CSync::addDMRDataSync(.., m_duplex=false)`). Call = `m_jitterSlots` idle + 8 voice LC headers + voice superframes + 3 terminators (`DMRSlot.cpp:1226-1234`, `:1117-1125`). DMO modem fills the 30 ms gap with PR_FILL (`DMRDMOTX.cpp`) |
| 0x20 YSF_DATA | 120 B: sync 5, FICH 25, payload 90 | 100 ms | same layout as `ysf_rx_t.frame[120]` |
| 0x30 P25_HDR / 0x31 P25_LDU | 99 B HDU / 216 B LDU / **18 B TDU (sent as 0x31)** | 82.5 / 180 / 15 ms | sync and **status symbols included** = the `p25_rx_t.dib[]` layout. The DU type comes from the NID (or the length) |
| 0x40 NXDN_DATA | 48 B = 192 symbols incl. the 10-symbol FSW | 80 ms | **scrambled** as on air: `service_frame` descrambles |
| 0x1B/0x21/0x32/0x41 LOST, 0x1E DMR_ABORT | none | | end or flush markers (treat as end of call) |

Host pacing (H): `Modem.cpp:1199-1274` sends one frame per clock while `space > 1` and decrements its own copy until the
next status, polled every 250 ms (`m_statusTimer(1000, 0, 250)`). The uncommitted `mmdvm.c` reports
`mq_space()` (24 slots of 218 B in ARM RAM) for all four modes. The host can therefore run up to ~23 frames ahead
(P25: 4 s). The ARM queue absorbs that, so latency is the only cost, but a cap such as 8 is kinder.

## 2. Design A — re-modulate and inject

**2.1 Where to inject.**
* The receivers read `s16[b][]`, which `dmr_process` builds from `CHAN(b)` (int32 >> 16, `hook.c:1275-1287`, L2).
* Writing `s16[0]` needs L2 code. Overwriting the stock buffer `CHAN(0)` in place would also feed our 4FSK into the
  stock DV demod and AF (false A0/AC events: L/M risk).
* A zero-L2 trick: repoint `((int32_t **)0x118273F0)[0]` to our own buffer in `m17_call_update()` (DDR, top of
  `dmr_process`) and restore it in `cp_account()`. This assumes nothing else reads the table in between (M).

**2.2 Renderers.** Each renderer pulls its framer from inside the symbol loop:
* `dmr_tx.c:358` `dmr_tx_next_burst()` in `next_sym()`;
* `ysf_tx.c:178`;
* `nxdn_tx.c:165`;
* `p25_tx.c:235` `p25_tx_next_dibit()`.

A raw mode therefore means a new `raw` callback field plus a branch in each of the four `next_sym()` functions, and
call-state handling: idle when the queue is empty, no preamble/headers of our own, `live` and `phase`. Renderer states
(`dtx/ytx/ntx/ptx`, DDRBSS) could be shared with RF TX, which never overlaps a terminal RX call (M).

**2.3 DMR specifics.**
* **Sync.** `dmr_rx` correlates only `BS_VOICE_SYNC 0x755FD7DF75F7` (`dmr_rx.c:27`, `:396-400`). The data sync is
  the symbol negation, `sign < 0` (`:337-348`). **MS syncs (0x7F7D5DD57DFD / 0xD5D7F77FD757, `dmr_tx.c:41-44`) are
  never detected (H).** The ROADMAP note "BS only" is still true. All 3 aux slots (`DMR_MAXAUX`) are used by YSF, M17
  and P25, and an extra pattern costs ~24 MAC/sample in the L2 hot path. Rewriting bits 108..155 to the BS pattern
  is therefore the only practical option for A. It is easy: replace MS↔BS, voice→voice, data→data.
* **Cadence.** The renderer's `dup = 1` produces one burst per 60 ms plus a silent 30 ms unit (`dmr_tx.h:13-16`),
  which matches the flywheel spacing `FLY_SPACING 2880` (`dmr_rx.c:32`).
* **CACH trap (M-H).**
  * `cach_tact()` slices the 12 symbols before each sync (`dmr_rx.c:276-293`). In our stream those are the
    `DMR_TX_GUARD` zero symbols. They slice to dibit 0, and all-zero CACH bits pass the Hamming check.
  * The result is `cach_new` → `dl_ok[0]`, `dl_ts2_tsc[0]` (`hook.c:1306-1310`) and `fofs_sum` / `fofs_publish()`.
    The next real DMR key-up would then phase against a downlink that does not exist (`tx_align` case 1 skips the
    wake-up / walk), and the ARM's automatic TX trim would get a synthetic offset.
  * Design A must gate both while injecting.
* **Polarity.** `rxA.pol` multiplies the input (`dmr_rx.c:409`). Inject `rxA.pol * sample`. Otherwise a learned -1
  inverts our stream, and the 60 ms same-sign check (`:301-317`) flips back only after 3 syncs.

**2.4 Scale.** No AGC. Every receiver fits gain and offset by least squares on its sync (`ls_fit`, YSF/P25/NXDN
`sync_fit`), and the detectors are variance-normalised (Pearson). Any amplitude from ~1000 to 16000 for symbol +3 works.
The TX `amp` (~1.68 × D-STAR peak) is fine. The only absolute-level users are:
* `IDLE_VAR`: harmless;
* the FOFS idle baseline: gate it (2.3);
* `e_band` → speaker gain: unused if the audio goes through `term_dec` (§5).
(H)

**2.5 Gating.**
* With band A in DV and UR = CQCQCQ, `rxm[0] = RXM_DSTAR`. Band A is then skipped entirely: no `WANT_*`
  (`hook.c:1295-1300`) and all `aux_on` are 0 (`band_restart`, `:409-411`).
* A must force the wanted mode's front end and aux pattern on for the call.

**2.6 CPU.** Band A's front end has to run: ~28k (front end) + NXDN ~7k + YSF/P25/M17 blocks + POCSAG. The renderer
adds ~2-3k (9-tap FIR on 24 samples + symbol logic, no SPLOOP: L/M). That is roughly what band A costs on RF today
(~84k for both bands idle, ROADMAP §5), so it fits, but it is ~35-40k per block more than B.

**Verdict A:** feasible, and the receivers are unchanged. But it needs 4 TX files, a sync rewrite, CACH/FOFS gating,
`WANT` forcing and an injection trick, and it keeps a front end running on samples we generate ourselves.

## 3. Design B — bit-level entry

Common rules (H for the code paths, M for the plan):
* During a host call, band A's RF receivers are off. Set `rxm[0] = RXM_DSTAR` from DDR code: `WANT_*` is all 0, so
  `dmr_process` skips band A by itself with **no L2 change**, and `band_restart(0)` at start and end gives a clean
  state. `rxmode_read()` (`hook.c:313-336`) must not overwrite it while `trm_on`.
* Band A's instances (`rxA, ysfA, nxA, p25A`, ctx 0) are reused. Callbacks, announcements (`ann_band` 0) and the
  vocoder ownership (`owner = 0`) all work unchanged.
* Run **one decode stage per block**, as the RF path does. Skip it when band B ran a stage this block (`rxB.busy`).
  See Q3 for the `voc_block` coincidence.
* Pacing: unpack one frame per air period (in blocks: DMR 120, YSF 200, NXDN 160, P25 LDU 360 / HDU 165 /
  TDU 30) after a ~2-frame prebuffer. The vocoder queue is 16 frames (`voc.c:28`).

**YSF (no ysf_rx.c change).** `service_fich()` (`ysf_rx.c:324-375`) refits the levels on `sv[]`, slices into
`frame[]`, and decodes FICH, then DCH, then voice, in separate stages.
* Fill `sv[k] = level(dibit k+20)`, `g = 1, c = 0`, `ready = 1`, `on_grid = 1`, `active = 0`.
* `fly_ok`, set by the decode, is only used by `ysf_rx_block()`, which does not run (band A is skipped). (H)
* Limitation: only V/D mode 2 (DN) gives voice. VW / FR (IMBE) frames are counted as `n_other_dt` (`:371`). Same as RF.

**NXDN (no change).** `service_frame()` (`nxdn_rx.c:319-390`) refits the levels on `sv[]`, makes soft bits,
descrambles, and reads LICH and SACCH.
* Fill `sv[]` from the still-scrambled host frame, `g = 1, c = 0`, `ready = 1`, `on_grid = 1`.
* **Advance `nxA.t += 960` per frame:** `n->t` only moves in the front end, and the `in_call` timeout
  (`:325`) and `last_ok_t` use it.
* Voice comes out only `in_call`, which is set by the FACCH1 VCALL header or a SACCH superframe; MMDVMHost sends both. (H)

**P25 (no change).** `dib[]` holds the dibits after the sync, status symbols included (`p25_rx.h:47`, `d_sym()`
`p25_rx.c:52-57`).
* Fill `dib[k] = dibit k+24`, `nsym = len*4 - 24` (HDU 372, LDU 840, TDU 48 = `du_body()`), and set
  `want = 0, nid_done = 0, duid = -1, fly = 0, next_imbe = lc_done = es_done = 0, active = 1`. This is `du_reset`,
  which is static, written out.
* `p25_rx_service()` (`:379`) then steps NID → LC/ES → 9 IMBE, one per call, and closes the DU. `du_close` sets
  `expect` from a stale `ts`, which is harmless because `p25_rx_block()` is not called. A TDU calls `call_end()`
  (kind-2 callback). (H)

**DMR (one new function in dmr_rx.c, RX_COLD → DDR).**
* Burst symbol k = bits 2k, 2k+1. The decoder's `dib[j]` is symbol j for j < 54 and symbol j+24 for j ≥ 54
  (`pay_off`, `dmr_rx.c:79-86`).
* Voice → `emit_frames()` (`:102`) → `on_voice`. Set `burst_ok[0] = 1` first (`hook.c:820-821`), because no
  `DMR_EV_VOICE_BURST` event fires.
* Data sync → slot type dt from bits 102..105 (as `decode_data_burst`, `:240`). dt 1/2 → `decode_lc()` → `on_lc`
  → caller ID 0x5A.
* Classification: data sync (MS or BS, exact compare) → data; anything else → voice. This covers burst A (voice
  sync) and B..F (EMB). Idle bursts are data with dt 9 and are dropped.

| mode | receiver change | hook-side unpack | stage cost |
|---|---|---|---|
| DMR | +`dmr_rx_bits()` ~25 lines | 33 B → call | emit 3 frames / LC (as RF) |
| YSF | none | 460 levels | FICH (≤82k, ROADMAP §5) / DCH / voice |
| NXDN | none | 182 levels + `t` | frame / FACCH (40-60k spikes) / voice |
| P25 | none | 840 dibits | NID, LC, 9 × IMBE |

## 4. A vs B

| | A (re-modulate) | B (bits) |
|---|---|---|
| receiver code | none | `dmr_rx_bits` only |
| TX code | raw source in 4 renderers | none |
| hook | inject, sync rewrite, CACH/FOFS gate, WANT forcing | ring reader, 4 unpackers, stage scheduler |
| side effects | fake downlink timing, TX trim, polarity | none known |
| CPU per block | +~35-40k vs B (band A front end) | stages only |
| fidelity | "exactly as over the air", including flywheels | same decode stages; bit-exact input |
| L2 | none with the pointer swap | optional ~16 B (`busy`) |

## 5. Q1 — speaker / AF with no carrier, and band A's rxm

* **Over the air today:**
  * Our decoders never open the AF themselves. On a named FM channel, the stock squelch opens it on the carrier (H).
  * On a DV channel, the stock DV path opens it on the non-D-STAR carrier ("FM auto detect"; mechanism
    0xC235DB38 unresolved, `dual_dstar.md:81`; `hook.c:433-435` comments; M).
  * `spk_override()` (`hook.c:1132-1154`) then replaces the mixed AF content with `vocbuf × sqrt(E_af/E_det)`, so the
    level follows the radio's volume through the stock AF energy.
* **Terminal mode, no RF:**
  * The busy byte for band A is 2 (no carrier; M, `dstar_rx_play.md` B.3), so the DV module opens the AF only when
    **DV-active** is set by **A0** (EV_SYNC `0x1181B000(0,0)`). A1 (`0x1181CBE0(0)`) closes it.
  * A0/A1 do not depend on UR or `rxm`: `term_dec` is reached through `dstar_dec_a` → `hot_dec` **before** any
    `dstar_ok` check (`hook.c:1185`, `:1240`). So A0/A1 work while `dstar_ok[0] = 0` (UR = TG91) (H).
  * Precondition, as for D-STAR: band A in DV/DR and its stock receiver running (`dstar_rx_play.md` A.3).
  * Skip **A4** (no D-STAR header). The DV module has no use for it, and our own 0x5A/5B/59/5D pop-ups carry the caller.
  * Side effect to check: A1 writes a D-STAR RX-history entry with blank calls (ED0302) (M).
* **Audio path:**
  * E_af is zero or meaningless with no RF on band A, so `spk_override`'s gain is wrong in terminal mode (H).
  * Instead, feed our vocoder's 8 kHz samples to `term_dec()`'s stock tail: `S16TOF → UPS2 → IFILT → GAINF`
    (`hook.c:1873-1876`, same as DVSI output). The stock mixer then applies band A's volume, as for D-STAR terminal.
  * `voc_block` renders at 8 kHz and ramps linearly ×6, so `vocbuf[5], [11], [17], [23]` **are** the 8 kHz samples
    (`voc.c:373-381`, H).
  * `dmr_process` (feeder) and `dstar_dec_a` (stock receiver Swi) run once per block in an unknown order. Copy the 4
    samples into a small block-stamped ring in `cp_account()` and consume it in order (M).
  * Level: voc `OUT_GAIN 7.0` vs DVSI PCM is unknown → one trim constant in `GAINF` (M).
* **mute_update / dmr_txpack:**
  * `mute_update()` already treats `term_call != 0` as "other band on", so there is no mute (`hook.c:1114`, H).
  * While our host call plays, `spk_override` must **not** overwrite the mix: early return when `trm_on` (DDR).
  * `tone_mix` must not add its copy of stock beeps (`erased` = `spk_valid` at `:1159`), else they double: gate it in
    `tone_mix` (DDR).
  * To keep the 1.5 s TG/ID re-announcement, set `last_sync[0] = blocks` on each host frame (`pres[0]`, `:1298`,
    `ann_poll(pres[ann_band])`).
* **rxm from RXCFG:**
  * `ui.c:239-258` `rx_mode()`: a DV/DR band takes its mode from UR (`TG91` → `RXM_DMR`; YSF / NX / M17 / P25 targets
    likewise), else `RXM_DSTAR`.
  * With `RXM_DMR`, band A runs our DMR front end on its discriminator and `dstar_ok[0] = 0`.
  * With CQCQCQ (`RXM_DSTAR`), **none of our receivers run on band A** (H). So terminal playback must not depend on
    `rxm[0]`: B ignores it, A would have to force it.

## 6. Q2 — shared memory for host → DSP frames

**Search (H for the scans):**
* `kpairs.py --range 80000c00 80002000` (DSP MVK/MVKH pairs, all three listings): the only constants are
  0x80000C00..0x80000D34 (band A block) and 0x80001000..0x80001134 (band B block).
* Raw 32-bit scan of the DSP file: only odd or misaligned instruction bit patterns in 0x80000D38-0x80000FFF and
  0x80001138-0x80001FFF, no data pointers.
* ARM v1.11 literal scan: **0 hits** in 0x80000D38..0x80000FFF and 0x80001138..0x80001FFF. The shram literals end at
  0x80001134; the base 0x80000000 is used 24 times (mailbox, facade). The DDR canary 0xC20A0000..0xC20C7FFF also
  has 0 ARM hits.
* Our own sources use only 0x80001F00..0x80001FFF.

| candidate | size | coherency | verdict |
|---|---|---|---|
| shram 0x80000D38-0x80000FFF | 712 B | as HS | small; the D75 grew its band block here (0x80000D38..D6D) |
| **shram 0x80001138-0x80001EFF** | 3.5 KB | ARM plain stores (HS ring works: H empirical); DSP `L1DIBAR/L1DIWC` | **use 0x80001400-0x80001B3F** (gap to the band B block and to our window) |
| DDR 0xC20A0000-0xC20AFFFF (canary) | 64 KB | DSP: MAR194 = 1, L1D only. ARM: the app re-inits the MMU (`bootloader_notes.md`); attributes unknown (boot: write-through) → would need clean-by-MVA (`mcr p15,0,Rx,c7,c10,1`) + drain (`c7,c10,4`) if write-back | fallback; also loses the canary |
| HIBSS tail 0xC20B7A00-0xC20B7FFF | 1.5 KB | DSP-only bss | not for ARM |

**Cache rules:**
* ARM: shram stores already reach memory before the DSP reads them (D-STAR terminal and hotspot rings, H). A
  drain-write-buffer before bumping `wr` is cheap insurance (M: ARM926 write buffer is FIFO-ordered).
* DSP: invalidate the header line, then the slot (≤ 56 words) before reading (`L1DIWC` takes word counts).
* No L2 maintenance: `link.ld` uses L2 up to 0x1183FFFF, i.e. all 256 KB as SRAM, so L2 cache = 0 (M-H).
* Single-writer per 64-B L1D line: the DSP never writes the ring. It reports `rd` through the mailbox (class 0 cmd
  **0x67**, free after 0x5A-0x66), as `hs_req`/0x61 does. A DSP write-back of a line also holding ARM data would
  clobber it.

Layout (ARM writes only):
```
0x80001400  u32 magic "MMTQ" (0x51544D4D), u8 seq (call), u8 active, u8 wr (slots written), u8 eot, pad to 64 B
0x80001440  8 slots x 224 B: [0] mmdvm cmd, [1] n (ctl + frame), [2] ctl, [3..] frame (<= 216)   -> end 0x80001B40
```
8 slots = 1.8 KB (≥ 600 B; 8 P25 LDUs = 1.4 s, 8 DMR bursts = 480 ms). The ARM's `mq[24]` stays the deep queue. The
ARM refills from task 0xF on each 0x67, as `mmdvm_dsp_req` does for HS (`mmdvm.c:161`).

## 7. Q3 — memory and CPU

* `tic6x-elf-nm dmr_hook.elf` (built 01:58): `__l2_end` 0x1183FF88 → **120 B L2**. `__ddr_end` 0xC209DBD0 vs DDRFREE end
  0xC209FFE0 → **9232 B DDR** for text, rodata, data and bss together. `.hibss` 31232/32768 → 1536 B. `.histack` is full.
* Design B adds roughly: hook ring, scheduler and unpackers ~2.5-3 KB (Os) + `dmr_rx_bits` ~0.3 KB + bss ~0.1 KB.
  It fits (M).
* CPU, B:
  * The band A front end is off: −28k front end, −7k NXDN, −2k POCSAG.
  * Per block: ring poll (every 8 blocks, like `hs_tick`) + one stage when due; the stages are the RF ones.
  * Worst block ≈ stock + band B front end (~42k) + the largest stage (YSF FICH ~82k).
  * **The risk:** our stage coinciding with a `voc_block` prepare stage or a band B stage in the same block.
    `voc_block(vocbuf, busy)` (`hook.c:1341`) only sees `busy` from the band loop.
  * Fix: run our stage from `m17_call_update()` (DDR, called first in `dmr_process`) and change L2
    `busy = 0` → `busy = trm_busy` after that call (~16 B of the 120). Band B's stages and the voc prepare then
    yield, as they do between bands on RF (M). Without the edit: measure `cyc_max` (status type 2) before deciding.
  * `m17_call_update` runs before `t0`, so add our stage cycles to `cyc_max` / `cp_*` by hand.

## 8. Recommended implementation (design B, hook.c style)

```c
/* ---- terminal mode, our modes: host frames -> band A receivers at bit level (research/term_modes_rx.md) ---- */
#define TQ_ADDR  0x80001400u
#define TQ_MAGIC 0x51544D4Du                       /* "MMTQ" */
#define TQ_SLOTS 8
#define TQ_SLOT  224
volatile int trm_busy DDRBSS;                      /* our stage ran this block (dmr_process: busy = trm_busy) */
static uint8_t trm_on DDRBSS, trm_kind DDRBSS, tq_seq DDRBSS, tq_rd DDRBSS, trm_save_rxm DDRBSS;
static uint32_t trm_due DDRBSS, trm_last DDRBSS, trm_req_ms DDRBSS;
static int16_t trm_pcm[8][4] DDRBSS; static uint32_t trm_pw DDRBSS, trm_pr DDRBSS;   /* 8 kHz -> term_dec */

static int dib_at(const volatile uint8_t *f, int k) { return (f[k >> 2] >> (6 - 2 * (k & 3))) & 3; }
static float lvl(int d) { return d == 1 ? 3.0f : d == 0 ? 1.0f : d == 2 ? -1.0f : -3.0f; }

COLD SMALL static const volatile uint8_t *tq_slot(void)         /* next unread slot, 0 if none */
{
    volatile uint32_t *ibar = (volatile uint32_t *)0x01844048u, *iwc = (volatile uint32_t *)0x0184404Cu;
    const volatile uint8_t *h = (const volatile uint8_t *)TQ_ADDR;
    uint32_t a; int w;
    *ibar = TQ_ADDR; *iwc = 16; for (w = 0; w < 10000 && *iwc; w++) ;
    if (*(const volatile uint32_t *)h != TQ_MAGIC || h[4] != tq_seq || h[6] == tq_rd) return 0;
    a = TQ_ADDR + 64u + (uint32_t)(tq_rd % TQ_SLOTS) * TQ_SLOT;
    *ibar = a; *iwc = TQ_SLOT / 4; for (w = 0; w < 10000 && *iwc; w++) ;
    return (const volatile uint8_t *)a;
}

COLD SMALL static uint32_t trm_unpack(const volatile uint8_t *s)  /* returns the frame's air time in blocks */
{
    const volatile uint8_t *f = s + 3;                /* after cmd, n, ctl */
    int k, n = s[1] - 1;
    last_sync[0] = blocks; nsync_seen[0] |= 1;        /* pres[0]: caller-ID repeats */
    switch (s[0]) {
    case 0x1A: {                                      /* DMR burst: data sync (MS or BS) -> LC, else voice */
        uint8_t b[33]; uint64_t y = 0;
        for (k = 0; k < 33; k++) b[k] = f[k];
        for (k = 0; k < 48; k++) y = y << 1 | ((b[(108 + k) >> 3] >> (7 - ((108 + k) & 7))) & 1);
        burst_ok[0] = 1;
        dmr_rx_bits(&rxA, b, !(y == 0xD5D7F77FD757ull || y == 0xDFF57D75DF5Dull));
        return 120; }
    case 0x20:                                         /* YSF: service_fich refits on exact levels */
        for (k = 0; k < YSF_SYMS - YSF_SYNC_SYMS; k++) ysfA.sv[k] = lvl(dib_at(f, k + YSF_SYNC_SYMS));
        ysfA.g = 1.0f; ysfA.c = 0.0f; ysfA.active = 0; ysfA.on_grid = 1; ysfA.ready_ts = rxA.t; ysfA.ready = 1;
        return 200;
    case 0x40:                                         /* NXDN: still scrambled, service_frame descrambles */
        for (k = 0; k < NXDN_SYMS - NXDN_SYNC_SYMS; k++) nxA.sv[k] = lvl(dib_at(f, k + NXDN_SYNC_SYMS));
        nxA.g = 1.0f; nxA.c = 0.0f; nxA.active = 0; nxA.on_grid = 1;
        nxA.t += NXDN_FRAME_SAMPLES; nxA.ready_ts = nxA.t; nxA.ready = 1;
        return 160;
    case 0x30: case 0x31:                              /* P25 HDU / LDU / TDU (18 B), status symbols included */
        while (p25A.active && p25_rx_service(&p25A)) ;  /* finish a late DU first (normally done long ago) */
        n = n * 4 - P25_SYNC_SYMS;
        for (k = 0; k < n && k < P25_MAX_BODY; k++) p25A.dib[k] = (uint8_t)dib_at(f, k + P25_SYNC_SYMS);
        p25A.nsym = k; p25A.want = 0; p25A.nid_done = 0; p25A.duid = -1; p25A.fly = 0;
        p25A.next_imbe = 0; p25A.lc_done = 0; p25A.es_done = 0; p25A.active = 1;
        return n >= 800 ? 360 : n >= 300 ? 165 : 30;
    }
    return 0;                                          /* LOST / ABORT: no frame */
}

COLD SMALL static int trm_stage(void)                  /* one decode stage, as the RF band loop */
{
    return trm_kind == 0x20 ? ysf_rx_service(&ysfA) : trm_kind == 0x40 ? nxdn_rx_service(&nxA)
         : (trm_kind & 0xF0) == 0x30 ? p25_rx_service(&p25A) : 0;     /* DMR decodes inside dmr_rx_bits */
}

/* every block, from m17_call_update() (DDR, first thing in dmr_process) */
COLD SMALL static void trm_tick(void)
{
    const volatile uint8_t *s;
    trm_busy = 0;
    if (!trm_on) {                                     /* every 8 blocks: a new host call (new seq, active)? */
        const volatile uint8_t *h = (const volatile uint8_t *)TQ_ADDR;
        if (blocks & 7u) return;
        tq_slot();                                     /* invalidates the header line */
        if (*(const volatile uint32_t *)h != TQ_MAGIC || !h[5] || h[4] == tq_seq) return;
        tq_seq = h[4]; tq_rd = 0;
        if (!(s = tq_slot())) return;                  /* header first, slot next poll */
        trm_on = 1; trm_kind = s[0]; trm_due = blocks + 200u;           /* 100 ms prebuffer */
        trm_save_rxm = rxm[0]; rxm[0] = RXM_DSTAR; band_restart(0);     /* band A RF off: dmr_process skips it */
        t_w = 0; t_pend = 0; t_sig = 2; t_new = 1; term_call = 1;       /* term_dec: A0 only, our PCM */
        return;
    }
    if (trm_stage()) { trm_busy = 1; return; }
    if ((int32_t)(blocks - trm_due) >= 0 && (s = tq_slot()) != 0) {
        uint32_t d = trm_unpack(s);
        tq_rd++; trm_last = blocks; trm_due = blocks + (d ? d : 1u);
        trm_busy = d != 0;                             /* the unpack is the block's heavy step */
    }
    if (blocks - trm_last > 1000u) {                   /* 0.5 s without host frames (or eot): end of call */
        term_call = 2; t_end_ms = now_ms() + 200u;     /* A1 after the vocoder drains (term_dec) */
        trm_on = 0; rxm[0] = trm_save_rxm; band_restart(0);
    }
    if (now_ms() - trm_req_ms >= 20u && ipc_quiet >= 2) {   /* refill request, as hs_req */
        uint8_t p[2] = { tq_seq, tq_rd };
        if (mb_send(0x67, p, 2)) trm_req_ms = now_ms();
    }
}
```
In `cp_account()`, while `trm_on || term_call`: copy `vocbuf[5], [11], [17], [23]` into `trm_pcm[trm_pw++ & 7]`.

`term_dec()` changes:
* call start: `t_sig = trm_kind ? 2 : 1` (no A4);
* `if (trm_kind) pcm = trm_pcm[trm_pr++ & 7] (zeros if trm_pr == trm_pw) else VOC_POST(...)`;
* the stock tail with `GAINF(out, a, 0.70794f * TRM_LEVEL, 8)`.

`spk_override()` / `tone_mix()`: `if (trm_on || term_call) { spk_valid = 0; return; }`.

`rxmode_read()`: leave `rxm[0]` alone while `trm_on`.

`dmr_rx.c` (new, RX_COLD; declare in `dmr_rx.h`):
```c
RX_COLD void dmr_rx_bits(dmr_rx_t *rx, const uint8_t b[33], int voice)   /* a clean burst (terminal mode) */
{
    int j, dt;
    for (j = 0; j < 108; j++) { int k = j < 54 ? j : j + 24; s_dib[j] = (unsigned char)((b[k >> 2] >> (6 - 2 * (k & 3))) & 3); }
    if (voice) { rx->n_voice_bursts++; emit_frames(rx, s_dib, 0); return; }
    for (j = 0; j < 108; j++) { s_bits[2 * j] = (unsigned char)(s_dib[j] >> 1); s_bits[2 * j + 1] = (unsigned char)(s_dib[j] & 1); }
    dt = s_bits[102] << 3 | s_bits[103] << 2 | s_bits[104] << 1 | s_bits[105];
    if (dt != 1 && dt != 2) return;                    /* idle (9), CSBK, data: nothing to show */
    rx->n_sync_data++;
    if (!lc_tables_ok) lc_tables();
    decode_lc(rx, s_bits, dt);                         /* -> lc_cb -> on_lc: caller ID 0x5A */
}
```
L2 (`dmr_process`, after `m17b = m17_call_update();`): `busy = trm_busy;` (call `trm_tick()` at the top of
`m17_call_update`).

ARM (`mmdvm.c`, other session's `mq[]`):
* on the first frame of a call (`mq` empty → non-empty, or a mode change): write the TQ header (seq++, active, wr = 0);
* on cmd 0x67 {seq, rd} (task 0xF): copy `mq` slots while `(uint8_t)(wr - rd) < 8`, then `TQ[6] = ++wr`;
* LOST / ABORT: set `eot` and let the DSP end after the last slot.

## 9. Open items / hardware checks

1. **Free shram check:**
   * `thd74dbg peek` 0x80001138..0x80001EFF (and 0x80000D38..0x80000FFF) after boot, DV/FM RX and TX on both bands,
     beeps, APRS and a band change: the content must not change.
   * Then poke a canary pattern and re-read it after an hour of normal use.
2. **AF on A0 with UR = TG91 and CQCQCQ:** check that busy `0xC235CFB5` = 2 and that AF state `0xC235D69D` opens and
   closes. Check the D-STAR RX-history entry A1 leaves (blank calls?) and whether the stock "RX" pop-up fights our
   caller-ID pop-up.
3. **Loudness:** compare a DMR parrot (9990) and a YSF/NXDN/P25 parrot with a D-STAR echo at the same volume, then set
   `TRM_LEVEL`. Check that the 8-sample `trm_pcm` ring never under- or overruns (order of feeder vs receiver Swi).
4. **CPU:** status type 2 `cyc_max` and the 0xA500002A records during a host YSF call (FICH stage) with band B
   receiving RF. Decide on the L2 `busy = trm_busy` line, then confirm `__l2_end` ≤ 0x11840000.
5. **Host behaviour:**
   * Does ReflectorLink/MMDVMHost need the status *state* byte = the mode it set? (Uncommitted mmdvm.c: `st_mode` if
     ≥ 2.)
   * Does it send LOST / DMR_ABORT host → modem? (In MMDVMHost, LOST is modem → host only; ABORT is mostly duplex.)
   * A space cap of ~8 instead of 24 would bound the latency.
6. **Call boundaries:** a new TQ seq starts a call. A seq change *during* a call (host switches mode or TG without a
   gap) should end the current call and restart, as `hs_tick` does. The sketch only ends a call on a 0.5 s gap.
   * Optional mode-specific end detection: DMR dt 2 (terminator), YSF FI 2 (`n_term`), P25 TDU (`call_end`), NXDN
     TX_REL.
   * D-STAR (HS ring) and our modes share `term_call`: the ARM must never run both rings at once.
7. **YSF VW / FR calls** (IMBE) produce no audio, as on RF. P25 encrypted calls are muted by the ES vote, as on RF.
8. **Mid-call `rxmode_read`:** with `trm_on` it must not call `band_restart(0)` (it would reset `ysfA/nxA/p25A`).
