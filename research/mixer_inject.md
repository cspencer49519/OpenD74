# Injecting our decoded voice into the stock mixer's per-band AF input (static RE)

By jcmerg (GitHub PR #10, 2026-12-20). The implementation on this branch follows design A (§6).

Goal: stop overwriting the finished speaker channel (frame +24) in `dmr_txpack` (`spk_override` / `mute_update`). Put our
voice into the stock mixer's per-band 16 kHz AF input instead, the way D-STAR voice gets there. The stock then handles
balance, volume, FIR, beeps, and mixing with the other band.

Static analysis only (V1.11). Nothing was built, flashed or run. Sources: the full L2-image disassembly (scratchpad
`dsp_full.txt` = `tic6x-elf-objdump -D -EL -b binary -m tic6x --adjust-vma=0x11800000 re/v111/02_DATA_00E0_00e00000.bin`;
the shared-RAM and DDR code inside that image are shown at wrong VMAs, but CALLP targets are PC-relative and stay
consistent), the ARM image `re/v111/00_FIRMWARE_00200000.bin` (Thumb at 0xC0000000), `dmr/dsp/hook.c`, `entry.S`, and
`research/beep_mix_dstar.md`, `dsp_tx_path.md`, `dstar_rx_play.md`, `dual_dstar.md`, `beep.md`.
Confidence: **H** = read in code, **M** = structural inference, **L** = guess.

## 0. Summary

* `dmr_hook` at 0x11804c54 runs **after** the mixer has used 0x11820F50/70 and written the speaker output. It replaces the
  **USB-audio feeder** 0x11815420, not anything in the mixer itself. (H)
* 0x11820F50 (band A) and 0x11820F70 (band B) are `*(rxobj+16)` of the per-band receiver objects 0x11821170 / 0x11823C38.
  The receiver 0x1180B9E0 **memsets them at the start of every block**, unconditionally. The FM/DV demodulator 0x11806B20
  then fills them, or the D-STAR decoder output is copied over them. The format is float x8 at 16 kHz, full scale 1.0
  (= int16 × 2^-15). Because the buffer is rewritten every block, writing it ourselves is safe and does not accumulate. (H)
* 0x1182088D/E/F come **only** from the ARM. The shared-RAM handler copies the word shm 0x80000478 → 0x1182088C (volume,
  AF A, AF B, AF 3). The ARM writes byte 0x80000479+n = "audio task source n open", where n = 0 is A and n = 1 is B. The
  **only DSP reader is the mixer**. The index is not swapped: 0x1182088D gates band A. (H)
* The balance bytes 0x11820882/83 come from ARM class 1 cmd 7 (shm 0x80000468 +6/+7, table 0xC0163C88). Gain = 10^((x−240)/40):
  0xF0 = 0 dB, 0xE4 = −6, 0xD8 = −12, 0xC0 = −24, 0 = mute. They are applied as floats 0x118267D4 / 0x118267D8. (H)
* **Feasible.** The cleanest general hook is to CALLP-redirect the mixer's two AF-flag getter calls, **0x1180481C
  (→0x1181D780)** and **0x11804858 (→0x1181D7A0)**. The hook writes our 8 floats into 0x11820F50/70 and returns the flag.
  This works in every band mode (DV, DR and FM-named channels) and writes no shared flag. Constraint: the stub must preserve
  **every register except A4**, because the TI compiler used interprocedural register allocation (§1.3). For DV/DR channels
  only, an alternative already exists and is proven on hardware: `dstar_dec_a` returns 1 with our audio in `out`, which is
  exactly what `term_dec` does for terminal mode.

## 1. Where our hooks sit (question 1)

### 1.1 Mixer 0x118047C0, annotated order (a11 = 0x11826700, b28 = 0x1182670D, a14 = frame struct) (H)
```
118047d0  if any of 0x1182670D/E/F == 5: 0x118191C0(0x11826874, 0x11827328)        test oscillator
1180481c  a = 0x1181D780()  (= *(u8*)0x1182088D);  if (!a) memset(0x11820F50, 0, 8)   <-- proposed hook 1
11804848  sp+8   = 0x11820F50 * *(f*)0x118267D4   (0x1181AA40 out,in,gain,n)
11804858  b = 0x1181D7A0()  (= *(u8*)0x1182088E);  if (!b) memset(0x11820F70, 0, 8)   <-- proposed hook 2
1180488c  sp+104 = 0x11820F70 * *(f*)0x118267D8
118048a2  sp+200 = sp+8 + sp+104                    (SPLOOP, 8 floats)
118048c4  fir = *(u8*)0x1182087A ? 0x118267DC : 0x118267EC
118048e4  af16(sp+392) = 0x1181A940(fir, out=sp+392, in=sp+200)
118048f4  memset(af48 = sp+296, 0, 24);  11804904 memset(sp+520, 0, 8)
1180491a  if *(u8*)0x11826708 == 1:  mic ch2 (frame+8) → ×2^-31 ×0.1585 → biquads → Q15 → decim. → 16 kHz in sp+520
             if !*(u8*)0x1182670C:  if bandB mode (0x11823C3D) == 7 && 0x1182088E:
                                       0x11820F70 = s16→f(sp+520)     (AFTER the mix, see §6)
                                       af48 = sidetone × gainB
             else if 0x1182088F: af48 = copy
11804a24  0x11826A58 / 0x11826A57 branches (TX-related monitor paths; may re-zero af48), TX modulator +28 (0x11804ae8/af4)
11804b34  out1 = 0x1180E9C0(sp+8, af16, tone 0x11827308, af48, interp 0x1182681C, 1.99526*vol, sel 0x1182670D, en 0x11826709)
11804b64  frame+24 = spint(out1 * 2^31);   +32 and the 3rd output likewise
11804bf8  sp+424 = Q15(out1)  (0x1181C780 = float→int16 via 0x11818E60)
11804c0c  if 0x11826710: sp+424 = interleave(0x11821110, 0x11821140)        (USB alternate sources)
11804c54  0x11815420(a4 = 0x11826864, b4 = sp+424)       <-- our dmr_hook (entry.S → dmr_process → tail-jump 0x11815420)
11804c64  switch *(u8*)0x11826A54 (1..4, table 0x1183368C) …; 0x11810660(0x11826A20, sp+424)
```
* **dmr_process runs after the mixer has read and mixed the band AF and written +24.** If it wrote 0x11820F50/70, the next
  block's receiver would memset that first. Writing from there is useless. (H)
* `dmr_txpack` (CALLP 0x11814EC0 in the Swi body, replacing pack 0x11815120) runs after the whole mixer. (H)

### 1.2 The original callee and the second site (H for code, M for naming)
* **0x11815420(obj, int16 *src)** is the USB-audio feeder (hook.c's existing name, and consistent with the code). If
  obj+8 != 1 and obj+7 == 1, it copies 24 int16 to `*(obj+0)` and advances the pointer. A count at obj+4 wraps after 500
  blocks and resets the pointer to 0xC3D10000 (DDR). Then 0x1181BD80 notifies. obj = 0x11826864 at the mixer site.
* **0x1180B790** is inside **0x1180B5A0**, the Swi body's alternate path, taken when byte 0x11826712 != 0 (`0x1181D4E0`).
  That path runs no receivers and no mixer. In normal RX/TX (0x11826712 == 0), **0x11804C54 is the call site that runs
  every block**. (H for the branch; M that 0x11826712 is 0 in all normal operation, which fits the fact that dmr_process
  runs every block with RX working.)

### 1.3 Register hazard for new hooks inside the mixer (H)
The mixer keeps scratch registers live across calls to its small leaf callees. Two examples: **B28** (0x1182670D) is set
at 0x118047C4 and used at 0x11804B18. **A1** (0x118267D4) is computed at 0x11804840 and used at 0x11804878, *across*
`callp 0x1181AA40` and `callp 0x1181D7A0`. That means the TI compiler knew those callees leave A1 and B28 alone.
0x1181D780/D7A0 touch only A4. A gcc-compiled replacement may clobber A0–A9, B0–B9 and A16–A31/B16–B31. **A redirect at
0x1180481C / 0x11804858 needs an asm stub that saves and restores all of A0–A31/B0–B31 except A4 (plus ILC/RILC if our
code could use SPLOOP), and switches to our own stack.** The existing redirects are safe without this: after 0x11804C54
the mixer only uses A15/A11/B15, and after 0x1180BB34 the receiver only uses A11/B11/B13. The same hazard applies to
any other new redirect inside 0x118047C0.

## 2. Who writes 0x11820F50 / 0x11820F70 (question 2)

* DDR-init constructor (image VMA 0x11882600, called at 0x1188326C/78 as `ctor(0x11821170, 0)` and `ctor(0x11823C38, 1)`)
  sets the per-band RX object: +4 = band index; +8 = 0x11820DD0 / 0x11820E30; +12 = 0x11820E90 / 0x11820EF0;
  **+16 = 0x11820F50 / 0x11820F70 (AF, float x8, 16 kHz)**; +20 = 0x11820F90 / 0x11820FF0 (x24, the mixer's sel 2/3
  sources); +24 = 0x11821050 / 0x118210B0. Object 0 = band A. (H; band A = object 0 also matches hook.c `dstar_dec_a`
  and the working `term_dec` on band A.)
* Receiver **0x1180B9E0(obj)**, called for both bands by 0x1181B5C0 (A then B), every block on the normal path:
  ```
  memset(*(obj+16), 0, 8); memset(*(obj+20), 0, 24); memset(*(obj+24), 0, 24);       // unconditional
  if (0x1181BC40(obj[4]) == 1) switch (mode = obj[5]) {     // mode getter for others: 0x1181B600(band)
    case 0,1,2:  copy / sign-flip 20 floats from *(obj+8); 0x11817E60(obj+36, ...);
                 0x11806B20(obj+56, af16=*(obj+16), *(obj+20), *(obj+28), *(obj+32), sp+8)   // FM/NFM/DV demod → AF
                 if (mode == 2 && 0x118077E0(obj+4760, sp+104, …) == 1)                    // callp 0x1180BB34 = dstar_dec_a
                     memcpy(*(obj+16), sp+104, 8);                                          // D-STAR voice replaces FM AF
    case 3: 0x1180FE20, 4/5: 0x11819940, 6: 0x11817CE0, 8: 0x1180DD20   (AM/SSB/CW-type demods, obj+0x1200)
    case 7: nothing
  }
  ```
  The buffer is **rewritten from zero every block, so writing it is not cumulative**. (H)
* Format: float, 8 samples, 16 kHz. Scale for D-STAR: int16 PCM × 2^-15 (`0x1181C8C0` → `0x1181A480`, multiplier
  0x38000000), ×2 upsample, interpolation FIR (state st+5648), ×0.70794. Our `term_dec` already uses this tail with
  `×0.70794×TRM_LEVEL` for our modes. (H) For FM the exact level of 0x11806B20 was not traced. It is in the same float
  domain, ~±1 full scale. (M)

## 3. AF-open flags 0x1182088D/E/F (question 3)

* **DSP side (H):** the shared-RAM handler (image VMA 0x11843640, class 1 cmd 8) does `*(u32*)0x1182088C = *(u32*)0x80000478`
  (volume, AF A, AF B, AF 3), and it flags only a *volume* change (b14+82). The **only readers** are the getters
  0x1181D780 / D7A0 / D7C0, and these are called only from the mixer: 0x1180481C (A), 0x11804858 (B), 0x118049E0 (B, mic
  copy), 0x11804A0C (AF 3).
* **ARM side (H for the chain):** the audio task 0xD message 0x00D10801 {x, n} (c009446E) sets `amp[0xC235DB80+1+n] = 0`
  (open) with source 3+n. That covers n = 0 band A, 1 band B, 2 third source. c00947B4 → c00946D0(n, open) sends 0xF31F01
  → c00C5F06 → c0060CDC: shm 0x80000479+n ← open, then class 1 cmd 8. 0x00D10A01 closes. The radio task sends D10801
  with {_, band−1} (A → 0). Our `ui.c amp_sync` sends {1, call_band}. **0x1182088D = band A, 0x1182088E = band B, not
  swapped.**
* **Meaning:** "the ARM has this band's audio source open". For FM that is squelch / tone squelch / monitor as decided by
  the radio task. For DV/DR it is the DV module getter c00EB640, which opens only for D-STAR DV-active (dstar_rx_play.md
  B.3). It is not the raw RF squelch.
  - DR (or DV) band carrying YSF/DMR/…: the **stock leaves it 0** (H via c00EB640). It becomes 1 only while our ARM patch
    holds the source open (`amp_sync`, `call_live && !call_tag`). (H for code, M for timing: it is 0 until call_live.)
  - Exception in c00946D0 (H): if both bands' sources are open and the balance setting byte (c0063CDC) == 9, the
    non-operating band (c0063CE2) is forced to 0. This is the "operating band only" balance position. Balance 9 itself
    sends 0 dB / 0 dB.
  - Beep id 2 closes all band sources (beep.md).
  - Single-band mode: not traced (L). The hidden band most likely has its source closed or the receiver idle.
* **Why band A went silent when we used AF_OPEN(b) as "other band audible":** not decidable statically. The flag
  semantics and index are as assumed. During a call, though, `spk_override` replaces +24 completely, whatever any flag
  says, so band A's FM is lost by design. And `mute_update` zeroes the whole channel whenever its `other_on` test fails.
  Any FM band whose source is not open, including during the ARM's open latency, therefore muted everything. (M)

## 4. Balance and FIR select (question 4)

* ARM `c0060FA8(bal)` (class 1 cmd 7, shm 0x80000468 → DSP 0x1182087C..0x1182088B, handler image VMA 0x11842220, with
  per-byte change bits at b14+80) writes byte 6 / byte 7 = **0x11820882 (A) / 0x11820883 (B)** from table **0xC0163C88**:
  bal 0..8 = (F0,00) (F0,C0) (F0,D8) (F0,E4) (F0,F0) (E4,F0) (D8,F0) (C0,F0) (00,F0); 9 and ≥10 = (F0,F0). (H)
* The DSP's 0x11803B60 (b10 = 0x11826700, called from 0x11805700 every block and from 0x1180B5A0) handles the change
  bits: `*(f*)0x118267D4 = 0x11819AC0(*(u8*)0x11820882)` and `*(f*)0x118267D8 = 0x11819AC0(*(u8*)0x11820883)`.
  0x11819AC0(x) = 0 if x == 0, 1.0 if x > 240, else 10^(0.025·(x−240)) (H). Those floats are the A/B weights at 0x11804848
  / 0x1180488C (H).
* 0x1182087A comes from class 1 cmd 6 (shm 0x8000045C, 12 bytes → 0x11820870..7B, handler VMA 0x11842EE0). If != 0 the
  mixer FIR is obj 0x118267DC, if 0 it is 0x118267EC. 0x11803B60 reconfigures 0x118267DC from 0x11827358. The same byte
  also selects the second mic biquad. Its user-facing meaning (RX/TX audio EQ?) is not identified (L).

## 5. af48 (sp+296) as a 48 kHz injection point (question 5)

af48 is zeroed unconditionally at 0x118048F4 (`callp 0x1181C940(sp+296, 0, 24)`). In `0x1180E9C0` case 1 it becomes
`out = interp(af16·gain) + af48·gain`. While a beep plays (0x11826A55 == 1) it is dropped (x48 = 0), like the AF (H). So
redirecting the 0x118048F4 memset to "fill with our 48 kHz voice" is possible: no resampling, volume applied, beep
handled. **Drawbacks:** (a) no per-band balance (we would multiply by 0x118267D4/D8 ourselves, which is trivial); (b) it
bypasses the band FIR; (c) the 0x11826708 / 0x11826A58 TX-monitor branches may overwrite or re-zero it (M); (d) the
same register hazard as §1.3. **Second choice.** The af16 route reproduces exactly what D-STAR gets.

## 6. Feasibility and recommended design (question 6)

**(a) Writing 0x11820F50/70: yes (H).** Write after the band's receiver (0x1181B5C0) and before the mixer reads it
(0x11804848 / 0x1180488C). Format: 8 floats at 16 kHz, full scale 1.0.
**(b) Forcing the AF flag:** it does not need to be written at all if the hook *is* the flag getter (design A below). The
ARM's cmd 8 copy then never conflicts. If the flag is written as a byte instead, rewrite it every block before the mixer,
because every cmd 8 (any volume change) overwrites all four bytes. Nothing else on the DSP reads or resets them (H).
**Stock D-STAR on the same buffer:** for a band in one of our modes `dstar_ok[b] = 0`, so `dstar_dec_a` returns 0 and the
receiver leaves the FM-demod AF there (buzz from the digital signal). Our write replaces that. In design A our write
comes later than the receiver's, so it always wins (H).

### Design A (recommended, all band modes)
1. `dsp_patch.py --callp 1180481c=af_gate_a --callp 11804858=af_gate_b`. Both are plain 32-bit `callp`. 0x1180481C is a
   non-compact packet. 0x11804858 sits in compact packet 0x11804840 (header 0xE2000300 at 0x1180485C), the same situation
   as 0x11804C54. Do **not** redirect the third 0x1181D7A0 call at 0x118049E0 (TX mic path).
2. L2 entries: small asm stubs that save all registers except A4 (see §1.3), switch stacks, call the C body in DDR,
   restore, `b b3`.
3. C body `af_gate(b)`:
   - band b not on one of our digital modes, or TX active → `return *(u8*)(0x1182088D+b)` (stock behaviour).
   - band b on our mode: write `(float*)(b ? 0x11820F70 : 0x11820F50)[0..7]`, either our voice from this band's 8 kHz
     PCM ring through the stock tail (`S16TOF(a,pcm,4); UPS2(t,a,2,4); IFILT(st_b+5648, a, t); GAINF(af, a,
     0.70794f*TRM_LEVEL, 8)` with `st_b = rxobj_b + 4760`, i.e. filter state 0x11823A18 for A and 0x118264E0 for B; the
     stock decoder that owns this state does not run on that band) or **zeros** when there is no voice and a signal is
     present (the per-band replacement for `mute_update`). Return the ARM flag. That keeps "operating band only" and the
     ARM's open/close, and relies on `amp_sync` to open the band during calls. Optional: also return 1 while our call is
     live, to cover the ARM's open latency (this would override balance-9 muting).
   - PCM ring: `dmr_process` (at 0x11804C54, after the mixer) pushes vocbuf[5,11,17,23] per block, as `trm_pcm_put` does,
     per band. The gate pops one entry per block. The latency is one block (0.5 ms) plus the FIR.
4. Remove `spk_override` / `mute_update` / `vol_gain` / `vol_learn` / beep freeze from the injected path. `dmr_txpack`
   becomes a plain pack again (the `STOCK_TONE_ON` handling is then automatic, see below). Keep AGC on vocbuf.

### Design B (DV/DR channels only, no new hook site)
Extend `dstar_dec_a`: for band b with `!dstar_ok[b]`, do what `term_dec`'s `trm_kind` branch does (pop PCM → stock tail
into `out` → return 1). The receiver copies it into the band AF (H, already proven by terminal mode on band A). This needs
the AF flag to be 1, either from `amp_sync`'s D10801 or by writing 0x1182088D+b = 1 there each block. It does not cover
FM-named digital channels (mode 0: `dstar_dec_a` is never called) and requires `0x1181BC40(band) == 1`.

### What the stock then does by itself (H, beep_mix_dstar.md §5)
* Per-band balance (0x118267D4/D8), the band FIR, volume ramp ×1.99526·*(f*)0x11826800, and mixing with the other band's
  FM.
* Beeps: while 0x11826A55 == 1 (tone running + 20 ms), `0x1180E9C0` outputs the tone alone and drops af16 and af48. Our
  voice is suppressed exactly like D-STAR. USB audio (sp+424 → 0x11815420) then also carries our voice.

### TX interplay (H for code, M for meaning)
At 0x118049E0..0x11804A08, only when 0x11826708 == 1 (mic active), 0x1182670C == 0, band B mode (0x11823C3D) == 7 and
0x1182088E != 0, the mixer writes the 16 kHz mic into 0x11820F70. This happens *after* the mix in that block, and the band B
receiver clears it at the start of the next block, so it never collides with a pre-mix write. The consumer of that copy
was not found (another task, L). Rule: do not inject while 0x11826708 == 1 or our TX is on, and leave the 0x118049E0
call site alone.

## 7. Open risks
* Register preservation in the new mixer redirects (§1.3). A wrong stub produces corrupted gains or pointers (A1 →
  wrong band-B gain address), not a clean crash.
* L2 space for two stubs (the hr_* jump trick only covers the branch; the register save code can live in DDR as long as
  the stub jumps there before touching anything).
* The ARM's AF open (amp + flag) lags the start of our call. The first syllable is lost unless the gate returns 1 early.
* Level: TRM_LEVEL (3.5) was calibrated for band A terminal playback through the same tail. It should transfer, but the
  user also reports the current level as too loud, so re-check.
* Mode 7 (band B) and the 0x11826A58 / 0x11826A57 / 0x1182670C branches are not understood (L).
* Single-band mode behaviour of the flags and receivers was not traced.

## 8. Hardware checks
1. Peek 0x1182088C..F and 0x118267D4/D8 for: band A FM squelch open/closed; band B DR with a YSF call (before and after
   `call_live`); every balance step (expect 1.0 / 0.063 / 0.251 / 0.501 / 0 per §4); single-band mode; balance 9 with both
   bands open.
2. Install the gate stubs **passing the stock flag through unchanged, with no injection**. Audio must be identical, with no
   glitches. This proves the register handling.
3. Inject a 1 kHz tone into 0x11820F70 only. Check that the balance B steps scale and mute it, the volume knob works, key
   beeps replace it, and band A FM plays at the same time.
4. Real calls: band B YSF/DMR in DR with band A FM active (both audible, balance works); FM-named DMR channel; band A
   digital with band B FM; the stock D-STAR band next to a band in our mode.
5. TX in FM, DV and our modes with band B digital: check sidetone/mic and that nothing is injected during TX.
