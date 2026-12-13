# Beeps on the TH-D74 (V1.11 ARM, plus the interaction with our DSP hook)

Static analysis only. No radio access, and no other repo file was changed. Image: `re/v111/00_FIRMWARE_00200000.bin` @ `0xC0000000`.
Sources: `research/scratch_arm/all2_annot.c`, `fn.py`, `callers2.txt`, `sm_dump.py`, objdump of the image, `re/dsp_objdump.txt` /
`re/dsp_shram_objdump.txt`, and `dmr/dsp/hook.c`.
Confidence: **H** = read in code, **M** = strong inference, **L** = guess / needs a test on air.

## TL;DR

* The ARM beep pipeline has **no** RX/TX, DV/FM, squelch or key-press gate. With the settings on the test radio, ids 0x11/0x23/0x24/0x28/0x2b
  all reach the DSP tone generator (class 1 cmd 0x10). The speaker amplifier is powered **by the beep request itself** (audio task 0xd, source bit 0). **(H)**
* **The most likely reason the beeps are silent is our own DSP hook.** `dmr_txpack()` (`dmr/dsp/hook.c` ~984) runs after the stock
  mixer has written the speaker channel (frame `+24`), and it **overwrites** that channel with decoded voice or silence whenever DMR syncs
  were seen in the last 360 ms or the vocoder is active (`spk_valid`). Otherwise `mute_update()` (~967) **zeroes** it whenever a band on a
  DMR/YSF/NXDN/M17 channel has unflat input. The stock beep is generated upstream (DSP `0x11805700` → tone gen `0x11808b20`) and mixed into
  `+24` by `0x118047c0`, so it is erased every time. The talk-permit moment (the downlink has just been heard) is exactly when `spk_valid` is set. **(M; H for the hook's behaviour)**
* **Fix:** generate the talk-permit tone **in the DSP hook**, added to `+24` after the override/mute (details in Q5). It needs no ARM messages at all.

---

## Q1. Beep pipeline after `0x00d10001`

### Task 0xd ("audio manager") state machine (H)
States at `0xc0147a24`, handlers at `0xc0147a2c` (`python3 sm_dump.py 0xc0147a24 0xc0147a2c 2`). State 1 handles everything:

| event | handler | meaning |
|---|---|---|
| `0x00d10001` {id} | `c014df04` → `c0094264(msg, 0)` | beep request (source 0) |
| `0x00d10101` | `c014df18` | cancel beep, only if the sender's src == the stored requester |
| `0x00d10801` {open, band} / `0x00d10a01` {band} | `c014de98` / `c014dec4` | radio task 0xe: band AF open/close (sources 3/4/5) |
| `0x00d10401`/`0601`, `d20001`/`0101`, `d10c01`/`0e01`, `d24a01`/`4b01` | sources 8, 2, 6, 7 | other audio users |
| `0x00f32402` {0} | `c014e05e` → `c00942c0(0, 0x5f)` | **beep finished**, from task 0xf (DSP) |
| `0x00540202` {timer} | `c014ddcc` | timer 0x21 → `c009474e` (amp warm-up done) |
| `0x01300302`/`0402` | → `c00945d0(1/0)` | task 0x13 (BT?) audio routing, `0xc235db8c` |

### Generic source manager (H)
`0xc235de78`: `+4` = **active source mask**, `+3` = current source. Tables: start `0xc009432c`, cont `0xc0094350`, stop `0xc0094374`, done `0xc00943bc`
(source 0 = beep: `c00c6180` / `c00c6196` / `c00c61c2` / `c00c61d8`).

```c
c0094264(msg,n): mask |= 1<<n; start[n](msg)            // n=0: c00c6180
c00c6180(msg):   busy(0xc2214ca0)=0; c009f21a(msg[0]);    // returns 0
c009f21a(id):    if (id>=0x2f || cur_id(0xc235dcd6)==2) return;    // after beep id 2 (power-off style), ALL beeps are ignored, no reply
                 if (cur_id==0x22) c009f37e(0x5f);       // restore beep volume
                 req.src(+0xc) = current_msg->src;  cur_id = id;  memcpy(0xc235dcc8, 0xc0147e78+12*id, 12);
                 if ((S1071==0 || *0xc235e310) && f5==0x5f) || f6 < S185e || (S185f==0 && f7==0x5f) || (S1a12==0 && f8==0x5f))
                      { mask &= ~1; 0xc2214ca0=0x5f; 0xc2214ca1=0; c00c61d8(); /* reply 0xd10202 */ }
                 else c00c6196();
c00c6196():      if (amp_on(0xc235db80)==0 && route(0xc235db8c)==0) c0094674();   // power the amp first
                 else if (busy==0) { busy=0x5f; c009f302(); }
c0094674():      if (mask&0x7f && route!=1 && (mask&5 || c0063a28()>=13)) gpio(0x33,1);   // amp power
                 else c00947b4();                                                      // per-band DSP AF mute f31f01
                 if (!timer_running(0x21)) timer_start(0x21, 3);
c009474e() /*timer 0x21*/: if (sources still want audio) { gpio(1,0) /*unmute*/; amp_on=1; c00c6196(); c0048716(); c00c61d8(); c00947b4(); }
                 else { gpio(1,1); gpio(0x33,0); amp_on=0; c00c61d8(); }
c009f302():      if (cur_id==0x22) c009f37e(0) /* f32301 {6} = max beep volume */;
                 if (cur_id==2) { mask &= ~0x38; db80[1..3]=0x5f; }        // id 2 closes all band audio
                 post 0x00f30001 (0x88 B: tone list, [0x84]=count) to task 0xf;
c00c61d8():      if (0xc2214ca1==0) { =0x5f; post 0x00d10202 (len 0) to mailbox = req.src; }   // "accepted"; c001d5c0 asserts src<26
end:             task 0xf posts 0x00f32402{0} → c00942c0(0,0x5f): mask&=~1; c00c61c2(): post 0x00f30101 (tone off),
                 c009452a() → c0094674() → amp off 30 ms later when no source is left.
```
**So `0xd10202` always goes back to the requester's mailbox.** With src 0xf it reaches task 0xf, which has no handler (that froze the radio in test (a)). Src 0x10 is handled by many UI screen tables (`0xc0129ba8`, `0xc0160820`, …). **(H)**

Beep table `0xc0147e78` flags: `+5`=0x5f means a key beep (off when Beep 0x1071=0). `+6` is a level compared with 0x185e (suppressed if `f6 < S185e`). `+7`/`+8` are
gated by 0x185f/0x1a12. With 0x1071=1, 0x185e=0, 0x185f=1, 0x1a12=0, **no** id in the table is suppressed except those with f8=0x5f (none).
Ids that are immune to every setting (f5=f7=f8=0, f6=4): **0x11, 0x12, 0x15, 0x22, 0x27, 0x2a**. 0x11 = 50 ms @1397 Hz.

### Task 0xf (DSP-control) (H)
`0x00f30001` has no slot bits, so `c00c3b0c` maps it to **slot 3** (state u16 `0xc235cb16`). Slot 3 has only two live states:

| slot-3 state | `0xf30001` | `0xf30101` | `0xf32301` |
|---|---|---|---|
| 17 (DSP (re)load after mode change `c0093bf2`) | handler 85 `c00c38bc` **defers** it (queue `0xc235d1e8`, max 8, extra ones are dropped) | same | same |
| 20 (ready, set by `0xf24001` `c00c37d2`/`c00c3858`) | `c00c2d20` → `c00611f8(payload)` | `c00c2d32` → `c00a7630(0)` | `c00c4118` → `c0060f1e(vol)` |

```c
c00611f8(p): shm_write(0x80000480, p, 0x84); dsp_cmd(class 1, cmd 0x10, {1});   // DSP: copy → 0x11820894, start flag 0x118268B0
c0060f1e(v): shm[0x80000468][0] = tbl_0xc0163c70[v<7 ? v : 4] /*0x30..0xf0*/; dsp_cmd(1, 7);  // beep level
```
There is **no** RX/TX, DV/FM or squelch condition in task 0xf. On the DSP the tone generator is started from the flag at `0x118268B0`
(`0x11804000`, `1181c5e0`) and run by `0x11808b20`, which is called from `0x11805700` (Swi body stage). That stage is upstream of the mixer `0x118047c0`,
which writes speaker frame `+24`. Our `dmr_txpack` hook runs after it **(M)**.

### Speaker amplifier (H)
It is controlled **only** by task 0xd: GPIO logical **0x33 = amp power**, **1 = mute (1 = muted)**, and 0x28 (route, `c0094534`/`c009454e`). The beep
request powers it itself (source bit 0), so **there is no key-press-only unmute**. The key beep (`c003aa30`) differs from `c0043518` only in src 0x210 and
its key-beep gating. The only "special" thing about id 0x22 is that it forces **beep volume 6** (max) through `f32301`.

What can make a beep fail on the ARM side: `cur_id==2` (blocks all beeps silently), slot-3 queue overflow during a DSP reload, or the route byte
`0xc235db8c==1` (BT/route). **None of these matches the symptoms.**

## Q2. `c004de00(0x5f)`, `c0022244`, `c0043674(0)`, `c0043698(0)` (H, meanings M)

```c
c004de00(a): if (a==0x5f) c0022244(0x5f); c0043674(0);
c0022244(x): UI builder → 0x00e20001 (0x24 B: band/mode/channel snapshot, [1]=x) to radio task 0xe   // battery-saver wake/refresh
c0043674(0): c0043698(0);
c0043698(0): if (S1076 /*Battery Saver*/ != 0 && c0061528()==0x5f && !timer_running(0x5f))
                 { c0022244(0x5f); timer_stop(0x5f); timer_start(0x5f, 0x32); }   // re-arm the saver delay
```
This is "user activity": it wakes the receiver from battery save and re-arms the save delay. It has nothing to do with audio routing, and it does not cancel any sound.
It is safe in the UI task (the stock code runs it on every beep). It uses the UI global builder, so call it **only from the UI task**.
Timer API: `c0041766(&{u16 dur, u16 id})` start, `c00417d2(id)` stop, `c00417f2(id)` running?

## Q3. Stock beeps without a key press

| id | requester (task) | trigger | reusable? |
|---|---|---|---|
| 0x11 | `c00444a0`/`c0044554`/`c0044528` (UI, radio-reply handlers, table `0xc0160214..22c`) | radio PTT-end reply with TOT flag (`0x00e00602` {band,1}) | Audible in any mode by ARM logic. Do **not** fake the event (it also runs the PTT-release UI path, `c00417d2(0x7f)`, …) |
| 0x12 | `c0044710` (UI handler `0xc0160254`) | PTT reply (refused/inhibit) | no: also writes settings 0x4e3e0/4/8 |
| 0x15 | `c0044a9c` (UI timer 0x73 callback, table `0xc0160ea8`) | alarm-style pattern | no (3.5 s pattern, state machine) |
| 0x13 | `c0063cxx` (task 0xd self-post, src 0xd) | level/volume limit | no |
| 0x22 | `c0029518` (UI) | channel/alert state → 2 (L: weather/alert) | no |
| 0x20/21/23–27/2b | APRS `c007db..`, `c007dd70`, `c007f728` | APRS RX/ACK/REJ, my-packet | yes as an id (0x24 = new message) |
| 2 | `c004f718`, `c008f5ae`, `c009e026` | power-off-like; **blocks all later beeps** | never use |

All of them go through the same task-0xd → task-0xf → DSP path, so in DV receive they behave exactly like ours. On a DMR-channel band they
are just as silent, because of the DSP hook. There is no stock event you can post that gives a beep without side effects. **Posting `0xd10001` directly
(src 0x10) is the cleanest stock request.**

## Q4. UI message builder `0xc235e1b4`

`c0030404`/`c003044e` → `c00304a0` allocates into `*0xc235e1b4`: pool 0x10 with **wait** for non-UI destinations, pool 0x1a no-wait for UI. There is no NULL check: on failure
it writes to 0xffffffff. `c0030474` returns `*ptr+0xc`, and `c0030480` sends the message. Build and send always happen inside one function, with no yield after the allocation.
So **inside the UI task** the pointer is free whenever a handler or redraw returns (M). Our redraw hook is safe unless it is reached from a
function that sits between its own `c0030404` and `c0030480` (no evidence of that; the redraw handlers build no messages). The pointer is **not** safe from
another task: preemption can clobber or double-send it. UI-task points known to beep correctly in stock code: radio-event handlers (`c00444a0`) and UI
timer callbacks (`c0044a9c`, timer events `0xff00xx` in the handler lists at `0xc0160e90..`). The builder does not explain the silence.
**Prefer a private allocation** (as `page_to_aprs()` in `dmr/arm/ui.c` already does: `MSG_ALLOC_W(0x10, 0x10, &b)`, `{src 0x10, dst 0xd, 0xd10001, 0, len 4}`,
`MSG_SEND_W(0xd, b)`). That works from **any** task, and the `0xd10202` reply lands in the UI, which has handlers for it.

## Q5. Recommendation

**A. Tone made by our DSP hook (recommended, no ARM messaging).** The DSP already owns the walk timing (`hook.c` "Walk the repeater", PERMIT).
In `dmr_txpack()`, **after** both the `spk_valid` override and `mute_update()`, add the tone into the speaker channel:

```c
static int beep_blocks; static float bc, by1, by2, bamp;            /* 48 kHz, 24 samples/block (0.5 ms) */
static void beep_start(float hz, int ms, float amp)                 /* call where PERMIT is raised */
{ float w = 6.2831853f*hz/48000.0f; bc = 2.0f*cosf(w); by1 = 0; by2 = -amp*sinf(w); bamp = amp; beep_blocks = ms*2; }
/* at the end of dmr_txpack, before the stock pack call: */
if (beep_blocks > 0) {
    int32_t *ch = *(int32_t **)((char *)frame_struct + 24);
    for (i = 0; i < 24; i++) { float y = bc*by1 - by2; by2 = by1; by1 = y;
        float v = (float)ch[i] + y; /* + 2 ms ramp at the ends to avoid clicks */ ch[i] = sat32(v); }
    beep_blocks--;
}
```
Suggested values are 1397 Hz × 80 ms (stock 0x11 pitch) and, for "deny", 2 × 494 Hz. For the amplitude, use the same scale as the voice: int16 ≈ 6000 × `256*SPK_TRIM*g`, with
`g = spk_gain` (keep the last valid value; the `+24` channel is post-volume). The cost is about 24 MACs per block.
**Amp power:** while band A's AF is open (radio task `0xd10801`, the same condition that makes DMR voice audible), task 0xd keeps GPIO 0x33/1 on. At the
permit moment the downlink has just been heard, so the amp should be on (M). If the start gets clipped on air, also do B1 in the same instant: its
source-0 request keeps the amp powered for ~100 ms, and the stock tone itself is harmlessly erased by the hook.

**B1. Stock beep request from task 0xf (only if you need the amp held, or for non-DMR channels).** From `dmr_dsp_handler` / `walk_msg`:
```c
b = 0; MSG_ALLOC_W(0x10, 0x10, &b); MSG_DONE();                     /* 0xc001c613, 0xc001ada1 */
if (b && b != (void*)-1) { *(u16*)b = 0x10 /*src = UI: reply 0xd10202 goes to the UI*/; *(u16*)(b+2) = 0xd;
  *(u32*)(b+4) = 0x00d10001; *(u16*)(b+8) = 0; *(u16*)(b+10) = 4; b[12] = 0x11; b[13]=b[14]=b[15]=0;
  MSG_SEND_W(0xd, b); MSG_DONE(); }                                   /* 0xc001c4e5 */
```
Never use src 0xf (fatal reply) or src 0xd/0xe (no `0xd10202` handler there, L). Never use id 2. Do not call `c0043518` outside the UI task.

**B2. From the UI hook:** `c0043518(0x11)` is fine (it adds the battery-saver wake). It is equivalent to B1, so it is equally silent while the DSP hook owns the speaker.

**Verification (one flash, no new code path):** with band A on a DMR channel and no signal on either band (> 0.5 s after any DMR), trigger
`c0043518(0x11)`: it should be audible. Repeat while a DMR signal is present: it should be silent. Or build the DSP image with the `spk_valid`/`mute_update`
writes disabled and repeat the walk test. If the beep is still silent with the hook disabled, re-examine the DSP order (whether the beep is mixed inside `0x11815120`, L).

## Addresses

| what | address |
|---|---|
| beep table / count | `0xC0147E78`, 47 × 12 B `{ptr, n, f5..f8, …}` |
| beep state | `0xc235dcc8` (+0xc requester src, +0xe current id); busy `0xc2214ca0`, replied `0xc2214ca1` |
| audio sources | mask `0xc235de7c`, amp state `0xc235db80` (+1..3 band AF 0 = open, +0xc route, +0x10.. DSP mute per band) |
| task 0xd SM / handlers | `0xc0147a24` / `0xc0147a2c` |
| task 0xf slot-3 handlers | `c00c2d20` (play), `c00c2d32` (stop), `c00c4118` (volume), `c00c38bc` (defer) |
| DSP | class 1 cmd 0x10 h `0x800036a0` (shm 0x80000480 → 0x11820894, start 0x118268B0); cmd 7 = levels (0x80000468) |
| GPIO (logical) | 0x33 amp power, 1 amp mute, 0x28 route |
| timers | 0x21 amp warm-up (3), 0x5f battery-saver delay (0x32), 0x73 UI alarm |
