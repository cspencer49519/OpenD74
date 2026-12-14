# Dual D-STAR receive on the TH-D74 (A and B both DV/DR), static RE + implementation plan

Static analysis only (V1.11 ARM + DSP "Ds1.07.00R00", D75 V1.03 for comparison). Nothing was flashed, built or run.
Confidence: **H** = read directly from code/data, **M** = structural inference, **L** = guess.
Addresses: DSP L2 0x118xxxxx, shared RAM 0x8000xxxx, DSP DDR 0xC20xxxxx (listings `re/dsp_objdump.txt`,
`re/dsp_shram_objdump.txt`, `re/dsp_ddr_objdump.txt`); ARM 0xC00xxxxx (image `re/v111/00_FIRMWARE_00200000.bin`).

## 0. Headline

**The stock D74 DSP is already built for two simultaneous D-STAR receivers, including two AMBE decoder contexts.**
This corrects `research/d75_dsp.md` §2.2 ("one task and one codec context", M) and the "probably not feasible" row in
`research/d75_arm.md`: the DVSI vocoder task is single, but it serves **per-band channels with per-band decoder state**.

| evidence | conf |
|---|---|
| Vocoder decode handler (msg type 1) `0xC2024680`: decoder context = `0xC2019BA8 + ch * 4072`, `ch` = u16 at msg+24 | H |
| Encoder context (msg type 4 handler `0xC2024EC0`) = `0xC201BB78` = `0xC2019BA8 + 2*4072`: room for exactly 2 decoder contexts | H |
| Vocoder init (msg type 0, `0xC2024C00`) initialises `ctx0+8` and `ctx0+4080` (= ctx1+8) | M-H |
| Decoder output PCM channels in shared RAM: `0x80007228 + band * 2940` (9 slots x 324 B + 24 B of indices); 2 channels end exactly at `0x80008920` where the encoder's struct starts | H |
| The D-STAR frame receiver posts decode requests with `ch = band` (u16 at D+5372, see §2.2) | H |
| Per-band output buffers: RX object +16 = `0x11820F50` (A) / `0x11820F70` (B), set by the RX-object constructor `0xC2022600` | H |
| Mixer `0x118047C0` adds both buffers with per-band gains and per-band ARM-controlled mute flags (§4) | H (code), M (gain meaning) |
| D75 V1.03 DSP keeps the same 2940-byte per-band PCM channel layout (shram `0x80006FD0..0x80007750` use stride 2940 / index 2934) | H |

So with both RX objects in mode 2 the stock path should decode **both** bands, each through its own DVSI context and
PCM ring, and mix them into the speaker with the A/B balance gains. What stops it on the D74 is (a) the ARM
(one DV band rule; it never sets band B's DSP mode to 2 while A is DV, see §1) and (b) our own hook's band handling
(§4.2). Our own band-B AMBE decoder (the original idea) becomes a **fallback** (§3), to use only if the stock second
decode proves broken or too slow on the radio.

---

## 1. ARM side (V1.11; D75 V1.03 equivalents in brackets)

Helpers: `c0011c60(b)` = band b is DV or DR; `c0011f18(b)` = band b's mode (1 DV, 7 DR); `c001138a` / `c0011392` =
operating / other band; `c0010e4c()` = 0 dual display, 1 single. Mode lives in the channel record
`0xC235C1A0 + b*0x28` (+9 >> 4).

### 1.1 Where "one band in DV/DR" is enforced (all UI-task checks; no global "DV band" variable) (H)

Patches use the `dmr/arm/Makefile` form `--half addr=new:expect`; every `expect` value was checked against the image.

| # | entry point | check site | effect today | minimal patch | D75 |
|---|---|---|---|---|---|
| 1 | [MODE] key (UI ev 0x21021102 kind 0, handler c008d738) | `bl c0011c60(other)` at c008d838, OR'd with the IF/Detect-out check c002777a (0xC235E310) | A: forced to FM + error 0x7F (c0023930); B: DV/DR skipped, goes to AM | `c008d838=2000:f784`, `c008d83a=46c0:fa12` (movs r0,#0; nop). Keep IF/Detect | removed (c009c7be) |
| 2 | explicit mode set `c0011950(band,mode)` (Digital Function Menu DV/DR c008ad7e → c002ccec; DR from repeater list c0010fd2) | `c0011f18(other)` == 1/7 → 0x7F; DR also needs `c001717e() != 0xFFFF` | refused + error beep | `c0011978=e7f7:2001` (A), `c00119a2=e008:2000` (B); keep the DR repeater check | removed (c001278c; DR check per band c0018706(b)) |
| 3 | channel usability `c001ed7a(band,ch,kind)` (MR scroll/scan c001df00/c001e074/c001e1b0, direct recall c001dc7a, band select/call c00112ec/c00111d6, c0024906) | DV/DR channel while other band DV/DR → 0x7F | channel skipped / recall refused | `c001edc8=e7fc:2001` (A), `c001ede8=e008:2000` (B) | removed (c002158a) |
| 4 | [MR] key VFO→memory `c0011d24` | site c0011da0 | refused | `c0011da6=e00c:d10c` | removed |
| 5 | CAT `MD` (c002b404 → App 0x210 → c001522c) and CAT `FO` (c00148b4) → `c0015344(band,mode,flag)` | dual display and other band DV/DR → refused; DR always refused over CAT | `N`-style refusal | `c00153ca=e047:d147` (A), `c0015410=e008:2e00` (B) | removed (c00164fc; DR still refused) |
| 6 | power-on restore `c0011c7e` (ev 0x21020002) | both DV/DR → non-operating band to VFO + FM (c0011f28(b,0)) | second DV band reverts to FM at boot | `c0011c7e=4770:b510` (bx lr) | removed |
| 7 | priority scan `c0011cbe(b)` | b=1 path forces priority scan off if A DV/DR and prio channel DV/DR | | `c0011cee=e010:2000` (drop b=1 path only; keep the band-A refusal like the D75) | b=0 kept, b=1 removed (c0012b6e) |
| 8 | DV call channel `c001f570` (site c001f5d4) | DV call channel refused if other band DV | | **leave** | kept (c0021df0) |

A/B key, dual/single toggle: no cross-band mode check (M).

**DR + DR caveat (H):** the D74's DR state is single: FROM repeater index `c001717e()` = `*(*(0xC235BC94+0x24))`, one
DV/DR toggle `*(0xC235C1A0+0x58)` (c0011e32/c0011e2a), and the DR late-entry header picker c0016c52 ("A if A is DR,
else B"). The D75 made these per band (`c0018706(b)` = `*(0xC23E2BF4 + b*4 + 0x24)`). Phase 1: allow DV+DV and DV+DR,
refuse DR+DR (replace `c0011950` and `c001ed7a` by small C that refuses only "7 requested while the other band is 7").

### 1.2 Per-band vs global ARM state for D-STAR RX

| state | where | |
|---|---|---|
| channel record (mode, UR at +0xF) | 0xC235C1A0 + b*0x28 | per band (H) |
| UI display mode (0 FM, 2 DR, 3 DV) | 0xC235D3C8 + b*0x14 + 2 | per band (H) |
| radio-task mode (+0xA9), mode modules FM 0xC0162EE8 / DV 0xC0162F78 (c00cc710) | 0xC2356730 + b*0x24 | per band (H) |
| DV sub-SM | 0xC235D714 + b*8 | per band (H) |
| radio-task D-STAR RX flags (header +6, fast data +0x10, DSQ result +2, EMR +8, UR +0x12) | 0xC2352984 + band(1/2)*0x94 | per band (H) |
| D-STAR TX struct | 0xC2358220 + b*0x44 | per band (H) |
| DSQ mode / check | 0xC2356730 + b*0x24 + 0xB4 (c00c8764) / c00eb1d8 | per band (H) |
| DSP→ARM events | class 4 table 0xC011CAC0, class 5 0xC011DA80 (dispatch c00c2cc8); class 5 = class 4 for 0xA1-0xAF; 0xA3/0xA4 → c00937ae → 0xF60312 (A) / 0xF60322 (B) → radio task c00eee4c | per band (H) |
| S-meter (0xA7) | u16 per band 0xC235DE9C | per band (H) |
| busy / DSQ open (UI) | 0xC235DF20 + b*4 (c0034a9c / c0034ac0(b)) | per band (M) |
| **UI-task D-STAR RX state** (header flags +0x10..+0x1B, MY/sfx/RPT1/RPT2/UR +0x44..+0x67, DR FROM +0x24, Data Mode +0x1D/+0x20) | 0xC235BC94 | **global** (H); D75: per band in 0xC23E2BF4 (+b*4, +b*8, +b*0x24+0x58) |
| UI-task RX slow-data message | 0xC235D9E8 (20 B + valid) | **global** (H) |
| **"DV band" getter `c001a0a4`**: 1 if A is DV/DR (dual, or single with A), else 2 if B is DV/DR, else 0 — band A wins. 42 callers, all UI-task D-STAR code c0016a7a..c001a264 (Data Mode port/TX, RX-history frequency c0018b38, SD log c0018ed4, route/display c001a0f4/c001a1b8/c001a01e, icons, TX ack/end matching c001734c/c0017378/c00173a8) | | **single-band assumption** (H); D75 `c001c2a6` returns 1/2/**0x12 = both**, wrapper c001c2fc drops band A during Reflector Terminal |
| received-call pop-up record | 0xC235CAD0, state 0xC235D510 | global, last wins (H) — D75 also shows only the most recent break-in |
| RX history | 100 x 0x80 B at settings 0x20000 | one list; **frequency taken from c001a0a4's band, not the RX band** (H) |
| GPS / D-PRS RX | 0xC235A4D8, parser c0040078 | global, last received (H) |
| FM auto detect on DV | 0xC235DB38 | not resolved (L) |

D-STAR TX uses the operating (PTT) band through the radio task (c00aaa7e); TX header shm 0x80000644 and the payload
are global but only one TX exists (H). `dmr/arm/ui.c` already computes RXCFG per band (`rx_mode(b)` handles
`BAND_CLASS(b)` 2/3 on both bands), so band B in DV already publishes RXM_DSTAR (or the UR target); only the
"(band A)" comment above RXCFG is stale (H).

### 1.3 ARM→DSP per-band mode (H)

Radio task `c00cc134` maps the mode to D = 2 and posts 0xF26611 (A) / 0xF26621 (B); the DSP-control task
(c00c3cd0 → c00c4b8c) keeps D at `0xC235C6A0 + b*0x18 + 8`; `FUN_c0060dc6` writes byte 0 = D to shm **0x80000C00 (A) /
0x80001000 (B)** (full init c0060da8 also byte 1 = `0xC235C6A0[b]+0x15`) and sends **class 4 / class 5 cmd 0x00**
(builder c00a6b38, send c00a6b94). This is exactly the DSP path of §2.2: no single "DV band" anywhere in the
ARM→DSP protocol. Per-band audio mute: cls1 cmd 0x08 (0x80000478 → 0x1182088C.., §4) — ARM sender not traced (L).

---

## 2. DSP stock D-STAR RX path (H unless marked)

### 2.1 Objects and per-band layout

| item | band A (0) | band B (1) | notes |
|---|---|---|---|
| RX object `obj` | 0x11821170 | 0x11823C38 | stride 0x2AC8; constructor c2022600(obj, band) |
| `obj+4` band, `obj+5` mode, `obj+6` sub-mode | 0x11821174/75/76 | 0x11823C3C/3D/3E | mode 2 = D-STAR |
| D-STAR state `st = obj+4760` (arg 1 of 0x118077E0) | 0x11822408 | 0x11824ED0 | our `dstar_dec_a` tests `st` |
| frame/bit object `D = st+200` (arg a4 of 0x11805240 and of the slow-data parser) | 0x118224D0 | 0x11824F98 | |
| `D+40` frame-SM state byte (0 hunt .. 4, see 0x11805240) | 0x118224F8 | 0x11824FC0 | M |
| `D+5372` band byte (u16 read) | 0x118239CC | 0x11826494 | = vocoder channel |
| `obj+16` 16 kHz voice/AF out (8 floats per block) | 0x11820F50 | 0x11820F70 | mixer inputs |
| RX config block (ARM→DSP) | shram 0x80000C00 → L2 0x11820B48, **cls4** | shram 0x80001000 → L2 0x11820C80, **cls5** | identical handlers per band |
| RX event struct / slot (DSP→ARM, class 4/5 id 0xA4) | 0x11820B54 / 0x80000C10.. | 0x11820C8C / 0x80001010.. | `research/dv_data_dsp.md` §3.2 |
| speaker mute flag (mixer) | 0x1182088D | 0x1182088E | ARM cls1 cmd 0x08 block 0x80000478 → 0x1182088C |
| vocoder PCM channel | 0x80007228 | 0x80007DA4 | 9 x 324 B slots; +2916.. status bytes, +2934 write idx, +2935 read idx, +2938 flag |
| DVSI decoder context | 0xC2019BA8 | 0xC201AB90 | 4072 B each |

### 2.2 Where the mode comes from

- `0x11811720(obj)` (called by the receiver 0x1180B9E0 when obj+2 bit0 is set) does
  `obj+5 = 0x1181B700(band)` and `obj+6 = 0x1181B6C0(band)`. These accessors read byte 0 / byte 1 of
  **0x11820B48 (A) / 0x11820C80 (B)**, the L2 copies of shram **0x80000C00 / 0x80001000**, copied by the
  **cls4 cmd 0x00 (A) / cls5 cmd 0x00 (B)** handlers 0x800050E0 / 0x800051E0 (`research/scratch_dsp/cmdmap.txt`). (H)
- Entering mode 2 also resets the D-STAR state: `0x1181CF20(obj+56, 0)` and `0x1181CEE0(obj+4760)` (sets st+2 = 1). (H)
- There is **no global "DV band"** on the DSP side. Every D-STAR-related ARM→DSP command exists in a band-A (cls4) and a
  band-B (cls5) copy (cmd 0x00, 0x01, 0x10, 0x11, 0x12, 0x20), and every DSP→ARM D-STAR event exists as class 4 / 5. (H)
- So "DSP band B in D-STAR" = ARM writes mode byte 2 to 0x80001000 and sends cls5 cmd 0x00, exactly as it does for
  band A today with 0x80000C00 / cls4. (H for the DSP side; the ARM writer is in §1.)

### 2.3 Per-block flow (both bands, from Swi 0x11814E20)

```
0x1181B5C0: 0x1180B9E0(0x11821170); 0x1180B9E0(0x11823C38)        (always both)
0x1180B9E0(obj):
   if obj+2 bit0: 0x11811720(obj)                      (apply cls4/cls5 config: mode etc.)
   if 0x1181BC40(band) != 1: done                      (band RX state: 0x11827438 A / 0x1182743C B; 0x11827434 = TX)
   switch obj+5: 2/4/5 -> FM/AF path 0x11806B20 (always, writes obj+16), then
      mode 2: r = 0x118077E0(st, sp+104, *(obj+28), *(obj+32), sp+8)   CALLP @0x1180BB34 (our dstar_dec_a)
              if r == 1: copy 8 samples sp+104 -> *(obj+16)          (D-STAR voice replaces the FM AF)
0x118077E0(st): GMSK filter/discriminator -> 0x1180E6C0 sync, bit loop:
      0x1180D0E0 (bit decision) ... 0x11805240(D = st+200, ...)  (frame state machine, below)
      -> 0x1181C8C0 / 0x118193A0 / upsampler 0x1181A940 (obj st+5648) / gain 0x1181AA40 -> out (16 kHz)
0x11805240(D, ...):  per bit: header, sync, voice and slow-data states (D+40)
      voice bits: 0x118000C0(D, bit, soft):
          soft[D[1717]][D[1714]] = quantised soft bit (0x11817960: float -> 0..15) at D+2404 + 144*ring + 2*bit
          hard bits packed into D+1732 + 252*D[1729] + 12*D[1716]   (96 bits per frame, 21 frames per superframe)
          at bit 72: 0x1180FB60(D) (frame done: pattern/EOT distance check via XOR+popcount)
      end of the block (0x11805590): 0x1181FE80 -> shram 0x8000A620(
          a4 = D+3608 (28-byte decode-message template, word 0 = pointer to the frame's soft bits; M),
          b4 = D+5374 + 8*band (4 int16 PCM out @8 kHz), a6 = D[3636] (new stream: reset channel 0x8000B5E0),
          b6 = *(D+3640) (1 = a new frame to decode), a8 = 1 (msg type 1 = decode), a10 = band, b8 = flag)
0x8000A620: if a new frame and the PCM ring has room: copy the template (7 words) into a message, add
      the PCM slot pointer (0x80007228 + band*2940 + slot*324), status-byte pointer, volume, ch = band,
      post to the vocoder mailbox *(b14+120) (0x8000C180); then pull 4 PCM samples from the band's ring (0x8000B440)
Vocoder task 0x11818260: receive -> type 6 init / types 0..5 via table 0xC2025A78:
      0 init c2024C00, 1 decode c2024680, 2 encode c2024A80, 3 decoder reset/config c2024E40,
      4 encoder config c2024EC0, 5 c20248C0
   decode(msg): ctx = 0xC2019BA8 + 4072*ch; bits from *(msg+0) (72 entries; plain copy or a table-driven
   reorder chosen by msg+16 bits 29-31); msg+16 bit31 = (re)init the stream; DVSI FEC + decode;
   160 samples -> PCM slot (msg+4); status byte (msg+8) = 2 (done); u16 result -> *(msg+20)
```

- **Signals** (M): frame-SM state `D+40`; new-stream flag `D+3636`; frame-ready flag `*(D+3640)`; per-band header
  and slow data to the ARM through 0x11812A00(kind, src, len, band) (class 4/5, id 0xA4; kind 0 = RF header);
  0x11812B00(kind, value, band) = id 0xAA status words; 0x11812E00(D) is called on sync loss / end (state reset).
- **What happens if both objects are in mode 2 today**: both run 0x118077E0; both post type-1 messages with their own
  `ch`; the task decodes them one after the other in separate contexts into separate rings; each band's 16 kHz
  output goes to its own mixer input. Nothing is shared except the task's CPU time and the mailbox (M-H; not run).
- **Cost** (L): the second 0x118077E0 runs in the Swi (not measured; time it in `dstar_dec_a`, §6 Step 2). The second
  DVSI decode runs in the vocoder task, i.e. in the time the Swi leaves per block. With both bands on D-STAR channels
  our 4FSK front ends are off on both bands (`WANT_FE` false for RXM_DSTAR), so the Swi load drops well below the
  ~109k/139k measured with our front ends on both bands.

### 2.4 Tap for band-B voice bits (fallback only)

Only needed if the stock second decode fails (§3). Cleanest tap: in `dstar_dec_a`, after the stock call for band B,
test the frame-ready word `*(uint32_t *)(D_B+3640)` (0x11825DD0; band A 0x11823308): 0x11805240 clears it on entry (H) and it is 1 in a
block where a voice frame was handed to the vocoder (H: 0x8000A620 posts only when it is 1). On such a block read
the 72 soft bits at `D_B + 2404 + 144*ring` (int16, 0..15 soft, `>= 8` = 1, M) or the packed hard bits at
`D_B + 1732 + 252*D_B[1729] + 12*D_B[1716]` (M). Open (L): whether these bits are still PN-scrambled and in on-air
(interleaved) order. Everything after the DVSI hand-off (bit 29-31 table selection at 0xC20250E0) suggests the DVSI
library does deinterleave/descramble/FEC itself, i.e. the stored bits are raw on-air order. Verify on the radio:
peek band A's buffer while a station sends silence (AMBE null frame, scrambled on-air form
`EE C2 A1 C8 42 6E 52 51 C3`, unscrambled `9E 8D 32 88 26 1A 3F 61 E8`, both in `research/dv_data_dsp.md` §1).

---

## 3. Our own decoder (fallback, if stock band B cannot be used)

What exists (H, `dmr/vocoder`, `dmr/dsp/Makefile`):
- `xcode.o` (XCODE=1, default) links mbelib-neo's **D-STAR AMBE 3600x2400** decode: `ambe3600x2400.c`, `dstar_frame.c`
  (`mbe_decodeDStarDVData` = 72-bit deinterleave), Golay C0/C1 + PN demodulation, `mbe_decodeAmbe2400Parms`.
- `xc_set_model_only(1)` + `xc_start(ring9)` + `xc_step()`: stage 1 = FEC (`mbe_eccAmbe3600x2400C0`,
  demodulate, `...Data`), stage 2 = parameter decode, returns **XC_MODEL** with `xc_model()` = {w0, L, Vl[57], Ml[57]}
  (that is what P25 TX uses). Input = 9 bytes **unscrambled, interleaved, bit-reversed per byte** (the TX ring form).
- `voc.c` synthesis (oscillator bank, 4 samples per block -> 48 kHz) accepts AMBE+2 72-bit frames, 49-bit AMBE+2
  parameters and 88-bit IMBE; it has **no D-STAR (2400) input**, and the original mbelib in `dmr/vocoder` does not
  compile `ambe3600x2400.c` (only declared in `mbelib.h`).

Minimal addition (M):
1. `voc_push_dstar(const uint8_t in9[9])`: queue entry kind 2 (store the 9 bytes; `q[]` has 96 B per entry).
2. In `stage_dec1` for kind 2: `xc_start(in9)` + `xc_step()` until XC_MODEL / XC_SILENCE (two stages; or split across
   two blocks as voc already does), then fill `cur.w0/L/Vl/Ml` from `xc_model()` and continue with `stage_dec3`
   (enhance + synthesis). Add `xc_*` exports only (XC_KEEP), no new tables: code ~0.5-1 KB, data ~0.
   Caveats: xcode's `X` is one static instance (also used by DMR/YSF/NXDN/P25 TX transcoding: only during our own
   TX, when band-B RX is irrelevant); `xc_set_model_only` must be restored for TX.
3. Cost (L): D-STAR FEC + 2400 parameter decode a few k..~20k cycles per 20 ms frame (one stage per block),
   synthesis as today (~15k/block mean during voice). Affordable because our 4FSK front ends are off on a DV band.
4. DDR is the constraint (~2.4 KB free per `research/ROADMAP.md` §5): the additions above fit; a separate model queue
   would not without trimming (16 KB TX stack candidate).
5. Bit preparation from the tap (§2.4): hard-decide the 72 soft bits, undo the PN scrambler if still applied,
   pack MSB-first, bit-reverse each byte into the xcode ring form. Validate on band A first (stock decode audible on
   the same signal).

---

## 4. Audio

### 4.1 Stock (H for structure)
- Each band's 16 kHz output (`obj+16`: FM AF or D-STAR voice) is a separate mixer input. The mixer 0x118047C0:
  for each band, if the mute flag (0x1182088D A / 0x1182088E B, `0x1181D780` / `0x1181D7A0`) is 0 the band's buffer is
  zeroed; then each band is scaled by its own gain word (state+197 / +201, ARM-set balance/volume, M) and summed,
  then decimated/upsampled to the 48 kHz speaker slot (frame struct +24).
- So two D-STAR voices are **mixed** (not prioritised) by the stock DSP, with the A/B balance; priority is the ARM's
  choice through the mute flags (cls1 cmd 0x08). The D75's "Operation Band Only" balance setting (§6) is exactly that.

### 4.2 Our hook today (`dmr/dsp/hook.c`)
- `dstar_dec_a` skips the stock D-STAR decode **only for band A** (`st == 0x11821170+4760`) when band A carries one
  of our digital modes (`dstar_ok = !RXM_DIGITAL(rxm[0])`). Band B always runs stock. (H)
- `spk_override` **replaces** the whole speaker slot (both bands' stock audio) with our `vocbuf` while one of our
  decoders is present/playing; `mute_update` zeroes the slot only when every unsquelched band is ours. (H)
- `mute_update` treats RXM_DSTAR as "other" (stock audio kept). With both bands RXM_DSTAR our code is idle
  (no front ends, no override): the stock mix plays. (H)
- Needed changes: per-band `dstar_ok[2]` (band from `st`: 0x11822408 -> 0, 0x11824ED0 -> 1). Optional
  improvement for "our mode on one band + D-STAR on the other": mix instead of replace (zero only our band's stock
  buffer before the mixer, e.g. by redirecting the AF call at 0x1180BB0C or forcing its mute flag, then add
  `vocbuf` in `dmr_txpack`; `spk_gain` must then use that band's energy only).

---

## 5. D75 behaviour to match

### 5.1 User-facing (TH-D75 User Manual B5A-4505-00 and Kenwood's TH-D75 IDM text)

| topic | D75 | source |
|---|---|---|
| dual D-STAR | "Supports with D-STAR 2-wave simultaneous reception"; IDM: "simultaneous reception of D-STAR on both Bands A and B ... operate D-STAR repeaters or hotspots on Band B even while using the Reflector Terminal Mode on Band A"; Kenwood web: "Simultaneous reception of any two channels in D-STAR (DV/DR) ... operating in DR while watching a call channel in DV" | manual p.2-x features; IDM §1, §4.6.1 |
| [MODE] cycle | A: FM/NFM → DR(DV); B: FM/NFM → DR(DV) → AM → LSB → USB → CW. No "cannot be selected for both bands" note (the D74 manual's sentence is gone) | manual "Selecting the demodulation mode" |
| audio | both bands mixed; Menu 910 Balance A:100/B:0 .. A:0/B:100 **or "Operation Band Only"**: "a voice is output only for the operation band when the operation and non-operation band become busy at the same time" | manual 5-1 |
| TX | operation band ([A/B]); PTT keys the operation band | manual 5-2 |
| RX break-in display | shown "in the operation band"; "When there are multiple RX Break-In, only the most recent RX Break-In is displayed"; dual-band size Menu 642 | manual 16-12 |
| Direct Reply | PTT replies to the call on the interrupt screen (temporary TX setting); with APRS: "D-STAR is on the active band" | manual 16-4, IDM §4.3.4.2 |
| RX history | one list of 100 entries (Menu 600), shows repeater/frequency/GPS per entry | manual 16-5 |
| DSQ | Callsign squelch / Code squelch (Menu 620); code squelch "can be set for each band"; per-memory digital squelch type/code | manual 16-11, memory table |
| Callsign announce, standby beep | suppressed when DSQ mutes the audio | manual 16-12/13 |
| Data Mode / fast data / Data Frame Output (618: All, Related to DSQ, DATA mode) | global menu settings; Data Mode from the Digital Function Menu | manual 16-9, 16-10 |
| Reflector Terminal Mode | band A only; locks A's [MODE]/[VFO]/[MR], Single-band-A [A/B], band B [DUAL] | manual 16-13 |
| DR scan, route select, FROM | DR mode per band (DR on both bands is allowed) | manual 16-x, Kenwood web |

### 5.2 D75 firmware structure (H unless marked)

- **ARM:** removes the cross-band checks of §1.1 #1-#6 and the b=1 part of #7; keeps the band-A priority-scan
  refusal, the DV call-channel check and the IF/Detect interplay. The "DV band" getter returns a mask (0x12 = both);
  UI-task RX state (header flags, calls, DR FROM) became per-band arrays; callees take a band argument.
- **ARM→DSP:** the per-band mode path is unchanged (class 4/5 cmd 0, 0x80000C00/0x80001000). The new shared-RAM
  fields 0x80000D38/0x80000D61/0x80000D6A/0x80000D6D (ARM writes header/AMBE/slow data) and 0x80000758 (ARM reads
  64 B) are the **DV Gateway / Reflector Terminal (MMDVM) pipe**, not dual RX (M). 0x80000781/0x8000078A/
  0x8000078D/0x8000083F have no ARM reference (DSP-only, L). No ARM sender of class 7 cmd 1 (DSP idx 0xE1) found (L).
- **DSP:** same per-band RX objects (bigger), same per-band vocoder PCM channels (stride 2940); the codec library
  changed (`AMBE DSHP1.00.01`). The D74 DSP already has the dual structure (§0), so on the D74 we only need the
  ARM semantics plus our hook's per-band gating.

### 5.3 What we mirror

| D75 behaviour | D74 implementation |
|---|---|
| DV/DR selectable on both bands | §1.1 patches #1-#7; DR+DR refused in phase 1 (single DR state), per-band DR in phase 2 |
| both voices mixed with balance; "Operation Band Only" priority | stock mixer does the mix (§4.1); priority = optional ARM/DSP addition: when both bands' D-STAR audio is open, force the non-operating band's mixer mute flag (0x1182088D/E) — in our DSP hook (read the operating band from a shared word published by ui.c) or by gating the ARM's cls1 cmd 0x08 |
| break-in on the operation band, most recent wins | stock pop-up record is global → already "last wins"; with the getter/context swap (§6 step 3) the right band's calls are shown |
| one RX history, correct frequency per entry | context swap so `c001a0a4` returns the event's band during RX handlers |
| PTT = operation band | unchanged (stock) |
| DSQ per band | already per band (radio task) |
| Data Mode / fast data follow one band | `dv_band()` = operating band if DV, else the other DV band |
| Reflector Terminal on A | not on the D74 (no DV Gateway) |

---

## 6. Implementation plan (ordered)

Rules for every step: test calls only to echo/parrots (D-STAR reflector echo / hotspot echo), never live; after any
TX-path or mode change also key up plain FM and D-STAR (stock-modes regression); build DSP images clean.

**Step 0: observe, no patches beyond what we run today.** With A in DV and B in FM, peek
`0x11821175` (A mode, expect 2) and `0x11823C3D` (B mode, expect the FM value) with
`tools/thd74dbg.py peek 11821170 8` / `peek 11823c38 8`. Also peek `0x80001000` (B config byte 0).

**Step 1: ARM, allow DV on band B (minimal):** patches #1, #2, #3, #5 (+ #4, #6, #7-b1) from §1.1, plus the
phase-1 DR+DR guard. Test: A DV, B MODE → DV appears; peek `0x11823C3D` = 2 and `0x80001000` byte 0 = 2; recall a DV
memory on B; CAT `MD 1,1`; power-cycle keeps both DV. Then the decisive DSP test: a station (or the second radio /
hotspot) transmits D-STAR on B's frequency while A idles in DV → B's voice plays? Then on A while B idles, then both at
once (two transmitters) → both voices mixed? Watch for stutter (vocoder-task overload) and check A-only DV still
sounds right.

**Step 2: DSP hook, per-band gating + measurement (`dmr/dsp/hook.c`).**
- `dstar_ok` → `dstar_ok[2]`; `dstar_dec_a`: `b = st == 0x11824ED0 ? 1 : 0`; skip when `!dstar_ok[b]`;
  `rxmode_read`: `dstar_ok[b] = !RXM_DIGITAL(rxm[b])`. (A DV channel whose UR selects DMR/YSF/NXDN/M17/P25 on band B
  then stops the stock D-STAR decoder there too.)
- Time the stock call per band in `dstar_dec_a` (read_tsc around 0x118077E0; mean/max per band) and report it in
  status record 0xA5000030 (or a new one), plus a count of blocks with `*(D+3640) == 1` per band (frames handed to the
  vocoder). Test: per-band frame counts both ~50/s during two simultaneous calls; worst Swi cycles < 139k.

**Step 3: ARM, single-band assumptions (only after Step 1 audio works).**
- P1: replace the getter `c001a0a4` (`--half c001a0a4=4b00:b5f8 --half c001a0a6=4718:2400 --ptr c001a0a8=dv_band:fed0f7f6`):
  `rx_override` if set; else operating band if DV/DR; else (dual display) the other band if DV/DR; else 0
  (identical to stock with one DV band).
- P2: wrap the UI-task D-STAR RX event slots (`--ptr`): 0xC0160154 ED0002 (c004410d), 0xC016015C ED0102 (c0044115),
  0xC0160164 ED0D02 (c004411d), 0xC016016C ED0302 (c0044125), 0xC0160174 ED0402 (c004412d), 0xC016017C ED0202
  (c0044135), 0xC0160184 ED0502 (c004413d), 0xC016018C ED0702 (c0044145), 0xC016023C E30002 (c0044353),
  0xC01600EC E00902 (c0043e11). Wrapper: band `b = *(u8 *)(*msg + 0xC)` (1/2) → `rx_override = b`; if b is not the
  context owner, swap per-band copies of `0xC235BC94+0x10..+0x1B`, `+0x44..+0x67` and `0xC235D9E8[0..0x14]` (field list
  M); call the stock thunk; clear `rx_override`. (Check whether the second table rows 0xC0144DCC/0xC0144E5C matter.)
- Test: B-only DV call → RX history frequency is B's; both bands: pop-up, scroll line, RX history callsign and
  frequency per band, DSQ per band, S-meter per band; Direct Reply answers on the operating band only.

**Step 4 (optional): "Operation Band Only" priority** (§5.3). Publish the operating band (`DISP_SEL`) in our shared
block (e.g. a spare RXCFG word), and in the DSP clear the non-operating band's mixer mute flag while both
0x1182088D and 0x1182088E are open and both bands are RXM_DSTAR. Needs a hook point before the mixer
(e.g. in `dstar_dec_a`, which runs inside the receiver before 0x118047C0 in the same Swi, M), plus a menu/setting.

**Step 5 (optional): our mode on one band + D-STAR on the other: mix instead of replace** (§4.2).

**Step 6 (phase 2, matches the D75): per-band DR** — per-band FROM index (c001717e and setters), c0016c52 uses the
radio-task band (`c00aaa7e()-1`), per-band DV/DR toggle (c0011e32).

**Fallback (only if Step 1 shows band B silent/garbled with the ARM correctly sending mode 2):** tap band B's frames
in `dstar_dec_a` (§2.4), stop the stock band-B post (e.g. clear `*(D_B+3640)` before 0x8000A620 runs — needs a hook
inside 0x11805240, or skip the stock call and keep only our tap; M), decode with xcode model-only + voc (§3), mix with
`spk_override`-style rendering into band B's buffer `0x11820F70` (8 floats @16 kHz per block, so the stock mixer/balance
still applies). Validate the bit format on band A first.

## 7. Open points

- Vocoder-task CPU headroom for two DVSI decodes per 20 ms with our hook loaded (Step 1/2 measurement).
- Bit format (scrambled? order?) of the stored RX voice bits (only for the fallback).
- Exact meaning of the mixer gain words (state+197 / +201) and the ARM sender of cls1 cmd 0x08 (mute) per band.
- `0xC235DB38` FM-auto-detect-on-DV state with two DV bands.
- D75 class 7 cmd 1 (DSP idx 0xE1) meaning.


## 8. Implementation and on-air results (2026-12-13/14)

What shipped (ARM `dmr/arm/Makefile` DUAL_PATCHES + `dmr/arm/dualdv.c`; DSP `dmr/dsp/hook.c` `dstar_ok[2]`):
- Mode checks relaxed as in §1.1 (#2, #3, #4, #5, #7-b1), with DR+DR still refused: a DV request is always OK; a DR
  request is refused only when the other band is DR. [MODE] key: the "other band DV/DR" refusal is gone
  (`cmp r0,#255`), and the DV->DR toggle read at c008d872 goes through `mode_dvdr()`, which answers "DV" while the
  other band is DR (otherwise MODE on band B with band A in DR would land in DR as well).
- **Display blacklist (not in §1.1):** the first try rebooted the radio the moment both bands were DV. The fatal
  record in ARM local SRAM (0xFFFF1EE4 = 0x00600003, 0xFFFF1EE8 = 0xC0037EA7; written by c0049904 before the reset)
  pointed at the layout sender c0037e6c: c0039584 refuses every (layout A, layout B) pair listed at **0xC013DBF4**,
  which is exactly the 16 DV/DR pairs (4..7 x 4..7), and c0037e6c then calls the fatal handler c001adac. Fix:
  `--half c013dbf4=ffff:0004` (list ends at its first entry). The layout tables themselves already cover every pair.
- "DV band" getter c001a0a4 -> `dv_band()`; the 8 UI-task D-STAR RX event slots 0xC0160154..0xC016018C -> `rxw_*`
  wrappers that set the event's band (byte *msg+0xC, 1/2) for dv_band. E30002 / E00902 not wrapped (layout unverified).
- Power-on fix-up c0011c7e left **stock** for now (safety net: both DV/DR at power-on -> band B back to FM).
- DSP: `dstar_ok[b]` per band (band from the state pointer: 0x11824ED0 = B); debug counters `dstar_frames[2]`
  (blocks with voice out) and `dstar_cyc_max[2]` (worst 0x118077E0 call).

On air (hotspot TX 438.725, linked REF001 E echo; band A DR via MMDVM/Local, band B DV on 438.725):
- Both decoders ran for the whole echo: +8917 / +8917 voice blocks for a 4.1 s reply (A / B); worst decoder call
  ~12.0k / ~12.4k cycles, unchanged with voice. Audio: both bands mixed by the stock mixer, no doubling heard.
- dv_band answered A 26x and B 10x across one echo (RX events of band B now reported as B).
- DR TX through the hotspot: BER 0.0-0.3%. The first key-up after the hotspot has been idle is sometimes not logged
  at all (likely its multi-mode scan missing the single D-STAR header); repeats within the 10 s mode hang work.
- FM key-up and D-STAR DR key-ups normal (stock-modes regression).
