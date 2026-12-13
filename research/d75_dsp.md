# TH-D75 V1.03 DSP image vs TH-D74 V1.11: static comparison

This was a static analysis only: nothing was flashed, built or run on a radio.
Inputs: D75 `re/d75/v103/sec_00E00000.bin` ("Dp1.01.00R00") and D74 `re/v111/02_DATA_00E0_00e00000.bin` ("Ds1.07.00R00").
The D75 image was disassembled with the repo's own `toolchain/bin/tic6x-elf-objdump -D -b binary -m tic6x -EL`, the same tool
behind `re/dsp_*objdump.txt`. Region VMAs were 0x11800000, 0x7ffc0000 (shram) and 0xC1FA0000 (DDR).
Confidence: **H** = read directly from code or data, **M** = structural inference, **L** = estimate or guess.

## 0. Summary

- **Container and load map: identical.** The D75 uses the same 3-region flat image and an identical ARM loader. The space inside each region is
  distributed very differently, though. **D75 L2 is full**: OpenD74's 48 KB L2FREE window does not exist on the D75. DDR is mostly empty (H/M).
- **The code was relinked with a different compiler or options.**
  - The D75 code uses `B disp` + `ADDKPC` calls (592 ADDKPC in D75 vs 217 in D74) and inlines heavily, for example the mod gain and the mailbox send.
  - Only about 18 % of 16-byte L2 code blocks match between the two images. Constant tables match about 87 %. Exact function-body matching therefore fails.
  - Functions were matched by anchors instead: object constructors in the DDR init, float constants, data-table refs and the Swi call order.
- **The AMBE codec was replaced.**
  - None of the D74's DDR codec (0xC2000000-0xC2019C00, 103 KB) is in the D75. None of its tables are either: 0 of 1226 8-byte chunks.
  - The D75 carries a different library ID string, `E5210  AMBE DSHP1.00.01` / `E5210  VTE0816SQ` at 0x1183D418 (H).
- **The D-STAR receive chain is already per band on the D74.**
  - There are two RX objects, each holding D-STAR state, and both run every block.
  - The D75 keeps the same 2-object design with bigger objects. It adds band-symmetric handlers and new IPC fields.
  - The real dual-RX difference is most likely the vocoder plus the ARM/UI, not the demodulator (M).
- **Hardware-facing I/O is the same, except GPIO and pinmux.**
  - Same McASP register values, same 10-slot frame struct, same shared-RAM mailbox, same command table.
  - The D75 adds one ARM→DSP command, a PINMUX2 write and different GPIO pins. **Do not run either image on the other radio.**

## 1. Container and load regions

The ARM loader copies `flash 0x60E00000` as follows (H). On the D74 the loader is at c00a68f0..c00a69a4; the D75 copy is identical at c00bcde2..c00bce94.

| file offset | size | → DSP address |
|---|---|---|
| 0x00000 | 0x40000 | L2 0x11800000 (r6) |
| 0x40000 | 0x20000 | shared RAM 0x80000000 |
| 0x60000 | 0xA0000 | DDR 0xC2000000 |

The version string sits at file 0x5FFF0 (= 0x8001FFF0) in both images. `tools/dsp_patch.py` REGIONS work unchanged.

Non-zero content and inferred layout (H for content, M for the bss/stack inference):

| | D74 V1.11 | D75 V1.03 |
|---|---|---|
| L2 .text | 0x11800000-0x1181FF00 (127.8 KB) | 0x11800000-0x11829B00 (166.8 KB) |
| L2 .bss (zero in file) | ~0x11820000-0x1182FB00 | 0x11829B00-0x1183A900 (refs up to 0x1183A8F8) |
| L2 .const/.data | 0x1182FB00-0x11833A00 | 0x1183A900-0x1183ED00 |
| reset SP / B14 | 0x11833330 / 0x11833808 | 0x1183E608 / 0x1183EB20 |
| **L2 free** | 0x11834000-0x1183FFFF = 48 KB (our L2FREE) | **at most ~0x1183ED00-0x1183FFFF ≈ 4.75 KB, unverified** |
| shram code+const | 0x80002000-0x80006E00, 0x8000A600-0x8000D400 | 0x80002000-0x80009800 (bss 0x80009800-~0x8000E0B0) |
| shram IPC area 0x80000000-0x80001FFF | see §3 | same layout + additions |
| DDR content | 0xC2000000-0xC2019C00 AMBE codec, 0xC201EC00-0xC2025B00 tables + init/cinit (0xC2023940) | 0xC2035000-0xC203A000 init + cinit (0xC20388C0) only. DDR bss 0xC2030000-0xC2035000 |
| DDR unused (no code refs) | 0xC2026000-0xC209FFDF (now ours, ~2.4 KB left) | **0xC2000000-0xC202FFFF and 0xC203A000-0xC209FFFF ≈ 600 KB** (M, needs a runtime canary check like the D74's) |
| image end | 0xC20A0000 window, trailer 0xFF | 0x99FE8 used |

Correspondences found during the mapping:
- Constant tables moved by about +0xAE18..+0xB240. Examples: D-STAR scramble table 0x11832258→0x1183D4F8, null AMBE 0x11832248→0x1183D4E8 (H).
- Shared-RAM tables 0x8000CBE0→0x80008FE8 and DDR tables 0xC20239F0→0xC2038978 (H).

## 2. Dual D-STAR RX

### 2.1 What the D74 DSP already does (H)
- Swi body 0x11814E20 calls 0x1181B5C0. That function calls the **per-band receiver 0x1180B9E0 twice**, with RX objects **0x11821170 (band 0)** and **0x11823C38 (band 1)**.
  - The two objects are 0x2AC8 apart.
  - They are constructed by c2023260 → c2022600(obj, band 0/1).
- Inside the receiver, the mode byte obj+5 selects the path. **mode 2 = D-STAR: `0x118077E0(obj+4760, sp+104, *(obj+28), *(obj+32), sp+8)`**, call site 0x1180BB34. When it returns 1, 8 samples (16 kHz) are copied to *(obj+16).
- The FM/AF path 0x11806B20 runs for every mode.
- The D-STAR per-band state (obj+4760: 0x11822408 / 0x11824ED0) has band-indexed accessors, for example 0x1181B7C0, 0x1181B800 and 0x1181D220..0x1181D2A0 (`[a0]` selects band 1).
- So **demod, sync and frame decode are instantiated per band on the D74 already**. Our hook's `dstar_dec_a` gate exists because band B's object also runs.

### 2.2 Vocoder
- **D74 (M):** the DVSI codec lives in DDR. It is driven only by the single **vocoder task 0x11818260**. That task loops on message receive 0x11813600. Message type 6 means init: trampoline 0x1181FB40 → c2024FC0 registers a function table at 0xC201EBF8. Other message types dispatch through c2025000 → table[type].
  - That is one task and one codec context. Both bands' D-STAR frame decoders would have to share it.
- **D75 (H):** that codec is gone, and the library ID string above shows a different one. **M:** it is linked into L2/const, since there is no DDR code.
- I did not prove whether the D75 runs two decoder contexts. Indirect evidence for per-band voice:

| evidence | conf |
|---|---|
| D75 RX objects **0x1182D5A8 / 0x118305A8**, stride **0x3000** (D74 0x2AC8, i.e. +0x538 = 1336 B per band). Dispatcher 0x118279A0 → receiver 0x1180CE00 ×2 | H |
| D-STAR state moved from obj+4760 to **obj+4944** (0x1182E8F8 / 0x118318F8). Decoder entry **0x118099A0**, call site `[b0] b` at **0x1180D3AC** (mode byte obj+5 == 2) | H |
| New per-band globals selected by band index right before the FM/AF call (0x1180D358..0x1180D370: 0x1182A3A2 vs 0x1182A22A) | H |
| Shared-RAM handlers come in exact band-0/band-1 pairs on the D-STAR state and objects (0x80006C64/0x80006CE4, 0x80006528/0x80006668, 0x80003464/0x8000346C ...) | H (code), M (meaning) |
| New shared-RAM IPC fields 0x80000758, 0x80000781, 0x8000078A, 0x8000078D, 0x8000083F, 0x80000D38..0x80000D6A. 0x80000781 = 0x80000681 + 0x100 looks like a second D-STAR data buffer | M/L |
| One extra ARM→DSP command (§3) | H (exists), L (meaning) |

### 2.3 Could D74 hardware do dual D-STAR RX?
- **Input: yes (H).** Both bands' discriminator samples reach the DSP every 0.5 ms block (frame struct ch0/ch1; our DMR/YSF RX uses both). The D75 uses the identical McASP setup (§3).
  - The D74 DSP already runs the band-B D-STAR receiver object. Only the ARM never sets band B to DV, and the stock codec is single-context.
- **Output:** there is one speaker AF slot (frame +24). Two voice streams have to be mixed or prioritised in software, as we already do for DMR A/B.
- **Cost (L):**
  - The band-B GMSK demod already runs on the D74.
  - The extra cost is a second 0x118077E0 per block (sync, FEC, slow data; not measured) plus a second AMBE 3600x2400 decode.
  - Our float mbelib AMBE+2 decode measures about 15k cycles/block on average (heavy stages ≤57k, spread). A fixed-point DVSI decode is probably cheaper.
  - Estimate: **+10-25k cycles/block** with both bands in DV, against 139.2k (stock + ours ≈109k today).
  - That fits only if our 4FSK front ends idle on a band that is in DV mode. The `dstar_ok`-style gating already exists for band A.
- **Memory (L/M):**
  - Stock band-B state already exists on the D74.
  - A second codec context is not possible with the D74's DVSI build: it has one context and no API to make a second. The practical route is **our own band-B voice decode**. mbelib `ambe3600x2400` is already vendored, and the XCODE build links mbelib-neo `ambe3600x2400.c`.
  - Feeding it needs the band-B D-STAR frame bits, either before 0x118077E0 calls the codec or from our own GMSK demod.
  - Rough cost: about 2-4 KB of state plus DDR code. The D74's DDR is the constraint (~2.4 KB free): something must move or shrink.

## 3. Could one image run on the other radio? **No.** Keep the DSP image matched to the model.

| item | D74 | D75 | same? |
|---|---|---|---|
| Loader / regions | §1 | §1 | **H same** |
| McASP0 RX regs (traced) | RMASK FFFFFFFF, RFMT 80F0, AFSRCTL 112, ACLKRCTL A0, AHCLKRCTL 8000, RTDM 3, RINTCTL 9 | same values | **H same** |
| McASP0 TX/pins | XFMT 80F0, ACLKXCTL A3, AFSXCTL 112, XTDM 3, CLKCHK FF0008, SRCTL0/4/12=2, 1/14=1, PFUNC E200AFEC, PDIR 14006DE2 | same immediates seen (ACLKXCTL 163, CLKCHK FF0008, SRCTL 2/1, PFUNC, PDIR) | **H** values, M that every slot is identical |
| Frame struct (10 × 24 int32 slot pointers, 96 B apart) | 0x118273F0 → 0x11828E70.. | **0x1182D1B8** → 0x1182CDF8.. | H same layout |
| McASP start / EDMA (XGBLCTL/RGBLCTL bit order, EDMA CC0 0x308/0x2228/0x240/0x348, PaRAM 0x4000/0x4014/0x4400) | | same registers, different code | M same |
| GPIO | via bank helpers: GP1[13], GP1[14] (bank01 bits 29/30), bank23 bits 10/13/15 | SET/CLR_DATA01 directly: **GP0[3], GP0[5]** (bits 3/5), bits 29/30, plus SET_DATA23 | **H different** |
| SYSCFG | PINMUX helper (0x01C14120 + n) | init **clears PINMUX2[11:8]** (0x01C14128) | **H different** |
| CHIPSIG to ARM (0x01C14174), cache regs | yes | yes (adds 0x01840CE4) | M same |
| Mailbox ARM→DSP 0x80000000, DSP→ARM 0x80000080 hdr / 0x80000084 payload, beep list 0x80000480, D-STAR TX config 0x80000600..0x80000754, 0x80000A00.., 0x80000C00.., 0x80001000..0x80001134 | yes | same addresses | **H same** |
| shram 0x80001F00-0x80001FFF (OpenD74 scratch) | unused by stock | unused by stock DSP | H (DSP side only; the D75 ARM side is unchecked) |
| ARM→DSP command handler table (idx = class*32 + cmd, M) | 0x8000CF78, 288 entries, 45 implemented | 0x80009350, 288 entries, 46 implemented. **All D74 slots kept, plus one new: idx 0xE1 (class 7 cmd 1)** | H |

Verdict:
- **The audio I/O and IPC transport are compatible. Pinmux, GPIO, the codec and the per-band state contract are not.**
- A D75 image on a D74 would drive GP0[3]/GP0[5] and remux a PINMUX2 field.
  - Neither belongs to the DSP on the D74.
  - The D74 ARM would also never send the new command or fill the new fields.
- A D74 image on a D75 would lack the per-band config the D75 ARM sends, and would leave the D75's DSP-owned GPIOs alone.
- Either way, the outcome is undefined. Do not flash a DSP image onto the other model (H for the differences, L for the exact symptoms).

## 4. Porting OpenD74's DSP hook to the D75

| OpenD74 dependency (D74) | role | D75 equivalent | conf |
|---|---|---|---|
| CALLP 0x11804C54 / 0x1180B790 → feeder **0x11815420** (`orig_feeder`) | per-block entry | **CALLP 0x11808CC0** (mixer) / **0x11813CDC** (RX-only path) → **0x11820A20**. Same arg (state+0x164) | **H** |
| CALLP 0x11814EC0 → txpack **0x11815120** | speaker override | **`b` at 0x11814D2C and 0x11814D38** (B+ADDKPC, two paths) → **0x11818E80**. The D75 version also clips the 4 outputs | M-H |
| CALLP 0x1180BB34 → D-STAR dec **0x118077E0**, st = 0x11821170+4760 | band-A gate | **`[b0] b` at 0x1180D3AC** → **0x118099A0**, st = **0x1182D5A8+4944 = 0x1182E8F8** | H |
| CALLP 0x1180BD8C → FM TX chain **0x118067C0** (T+56) | DMR/4FSK TX | **`[a0] b` at 0x118140CC** → **0x1180BE40** (float consts 0x3FC63FA0 / 0x413385E0 match) | H |
| CALLP 0x1180BD78 → DV generator **0x1180D620** (T+776) | DV TX hook | **`[!a0] b` at 0x118140D0** → **0x11812BE0** (consts 0x3FB4CE08 / 0x4020C2BF / 0x3E809BCC match). Taken for T+24 ∈ {2,3}: **mode 3 is new** | H (targets), M (args) |
| TX loop 0x1180BD98 (out = −in → mod buf) | | sploop at 0x11814100..0x11814124 | H |
| TX object T 0x11827448; T+24 mode 0x11827460 | | **0x11834580**; +24 = 0x11834598. Same constructor layout (c2036900) | H |
| 0x11827370 float / 0x11827390 int16 mic | mic sources | **0x118344E0 / 0x11834500** (T+28 / T+32) | H |
| 0x118273C0 modulator in (T+44) | | **0x11834530** | H |
| 0x11821110 / 0x11821140 USB-feeder alt sources (T+52/48) | | 0x1182D548 / 0x1182D578 | H |
| 0x118273F0 frame struct (CHAN, +24 spk, +28 DAC) | RX samples / speaker | **0x1182D1B8** | H |
| Mixer state 0x11826700 (+8 mic byte 0x11826708, +0x12 mode 0x11826712, +0xC0, +0x174) | | **0x118335A8** (+8 = 0x118335B0, +0x12 = 0x118335BA, +0xC0 = 0x11833668, +0x174 = 0x1183371C, all seen) | H |
| Gain/shift 0x11826870/2 (state+0x170), fn 0x1181AA00 | DMR TX level | **0x11833718/A**. The multiply is inlined in mixer 0x11808220 at 0x118088A0.. (ldhu/ldh a11[184]/[185], mpy2). There is no separate gain function | H |
| 0x1181AB40 (int16<<16 → +28) | | inlined | M |
| DV gen object 0x11827774 (= T+776+0x24); +0x918 0x1182808C, +0x91A ring, +0x95A CE 0x118280CE, +0x95B, +0x95C, +8 state 0x1182777C | EOT / PTT-release / walk | obj = **0x118348AC**: +0x918 **0x118351C4**, ring **0x118351C6**, CE **0x11835206**, CF 0x11835207, D0 0x11835208, state 0x118348B4. The D75 code uses the same offsets (0x918/0x91A/0x95A-0x95C all present) | D H, obj fields M |
| W_BASE 0x11827800 (obj+0x8C, debug) | | 0x11834938 | M |
| Mailbox 0x80000080/84 | status to ARM | same | H |
| 0x1181FDE0 → shram 0x800043C0 send (seq, valid bit, CHIPSIG) | | **inlined**. Send path around 0x1180F734..0x1180F8D4 (CHIPSIG at 0x1180F8B8). Reimplement it in our code | M |
| 0x1181FE00 → 0x8000BE60 L1D writeback | | the 0x01845040 user at ~0x800023C0 (also inlined at 0x1180F864, 0x11814A50) | M |
| 0x8000CA60 (stock seq byte read by hook) | | not found. Candidates near 0x800098A4 | L |
| 0x80000480 beep list, 0x80001F00-0x80001FFF our scratch | | same / unused by stock DSP | H |
| Per-band RX objects 0x11821170 / 0x11823C38 | | 0x1182D5A8 / 0x118305A8 | H |
| `L2FREE` 0x11834000 (48 KB), `DDRFREE` 0xC2026000, `HIFREE/HIBSS` 0xC20B0000.. | link.ld | **L2: ≤~4.75 KB at 0x1183ED00 (unverified).** DDR: 0xC2000000-0xC202FFFF or 0xC203A000-0xC209FFFF. 0xC20A0000+ needs the same canary check | M |

Effort and what to automate:
1. **`dsp_patch.py`:** add re-encoding of B-displacement branches. Keep creg/z and change only cst21, exactly like CALLP. 4 of the 8 D75 sites are plain or conditional `b`/`bnop` with ADDKPC, not CALLP. About 0.5 day.
2. **hook.c / entry.S:** move the ~35 stock addresses into a per-model header (`model_d74.h` / `model_d75.h`). Re-derive the args of the inlined TX paths: b10 in 0x11813D20 is first loaded with T+2. Our `dmr_txmod` stubs must follow the B+ADDKPC return convention, which they already do (`b3`). About 1-2 days.
3. **Memory:** the D75 has no fast L2 room.
   - Our L2 per-block code (~48 KB: entry, hook, dmr_rx, mbelib hot paths, sincos) must run from DDR through cache, or the L2 cache config must change. Our measurements put cold L1P from DDR at about 50k cycles per stage.
   - Expect a significant re-tuning effort, plus an unknown stock load on the D75 (dual voice decode).
   - Gain: DDR space is plentiful, about 600 KB against the D74's 2.4 KB.
   - About 3-5 days plus profiling.
4. **Validation:** this needs a D75 on the bench.
   - Re-run the stock-address sanity checks: a probe build that only reports values at the mapped addresses via the status mailbox.
   - Cover every mode, including the stock FM and D-STAR regression set.
   - Several days.
5. **Automatable now:** the anchors used here would make a reusable matcher (prototype scripts were kept outside the repo):
   - (a) DDR-init constructor store patterns (object field offsets), which map every bss object;
   - (b) 32-bit float immediates in MVK/MVKH pairs, which identify DSP algorithm functions;
   - (c) block-matching of constant tables, which gives the D74→D75 address deltas;
   - (d) Swi-body call order plus per-band dispatch pairs;
   - (e) CHIPSIG / McASP / L1D register refs.
   - Plain normalised-instruction or n-gram matching **does not work**: only 34 exact matches, because of the compiler change.
6. **Total:** about 1.5-3 weeks for the DSP side with hardware access. Add the ARM side, which another agent covers.

## 5. Not done or open
- The D75 vocoder task and codec API. It is not located beyond the ID string, so the decoder instance count is unproven.
- The meaning of the new command 0xE1 and of the shram fields 0x80000758..0x8000083F.
- The exact free L2 tail on the D75.
- The D75 ARM's use of 0x80001F00-0x80001FFF and of DDR 0xC2000000-0xC202FFFF.
- The D75 stock cycle load.
