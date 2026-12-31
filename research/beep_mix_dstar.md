# How the stock DSP mixes beeps into the speaker (D-STAR / FM receive), TH-D74 V1.11

Static analysis only (L2 image `re/v111/02_DATA_00E0_00e00000.bin` @ 0x11800000, LE; ARM image for the level tables).
Nothing was built, flashed or run. Confidence: **H** = read in code, **M** = strong inference, **L** = guess.

## TL;DR

* **The beep does not get added to the AF. It replaces the AF.** The per-output mixer `0x1180e9c0` checks a "tone active" flag,
  **`0x11826A55`**. While that flag is 1, the speaker channel is `interp3(beep)` and the AF (band A and B, the D-STAR voice and FM alike) is
  **set to 0** for those blocks. There is no ducking or ramp: it is a hard switch for whole blocks. **(H)**
* The flag is set in **every block in which the tone generator (or the voice-guidance player) is running**, including the pause segments
  (0 Hz) of multi-part beeps. A **20 ms hang** follows (byte `0x11826A56` = 40 blocks). So the AF is muted from the first beep block until 20 ms after
  the last one. **(H)**
* **The beep level does not depend on the volume knob, the band, the squelch or the AF state.** It depends only on the menu "Beep Volume" byte
  `0x1182087C` (from cmd 7, shm `0x80000468[0]`, table 0x30..0xF0):
  `beep16 = sine_table(±32767) × Q15( 0.0631 × 10^((L−240)/80) )`, that is **−24 dB + (L−240)/4 dB**. The volume knob gain
  (`2 × *(float*)0x11826800`, a ramped value) and the AF-open flags `0x1182088D/E` act **only** on the AF. **(H)**
* Waveform: a 32-bit phase accumulator at **16 kHz, exactly** (inc = Hz × 2^32/16000). It indexes a **512-entry int16 sine table**
  (`0x11829BD0`, built at init as `sin()·2^31 >> 16`) with no interpolation. The phase is **reset to 0 at every segment start**, and the generator itself has
  **no amplitude envelope**: hard on, hard off. There is one optional quirk: unless byte `0x1182087E == 1`, the sine is clamped to ±8192 and doubled
  before the level gain, which gives a clipped sine. ARM code never writes that byte, so its runtime value is **unknown** (L/M). **(H for code)**
* Path difference: the AF goes through FIR `0x1181a940` (RX EQ/filter), per-band gain, the volume gain and ×2 (+6 dB). The beep gets **none of these**: only
  the level gain, int16→float/32768 and the **same** ×3 interpolator object (`0x1180f740`, obj `0x1182681C`) that the AF uses. There is no limiter,
  AGC or de-emphasis on the beep. **(H)**
* **For our hook:** while `*(u8*)0x11826A55 == 1`, **do not touch frame +24**. The stock mixer has already written exactly the stock result
  (beep only, AF muted). Throw away the voice that we decode in that window. Do not delay it. Details are in the last section.

---

## 1. Call order per 0.5 ms block (Swi body, branch `0x11826712 == 0`)

`… 0x11805700 (beep/VG stage) → 0x1181b5c0 (D-STAR RX) → 0x1181e540/0x1180bbe0 (TX) → 0x118047c0 (mixer, writes +24/+28/+32)` → our
`dmr_txpack`. D-STAR voice reaches the mixer as 16 kHz float in `0x11820F50` (band A) / `0x11820F70` (band B), the same inputs as FM AF.

## 2. Beep/VG stage in 0x11805700 (H)

```c
// base B = 0x11826700
a6 = *(u8*)0x1182087E;                                   // 0x1181d5a0
act1 = tonegen_0x11808b20(obj=0x118268B8, out=s16 beep[8] /*sp+328*/, a6);
gain_0x1181aa00(obj=0x118268A4, dst=b1[8], src=beep, 8); // y = (g*x) >> sh, Q15, see §4
act2 = vguide_0x1180cb60(obj=0x118269C0, out=v[8]);      // voice-guidance sample player
gain_0x1181aa00(obj=0x118268AC, dst=v1[8], src=v, 8);    // VG level: -12 dB * f(0x1182087F)
for i<8:  T1[i] = b1[i] + v1[i];         // int16 add2, no saturation  -> 0x11827308  (speaker)
          T4[i] = (b1[i] + v1[i]) << 2;  //                            -> 0x11827318  (+32 and 3rd output)
if (act1 | act2) { *(u8*)0x11826A55 = 1; *(u8*)0x11826A56 = 40; }        // 0x11805b34
else if (*(u8*)0x11826A55 == 1) { if (*(u8*)0x11826A56) (*(u8*)0x11826A56)--; else *(u8*)0x11826A55 = 0; }
// 0x1180c980 (stream/mode reset) clears 0x11826A56
```

## 3. Tone generator 0x11808b20 (H)

Object `T = 0x118268B8`: `+0` state, `+1` request bits (bit0 start, bit1 stop; set by `0x1181c5e0` from start flag `0x118268B0`,
cmd-flag bit 18 at `0x11804000`), `+2` u16 Hz[], `+68` u16 ms[], `+134` idx, `+136` count, `+138` blocks left, `+140` phase inc,
`+144` phase, `+148` n=8. List source `0x11820894` (`0x1181c5a0`), parsed by `0x11814ca0`.

```c
int tonegen(T, s16 out[8], flag) {
  if (T->state == 1) {
     osc_0x118191c0(&T->inc, tmp);              // tmp[i] = sintab[(phase + i*inc) >> 23]; phase += 8*inc
     if (flag == 1) memcpy16(out, tmp, 8);      // 0x1181a7c0: pure sine, ±32767
     else { clamp_0x118192e0(tmp2, tmp, 8192, 8); out[i] = 2*tmp2[i]; }   // clipped: ±16384 trapezoid
     if (--T->left == 0) {
        if (T->idx == T->count) T->req |= 2;    // list done -> stop below
        else { hz = T->hz[T->idx]; T->left = 2*T->ms[T->idx]; T->idx++;
               T->inc = (u32)(hz * 268435.47f /* 2^32/16000 */); T->phase = 0; }   // phase reset every segment
     }
     ret = 1;
  } else { memset16(out, 0, 8); ret = 0;
     if (T->req & 1) { T->req &= ~1; parse list; first segment as above; T->phase = 0; T->state = 1; notify ARM(1); }
  }
  if (T->req & 2) { T->req &= ~2; T->state = 0; notify ARM(0) /* -> ARM 0xf32402 "beep finished" */; }
  return ret;
}
```
* Sine table `0x11829BD0` (512 × s16) is filled at init (`0x11882820`): `(int)(sinf(2πi/512)·2^31) >> 16`, peak **32767**. Cos table `0x118293D0`
  and fine tables `0x118297D0/0x11829FD0` belong to other oscillators. The table is zero in the flash image. **(H)**
* The index is a truncated 9-bit phase with no interpolation, so the phase-truncation spurs sit around −50…−60 dBc. A 0 Hz segment gives inc 0 and phase 0,
  which outputs exact zeros (and the AF is still muted).
* Timing: the start block outputs zeros. Then each segment lasts exactly `2·ms` blocks. It ends abruptly at whatever phase it has reached. A segment
  change from tone to tone gives a phase jump.

## 4. Beep level (H)

* cmd 7 handler (`0x11842220`, shram-resident) copies shm `0x80000468..77` to **`0x1182087C..8B`** and sets one change bit per byte.
  ARM writes `[0]` = Beep Volume (`c0060f1e`, table `0xC0163C70` = `30 50 70 90 B0 D0 F0` for Level 1..7), `[3]` = Voice Guidance vol, `[5]` = USB out, `[6..8]`.
  **`[2]` (= `0x1182087E`, the clip flag) is never written by the ARM**, so its value is whatever the shared RAM / DSP init left there (L).
* Bit 8 handler `0x11803d94`: `g = 0.0630957 (−24 dB) × dB2lin(*(u8*)0x1182087C)`, then `0x11816060` → obj `0x118268A4` {u16 shift, s16 gain} (Q15).
  `dB2lin` = `0x11819ac0`: `v==0 → 0; v>240 → 1.0; else 10^((v−240)/80)` (0.25 dB per step).

| Level | byte | total gain | Q15 | peak int16 (flag==1, interpolator gain 1) |
|---|---|---|---|---|
| 1 | 0x30 | −72 dB | 8 | 7 |
| 2 | 0x50 | −64 dB | 20 | 19 |
| 3 | 0x70 | −56 dB | 51 | 50 |
| 4 | 0x90 | −48 dB | 130 | 129 |
| 5 (default) | 0xB0 | −40 dB | 327 | 326 |
| 6 | 0xD0 | −32 dB | 823 | 822 |
| 7 | 0xF0 | −24 dB | 2067 | 2066 |

The DC/passband gain of the interpolator (coefficients from DDR init) was not resolved, so treat the absolute values as M. The ~455 measured by
`beep_amp` fits none of the levels exactly (Level 5 would need about +3 dB of interpolator gain).

## 5. Mixer 0x118047c0 → per-output 0x1180e9c0 (H)

AF preparation (16 kHz, 8 floats):
```c
if (!*(u8*)0x1182088D) memset(0x11820F50, 0, 8);   // band A AF (D-STAR voice / FM)
if (!*(u8*)0x1182088E) memset(0x11820F70, 0, 8);   // band B
af16 = FIR_0x1181a940( A * *(f*)0x118267D4 + B * *(f*)0x118267D8 );   // per-band gain = dB2lin(0x11820882/83); FIR obj chosen by 0x1182087A
af48 = 24 floats (sp+296), normally 0 (monitor/sidetone paths)
volume: obj 0x118267FC (target = (float)*(u8*)0x1182088C, ramped by 0x11816100 every block in 0x11805700) -> *(f*)0x11826800
spk = out_0x1180e9c0(sp+8, af16, tone=0x11827308, af48, interp=0x1182681C, gain=1.99526f * *(f*)0x11826800,
                     sel=*(u8*)0x1182670D, en=*(u8*)0x11826709);
*(frame+24)[i] = spint(spk[i] * 2^31)    // 0x1181a9c0 → int16 = value>>16 = spk*32768
// the same with tone=0x11827318 (x4) and gains *(f*)0x11826814 / *(f*)0x11826818 for +32 and the 3rd output (sel 0x1182670E/F, en 0x1182670A/B)
```
`0x1180e9c0(out, af16, tone, af48, interp, gain, sel, en)`:
```c
if (!en || sel-1 > 5) { memset(out, 0, 24); return; }
switch (sel) {                                       // jump table 0x11833638
case 1:                                              // normal speaker mode
  if (*(u8*)0x11826A55 == 1) {                       // beep / voice guidance active (+20 ms)
     x16 = int16_to_float(tone, 8) /* × 2^-15 */;    // NO volume gain
     x48 = 0;                                        // AF dropped completely
  } else {
     x16 = af16 * gain;  x48 = af48 * gain;          // tone NOT included
  }
  out = interp3_0x1180f740(interp, x16) + x48;       // same interpolator state in both cases
  break;
case 2/3/4: out = {0x11820F90 | 0x11820FF0 | 0x118210B0}[24] * gain;     // other sources
case 5:     out = s16→f(0x11827328 test-osc) * gain * 0.2512;
case 6:     out = copy(0x11827288);                                       // raw input loop-back
}
```
There is nothing after this that touches +24 in the mixer.

## 6. Answers

1. **Where/how added:** it is not added. When flag `0x11826A55` is set, `0x1180e9c0` case 1 outputs `interp3(T1/32768)` instead of the AF. The buffer is
   `0x11827308` (s16[8] @16 kHz = beep·level + voice-guidance·level). The level comes from cmd 7 byte `0x1182087C` (yes, the beep level scales it).
   The volume knob `0x1182088C` scales **only the AF** (H).
2. **AF during a beep:** **fully muted** (replaced) for every block with an active beep/VG, plus 20 ms after. There is no ramp: the switch is hard at 0.5 ms block
   boundaries, and only the shared interpolator FIR smooths the transition. The mute does not depend on `0x1182088D/E`: those only zero
   one band's AF input before the mix. It applies to D-STAR voice and FM in the same way. Decoded D-STAR voice is still produced and consumed during that time,
   so it is lost, not delayed (H for the mixer; M that the D-STAR decoder keeps running, since nothing pauses it).
3. **Waveform/level:** 512-point sine table at 16 kHz with an accumulator, peak 32767, phase reset at each segment, no envelope. Amplitude = table × Q15 level
   (§4), optionally clipped if `0x1182087E != 1`. Nothing depends on squelch, AF-open, band or receive state (H).
4. **Other differences:** the AF gets FIR `0x1181a940`, per-band gain, the ramped volume and +6 dB. The beep gets none of these. Both share interpolator
   `0x1182681C`. Beep and VG are summed without saturation (wraparound possible if both are loud). Other outputs (+32, 3rd) get the beep ×4 with their own gains.

## 7. Note on the captures

All beeps in `beepcap*.wav` (880.00 / 440.00 / 554.99 Hz, ~455 peak) have **linear 96-sample (2 ms) ramps** and harmonics below −80 dB.
That is the fingerprint of our own `tone_mix` (`TONE_RAMP 96`, recurrence oscillator, /48000). It is **not** the stock generator, which has no envelope
and a truncated-table sine. So "stock beeps have 2 ms edges" is probably a capture of the re-created beep (M). To verify, capture a stock beep on an FM channel
with the hook passive: expect hard edges (only interpolator-smoothed), spurs around −55 dBc, and a 20 ms silence after the beep.

## 8. Recommendation for `dmr/dsp/hook.c`

1. **Preferred (exactly 1:1):** at the top of the speaker part of `dmr_txpack`:
   ```c
   #define STOCK_TONE_ACTIVE (*(volatile uint8_t *)0x11826A55u)   /* beep or voice guidance (+20 ms hang) */
   if (STOCK_TONE_ACTIVE == 1) { /* consume/drop the decoded voice of this block; no spk_override, no mute_update, no tone_mix */ }
   ```
   Frame +24 then already holds the stock result (beep only, AF muted, correct level, timing and hang). The voice decoded during the window
   must be **dropped**, not queued (the stock loses it too). Keep the AF level trackers frozen while the flag is set (the existing `beep_quiet` logic).
   `beep_poll`, `beep_amp` learning and `tone_mix` for **stock** beeps become unnecessary. Keep `tone_mix` only for our own tones (talk-permit/deny), and
   make those **replace** the voice (not add to it), like the stock does.
2. **If +24 cannot be used** (e.g. a mode where the stock speaker selector is not case 1): rebuild it from the stock's own
   16 kHz output: when the flag is 1, `+24[3k+j] = interp3(*(int16_t*)(0x11827308 + 2k)) << 16` for 8 → 24 samples (linear interpolation or a short
   FIR is fine), with the voice dropped. This copies the level, clip flag, voice guidance and timing automatically.
3. **If we really generate it ourselves:** frequency exact at Hz/16000 per 16 kHz sample (or Hz/48000 at 48 kHz). Phase 0 at each segment start, no ramp.
   Peak = `32767 × trunc(32768 × 0.0631 × 10^((L−240)/80)) / 32768` with `L = *(u8*)0x1182087C`, not scaled by volume. **Replace** the voice
   from the first block until 40 blocks after the last tone block.
