# D-STAR hotspot mode (MMDVM modem, RF on): ARM V1.11 side

> **Correction after hardware tests (2026-12-14):** in the radio task's per-band arrays band A is index **1**, not 0:
> `PTT_BAND()` (`c00aaa7e`) returns 1 with band A as the PTT band, and `PTT_STATE(b)` / `DV_SUB(b)` / `DSTAR_ST(b)` take
> `PTT_BAND() & 1` (as `walk.c` does). The checks below that use index 0 refused every key-up; `dmr/arm/mmdvm.c` uses
> `HB_A = 1`. `BAND_CLASS(b)` is indexed by display band (0 = A) and is right as written.

Static analysis only (`re/v111/00_FIRMWARE_00200000.bin` @ 0xC0000000, `research/scratch_arm/all2_annot.c`, `callers2.txt`,
objdump, table dumps). Nothing was built, flashed or run. Builds on `tx_rekey.md` (shipped PTT injection), `dv_data_arm.md`,
`rf_off_tx.md`, `dstar_eot.md`, `dstar_rx_play.md`, `dmr/arm/{mmdvm,trim,walk,callerid}.c`, `dmr/dsp/hook.c` (hs_tick).
Confidence: **H** = read in code/data, **M** = strong inference, **L** = guess / bench needed.

## 0. Summary

| Q | Answer | Conf |
|---|---|---|
| Q1 key-up | **Inject a PTT key event (key 0x19) into the stock key flow `c0098586`**, exactly as `walk.c inject_ptt()` (proven on air). Do it from the **DSP-control task 0xF** in `mmdvm_dsp_req()`, which the DSP calls within ~4 ms of a new HS call seq (`hs_tick` → `hs_req`). Release = inject state 0 from the same place when the DSP reports the end (0x61 `d[2]`). All stock guards, TOT, header build and DV release/EOT then run unchanged | H (mechanism), M (context choice) |
| Q2 header | `c00f0a84` (radio task 0xE, only caller `c00f0920` = DV `0xE00501`) builds struct → cfg `0x80000638` (`c00ecd30`) → **header `c00ecfe8` → `0x80000644`** → msg → GPS block, **before** the key-up post. Wrap the two BLs at **`c00f0aa6`** (cfg) and **`c00f0aaa`** (header): for a host key-up disable TX message / GPS / DSQ code in the struct, then overwrite the 41 bytes with the host header. ARM never computes the CRC (bytes 39..40 are uninitialised stack) | H |
| Q3 safety | Stock TOT (timer 0x39) applies to every DV TX, PTT or not. User PTT during a host TX is de-duplicated on press and **ends** the TX on release. Beacons / other PTT sources are refused while the UI is in TX. Layered watchdog: DSP end → ARM silence counter on 0x61 polls → state check → TOT | H/M |
| Q4 RX | **No new patch**: `dmr_dsp_handler` (handler 92) already sees every DSP message in task 0xF. Act on class 4 (band A): A0 {v} start (v = 1 late entry), A4 {0} header valid at `0x80000C10`, A1 end → EOT, A2 / AC → LOST. Optional per-event `--ptr` slots are listed in §4 | H |
| Q5 mmdvm.c | Split `mmdvm_term` into a mode (1 terminal / 2 hotspot). `rf_inhibit` only for terminal. `term_header` must not write `0x80000C10` in hotspot mode. Add an `hs_tx` latch in `term_tx_prep` (published as HS[63]) so the DSP overwrites the ring only on host key-ups; clear it in `tx_off`. `HS[62]` = 2 for hotspot (hook.c already expects it) | H/M |

## 1. Q1: programmatic DV key-up and release on band A

### 1.1 Options weighed

| Mechanism | Status | Verdict |
|---|---|---|
| **PTT key injection** `c0098586({src 0x0C, dst 0x210, ev 0x00C01202, len 4, key 0x19, state})` | Shipped in `walk.c` (DROP/KEY from task 0xF). On air, 13 Dec 2026 | **Use.** UI, radio and DSP-control tasks run their normal press/release. UI guards (menu busy, band edge `c002884a`, lock), radio DV checks, TOT, D-STAR end gating and EOT all stay stock (H) |
| Data-Mode auto-TX (`c00198c6` → `c002859a`, source 6, type 1) | Stock, but only reachable in UI-task context. It makes a **data** TX (struct+0x22 = 0 → cfg byte 5 fast data, 2/0x20↔2/0xA1 block flow, 3-s watchdog 0x45, end via 0xED0C02) | Reject: wrong TX type for AMBE voice (H) |
| DSP-task post `0xF20521` / `0xF20721` (tx_rekey Option A) | Radio/UI never learn about the TX. Key-down reply in DV substate 3 **rebooted** the radio | Reject (H, on air) |
| Radio-level `0xE00501`/`0xE00601` around the UI | **Hung the UI** on re-press (tx_rekey) | Reject (H, on air) |

### 1.2 What the injection does (H unless marked)
* `c0098586` → `c00985a0`: per-key record **`0xC235A154 + key*8`** (PTT: `+5` = last state = **`0xC235A221`**). If the new state
  equals `+5` the event is **dropped** (`c0098606`: `*rec = 0; return`). Otherwise `+5` = state, then `c0098694` allocates from the
  **calling task's pool** (`c001d6a2` → `c004d178` = current-task query, M) and posts to the UI. walk.c already relies on this from task 0xF.
* UI → `0x21020702` → `c00284b4` guards → PTT record `0xC235B984` (source 1) → `0x00E00501` → radio `c00cb3f8` → DV `c00f0920`:
  `c00f0a84` (struct, cfg, header, msg, GPS block) → voice branch (`c00eca86() != 0`) → **`c00ed874` → `c00ede54` posts `0xF20521`**.
  Voice has no TX-wait or busy lockout. That check sits in the data branch only (H, `c00f0920` decompile).
* Release: UI `0x21020802` → `0xE00601` → DV substate 3 `c00f0746` → `c00eecc8` sends **2/0x22 finish** → DSP generator EOT at the
  next voice frame once CE = 1 and CF = D0 = 0 (`dstar_eot.md`). With message/GPS off (§2.3) CF and D0 are never set, so the TX ends
  ≤ 20 ms after the last frame plus ~20 ms TX-off (tx_rekey "faster walk": 23 ms measured) (H/M).
* Timing: inject → TX live ≈ 60–100 ms (UI + radio + `c00c55de`…`c00c5738`, tx_rekey Q4, M). Then preamble + sync + 660-bit header
  ≈ 268 ms before the first AMBE frame (`dstar_eot.md`). Expect ~17 host frames queued by then; FIFO_N = 256 is ample (M).

### 1.3 Context and preconditions (recommendation)
Inject from **task 0xF**, in `mmdvm_dsp_req()` (class 0 cmd 0x61). Do not inject from the Com task:
* it is the proven context (walk.c);
* the state it must check (`SM1 0xC235CB12`, `PTT_STATE(b) 0xC235D6B4+b*8+4`, `DV_SUB(b) 0xC235D714+b*8`) belongs to tasks 0xF/0xE;
* the Com task's pool already carries all port output.

The DSP sends 0x61 at once on a new HS seq (`hs_tick`: `m[4] != hs_seq_seen` → `hs_req`), and every ≥ 20 ms while ≤ 3 frames are
queued (H, hook.c). So the Com task only arms a request (`hs_state = REQ`), and the next 0x61 keys up 4–8 ms later. `trim_poll`
(UI task, once per redraw pass, period unknown) is a fallback watchdog only (§3.3).

Key up only when **all** of these hold, otherwise refuse the host call (hs_state = ABORT, ring inactive, frames dropped):

| Check | Expression | Conf |
|---|---|---|
| hotspot mode, band A is the PTT band | `mmdvm_mode == 2 && (PTT_BAND() & 1) == 0` (`c00aaa7e`) | H |
| band A in **DV**, not DR | `BAND_CLASS(0) == 3` (`0xC235D3C8+2`; 2 = DR keys the repeater route and offset) | H |
| radio idle | `PTT_STATE(0) == 0 && DV_SUB(0) < 3 && (SM1 == 5 \|\| SM1 == 6)` | H |
| user not on PTT | `GP0[7]` (`0x01E26020` bit 7) == 1 (released) | H (walk.c) |
| key-flow record in sync | `*(u8*)0xC235A221 == 0`, otherwise inject 0 first (see TOT below) | H |

Confirm the key-up within ~10 polls (~200 ms): `PTT_STATE(0) == 2 && DV_SUB(0) == 3`. If it does not come, the UI refused (menu open,
lock, band edge, TX inhibit). Then inject 0 (resync the record) and abort the call (M).

## 2. Q2: the TX header and slow-data flags

### 2.1 Stock build: `c00f0a84(rec)` in radio task 0xE (H)
```
c00f0a9e bl c00ed33e   struct(0xC2358220+b*0x44) <- PTT record+0xC: UR +4, RPT1 +0xC, RPT2 +0x14, +0x1c..+0x22 flags
c00f0aa2 bl c00ec8ce   TX message (setting 0x1A60/0x1A61..): +0x23 = 0 on / 0x5F off, text +0x24
c00f0aa6 bl c00ecd30   f7fc f943   cfg 12 B -> 0x80000638 (read-modify-write via c006135c / c0061354)
c00f0aaa bl c00ecfe8   f7fc fa9d   header -> c0061364 -> c00a78ec: memcpy 41 B to 0x80000644
c00f0aae bl c00ed26c   message 20 B -> 0x8000066D (only if +0x23 == 0)
c00f0ab2 bl c00ed2bc   first GPS/D-PRS block -> 0x80000681/0x80000751 (only if voice && +0x21 == 0)
```
`c00f0a84` has one caller, `c00f0930` in `c00f0920`. It runs before `c00ed874` posts `0xF20521`, and therefore before handler 17
and before DSP 0/0x12 = 1 in `c00c5610` (H for the order).

### 2.2 `c00ecfe8` header layout (H)
| Bytes | Source |
|---|---|
| 0 flag1 | `0x80` data = 0; **`0x40` repeater = 1 iff RPT1 (struct+0xC) is neither 8 spaces (`0xC016501C`) nor `"DIRECT  "` (`0xC0165028`)**; `0x20` = struct+0x1F==0 (BK); `0x10` = 0; `0x08` = struct+0x1E==0 (EMR); bits 0–2 = 6 if struct+0x20==0 (D-STAR code 110 = auto-reply, L), else 0 |
| 1, 2 | 0 |
| 3..10 RPT2 / 11..18 RPT1 / 19..26 UR | struct+0x14 / +0xC / +4, NUL → space (`c00c7ac6`) |
| 27..34 MY, 35..38 sfx | settings: slot index `0x2B0` → {0x2B1, 0x2BD, 0x2C9, 0x2D5, 0x2E1, 0x2ED} + 8 for the suffix (12 B per slot) |
| **39, 40 CRC** | **Not written.** `local_3c` covers 39 bytes and `c00a78ec` copies 0x29 = 41 from the stack, so these 2 bytes are stack garbage. That matches the stale CRC seen at `0x80000644`. **The DSP must compute the on-air CRC** (M: stock D-STAR TX is decoded fine by other radios; the DSP routine is not located) |

### 2.3 Substituting the host header (recommendation, H for the mechanics)
* **`--bl c00f0aa6=hs_txcfg:c00ecd30`**. For a host key-up (`hs_keying` set by task 0xF just before the injection), before the
  stock cfg build set:
  * struct **+0x23 = 0x5F** (no TX message);
  * **+0x21 = 0x5F** (no GPS-in-frame);
  * **+0x1C = 0** (no DSQ code).

  `c00ecd30` then writes cfg **+3 = 0** (message), **+4 = 0** (GPS slow data), **+5 = 0** (fast data), **+6 = 0** (code squelch).
  (+2 is always 1; +0/+1/+7 are preserved; +8 is the u16 code.) `c00ed26c` and `c00ed2bc` then skip themselves. No GPS block is
  loaded, so the 2/0x20↔2/0xA1 slow-data loop and its watchdogs never start (H). The struct is rebuilt on every key-up, so nothing
  leaks into later user TX (H).
  * Do **not** just zero `0x80000638`+3/+4 after the fact. `c00ed2bc` would already have loaded a GPS block and armed the ARM side
    of that loop (M risk of a stall or a 0x45 watchdog release).
* **`--bl c00f0aaa=hs_txhdr:c00ecfe8`**: call stock, then copy the host's 41 bytes to `0x80000644`, with `hdr_crc()` recomputed
  (mmdvm.c already has it). The result is correct whether or not the DSP recomputes the CRC.
* **Flags: transmit the host header verbatim.** MMDVM_HS `DStarTX::writeHeader` queues the host's 41 bytes unchanged. MMDVMHost
  `writeNetwork` passes the network header through, and only with `m_remoteGateway` does it set repeater = 1 and RPT1 = RPT2 = its
  callsign (`ref/MMDVMHost/DStarControl.cpp:697-760`). No bit needs forcing for simplex. Do not let the stock 0x40 rule apply: the
  overwrite replaces the whole buffer (H).
* The radio-side struct (UR/RPT at +4/+0xC/+0x14) keeps the user's settings. Only the TX display/logs could show them (L, cosmetic).

## 3. Q3: interference and safety while host-keyed

| Case | What happens | Conf |
|---|---|---|
| **User presses PTT** during a host TX | Key-flow record already 1, so the press is **dropped** (`c0098606`). The mic is not on air (DSP overwrites the ring). Their **release** (state 0) passes and ends the TX through the stock path. Treat `PTT_STATE(0)` leaving 2 without our release as ABORT: stop the ring (`HS[5] = 0`) and ignore frames until the next header | H (dedupe), M (UX) |
| User already on PTT when a header arrives | Refuse (GP0[7] / `PTT_STATE != 0`). Injecting would be deduped, and our later release would cut the user's TX | H |
| Mic / slow data | AMBE overwritten by the DSP only while **HS[63] (hs_tx)** = 1. Stock TX message, GPS and DSQ code are disabled per key-up (§2.3). The host's 3 slow-data bytes are the DSP agent's job | H (ARM), M |
| **TOT** | `c00ede9c` (TX-OK path, every DV TX, no source check) → `c00ed784(0)` starts radio timer **0x39** (A) from setting **0x1003** (30 s…600 s). Expiry `c00f0208` → `c00c7c08` self-posts `0xE00601` = normal release; UI gets `0xE00602 {b,1}` + beep 0x11. The key-flow record stays 1, so **always inject 0 after any end** (the release is ignored by an idle radio, tx_rekey Q2) before the next press. Suggest TOT ≤ 3 min in hotspot mode (MMDVMHost's default timeout is 180 s) | H |
| APRS / D-PRS beacons, data TX, VOX | They all go through UI `c002859a` → `c00284b4`, and are refused while the UI/radio are in TX (M, tx_rekey Q5). Between calls they can key band A with the **user's** header: tell the user to turn off D-PRS auto TX (`0x1A0C`), DV auto-reply and VOX in hotspot mode. If a beacon owns the TX when a header arrives, the idle check fails and the call is refused | M |
| Band B | Not involved: TX is always DSP slot 1 on the PTT band, and the key-up is refused unless `PTT_BAND() == 0`. If the user moves the operating band to B, host calls are refused | H |
| DR vs DV | Require `BAND_CLASS(0) == 3` (DV). DR goes through `c00cb3f8`'s DR special case and transmits on the repeater route/offset | H |
| TX inhibit, out of band, lock | Enforced, because the key-up is a normal UI PTT (`c0028970` busy/menu, `c002884a` band-edge table, `c0028b48`). Failure shows up as "no key-up within 200 ms" → abort | H (path), M (which settings) |
| Split/offset on a DV channel | Not checked by stock for simplex intent. Optionally refuse when `c00c8a28()` (TX Hz) ≠ the RX frequency (RX getter not traced, L) | L |

### 3.3 If our code fails to release: layered watchdog
1. **Normal end.** Host EOT/LOST → `term_eot_pending` → `HS[7] = 1` once the FIFO is drained → the DSP sends 0x61 with `d[2] = 1`
   once the last frame is on air → `inject_ptt(0)` (task 0xF) (H for the existing protocol).
2. **Host silence** (USB unplugged, host crash). While keyed, the DSP keeps polling 0x61 every 20 ms with an empty ring (it plays
   nulls). Count polls with no new host frame: **50 (~1 s) → behave as EOT**. If no `d[2]` arrives within 25 more polls, hard
   `inject_ptt(0)` (M).
3. **Desync.** On every DSP message (the `walk_publish` branch of `dmr_dsp_handler`), if hs_state = ON_AIR and `PTT_STATE(0) != 2`,
   go to ABORT (TOT, user release, stock error `0xF21C02`) (H).
4. **No DSP polls at all** (DSP wedged): `trim_poll` (UI task) also compares `mmdvm_cnt[11]` (0x61 count). If it has not moved for
   N calls while keyed, call `inject_ptt(0)`; from the UI task the key flow posts to the UI from its own pool (M). The redraw
   cadence during TX is unknown (L). Possible stronger tick: the state-10 step BL at **`c00c39c0`** (`bl c0092f90`, APC loop, HW
   channel 6), which runs in task 0xF only while TX is live. Whether it repeats for the whole TX is unverified (L).
5. **Stock TOT** (timer 0x39), always on (H). Last resort, tx_rekey Q2 option B (M): `c00c7c08()` self-posts `0xE00601`
   (radio-level release, task-safe alloc, src 0xE).

## 4. Q4: RF RX signalling to the host

**Hook point: the existing `dmr_dsp_handler`** (`--ptr c011a058=dmr_dsp_handler:c00c2cc9`, wraps the class dispatcher `c00c2cc8`;
task 0xF; sees every DSP→ARM message) (H). `DSP_MSG_HDR` (`0xC235CB34`) layout, read from the stock handlers: **class = bits 0–3
(4 = band A), cmd = bits 8–15, len = bits 24–31**; payload at `0xC235CB38` (H: `c0093748`, `c00937ae`, `c00937fa`).

| DSP msg (class 4) | Stock handler (column 6 only = RX) | Meaning | Forward |
|---|---|---|---|
| **A0** len 1 {v} | `c0093731` → `c0093748` → `0xF60212` | frame sync. **v = 0**: sync before a header (normal start). **v = 1**: late entry from voice sync (no RF header) | start call; `rx_late = v` |
| **A4** len 1 {kind} | `c00937af` → `0xF60312 {1,kind}` | **kind 0**: header passed the DSP CRC, 41 B at **`0x80000C10`** (written before the post). kind 4: header rebuilt from slow data (same slot). 1/2 data, 3 message | kind 0 → `DSTAR_HEADER` (41 B as read, CRC valid) |
| **A1** len 0 | `c00937fb` → `0xF60412` | end pattern | `DSTAR_EOT` |
| **A2** len 0 | `c0093829` → `0xF60512` | loss | `DSTAR_LOST` |
| AC len 0 | `c0093781` | sync search failed / no frame sync after header | `DSTAR_LOST` if a call is open |
| AF | `c0093a21` | header CRC status (fail → AF {2}) | optional: count |

* **Late entry can be told apart (H):** A0 {1} with no A4 {0}. Send no header; forward frames only. MMDVMHost recovers the header
  from slow data in its LISTENING state (`DStarControl::writeModem`). Ignore A4 kind 4 (M).
* Gate forwarding on `mmdvm_mode == 2 && !hs_tx && RXTX == 1` and on "call open" (A0 seen), so that noise A2/AC and our own TX are
  not reported (M). In hotspot mode the DSP must not run the terminal-playback fake A0/A4/A1 (`term_dec`) (H, hook.c).
* `tx_out()` / `PORT_OUT` from task 0xF already works (terminal mic→host, shipped) (H).
* Ordering risk (M): stock A-events are queued through the DSP's Swi runner. Our frame messages (DSP agent) use a direct `mb_send`.
  Make the DSP start RX frames only after it has posted A0/A4, and stop before A1/A2 (A1 is detected ≥ 1 frame after the last
  voice frame, so that ordering holds naturally). Or carry first/last flags in the frame message as 0x62 does.
* Per-event alternative (table slots are **per class**, so only band A is affected), `--ptr` like handler 92:
  A0 **`c011d558`** (old `c0093731`), A1 **`c011d5ac`** (`c00937fb`), A2 **`c011d600`** (`c0093829`), A4 **`c011d6a8`**
  (`c00937af`), AC **`c011d948`** (`c0093781`). Class 5 (band B) rows are at `0xC011E500`+. Not needed if
  `dmr_dsp_handler` is used (H).

## 5. Q5: changes to the mmdvm.c terminal-mode code

| Item | Today | Hotspot |
|---|---|---|
| Mode flag | `mmdvm_term` (0/1) from menu 997 bit 6 (`0x10EC`) | `mmdvm_mode` 0/1/2. Menu 997 needs a 4th option; e.g. bits 7+6 both set = hotspot, with `dmr_simplex()` changed to test `== SEL_SIMPLEX` (trim.c) (M) |
| `rf_inhibit` in `term_tx_prep` | `mmdvm_term && TXP[5] == 2` | **`mmdvm_mode == 1 && TXP[5] == 2`**. Otherwise hotspot TX stays RF-off (H) |
| host-TX latch | none | `hs_tx = hs_this_tx && TXP[5] == 2` in `term_tx_prep` (handler 17, task 0xF); `HS[63] = hs_tx` for the DSP; cleared in `tx_off` (`c00c582c`) **and** on the next handler 17, because the RX re-tune `c00c51bc` can end a TX without `tx_off` (M) |
| `term_tx_step`, `term_pa_on`, `tx_freq` interlocks | pass through when `rf_inhibit == 0` | unchanged (H). `tx_freq` adds no trim (plain D-STAR is not a digital_keyup target) |
| `term_header` | writes `0x80000C10` (fake RF header for playback) | **skip in hotspot mode**: that slot belongs to real RF RX. Otherwise start the ring the same way, keep the header in `hs_hdr[41]`, set hs_state = REQ (H) |
| `HS[62]` | 1 = terminal (DSP forwards mic, plays host audio) | **2 = hotspot** (hook.c `term_tx_tap` already treats 2 as "mic goes on air"). The DSP uses the ring for TX overwrite only while `HS[63]` is set |
| `mmdvm_tx_frame` (0x62 mic → host) | on in terminal | off in hotspot (`t_mode != 1` in the DSP already) |
| GET_STATUS | `tx` = loopback replay | `tx = (RXTX == 2) \|\| hs_state in {KEYING, ON_AIR, ENDING}`; space as now |
| Version string | "...D-Star terminal" | e.g. "OpenD74 TH-D74 MMDVM D-Star hotspot" (cosmetic) |
| Free HS bytes | `HS[0..7]` header, slots 8..61, `HS[62]` mode | **`HS[63]`** is the last free byte before TXCFG `0x80001F80` (H) |

## 6. Recommended implementation (sketches, mmdvm.c style)

```c
/* --- shared definitions (task 0xF / 0xE / Com) --- */
#define PTT_BAND      ((uint32_t (*)(void))0xC00AAA7Fu)
#define BAND_CLASS(b) (*(volatile uint8_t *)(0xC235D3C8u + (b) * 0x14u + 2u))   /* 3 = DV */
#define SM1           (*(volatile uint16_t *)0xC235CB12u)
#define PTT_STATE(b)  (*(volatile uint8_t  *)(0xC235D6B4u + (b) * 8u + 4u))
#define DV_SUB(b)     (*(volatile uint16_t *)(0xC235D714u + (b) * 8u))
#define KEYREC_PTT    (*(volatile uint8_t  *)0xC235A221u)     /* key flow: last state of key 0x19 */
#define GPIO01_IN     (*(volatile uint32_t *)0x01E26020u)    /* GP0[7] = PTT button, 0 = pressed */
#define DSTAR_ST(b)   ((volatile uint8_t *)(0xC2358220u + (b) * 0x44u))
#define TX_HDR_W      ((volatile uint8_t *)0x80000644u)
#define CFG_BUILD     ((void (*)(void))0xC00ECD31u)
#define HDR_BUILD     ((void (*)(void))0xC00ECFE9u)
#define KEY_FLOW      ((int (*)(void *))0xC0098587u)
enum { HS_IDLE, HS_REQ, HS_KEYING, HS_ON_AIR, HS_ENDING, HS_ABORT };
uint8_t mmdvm_mode;                              /* 0 off, 1 terminal (RF off), 2 hotspot */
static uint8_t hs_hdr[41], hs_state, hs_wait, hs_quiet;
static volatile uint8_t hs_keying, hs_this_tx;
uint8_t hs_tx;                                   /* latched per key-up in term_tx_prep */
static void inject_ptt(int st) { /* as walk.c */ }

/* Com task, DSTAR_HEADER in hotspot mode (instead of writing RX_HDR_A) */
static void hs_header(const uint8_t *h)
{
    unsigned i;
    for (i = 0; i < 41; i++) hs_hdr[i] = h[i];
    hdr_crc(hs_hdr);
    /* ring start as term_header(), minus the 0x80000C10 write */
    hs_quiet = 0;
    if (hs_state == HS_IDLE || hs_state == HS_ABORT) hs_state = HS_REQ;
}

/* task 0xF: from mmdvm_dsp_req() (every 0x61) before the refill */
static void hs_service(const volatile uint8_t *d)
{
    int idle = PTT_STATE(0) == 0 && DV_SUB(0) < 3;
    int tx   = PTT_STATE(0) == 2 && DV_SUB(0) == 3;
    switch (hs_state) {
    case HS_REQ:
        if (mmdvm_mode != 2 || (PTT_BAND() & 1u) || BAND_CLASS(0) != 3u || !idle ||
            !(SM1 == 5 || SM1 == 6) || !((GPIO01_IN >> 7) & 1u)) { hs_state = HS_ABORT; HS[5] = 0; break; }
        if (KEYREC_PTT) inject_ptt(0);           /* resync after TOT / user release */
        hs_keying = 1; hs_wait = 0; inject_ptt(1); hs_state = HS_KEYING;
        break;
    case HS_KEYING:                              /* ~20 ms per poll */
        if (tx) { hs_state = HS_ON_AIR; break; }
        if (++hs_wait > 10) { hs_keying = 0; inject_ptt(0); hs_state = HS_ABORT; HS[5] = 0; }
        break;
    case HS_ON_AIR:
        if (!tx) { hs_state = HS_ABORT; HS[5] = 0; break; }      /* TOT, user release, TX error */
        if (d[2]) { inject_ptt(0); hs_state = HS_IDLE; break; }  /* DSP: last frame on air */
        if (fifo_rd == fifo_wr && ++hs_quiet >= 50) { term_eot_pending = 1; hs_state = HS_ENDING; hs_wait = 0; }
        break;
    case HS_ENDING:
        if (d[2] || ++hs_wait > 25 || !tx) { inject_ptt(0); hs_state = HS_IDLE; }
        break;
    }
}
/* Com task: term_frame() also does hs_quiet = 0; EOT/LOST set term_eot_pending (and hs_state = HS_ENDING when ON_AIR) */

/* radio task 0xE: --bl c00f0aa6=hs_txcfg:c00ecd30 */
void hs_txcfg(void)
{
    volatile uint8_t *s = DSTAR_ST(PTT_BAND() & 1u);
    hs_this_tx = 0;
    if (hs_keying && (PTT_BAND() & 1u) == 0 && s[0x22] != 0) {   /* our voice key-up */
        hs_keying = 0; hs_this_tx = 1;
        s[0x23] = 0x5F; s[0x21] = 0x5F; s[0x1C] = 0;              /* no TX message, GPS, DSQ code */
    }
    CFG_BUILD();
}
/* radio task 0xE: --bl c00f0aaa=hs_txhdr:c00ecfe8 */
void hs_txhdr(void)
{
    unsigned i;
    HDR_BUILD();
    if (hs_this_tx) for (i = 0; i < 41; i++) TX_HDR_W[i] = hs_hdr[i];
}

/* task 0xF: term_tx_prep() head */
    rf_inhibit = (mmdvm_mode == 1 && TXP[5] == 2u) ? 1u : 0u;
    hs_tx = (mmdvm_mode == 2 && hs_this_tx && TXP[5] == 2u) ? 1u : 0u;
    HS[63] = hs_tx;                              /* DSP: overwrite the DV ring with host AMBE */
/* trim.c tx_off(): ... rf_inhibit = 0; hs_tx = 0; HS[63] = 0;  (mmdvm.c helper) */

/* task 0xF: dmr_dsp_handler(), before ORIG_HANDLER */
static uint8_t rx_call, rx_late;
void hs_rx_event(uint32_t h, const volatile uint8_t *d)
{
    uint8_t cmd = (uint8_t)(h >> 8), len = (uint8_t)(h >> 24), hd[41];
    unsigned i;
    if (mmdvm_mode != 2 || (h & 0xFu) != 4u || hs_tx || RXTX == 2u) return;
    if (cmd == 0xA0 && len == 1) { rx_call = 1; rx_late = d[0]; }
    else if (!rx_call) return;
    else if (cmd == 0xA4 && len == 1 && d[0] == 0 && !rx_late) {
        for (i = 0; i < 41; i++) hd[i] = ((const volatile uint8_t *)0x80000C10u)[i];
        tx_out(CMD_DSTAR_HDR, hd, 41);
    } else if (cmd == 0xA1 && len == 0) { tx_out(CMD_DSTAR_EOT, 0, 0); rx_call = 0; }
    else if ((cmd == 0xA2 || cmd == 0xAC) && len == 0) { tx_out(CMD_DSTAR_LOST, 0, 0); rx_call = 0; }
}
```
Makefile additions: `--bl c00f0aa6=hs_txcfg:c00ecd30 --bl c00f0aaa=hs_txhdr:c00ecfe8` (bytes `f7fc f943` / `f7fc fa9d`, checked).
Nothing else is new: handler 17, the step calls, PA-on, `tx_freq`/`tx_off` and handler 92 are already wrapped.

Race notes (M):
* `hs_keying` is set in task 0xF and consumed in 0xE. A user PTT within the same ~10 ms would take the host header. That needs a
  physical press, which the GP0[7] check just ruled out.
* `hs_hdr` is written by the Com task only in HS_IDLE/HS_ABORT/HS_REQ, before 0xE reads it.

## 7. Open items / how to verify on hardware
1. **Dummy load + monitor RX first.** In hotspot mode, poke a host header plus null frames (`tools/mmdvm_test.py`, not run here).
   Peek `hs_state`, `PTT_STATE(0)`, `DV_SUB(0)`, `SM1`, `0xC235A221`, `RXTX` and `0x80000638`..`+0x29` (bytes 3..6 must be 0;
   header = host's).
   * Expect the stock TX icon and a key-up ≤ 100 ms after the header.
   * A second radio must show the host's MY/UR and a valid header.
   * CRC: confirm the DSP recomputes it by deliberately writing a wrong CRC once (M → H).
2. **End latency.** EOT → TX off should be ≤ ~60 ms after the last frame (no TX message/GPS superframe wait). Check with
   TX message and GPS-in-frame **on** in the settings: they must not appear in the host TX.
3. **TOT.** Set 30 s and stream 60 s. TX must stop at 30 s and the state go to ABORT with no re-key. The next header must key
   again, which checks the `0xC235A221` resync.
4. **User PTT** press/release during a host TX: the press is ignored and the release ends the TX cleanly. PTT held when a header
   arrives: refused.
5. **Silence.** Unplug USB mid-call: TX must end ≈ 1–1.5 s later. Also stop the DSP polls (debug flag), to size the `trim_poll`
   fallback and see whether `c00c39c0` ticks for the whole TX (L).
6. Refusal paths: menu open, key lock, out-of-band frequency, DR mode, band B selected. No TX, and the call is aborted.
7. RX: a second radio calls the hotspot. Check A0 {0} → header (41 B, CRC OK) → EOT. Late entry (key up the second radio during
   our TX tail): A0 {1}, no header, MMDVMHost recovers it from slow data. Check A2/AC → LOST and no spurious LOST when idle.
8. Regression (memory: stock-modes-regression): terminal mode stays RF-off (`rf_blocked` = 0, no current rise); plain FM and
   D-STAR PTT; DMR walk; Data Mode TX (shares `c00f0a84`: wrappers must pass through).
9. Unknowns: the CRC routine in the DSP (M); the meaning of header low bits = 6 (L); `trim_poll` cadence during TX (L); the RX
   frequency getter for a split check (L); whether D-PRS auto TX / auto-reply can fire between host calls (M).
