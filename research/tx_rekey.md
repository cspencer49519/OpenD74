# TX re-key on one PTT press ("walk the repeater"): ARM V1.11 findings

This is static analysis only: no radio access, and no other repo file was changed. The image is `re/v111/00_FIRMWARE_00200000.bin` @ `0xC0000000`.
Sources: `research/scratch_arm/all2_annot.c`, `fn.py`, `callers2.txt`, `sm_dsptask.txt`, and objdump of the image. The scratch
helper `evmap.py`, which maps event to UI handler through the `{ev, flags, entry}` tables, is in the session scratchpad only.
Confidence: **H** = read in code/data, **M** = strong inference, **L** = guess / must be tested on air.


## Outcome (on-air testing, 13 Dec 2026)

What shipped (`dmr/arm/walk.c`, `dmr/dsp/hook.c` "Walk the repeater") is **not** the design in Q6. It drives the walk
by injecting PTT key events into the stock key flow (`c0098586`, `{src 0x0c, dst 0x210, ev 0x00c01202, key 0x19,
state}`), so the UI, radio and DSP-control tasks run their normal release and press. The physical button is
**GP0[7]** (GPIO IN_DATA 0x01E26020 bit 7, 0 = pressed). Dead ends:

| Attempt | Result |
|---|---|
| Option A: DSP-task drop (0xf20721 from task 0xf) | The "key-down done" reply (pending bit 2, mask 0xc235e2c4) to the radio in DV substate 3 **rebooted** the radio. With the bit cleared there was no reboot, but band A receive audio stays off (DSP front end "flat") while the radio task thinks it transmits: no downlink heard. |
| Radio-level drop (0xe00601) plus re-press 0xe00501 to the radio | The drop works, but the UI counts PTT as released, and the re-press around the UI **hung the UI** (stuck TX, hard power-off). |
| Beep message 0xd10001 posted from task 0xf | Silent, and the player's "beep done" 0xd10202 back to task 0xf is a fatal unknown event that froze the radio. Posting as the UI (src 0x10) was also silent. The UI beep `c0043518` called from our redraw hook was silent too. Unsolved. |
| PTT state from the UI flag 0xc235df32, or GP0[15] | Both follow the TX state, not the button. The key-flow record 0xc235a221 also holds injected states. |

### Faster walk (13 Dec 2026, measured at 2.6 ms resolution over debug CAT)

Before: press → TX live 57 ms → wake-up → our drop at +0.44 s → **TX off only at +1.72 s** → RX → permit beep → re-key;
press-to-call ≈ 2.1 s. The radio task accepts the injected release at once (DV substate 4) and its release path
(`c00cb140` → `0xed0901` → `c00eecc8`, because D-STAR struct byte 0 ≠ 4) asks the DSP to finish; the ARM then waits
for the stock DSP generator's "TX done". That generator sends EOT only when CE=1 **and** its slow-data payload is
through (CF `0x118280CF` = 0, D0 `0x118280D0` = 0): the TX message superframe and then the GPS/D-PRS string
(~110 bytes at 5 bytes per 40 ms) held it to ~1.7 s after key-up (`research/dstar_eot.md`). The hook now clears
CF and D0 every block after it hands the end flag back, while the generator state (`0x1182777C`) is 1..6, in all
our digital modes (stock D-STAR is untouched: `tx_on` is off there).
After: drop → TX off **23 ms**, RX 50 ms later, permit beep ~70 ms into RX, call live ≈ **0.84 s** after the press.
DMR parrot 0.4% BER, P25 0.5 s call 0.2%, plain D-STAR and FM key-ups normal.

## 0. Corrections to `arm_modes_ui.md` 2.x (H)

| Old statement | Actual |
|---|---|
| ev `0x00f90602` = "sub-MPU ack" | It is the **TX/RX step timer** (HW one-shot channel 6, `c00c58be(1,n)`, callback `c00c5926` posts `0x00f90622` to task 0xf with payload `[1]=6`). Sub-MPU replies arrive as `0x30f00002` / `0x30f00102` (payload[0] = command char, `'"'` + `'0'` = OK). |
| "state 2 (RX) + 0xf20501 → state 7" | The DSP-control SM is **per slot** (`c00c3ae6`: event bits 4-5, 0x10→slot 0, **0x20→slot 1**, 0x30→slot 2). Current state is u16 `0xc235cb10+slot*2`, and next is `+8+slot*2`. TX always runs on **slot 1**, so the TX state is u16 **`0xc235cb12`**. The handler can override the table's next state via `c00c2a1a(slot,st)`. |
| `0xc235d6b4+band*8+4` = "TX inhibit" | It is the radio task's **PTT/TX state**: 0 idle, 1 TX requested, 2 TX on (reply seen), 3 release posted (`c00e9fec`). `c00ed874` only refuses when it is already 1. |
| `0x00f20501` vs `0x00f20521` | These are the same event. The SM masks `& 0xffffffcf`, and `0x21` = cmd 0x01 + slot field 0x20 (slot 1). **Always post `0x00f20521` / `0x00f20721`.** |

DSP-control SM states for slot 1, from `sm_dsptask.txt` plus the handlers:

| State | Meaning | Notes |
|---|---|---|
| 2 | idle | |
| 4 | RX re-tune after TX | `c00c3ed4` → `c00c4f1c` |
| 5 | RX waiting for lock | |
| 6 | RX ready | |
| 7 | re-tune | |
| 8 | TX prepare | |
| 9 | TX on, waiting for PLL / PA / APC | |
| 10 | TX live | |
| 11, 12 | DV-TX variants | 12 = `0xf27401` "TX tail" with timer 0x4c |
| 13 | TX-off sequence | |
| 17–19 | busy | Handler 85 `c00c38bc` re-queues the event. |

## Q1. PTT input path (M unless marked)

* **Hardware.** The front keys and PTT come from a key-scan controller on the bus device `0x44`. Key task **0x16** (`c00c787e`) reads it
  on the key IRQ (GPIO logical 0x24): `c00a8920` (reg 0x0b, 4-key state list) and `c00a89aa` (reg 0x10, single event,
  bit7 = release). Raw codes map through the table `*(0xc235d288+0x20)`. `c00c24c4(code, rel)` posts **`0x01602002` {code,
  1=press/0=release}** to the UI. Key codes: **0x19 = PTT** (source 1), 0x1a = second PTT source (2, probably mic/BT),
  **0x1b = VOX** (source 3; VOX-delay timer 0x8e).
* **Direct GPIO.** Logical pin 6 = GP0[7], 0 = pressed. It is read **only** by `c00c256a` (key-task event `0x00c00401`, posted once by the
  power-on sequence `c009c5ee`→`c00c252a`). The reply is `0x00c00503` {0x19 if held, other key} for power-on key combos. No code polls
  it during TX (H for the read; M that this is the only read).
* **UI (task id 0x10, mailbox 0x1a).** The key dispatch goes `c004e214` → `c0034132`/`c0034590` → `c0030a68` → handler lists `0xc0030bb0`.
  * **Press:** `c006758e` posts **`0x21020702`** {src, type 0|2} (`c002c998`/`c002ca30`) to the UI itself. Handler `c008d062` → `c00284b4`
    (guards, see Q3) → `c0028632` fills PTT record `0xc235b984` → `c00221b8` posts **`0x00e00501`** to the radio task 0xe.
    The payload is the record: `[0]`=band, `[2]`, `[3]`=type, `+4` TX Hz, `[8]`, …
  * **Release:** `c0067640` → `c0067666` → `c002cac4(src)` posts **`0x21020802`** {src}. Handler `c008d1ae`/`c008d272` → `c0028710` →
    `c0022204` posts **`0x00e00601`** {band} to 0xe.
* **Radio task 0xe.**
  * **Press:** `c00cb3f8` (stores TX Hz in channel `+0xa4`) → module `+4` → DV: `c00f241e` → `c00ee084` (DV sub-SM
    `0xc235d714+band*8`, tables `0xc0153680`, handlers `0xc0153698`) → in DV substates 0/1/2, `0xe00501` → **`c00f0920`** →
    `c00ed874` → **`c00ede54` posts `0x00f20521`** to task 0xf. It also sends `0x300401` {2} to task 3 (the TX icon). The reply to the UI is
    **`0x00e00503`** {band, 0|0x7f, reason, x} (`c00c7c64`).
  * **Release:** `c00cb140` → DV substate 3 `0xe00601` → `c00f0746` → (D-STAR end logic) → `c00ed91e` → **`c00c7c28` posts
    `0x00f20721`** (len 4, payload unused) and sets PTT state = 3. The DSP task replies `0x00f20823` → radio `0xf20803` (DV substate 4 →
    `c00f0710`, state 0) → UI **`0x00e00603`** (normal end) or **`0x00e00602`** {band, 1 = TOT}.
* **Re-check / auto re-key.** The UI keeps a PTT-held flag at **`0xc235df2c+6`** (0 = held for src 1/3, 0x5f = released; `c00287aa`).
  Stock never re-keys a PTT by itself. The only replay is `c00445b8`/`c015f900` → `c002880e`, which replays a *deferred* request
  stored at `0xc235d0b8`, and only VOX (src 3) gets deferred (`c00284b4`). After TOT, the user must release and press again (M).

## Q2. Ending TX programmatically while PTT is held

**TOT (H).** TOT is a radio-task long timer **0x39** (band A) / **0x3a** (band B), unit 1 s. The setting `0x1003` gives 30…300 s, then 600 s
(`c00ed784`). On expiry, DV substate 3 runs `c00f0208`: `+0x3b=0x5f`, `+0x3c=0` (TOT-expired flag), then **`c00c7c08()` self-posts
`0x00e00601` {band} to task 0xe**. This is exactly the user-release event, so it runs the normal release path. At the end,
`c00ed94a` sees `+0x3c==0` and sends the UI `0x00e00602` {band,1}, which the UI handles with beep 0x11 and stops timer 0x7f. TOT therefore
ends TX at the **radio-task level** and leaves UI and radio idle while PTT is still held. Releasing later finds radio DV substate 0 with no
`0xe00601` entry, so it goes to the default handler `c00f2556` and is ignored (M).

There are two ways to do this.

| Option | How | Effect |
|---|---|---|
| **A: DSP-task level (recommended for the listen gap)** | From inside task 0xf: `c0093afe(&p, 0x00f20721, 0xf, 4); c0093b32(p, 0xf);` (src = 0xf). Only when slot-1 state == **10** (TX live; in 8/9 `c00c34ac` aborts key-up). | State 10 → `c00c341e` → `c00c57e0` → 13 → TX-off steps → `c00c5898` (PA off, `0xc235d580`=1, DSP 0/0x12=0) → `c00c3ed4` → state 4 → 6 (RX). The `0xf20823` reply goes to the requester (radio): DV substate 3 has no entry, so it falls to the default (`c00ee12e` result 2, `c00cb7ac` does nothing) (M). **The radio and UI stay in "TX"** (icon on, PTT state 2, TOT running, no beacons or other PTT requests can get in). |
| B: radio level (TOT-like) | `c00c7c08()` (task-safe: local alloc via `c00c7a92`, src 0xe) | Full stock end, UI goes idle. This goes through the D-STAR end gating (`c00ede0c`/`c00eddc0`: an immediate release happens only if `dv[0]==3` or `c00279f0()==1`; otherwise `dv[0]=4`, "release pending/EOT"). See the risk below. |

**What happens on the real release later.**
* **In option A while in the gap (DSP SM in RX).** The UI posts `0xe00601` → radio DV substate 3 → `c00f0746` → next substate 4 → D-STAR end
  logic. If/when the radio posts `0xf20721`, the DSP task (state 5/6) runs **`c00c3480`**, which replies `0xf20823` at once. The radio goes
  from substate 4 to 0, which is clean.
* In state 2, `c00c349a` only sets the pending bit. The reply comes at the next `c00c5424` (RX ready) (H).
* In state 13, `c00c3466` sets the pending bit, and the single reply goes out at the end of TX-off (H).
* **Open risk (L).** The DV release gating waits for the DSP's D-STAR "EOT done". This wait was not traced to the end. `0xf20721` is posted
  only by `c00c7c28` (callers: FM `c00ec57a`, DV `c00ed91e` ← `c00eddc0` ← `c00ede0c`). If the stock DSP generator does not report EOT
  while TX is off, a release during the gap could leave radio DV substate 4 / `dv[0]==4` waiting. **Test it.** If it hangs, the fallback is:
  when `UI_PTT_UP==0x5f` (or DV substate == 4) and `PTT_STATE(b)==2` and slot-1 SM ∈ {4,5,6}, call **`c00c7c28()`** (posts `0xf20721` +
  PTT state 3). The DSP task in RX replies immediately, and DV substate 4 + `0xf20803` → 0.
* Do **not** call `c00c7c28()` while radio DV substate is still 3 (user still holding). The `0xf20803` reply would then be lost in
  substate 3, and the later real release would wait forever in substate 4, which ignores the next `0xe00501`.

## Q3. Starting TX programmatically while PTT is held

`c00ede54` (DV) builds and posts this (H):
```c
c00c7a92(&p, 0x00f20521, /*dest*/0xf, /*len*/0x10);   // alloc, src = 0xe; p = payload (msg+12)
*(u32*)(p+0) = c00c8a28();      // TX Hz (channel +0xa4, offset applied)
p[5] = c00c86f8();              // TX class (error 0xe0301d for non-FM/NFM/DV/DR modes)
p[6] = c00e9f0c();              // band / power byte (struct 0xc235d940+6, used by c00632c4)
p[8..11] = 0;                   // tone type/idx (FM fills these from 0xc235c140)
p[12] = 0x5f;                   // -> 0xc235d940+0xd   (p[7] left stale, copied to +7)
c00c7b16(p, 0xf);               // send
```
FM uses `c00ec684` with tone fields. The DSP-task handler 17 `c00c33c8` copies the payload into **`0xc235d940`** (`c00c46dc`). It sets the
**requester** u16 `0xc235db94` = message src (negative → 0xe), stops timers 0x4e / steps, calls `c009216c(0..2)`, then `c00c55de`, and moves to
state 8. **There are no PTT, inhibit, busy or band checks at this level** (H).

Where `0x00f20521` is accepted (slot 1):

| State(s) | Handling |
|---|---|
| 2, 4, 5, 6, 7 | handler 17 (TX starts) |
| 17–19 | re-queued (handler 85) |
| others, **including 13 (TX-off)** and 8–12 | dropped |

So **re-key only when slot-1 state ∈ {5,6}** (RX ready; 4 also works but interrupts the RX re-tune).

Guards that exist only on the stock path, and are bypassed by a direct DSP-task post:

| Level | Guard |
|---|---|
| UI `c00284b4` | `c0028970` (UI busy/menu states → codes 2,4,5,9,10,11); VOX deferral (src 3); `c0028b48` (data/packet restrictions); **`c002884a` TX band-edge table `0xc013dcb8`/`0xc013dd78`** (→ code 3) |
| Radio `c00cb3f8` | DR special case (`c00c8a5e()==0x33` → `0xee0802` or refuse `c00c7c64(0x14)`) |
| Radio DV sub-SM | `0xe00501` only in substates 0/1/2. In `c00f0920`: `c00eca86()==0 && c00eb15c()==1` → refuse reason 1 (lockout-type); else substate 5 = "TX wait" (timers 0x2d/0x2e, 0x37/0x38 → `c00f0304`). |
| `c00ed874` | `PTT_STATE != 1` |
| `c00c86f8` | mode check |
| DSP task | the state acceptance above. TX-on watchdog **0x52 = 90 (0.9 s)**: if PLL/PA steps don't finish, `0xf21c02` goes to the radio and status 0x7f to the requester. |

For the re-key the requester must end up **0xe**, so that the final `0xf20823` (user release) reaches the radio. If the requester is not
0xe, radio DV substate 4 never gets `0xf20803` and the next PTT is ignored. Either allocate with `c00c7a92` (src 0xe), or post with src 0xf
and set `*(u16*)0xc235db94 = 0xe` right after handler 17 runs (wrapper).

## Q4. Timing

**Units.**
* Software timers (`c0041766({u16 dur, u16 id})`, stop `c00417d2(id)`, expiry `0x00540202` {id,…} to the owner from table `0xc014b698`;
  `+4` = unit): unit 0 = **10 ms** (VOX delay 0x19..300 = 250 ms..3 s) (M); 1 = **100 ms**; 2 = **1 s** (TOT 30..600) (M).
* HW step timer `c00c58be(1,n)`: n × 92 800 ticks (`c008c826`). The DSP budget of 139.2 k cycles per 0.5 ms implies 278.4 MHz, and
  278.4/3 = 92.8 MHz, so **1 unit = 1 ms** (M). Max n = 80.

| Phase | Sequence | Estimate |
|---|---|---|
| TX request → TX live | `c00c55de` (`'G'`,`'K'`, TX PLL select) +**3** → `c00c5610` (`'N'`,`'E'`,`'G'`, 4×`'B'`; DSP 0/0x12=1 → our generator starts; timer 0x4b=**100 ms** fallback) → sub-MPU reply `0x30f00002 '"','0'` → PLL lock (GPIO 7) → `c00c5680` +**10** → `c00c5700` PA `'D'` +**10** → `c00c5716` APC +**12** → **`c00c5738` DSP 2/4=1 (TX live)** +**13** → reply `0xf20623` status 0, state 10 | ≈ **35 ms + sub-MPU round trip** (UART, unmeasured) → expect **~40–60 ms**. ~100 ms if the lock IRQ is missed (0x4b fallback); 0.9 s watchdog. Note: PA is on ~10 ms after the sub-MPU reply and modulation ~22 ms after that, so the first ~30–50 ms of DSP output after 0x12=1 is not on air at full power. |
| key-down → RX | `0xf20721` → `c00c57e0` (stop 0x4c / 0x58, APC stop) +**4** → `c00c5848` +**6** → `c00c585a` (`'D'`|=4, APC reset) +**4** → `c00c5874` +**6** → **`c00c5898`** (`'D'`=4, `0xc235d580`=1, DSP 0/0x12=0) | **≈20 ms** |
| RX re-tune (state 4) | `c00c4f1c` (RX Hz via `c00631e0`) +1 → `c00c5010` +2 → `c00c5052` +10 → … → lock → `c00c5424` → state 6 | **≈15–30 ms + sub-MPU** (M/L) |
| Whole cycle | drop → RX usable ≈ 40–60 ms; listen ≤ 500 ms; re-key → TX live ≈ 40–60 ms | **~0.1 s overhead per walk cycle** besides the listen window (L until measured) |

D-STAR EOT / frame tails are DSP-side (see memory note) and are **not** paid on a DSP-task-level drop.

## Q5. Side effects and state variables

| Item | Address / function | Conf |
|---|---|---|
| RX/TX flag | `0xc235d574+0xc` (`0xc235d580`): 1 RX, 2 TX (set in `c00c5610`, cleared in `c00c5898`) | H |
| TX sub-state | `0xc235d940+0x15` (`0xc235d955`): 6 prep, 7 TX on, 8 locked, 9 PA, 10 APC/live, 12–15 key-down steps | H |
| DSP-control SM state, slot 1 | u16 `0xc235cb12` (8–12 TX, 13 off, 4 re-tune, 5/6 RX) | H |
| TX params / requester | `0xc235d940` (+0 Hz, +5 class, +6 band/pwr, +8..b tone, +0xd); u16 `0xc235db94` | H |
| Radio PTT state | `0xc235d6b4+band*8+4` (0/1/2/3) | H |
| DV sub-SM | u16 `0xc235d714+band*8` (0–2 RX, 3 TX, 4 ending, 5 TX-wait) | H |
| D-STAR struct | `0xc2358220+band*0x44`: +0 2 TX / 3 released / 4 release pending; +0x3b TOT running (0); +0x3c TOT expired (0) | M |
| UI PTT held | `0xc235df2c+6`: 0 held, 0x5f released | M |
| TX icon / S-meter | radio → task 3 `0x300401` {kind, 0/0x5f} (`c00c7ae6`: 2 at PTT, 1 at TX OK, 0 at end). With option A, the icon stays "TX" through the gap. | M |
| Beeps | `c00c5610` → `c008f83e` cancels sounds on every key-up. TOT beep = id **0x11** (UI `c00444a0`). Beep post = `0x00d10001` {id} to task 0xd. `c0043518(id)` uses the non-reentrant UI builder: from task 0xf, post it yourself with `c00c7a92(&p,0x00d10001,0xd,4); p[0]=id; c00c7b16(p,0xd)`. Id 3 is the most common stock beep (likely the error tone) (L). | M |
| Backlight | trim.c `tx_freq`/`tx_off` already light it on each key-up (re-key-safe). | H |
| APRS / GPS beacons, other PTT sources | They use the UI path (`c002859a` → `c0028632`). UI and radio stay "in TX" during an option-A gap, so they cannot jump in (M). | M |
| Busy lockout / TX-wait | Radio DV `c00f0920` only applies at the first key-up. A DSP-task re-key bypasses it (wanted: the downlink is "busy"). | M |
| TOT | Keeps counting from the first key-up across the whole press (radio level). Its expiry self-posts `0xe00601` → must be treated as "user released". | H |
| D-STAR auto-reply / TX-hold timers | 0x45–0x48 in DV substate 3 → `c00c7c08`, same handling as TOT | M |

## Q6. Recommended hook design

Run all ARM walk logic **in the DSP-control task (0xf)**, purely reactive, with **the DSP owning all timing**. The ARM needs no timers.
DSP→ARM requests arrive through the existing `dmr_dsp_handler` (handler 92, `0xc011a058`, every state). The DSP repeats a request (e.g.
every 10–20 ms) until it sees the effect (class 0 cmd 0x12 going 0 or 1), so the ARM side is idempotent.

Patches (`tools/arm_patch.py --ptr`, same pattern as handler 92), with handler table `0xc0119ee8 + 4*i`:

| Handler | Slot | Stock | Purpose |
|---|---|---|---|
| 17 TX request | `0xc0119f2c` | `c00c33c9` | snapshot payload (user key-up), fix up the requester after our re-key |
| 43 / 95 release (10 / 11) | `0xc0119f94` / `0xc011a064` | `c00c341f` / `c00c3443` | mark user release (src ≠ 0xf) |
| 163 (12, 13) | `0xc011a174` | `c00c3467` | same |
| 175 (5, 6) / 178 (2) | `0xc011a1a4` / `0xc011a1b0` | `c00c3481` / `c00c349b` | same (release during the gap) |
| 194 (8, 9) | `0xc011a1f0` | `c00c34ad` | same |
| existing BLs | `0xC00C561E` (TX on), `0xC00C582C` (TX off) | | clear `rekey_pending` / track phase |

DSP→ARM: new DSP message **class 0 cmd 0x60 "WALK"** {op, band, seq}: op 1 **DROP** (wake-up sent), 2 **KEY** (downlink locked, or retry wake),
3 **FAIL**. ARM→DSP: the walk-enable bit in TXCFG (`0x80001F80`) plus a small status block (e.g. `0x80001FE0`, which looks unused: only
F00/F80/FA0/FC0/FD0 are referenced in `dmr/`). The status block holds {magic, arm_phase, sm_state1, user_rel, gave_up, counters}, so the DSP
can see "PTT released" and stop retrying.

```c
#define SM1        (*(volatile uint16_t*)0xC235CB12u)
#define TXSUB      (*(volatile uint8_t *)0xC235D955u)
#define REQUESTER  (*(volatile uint16_t*)0xC235DB94u)
#define PTT_STATE(b) (*(volatile uint8_t*)(0xC235D6B4u + (b)*8u + 4u))
#define DV_SUB(b)  (*(volatile uint16_t*)(0xC235D714u + (b)*8u))
#define UI_PTT_UP  (*(volatile uint8_t *)0xC235DF32u)          /* 0 = held */
#define CUR_MSG    (*(uint8_t * volatile *)0xC235CB30u)        /* header; payload = +12, src = u16 +0 */
#define BAND()     ((uint32_t (*)(void))0xC00AAA7Fu)()
#define ALLOC_F    ((void *(*)(uint8_t **, uint32_t, uint32_t, uint32_t))0xC0093AFFu) /* src 0xf */
#define SEND_F     ((void (*)(uint8_t *, uint32_t))0xC0093B33u)
#define ALLOC_E    ((void *(*)(uint8_t **, uint32_t, uint32_t, uint32_t))0xC00C7A93u) /* src 0xe */
#define SEND_E     ((void (*)(uint8_t *, uint32_t))0xC00C7B17u)

static uint8_t pl[16], have_pl, walk, user_rel, rekey_pending;

static int ptt_held(uint32_t b) { return PTT_STATE(b) == 2 && DV_SUB(b) == 3 && UI_PTT_UP == 0 && !user_rel; }

uint64_t w17(a0..a3) {                        /* 0x00f20501, any state */
    uint8_t *m = CUR_MSG; int ours = *(uint16_t *)m == 0xF;
    if (!ours) { memcpy(pl, m + 12, 16); have_pl = 1; user_rel = 0; walk = walk_enabled(); }
    uint64_t r = H17(a0, a1, a2, a3);
    if (ours) REQUESTER = 0xE;                /* final 0xf20823 must reach the radio task */
    rekey_pending = 0;
    return r;
}
uint64_t wrel_N(a0..a3) {                     /* one per release handler 43/95/163/175/178/194 */
    if (*(uint16_t *)CUR_MSG != 0xF) { user_rel = 1; walk = 0; }   /* PTT up, TOT, or stock stop */
    return ORIG_N(a0, a1, a2, a3);
}
void walk_msg(uint8_t op) {                   /* from dmr_dsp_handler, cmd 0x60 */
    uint32_t b = BAND(); uint8_t *p;
    if (!walk || !ptt_held(b)) return;        /* also publish user_rel to the DSP status block */
    if (op == 1 && SM1 == 10 && TXSUB == 10) {                       /* DROP */
        ALLOC_F(&p, 0x00F20721u, 0xF, 4); SEND_F(p, 0xF);
    } else if (op == 2 && (SM1 == 5 || SM1 == 6) && have_pl && !rekey_pending) {  /* KEY */
        rekey_pending = 1;
        ALLOC_F(&p, 0x00F20521u, 0xF, 16); memcpy(p, pl, 16); SEND_F(p, 0xF);
    } else if (op == 3) {                                            /* FAIL */
        walk = 0;
        ALLOC_E(&p, 0x00D10001u, 0xD, 4); p[0] = 3; SEND_E(p, 0xD);  /* error beep (id to verify) */
        ((void (*)(void))0xC00C7C09u)();      /* c00c7c08: TOT-style self-post 0xe00601 {band} */
        /* + fallback, if the radio hangs in DV substate 4 (Q2 risk): on a later DSP tick, if DV_SUB(b)==4 &&
           PTT_STATE(b)==2 && SM1 in {4,5,6}: call c00c7c28 (0xC00C7C29) once */
    }
}
```

DSP side:
1. Key-up (0x12=1): send the wake-up (~0.3–1 s), then send WALK/DROP repeatedly until 0x12=0.
2. Listen with the DMR RX up to ~500 ms, counted from when the RX front end is valid again (≈40–60 ms after 0x12=0).
3. On CACH/sync lock: WALK/KEY until 0x12=1, then send voice phased to the downlink.
4. On timeout: re-key with WALK/KEY and send another wake-up; after N tries, WALK/FAIL.
5. Stop at once if the status block says `user_rel`.

**Failure handling.**
* A user release, TOT or stock stop at any time is caught by the release wrappers (src ≠ 0xf), which disable the walk. Stock completes the
  key-down by itself (gap case: `c00c3480` immediate reply).
* A lost KEY (state not 5/6) is simply retried by the DSP.
* TX-on failure: watchdog 0x52 → `0xf21c02` → stock error path.
* Verify on air:
  * the gap-release / FAIL path does not leave radio DV substate 4 hanging (Q2 risk);
  * the TX icon / S-meter behaviour during the gap is acceptable;
  * beep id 3 is the error tone.
