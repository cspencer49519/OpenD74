# TH-D74 DSP TX path (V1.11), static analysis, partial

Status: **partial**. The output-side data flow is solid. The modulator internals, the command-ID mapping and the AMBE encoder budget are still open (see the last section).
Sources: re/dsp_objdump.txt (L2), re/dsp_ddr_objdump.txt (DDR init). Scratch: research/scratch_dsp/ (f_118047c0.txt, f_1180bbe0.txt, f_1180d620.txt, kpairs.py = MVK/MVKH constant indexer across all three listings).

## 1. Swi body gating (0x11814e20)
- `mode = 0x11813300()`. If it returns 255 the whole block is skipped. After the shared-RAM stages, the block is also skipped whenever `mode != 0`, and then the **TX pack 0x11815120 is not called** either.
- `0x1181d4e0()` returns byte 0x11826712. If it is 0: 0x1180ecc0, 0x1181e040, 0x11805700, 0x1181b5c0 (D-STAR RX), **0x1181e540 → 0x1180bbe0 (TX modulator dispatcher)**, **0x118047c0 (audio/TX mixer, writes +24/+28/+32)**. If it is non-zero: 0x1180b5a0 (RX-only path, zeroes +28).
- So TX can only happen on the 0x11826712 == 0 branch. (High confidence.)

## 2. Modulator output (frame +28) — HIGH confidence
In 0x118047c0 (a14 = frame struct 0x118273F0, a11 = state 0x11826700):
```
11804ae8 callp 0x1181aa00(a4=0x11826870 obj, b4=sp+424 out, a6=0x118273C0 in, b6=24)
11804af4 callp 0x1181ab40(a4=*(struct+28), b4=sp+424, a6=24)
```
- `0x1181aa00(obj,out,in,n)`: out[i] = (s16 gain @obj+2 * in[i]) >> (u16 shift @obj+0). Int16 in, int16 out.
- `0x1181ab40(dst,src,n)`: dst[i] = (int32)src[i] << 16. This writes the McASP AXR1.R slot, which is the modulator DAC.
- **The modulator input is the int16[24] buffer 0x118273C0 at 48 kHz**, scaled by a single gain/shift pair at 0x11826870/0x11826872. No filtering happens between 0x118273C0 and +28: just one multiply, a shift and `<<16`. That makes it a clean hook point. The gain/shift values are set at runtime (likely calibration or deviation adjust from the ARM). Not yet traced.

## 3. Who fills 0x118273C0: TX dispatcher 0x1180bbe0 — HIGH confidence on structure
TX object **T = 0x11827448** is initialised by DDR init 0xC2022AC0:

| off | content |
|---|---|
| +0 h, +2 h | flags (0x1182744A bit0/bit1 cleared/acted on each block) |
| +5 b, +7 b | source select (float 0x11827370 vs int16 0x11827390) |
| +8 | upsampler obj {coef 0x11828428, state 0x11828568, n=8, taps=80} (16k→48k) |
| +24 b | **TX mode: 2 = DV (0x1180d620), else analog (0x118067c0)** |
| +28 | 0x11827370 float[8] (16 kHz TX audio in) |
| +32 | 0x11827390 int16[8] |
| +36 | 0x118273A0 int16[8] |
| +40 | 0x118273B0 int16[8] (monitor/sidetone out) |
| +44 | **0x118273C0 int16[24] (modulator out)** |
| +48/+52 | 0x11821110 / 0x11821140 (USB-feeder alternate sources) |
| +56 | analog-TX sub-object; +776 = DV-TX sub-object |

Per block, 0x1180bbe0 does this:
1. Clears *(T+40) (8) and *(T+44) (24).
2. **Returns early unless `0x1181bc40(2) == 1`.** This is the TX-active test (state 2 = TX?). Medium confidence.
3. Takes 16 kHz audio from 0x11827370 or 0x11827390 (or zeros), upsamples ×3 to 48 kHz (`0x1181a940`, obj T+8) into sp+104, and writes 8 samples to 0x118273B0.
4. `if byte[T+24]==2`: `0x1180d620(T+776, out=sp+200, in=sp+104)` (DV: calls 0x11812c00 → 0x118018a0 D-STAR frame/sync generator, 0x8000b1a0, then interp 0x1181a980 and gain 0x1181aa00 obj T+776+32). Otherwise: `0x118067c0(T+56, out, in, b6=flag)` (analog: biquads, limiter-like 0x118107a0, interpolators, CTCSS/DTMF helpers likely).
5. **0x118273C0[i] = −(int16)out[i]** for 24 samples (the polarity is inverted here).

The cleanest TX hook is therefore the 24-sample loop at **0x1180bd98–0x1180bdc8** (or the call sites 0x1180bd78 / 0x1180bd8c). Replacing the out[] buffer there gives direct control of the modulator baseband. Another option is to hook 0x11804ae8/0x11804af4 in 0x118047c0 and write *(struct+28) directly (int16<<16), which skips the gain object.

## 4. Mic capture — MEDIUM confidence
In 0x118047c0, when byte **0x11826708 == 1** (candidate "TX/mic active"):
- ch2 = *(struct+8) (AXR4.L int32) is scaled by 2^-31, then by 0.1595 (0x3E234B06).
- It goes through biquad cascade obj 0x11826880 (`0x11813ce0(obj,out,in)`, TDF-II, float), then an optional second biquad 0x1182688C (bypassed if byte 0x1182087A).
- The result becomes float→Q15 (`0x11818e60`: ×32768, saturating) in sp+424.
- An int16 FIR decimator obj 0x11826898 (`0x118175e0`) then keeps every 3rd sample (`0x1181a880`), giving **8 samples @16 kHz in sp+520**.
- When `0x1181b600(1)==7` this 16 kHz mic stream is copied (int16→float ×2^-15) into **0x11820F70**, which is one of the two 16 kHz inputs mixed at the top of 0x118047c0. This is the likely feed toward the TX audio buffer and the AMBE encoder input.
- So the **mic is RX-struct ch2 (AXR4.L), int32, use >>16**, which fits the earlier probe finding that ch2 is silent on RX. Still to confirm: that 0x11826708 is set by PTT, and the exact path from the 16 kHz mic into 0x11827370 / the vocoder mailbox.

## 5. Feasibility verdict (4FSK TX) — preliminary
- **Likely feasible.** The modulator input is a plain 48 kHz int16 sample buffer with no filtering after 0x118273C0, only a gain. RRC-shaped 4FSK at 4800 sym/s is exactly 10 samples/symbol, and NXDN 2400 sym/s is 20.
- **DV mode is the better carrier.** D-STAR GMSK has to pass through the same path DC-coupled, so DV's analog path to the VCO should keep low frequencies. FM TX probably has pre-emphasis, a limiter and HPF in 0x118067c0, but our hook sits after that, so they wouldn't matter if we overwrite the final buffer.
- **Main risk:** DC/low-frequency response of the analog modulator path (IC720 DAC → IC671). D-STAR needs this response as well, so DV mode is the safer one to piggy-back on.
- **Deviation scaling: not derived yet.** Proposal: measure the GMSK peak value of 0x118273C0 during DV TX with a debug patch. D-STAR is ±1.2 kHz-ish nominal, so DMR's outer ±1944 Hz is about 1.6× that peak.
- **What the ARM needs to do:** put the band in DV mode, key PTT normally (so the DSP sets TX-active, T+24=2 and runs 0x1180bbe0), and ideally not fail on missing D-STAR header/frame-timer events. Our DSP hook would overwrite out[] at 0x1180bd98 while a "4FSK mode" flag is set. The ARM side also needs to supply TX duration/keying (DMR TDMA would need repeater/hotspot-style timing; simplex DMR, YSF, NXDN and M17 are continuous).

## 6. Open questions (not yet done)
- 0x1180d620 internals: Gaussian filter taps, deviation constant (0x3FA0C3BF ≈ 1.255 and 0x3FDA… gains seen at the top), and the role of 0x8000b1a0.
- 0x118067c0 analog chain details (pre-emphasis, limiter, CTCSS mixing).
- ARM→DSP command IDs that set 0x11826708, T+24, 0x1181bc40 state, 0x11826712, and gain 0x11826870. Handlers live in the shared-RAM stage 0x80002aa0. Not traced.
- AMBE encoder entry/cycle cost (vocoder task 0x11818260, DDR 0xC2024xxx table). Not traced.
- RX-side per-mode filtering (question 6). Not traced.
