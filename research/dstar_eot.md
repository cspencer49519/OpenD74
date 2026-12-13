# Stock D-STAR TX generator: why PTT release takes ~1.7 s, and how to end at the next frame

Static RE only. Sources: `re/dsp_objdump.txt` (L2 image `re/v111/02_DATA_00E0_00e00000.bin` at 0x11800000),
jump tables read from the image. Confidence: H = read directly from the code, M = inferred, L = guess.

## Objects and call path (H)
- `0x11812c00(obj)` runs once per 24-sample block. It loops over the 24 samples, counting down u16 obj+6 from 10. That gives
  one bit per 10 samples at 48 kHz, i.e. 4800 bps. On each bit it dispatches on byte obj+0, through the table at
  0x118336C4: outer states 0 and 2 call the **generator 0x118018a0**.
- `obj = 0x11827774` (a10 in the generator). The offsets match the live addresses:
  0x95A=CE 0x118280CE, 0x95B=CF 0x118280CF, 0x95C=D0 0x118280D0, 0x950=slow-data pointer 0x118280C4.
- **Generator state is the byte at obj+8 = `0x1182777C`.** The jump table at 0x118333D4 holds:

| st | entry | sends |
|---|---|---|
| 0 | 0x11802198 | idle; goes to 1 when obj+9==1 (TX init 0x11804240 sets it) |
| 1 | 0x11802138 | bit-sync preamble, count obj+10 (cfg u16 0x118209F6) |
| 2 | 0x11802100 | 15-bit header frame sync 0x7650 |
| 3 | 0x11801f80 | 660-bit header (obj+32 counts down from 0x294) |
| 4 | 0x11801d04 | 72 AMBE bits from ring obj+0x91A[idx obj+0x918]; u16 obj+16 = byte, obj+14 = bit |
| 5 | 0x11801c94 | 24-bit data sync (table 0x11832330: aa b4 68), frame 0 of a superframe |
| 6 | 0x11801974 | 24 slow-data bits from `*(obj+0x950)` at byte index u16 obj+20 (0..59) |
| 7 | 0x11801904 | **EOT**, 48 bits (table 0x118322C0: aa aa aa aa 13 5e), then +9=0 and state 8 |
| 8 | 0x118018d0 | 20-bit tail (obj+0xB14), then 0x1181ce00 (the "TX done" event to the ARM) |

- u16 obj+30 (`0x11827792`) is the frame number within the superframe, 0..20 (wraps at 21).

## 1. The gate: CE alone is not enough (H)
The generator reads CE in one place only: at the end of every voice frame, after state 4 sends its 9th byte
(0x11801f0c..0x11801f4c):
```
next = (CE==1 && CF==0 && D0==0) ? 7 /*EOT*/ : (frame_no==0 ? 5 : 6);
```
So EOT goes out only at a voice-frame boundary where **CF and D0 are both 0**. Despite its name, CF is not "TX active",
and D0 is not just a "header phase" marker:

- **D0 (0x118280D0) means "the first TX-message superframe is still going" (H/M).** TX init sets it when obj+0x2BC==1
  (0x1180468c; the init also copies the 20-byte message from cfg 0x11820A21 to obj+0x82B: TX message enabled, M). At the
  same time init sets pointer = obj+0xA56 and mode obj+0x2BA=2. D0 is cleared only at the 60-byte slow-data wrap at
  the end of that superframe (0x11801b90 and 0x11801c90). That is the 0x118281CA to 0x11828206 pointer switch measured
  at about 670 ms.
- **CF (0x118280CF) means "the slow-data payload is not finished yet" (H).** It is set at TX init when obj+0x2BD==1 and cfg
  byte 0x11820B05 (length) is non-zero (0x11804564). That is mode 3, the GPS/D-PRS data string, M. It is also set when
  obj+0x2BE==1 (0x118045f0), mode 4. It is set again at each superframe wrap where the payload continues (0x11801bd0,
  together with pointer = obj+0xA92). It is **cleared only at 0x11801a20-28**, at a 6-byte slow-data block boundary (every
  2 frames, 40 ms), and only when all of these hold:
  - B0F `0x11828283` == 0: bytes of the payload still to send;
  - B0D `0x11828281` != 1: no new payload waiting to load;
  - D0 == 0.
- The mode-3 block builder 0x11809020 fills each 6-byte block with a header byte 0x30+n and n ≤ 5 data bytes from
  obj+0x83F, and lowers B0F by 5 (0x118090c4..d4). The last chunk sets B15 `0x11828289` = 1. Then, at the next
  superframe wrap, B0F==0 && B15==1 clears B15 and runs one more payload superframe, which sets CF=1 again
  (0x11801b14..0x11801b34, 0x11801bb8). Once that is cleared, the wrap switches to the message buffers (A1A/A56) and
  does not set CF.
- Payload source: B0E `0x11828282` = length (from cfg 0x11820B05). Each B0D reload copies it to obj+0x83F, sets B0F to
  it and B0C (offset) to 0 (0x11801a2c..0x11801a74).

There is no minimum frame or superframe count. The generator waits for **(a) the whole first TX-message superframe and
(b) the whole slow-data payload string (B0F to 0).** (H for the logic, M for calling it "GPS/D-PRS")

## 2. Why a release at about 0.44 s ends at about 1.69 s (M)
- 0 to 268 ms: preamble, sync and header (states 1-3).
- 268 to about 680 ms: superframe 1, sending the TX message (D0=1). The payload is not sent here: the mode-3 builder
  runs only when mode is 3 or 4. CE goes to 1 at 441 ms, but D0=1 blocks EOT.
- About 680 ms: wrap. The payload is pending, so mode becomes 3/4, CF=1, D0=0 and the pointer moves to obj+0xA92.
- 680 to about 1690 ms: the payload goes out at 5 bytes per 40 ms. Sync frames carry no data, so a superframe holds
  10 blocks. About 22-23 blocks means a string of roughly **110-115 bytes**, which fits an NMEA/D-PRS sentence.
  B0F reaches 0. At the next block boundary CF=0, and EOT follows at the next voice-frame boundary (≤20 ms).
  Then come 10 ms of EOT, a 4 ms tail and the ARM event.
- Long TX: by the time of the release the payload is already sent (CF already 0), so stock ends within a frame.
  Prediction to check: turn GPS data TX off and a short key-up should end at about 0.69 s; turn the TX message off too
  and it should end at the first frame boundary after CE.

## 3. Proposal: force the end at the next frame boundary (H for the effect, M for side effects)
Write **two bytes: `0x118280CF = 0` and `0x118280D0 = 0`**. Write them every block while all of these hold:
- `*(u8*)0x118280CE == 1`, after our hook has handed CE back (`tx_rel_back` set, e.g. right away in the `W_DROP` branch);
- the generator state `*(u8*)0x1182777C` is 1..6, so stop writing once it is 7/8/0.

Result: EOT starts after the current voice frame's AMBE, ≤20 ms later (or after the first voice frame if the release
happens during the header). Then 10 ms of EOT, the stock tail and the normal "TX done" event, so the ARM-side shutdown
path is unchanged.

Why it is safe:
- In the L2 code, CF and D0 have no readers other than:
  - the EOT check;
  - the CF-clear check (0x11801a14), which reads D0;
  - state 4 (0x11801d14), which reads D0 only in mode-4 fast data (obj+0x2BE==1).
- TX init (0x11804360..0x11804388) clears CE, CF and D0 again for the next TX, so nothing carries over.

Why it must be written every block: the superframe-wrap path writes CF=1 again (0x11801bd0). A single write made in
frame 20 would be undone before the check that comes after frame 0's AMBE.

Risks:
- The slow data is cut mid-block, so receivers get a partial TX message or GPS string. Do this only where we want the
  fast drop: walk-drop, and modes where our renderer replaces the stock D-STAR output. In those modes the stock EOT is
  never on air anyway; only its timing matters. Do not do it for plain stock D-STAR voice.
- B0D/B0F stay as they are. At most a pending GPS sentence is not "consumed": no 0x1181ce20 event to the ARM.
  Effect on the ARM is unknown but probably harmless (L).
- Whether the ARM reads CF/D0 itself is not checked (L). The measured "ARM ends right after CF→0" is consistent with
  the ARM simply waiting for the DSP's state-8 event, which comes about 15-35 ms after CF clears.
- Softer alternative: write B0F=0 and B0D=0. That only shortens the payload wait. It still waits for D0, plus up to
  40 ms for the block boundary.
