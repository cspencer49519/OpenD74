# TH-D74 V1.11 ARM: keypad / key-event input path

Static RE only. Sources: the full decompile `research/scratch_arm/all2_annot.c` (via `fn.py`, `callers2.txt`), raw Thumb
disassembly of `re/v111/00_FIRMWARE_00200000.bin` (stock, base 0xC0000000), and flash tables dumped from that image.
Ghidra was not opened. Nothing was run on the radio.
Confidence: **H** = read directly in code or data. **M** = strong inference. **L** = guess.

## 0. Overview

```
LM8325 (I2C0 addr 0x44) --IRQ GP6[7]--> task 0x16 "keypad" --(I2C task 0x18 does the bus)--> EVTCODE
   scan code --table 0xc004af1c--> logical key --c00c24c4--> c0098586 (key flow-control SM)
                                                                |  msg ev 0x01602002 {key,state}
GPIO PTT GP0[7] -> task 0x0c "gpio" ---- c0161250 -------------->|  msg ev 0x00c01202 {0x19,state}
mic PF (ADC ladder) -> task 0x16 ------- c00c2504 -------------->|  msg ev 0x01602102 {0x16..0x18,state}
encoder GP6[11]/GP6[10] -> task 0x16 --- c003195c -- (direct) -->|  msg ev 0x01602202 {dir,count}
                                                                v
                                            UI task (addr 0x210 = mailbox 0x10)
     state table 0xc014f7b0: 0x1602002/0x1602102 -> c004e122, 0xc01202/0xd21b02 -> c004e1c4,
     0x1602202 -> c004e214 (encoder), 0xc01102 -> c004e1ac (power key), 0x540202 -> c004ea88 (timers)
     press/long/repeat logic (timers 0x91/0x92) -> c004e780(key, phase) -> per-screen handler tables
     -> handler posts a UI command c0030a40(cmd,...) -> c0030b58 filter chain (key lock, F mode, ...)
     every key message is acked back with ev 0x01000501 (c009874a) -> sender task -> c0098586
```

## 1. Scan path

### 1.1 Tasks and messages (H)
* Messages use the RTOS mailbox wrappers: `c001c612(pool, size, &p)` allocates from a fixed pool (TMO_FEVR, via `c004b494`).
  The pool id is the current task id from `c001d5fc(c001d6a2())`. `c001c4e4(mbx, p)` sends (via `c004b298`, TMO_FEVR).
  The user part of a message starts with `{u16 src, u16 dst, u32 event, u16 ?, u16 len, payload...}`.
  `dst` 0x210 means mailbox 0x10 (`c001d5c0` keeps only the low byte; valid ids are below 0x1a).
* **Task 0x16 (keypad / encoder / mic-PF)** event handler `c00c787e`:
  `0xc04202` keypad IRQ -> `c00a86e0`; `0xc02b02` encoder edge -> `c0031a40`; `0x1800503` I2C read reply -> `c00ad1c4`;
  `0x1000501` key ack -> `c0098586`; `0x540202` timers (0x17 `c00ad0d4`, 0x18 mic-PF ADC poll `c00e9e3e`, 0x1b encoder flush `c0031a4a`);
  `0xc00401` -> `c00c256a` (replies `0xc00503` with the currently held key; looks like a power-on held-key query, M);
  `0x1601001`/`0x1601201` init/sleep (`c00c7928`, `c00c7958`).
* **I2C task 0x18** (`c00e8430`): requests `0x1800001` write, `0x1800201` read, `0x1800401` write-reg-then-read,
  `0x1800601` write table. Replies are `0x18001/3/5/703`. The I2C0 low-level code is `c00c67c0` (init), `c00c680a`/`c00c687e`/`c00c68fe`
  (write, read, write+read), and `c00c698c`/`c00c69da` (byte loops on 0x01C22000). Request builders:
  `c00c6a4c(dev, buf, len, replyTask)` writes and `c00c6ac0(dev, reg, len, replyTask)` reads a register.
  Both only accept dev 0x44 (keypad controller) or 9.

### 1.2 LM8325 handling (task 0x16; context struct 0xc235d288) (H for flow, M for register names)
Registers follow the LM8330/TC3589x-style map.
1. GPIO IRQ, logical pin 0x24 = **GP6[7]**. The GPIO-IRQ table at 0xc0163370 maps pin 0x24 to event 0xc04202 for task 0x16.
2. `c00a86e0`: read reg **0x91** (IRQST). The reply goes to `c00ad1f2(reg,len,data)`, which dispatches on the reg.
   `c00a8864`: bit7 is ignored. Bit6 reads reg **0x07** (KBDMIS, via `c00a86f0`). Bit3 reads reg **0x7B** (`c00a8700`, PWM/LED-related, not keys).
3. `c00a88c4` (KBDMIS): bit3 writes {0x08,0x02} and logs 0x1600009 (overflow / lost event). Bit2 reads **0x10**
   (EVTCODE, the key-event FIFO) and **0x0B** (4 bytes, KBDCODE0-3, keys currently down).
4. `c00a89aa` (EVTCODE byte): the low 7 bits are the scan code and **bit7 = release**.
   `logical = (*ctx->map)[code]`, where `ctx+0x20` points to {0xc004af1c, max 0x70} (set in `c00a869c`).
   A value of 0xFF is ignored. Each event goes to **`c00c24c4(logical, bit7)`**, then EVTCODE is read again until the FIFO is empty.
   The empty marker is 0x7F (above max), which leads to `c00a8ae8`: write {0x08,3,3} to clear the IRQ.
   If the "keypad active" flag 0xc235e305 (`c00c7820`) is 0 (asleep or initialising), the key is stored in 0xc235e00a and is not posted.
5. `c00a8920` (KBDCODE0-3): when all 4 slots are valid, any key in the previous snapshot (ctx+0x1c..0x1f) that is
   no longer down gets a synthetic release, `c00c24c4(key,1)`. This recovers lost releases.
6. Re-arm: `c00679a0(0x24, 6/7/8)` sets or rearms the GPIO interrupt edge.

**Scan code to logical key** (flash 0xc004af1c, scan = row<<4 | col, H):

| scan | 0 | 1 | 2 | 3 | 4 |
|---|---|---|---|---|---|
| 0x0_ | 14 (*) | 11 (7) | 0e (4) | 0b (1) | 04 (MONI) |
| 0x1_ | 0a (0) | 12 (8) | 0f (5) | 0c (2) | 09 (ENT) |
| 0x2_ | 15 (#) | 13 (9) | 10 (6) | 0d (3) | - |
| 0x3_ | 03 (F) | 02 (A/B) | 01 (MENU) | 00 (MODE) | - |
| 0x4_ | 08 (Right) | 07 (Left) | 06 (Down) | 05 (Up) | - |

The digit columns form an exact phone-keypad pattern (*,0,# / 7,8,9 / 4,5,6 / 1,2,3). That confirms digit = 0x0A + n.

### 1.3 Other inputs
* **PTT**: logical GPIO pin 6 = **GP0[7]** (active low). GPIO-IRQ entry {6, ev 0xc04502, task 0x0c}.
  Task 0x0c (`c01610e2`) runs the debounce descriptor list at RAM 0xc22149a8/ac (from flash 0xc01644ec, 16-byte entries
  `{u8 pin, u8 useTimer, u8 deb0, u8 deb1, fn cb, u32 event, u32 dstTask}`). Its callback **`c0161250`** posts
  `{src 0x0c, dst 0x210, ev 0x00c01202, len 4, key 0x19, state}` through `c0098586` (state 1 = pressed). (H)
* Other entries in the same descriptor list (H for wiring, L for meaning):
  * pin 2 = GP0[1], callback `c0151814`: **power/lamp key**. It posts **ev 0xc01102** `{0xff, state}` to task 1 and to the UI.
    Task 1 (`c0061e1a`) calls **`c00620a0` = power-down** when state==0. Never inject this event.
  * pin 0x10 = GP1[15] -> ev 0xc02a02 to task 1 (power related, L).
  * pin 0x13 = GP2[4], callback `c0151891` (?).
  * pin 0x23 = GP6[6] -> ev 0xc02402 to the UI (`c004e940`; jack/accessory detect, L).
  * pin 0x39 = GP8[10] -> ev 0xc02502 to task 0x17.
* **Encoder (ENC dial)** (H): the IRQ is on pin 0x26 = **GP6[11]** (ev 0xc02b02 to task 0x16) and the second phase is read from pin 0x25 = **GP6[10]**.
  `c00319c0` adds or subtracts 1 on a counter at 0xc235e304 (centred at 0x80). Timer 0x1b (6 units) runs `c0031a4a`,
  which posts the accumulated count through **`c003195c(cnt)`** as ev **0x01602202** with payload `{dir (1 = up), count}`. This message goes straight to the UI and does not pass through the key state machine.
* **Mic PF1..3** (H): ADC ladder polled by timer 0x18 (`c00e9e3e`, `c004dd38(2)`), then `c00e9ede`, then **`c00c2504(key 0x16..0x18, state)`**
  (state 1 = press, 0 = release), which posts ev 0x01602102.
* Key 0x1b: ev 0xd21b02 is posted by `c0063832`/`c00638ec`/`c0063946` (struct 0xc2214b1c) with payload 0x5f or 0.
  The UI treats it like PTT. The source is probably an external/accessory (BT headset?) PTT. (L)

## 2. Raw key to UI event

### 2.1 Flow-control state machine `c0098586(msg)` / `c00985a0` (H)
* Input `msg` can live on the caller's stack. The function reads `+4` event, `+0xc` key, `+0xd` state.
* Key class table 0xc00987fc[29] gives: 0x00-0x15 = class 1 (matrix), 0x16-0x18 = class 2 (mic PF), 0x19 = class 0 (PTT),
  0x1a-0x1c = class 3. **Class 3 or key >= 0x1d goes to `c0098654`, which calls `c001adac`. `c001adac` is the fatal error handler (`c0049848`) and ends in an infinite loop.**
* Per-key state is 8 bytes at **0xc235a154 + key*8**: `[0]` sm state (0 idle, 1 waiting for ack), `[2]` dst 0x210, `[4]` state in flight, `[5]` last state seen.
  * New event in idle state (`c0098606`): if the state equals the last one it is dropped (dedupe). Otherwise the state is recorded and
    `c0098694(key, class)` builds a fresh message from the per-class template table 0xc0098884
    (class0 {0x0c, ev 0xc01202}, class1 {0x16, ev 0x1602002}, class2 {0x16, ev 0x1602102}, len 4).
    It sets `+2 = 0x210`, `+0xc = key`, `+0xd = state`, allocates from the *current task's* pool and sends to mailbox 0x10.
  * New event while waiting for an ack (`c0098643`): only the latest state is latched.
  * Ack ev 0x01000501 (`c0098666`): if a newer state is latched, it is sent; otherwise the key goes back to idle.
* The UI acks every key message with **`c009874a`** (ev 0x1000501, swapped src/dst). The ack goes to mailbox 0x16 if src==0x16,
  otherwise to 0x0c (src 0x0b is redirected to 0x0c and src 0x11 to 0x0d). So matrix and mic keys are acked to task 0x16, and PTT to task 0x0c.

### 2.2 Message layout (H)
```c
struct key_msg {        /* user part; 16 bytes is enough */
  uint16_t src;         /* +0  0x16 keypad task | 0x0c gpio task | 0x210 UI (CAT TX/RX) */
  uint16_t dst;         /* +2  0x210 (UI task, mailbox 0x10) */
  uint32_t event;       /* +4  0x01602002 matrix | 0x01602102 mic PF | 0x00c01202 PTT | 0x01602202 encoder */
  uint16_t rsv;         /* +8  0 */
  uint16_t len;         /* +a  4 */
  uint8_t  key;         /* +c  logical key (encoder: dir 1=up/CW, 0=down/CCW) */
  uint8_t  state;       /* +d  1 = pressed, 0 = released (encoder: step count) */
  uint8_t  pad[2];
};
```

### 2.3 UI side (UI task, mailbox 0x10; state struct 0xc235ddc8, key struct 0xc235def0) (H)
* Top-level UI event table **0xc014f7b0** (the same pairs appear in the per-mode tables at 0xc01452a8, 0xc01467e0, 0xc015eea8, 0xc0164340, ...):
  `0x1602002 -> c004e122`, `0x1602102 -> c004e122`, `0xc01102 -> c004e1ac`, `0xc01202 -> c004e1c4`, `0xd21b02 -> c004e1c4`,
  `0x1602202 -> c004e214`, `0xc02c02 -> c004e22c`, `0xc02402 -> c004e23c`, `0x540202 -> c004ea88`, ...
* **`c004e122`** (matrix and mic keys): stores `0xc235d260[key] = state` (0x27-byte "down" array), then branches:
  * **Press** (state 1 and no active key): `c004e004`. If another key is already down (`c004e0de`) the press is **ignored**
    (no multi-key chords). Otherwise it records the active key (0xc235def0[0] = key, [1] = 1), calls **`c004e780(key, 0)`** = press,
    and starts **timer 0x91** (long-press) with the delay `0xc235d13c[key]`.
  * **Long press**: timer 0x91 expires, then `c004e246` calls `c004e780(key, 2)`, sets [1] = 2, and starts **timer 0x92** (auto-repeat) with
    `0xc235d168[key]`. On each 0x92 expiry `c004e780(key, 2)` runs again (repeat).
  * **Release** (all keys up): `c004e03c`. It wakes the backlight (`c00396ac`, then `c003982e`). If [1]==1 (short press) it calls `c004e780(key, 1)` = release
    and stops timer 0x91. If it was long, it stops timer 0x92, and a release phase is sent only in UI mode 3 or 4. It then clears the active key.
  * UI mode 3 ("remote/PC-control-like" mode, `c002589a`) can divert keys to `c0025900`, which posts cmd 0x26 with {key,phase}.
* **`c004e1c4`** (PTT): `c004e780(0x19 or 0x1b, 0/1)` directly, with no long-press logic.
* **`c004e214`** (encoder): `c004e8c2(dir==1 ? 0 : 0x4f, count)`. This calls the per-screen encoder callback at `0xc235ddc8+8`.
* **`c004e780(key, phase)`**: phase **0 = press, 1 = release, 2 = long/repeat**. It calls the per-screen handler
  **`*(0xc2355138 + phase*0xac + key*4)`** (43 slots per phase). These RAM tables are loaded per screen by `c004e6c8(desc)`.
  The descriptor is `{encoderCb, cb2, pressTbl, releaseTbl, longTbl, longDelay[43], repeatDelay[43]}`, and the copy targets are
  listed at 0xc004eba4. Keys 0x19/0x1a/0x1b get special PTT handling (`c004ea1c`, etc.).
* Example: the main VFO/MR screen keymap descriptor is at **0xc0151b5c** (chosen by `c00519b8` from 0xc00519dc[*(0xc235df98)]).
  * Press handlers exist for keys 00-1b.
  * Release handlers: 04, 0a, 0d, 13, 15, 16-1b.
  * Long handlers: 03, 05-0d, 13-18.
  * Long delays: 03, 05, 06, 09-0d, 13-18 = 0x0a; 07, 08 = 0x05. Repeat: 05, 06 = 0x07.
  * Units are probably 100 ms, since the manual's "[F] (1s)" matches 0x0a (M).
* Handlers post a **UI command** with `c0030a40(cmd, 1, {key,phase})` (for example MODE 0x44, MENU 0x3d, A/B 0x48, F 0x30, F-long 0x38, MONI 0x45).
  PTT uses `c0030a68`. Commands go through **`c0030b58`**, which runs the filter chain at 0xc0030bb0[cmd].
  Each filter can veto the command or set a beep/result in `res+4..7`.

### 2.4 F key and key lock (H for the code, M for the flag polarity)
* F press: cmd 0x30, filter `c0032116`. F-function mode is entered with `c0068a20`, tested with `c0068aa0()`, and cancelled with `c0068a68`.
  The next key is then interpreted as F+key by the screen handlers. So **F+X = tap F, then tap X**.
* F long press (1 s): cmd 0x38, filter **`c003228c` toggles key lock**. The lock flag is **0xc235e32e** (`c001aa92` reads it,
  `c001aa74(v)` sets and persists it). **0 = locked, 0x5f = unlocked.**
* The lock check is filter **`c0032d44`**. When locked and the key is lockable (`c003344c`), the command is refused with an error beep (result 0x31).
  **Not lockable: key 0x04 (MONI) and keys 0x16-0x1b (mic PF, PTT).** This matches the manual.
* Mic PF handlers check setting 0x1086 (`c000f9ea`, probably menu 962 "Mic keys lock", M).
* Beeps and backlight: injected keys behave exactly like real ones (key beep through the result codes, backlight wake on release,
  popups closed by the first key).

## 3. Logical key codes

| code | key | evidence |
|---|---|---|
| 00 | MODE | matrix; press -> cmd 0x44 (M, + TH-D75 ABI table) |
| 01 | MENU | cmd 0x3d (M) |
| 02 | A/B | cmd 0x48 (M) |
| 03 | F | press cmd 0x30 (F mode), long 1 s cmd 0x38 = key lock toggle (H) |
| 04 | MONI (side key, wired into the LM8325 matrix) | press+release handlers (hold-to-monitor), lock-exempt (H) |
| 05 / 06 | Multi-scroll Up / Down | long + auto-repeat (H for repeat; M for which is up) |
| 07 / 08 | Left / Right (hold = band select) | long 0.5 s (M) |
| 09 | ENT | long (M) |
| 0a | 0 / MARK | long 1 s = Mark waypoint (H) |
| 0b..13 | 1/VFO, 2/MR, 3/CALL, 4/MSG, 5/LIST, 6/BCN, 7/REV, 8/TONE, 9/PF1 | keypad geometry (H) |
| 14 | * / MHz | long = MHz scan (H) |
| 15 | # / PF2 | (H) |
| 16 / 17 / 18 | mic PF1 / PF2 / PF3 | ADC ladder, ev 0x1602102 (H) |
| 19 | PTT (body PTT GP0[7]; also CAT TX/RX) | ev 0xc01202 (H) |
| 1a | PTT variant (handled with 0x19 in the UI; source unknown; class 3 = fatal through c0098586) | (L) |
| 1b | secondary PTT (ev 0xd21b02, accessory/BT?) | (L) |
| 1c..2a | unused handler slots | |
| - | Encoder CW/CCW | ev 0x1602202 {1=up/CW, n} / {0=down/CCW, n}, not a key code (H; CW = up inferred from CAT UP) |
| - | Power/lamp | GPIO GP0[1], ev 0xc01102, power-off path, not a key code (H wiring, L semantics) |
| - | VOL | analogue, not in the key path |

This matches the TH-D75 "Azimuth" key ID table in `ref/thd75-fw/firmware/RADIO_AUTOMATION.md` for 0x00-0x18.

## 4. Injection from a CAT handler (another task)

### 4.1 Recommended calls
* **Matrix keys 0x00-0x15**: **`c00c24c4(key, isRelease)`**, where `isRelease` 0 = press and 1 = release (note the inverted sense).
  It builds the message on its stack and calls `c0098586`. You get the stock flow control (ack, latest-state latch, dedupe).
  Side effect: it writes 0xc235e00a (last key held). This is harmless.
* **Mic PF 0x16-0x18**: **`c00c2504(key, state)`**, with state 1 = press and 0 = release.
* **Generic option**: build `struct key_msg` on the stack (src 0x16, dst 0x210, ev 0x01602002, len 4) and call **`c0098586(&msg)`**.
  This is exactly what the stock CAT `TX`/`RX` code does for PTT (`c009c084`/`c009c0e6`).
* **Encoder**: **`c0031942(dir, n)`**, where dir 1 = up/CW, 0 = down/CCW, and n is 1..127 steps.
  The stock CAT `UP`/`DW` commands call it (`c0013ef4`/`c0013f5a`, guarded by `c0031610()==0`).
* **Long press**: send press, wait at least the screen's long delay (about 1.0 s for most keys, 0.5 s for Left/Right), then send release.
  Up/Down auto-repeat while held. The cleanest way is to let the host send press and release as separate CAT commands.
  Don't sleep inside the CAT handler.
* **F + key**: tap F (press+release), then tap the key.

### 4.2 Safety and threading
* **Hard rule: validate `key <= 0x18`.** Keys 0x1a-0x1c (class 3) and any key >= 0x1d reach `c001adac`, the fatal handler, and hang the radio.
  Never post ev 0xc01102 (it powers the radio off).
* **Posting is thread-safe**: RTOS memory-pool and mailbox calls with TMO_FEVR. They block only if the sender's pool is exhausted.
  The pool is chosen by the *calling* task id (`c001d6a2`). Stock code uses this path from tasks 0x16, 0x0c and the UI.
  Calling it from the CAT task needs that task to own a pool (every task seems to have one; verify, M).
* **`c0098586` itself is not locked**: it updates 0xc235a154[key]. The ack for a matrix key is processed by task 0x16
  in the same function, so a race is possible only on the same key at the same instant, and the worst case is one lost or duplicated edge.
  * Lock-free alternative: allocate (`c001c612(c001d5fc(c001d6a2()), 0x10, &p)`), fill in `key_msg`, and send it directly
    (`c001c4e4(0x10, p)`), bypassing the state machine. The UI's ack then finds the key idle in task 0x16 and is a no-op (`c0098662`).
* **Do not call `c004e780` / the screen handlers / `c0030a40` directly from the CAT task.** They own UI state and the
  non-reentrant global message builder (0xc235e1b4), and must run in the UI task.
* **UI-side behaviour to expect**:
  * A press is ignored while any other key is down (physical or injected).
  * Every press must be followed by a release, otherwise the UI keeps the key active and blocks all other keys.
  * With key lock on, every key except MONI and PTT is refused with a beep. F-long still toggles the lock (or call `c001aa74(0x5f)` to unlock).
  * The first key may only close a popup.
* **PTT (key 0x19, ev 0xc01202)**: injecting `{src 0x0c or 0x210, ev 0x00c01202, key 0x19, state 1}` **keys the transmitter**
  exactly like the body PTT. It stays keyed until a matching release (state 0) is processed, or until the TX time-out timer fires.
  * The stock CAT `TX`/`RX` already do this (`c009c084`: requires `0xc235e335`==1 and no CAT-TX in progress `0xc235e336`; sets it
    via `c00989a8(1)`).
  * Recommendation: exclude 0x19/0x1b from the generic key command, and leave PTT to the stock TX/RX commands or an explicit opt-in.
  * If PTT is ever exposed, send the release whatever happens (host watchdog). An injected release can also cancel a physical PTT that is held at the time.

## 5. Key addresses

| what | addr |
|---|---|
| keypad task handler | c00c787e (task 0x16) |
| LM8325 IRQ read / dispatch | c00a86e0 / c00ad1c4 -> c00ad1f2 |
| EVTCODE -> key | c00a89aa; map 0xc004af1c (ptr struct 0xc00a885c, ctx 0xc235d288) |
| lost-release recovery | c00a8920 |
| post key (keypad) | **c00c24c4(key, isRelease)** |
| post mic PF | c00c2504(key, state) |
| post encoder | **c0031942(dir, n)** / c003195c(0x80±n) |
| key flow-control SM | **c0098586(msg)** / c00985a0, state 0xc235a154, class 0xc00987fc, templates 0xc0098884 |
| UI ack | c009874a (ev 0x1000501) |
| PTT GPIO callback | c0161250 (task 0x0c, GP0[7]) |
| GPIO IRQ -> event table | 0xc01632f0 {pin, ev, task} |
| debounce descriptors | flash 0xc01644ec, RAM 0xc22149a8 |
| UI key / PTT / encoder handlers | c004e122 / c004e1c4 / c004e214 |
| press / release / long | c004e004 / c004e03c / c004e246 (timers 0x91 / 0x92) |
| key phase dispatcher | c004e780(key, phase) -> 0xc2355138[phase][key] |
| screen keymap load | c004e6c8(desc); main screen desc 0xc0151b5c |
| UI command + filters | c0030a40 / c0030b58, chains 0xc0030bb0 |
| key lock flag / toggle / check | 0xc235e32e (c001aa92/c001aa74) / c003228c / c0032d44 + c003344c |
| F mode | c0068aa0 / c0068a20 / c0068a68 |
| fatal error | c001adac -> c0049848 (hangs) |
