# Terminal-mode TX with the transmitter off (D74 V1.11, compared with the D75 V1.03 Reflector Terminal Mode)

Static analysis only. Nothing was built, flashed or run.

Images:
* D74 `re/v111/00_FIRMWARE_00200000.bin`
* D75 `re/d75/v103/sec_00200000.bin`

Both run at 0xC0000000 in Thumb. Disassembly: `arm-none-eabi-objdump -D -b binary -m arm -M force-thumb --adjust-vma=0xc0000000`.

Other sources:
* `research/scratch_arm/all2_annot.c`, `callers2.txt`, `sm_dsptask.txt`
* service manual `ref/service_manual/sm.txt`, §2.1.4–2.1.8 and the schematic text

Confidence: **H** = read in code or data. **M** = strong inference. **L** = guess or needs the bench.

## 0. Summary

* **The D75 keeps the RF off with one branch in its TX-prepare function (H).**
  * D75 `0xC00D64C4` (D74 `c00c55de`): `ldrb r1,[r4,#5]; cmp r1,#9; bne` at **0xC00D64D2**.
  * TX class 9 means "DV with terminal mode on". `c00db0ec` (the D75 `c00c86f8`) returns 9 instead of 2 for DV/DR when the
    per-band flag `c00db498(band)` (channel struct +0xE3) is set.
* **What the class-9 path does.** It sends no PLL/TX frequency, no `'D'` (PA/TX switch) and no APC. It only does this:
  * the tone fix-ups, RX/TX flag = 2, **DSP 0/0x12 = 1** (`c00d6d9e` → `c006b51a(struct,1,0x5f)`, the D74 `c0060c7a`);
  * TX sub-state **20** and a 20 ms step;
  * then, in sub-state 20 (`c00d66b6`): **DSP 2/4 = 1** (`c006b7fa(1)`, the D74 `c0060f16`), "TX OK" to the requester
    (`c00d5644(1,0)`, the D74 `c00c47dc`), and DSP-ctrl state **10** (`c00d3526(1,10)`, the D74 `c00c2a1a`). It returns
    0x7F, so the state-8 step handler adds nothing (no 0.9 s watchdog, no lock check).
* **Key-down is not special-cased in the D75 (H).** `c00d6760` → sub-states 16..19 → `c00d681c` send the same
  `'D'|=4`, `'D'&=0xBC`, `'D'=4` and APC stop/reset as after a real TX.
* **On the D74, RF energy needs two steps, and both are reached only through the stock step dispatcher `c00c56c8`
  (H for the code paths):**
  * `c00c5700` → `c00632cc` → `c00ac9f0`: sub-MPU `'D'` with the TX bits = PA / TX switching on. This is the only
    writer of TX bits in `'D'`.
  * `c00c5716`: the APC loop sets the drive/final gate voltage.
  * `c00c5610` (`'N'`/`'E'`/`'G'`/`'B'`) moves the VCO/PLL to the TX carrier frequency (on-channel signal inside the
    radio, no PA).
* **Proposed D74 patch.** Reproduce the D75 path:
  * 1 BL replaces TX-prepare.
  * 2 BLs wrap the step dispatcher at its two call sites.
  * 1 BL is a PA interlock.
  * The existing `tx_freq`/`tx_off` (trim.c) gain a PLL interlock and the latch clear.
* **Key-down stays stock.** It only sends RX-direction `'D'` values, which is what the D75 does.

## 1. The D74 TX chain: what makes RF (Q1)

All RF hardware sits behind the sub-MPU IC661 (UART0 ASCII commands). Service manual:
* IC661 outputs: **45TXS** (TX DC switch Q5/Q8), **APCSW**, band TX switches **144TS/220TS/430TS**, VCO1/VCO2, VTX1,
  /P_A_PD2.
* The APC voltage comes from the main MPU through DAC IC671 → IC287 → **gates of the drive Q6 and final Q2**. The same
  line, "OAGCA/APC", is band-A AGC in RX.
* The TX signal is the B-band VCO → Q361 → pre-drive IC1 → Q6 → Q2 → antenna switch diodes.

So the main MPU has no direct T/R GPIO. **TX = sub-MPU `'D'` + APC DAC (M).**

| Step (DSP-ctrl slot 1) | D74 code | What it does | RF? |
|---|---|---|---|
| TX request, handler 17 `c00c33c8` (`0xf20521`) | pending bit 1, stop timers 0x4e and HW ch 6, copy payload → `0xC235D940`, requester → `0xC235DB94`, `c009216c(0..2)` (per-index state at 0xC235CD08), **BL `c00c3406` → `c00c55de`**, next = 8 | bookkeeping | no (H) |
| prepare `c00c55de` | `c0063398(1,1)`: sub-MPU "reply pending" flag; UART link on via `c00b2128`; **sends no command**. `c00632a8` → `c00ab974(txHz,1,cls)`: band-B shadow ← TX Hz, **`'G'` \|= 0x3820** (band-B PLL/VCO control). `c00abde4(1)`: **`'K'`** = band-B IF-IC word (table `0xC00AC880+0x1C`). `c006328c(1)`: shadow-only TX PLL word `0x11FFFF00`. TXSUB = 6, step 3 ms | PLL/IF configuration toward TX. No PA. | no energy (M) |
| step, sub 6 → `c00c5610` "TX on" | `'G'` \|= 1 (`c00abb18`). **`c00632c4` → `c00ac994`: `'N'` TX PLL word, `'E'`+10-digit TX Hz, `'G'` VCO word** (trim.c `tx_freq` wraps this BL). `c006330a`: 4 × `'B'` PLL serial words. Timer 0x4b (100 ms). **GPIO logical 50 = GP7[13] = 1** (set at each TX-on, never cleared at TX-off, cleared only by init/off routines `c00620a0`, `c00622f8`, `c0096e48` → not a T/R line). `c008f83e` beep cancel. Tone fix-ups. RX/TX flag `0xC235D580` = 2. **DSP 0/0x12 = 1** (`c0060c7a`, shm 0x80000624 = class). `0xC235DBA4` = 1 (used only by timer-0x4e handlers). TXSUB = 7 | **The VCO now runs on the TX carrier frequency.** Its only path out is leakage, because the driver and PA are not switched on. | carrier inside the radio (M) |
| sub-MPU reply `'"','0'` (`0x30f00022`, sent by `c00ab808` from the reply table `0xC00AB220[0x22]`) → `c00c3c6a` (state 8) | if lock (GPIO logical 7 = GP0[13], `c00c3a7e(1)`) → `c00c5680`, else arm the lock IRQ; next = 9. `'"','1'` → error `0xf21c02` | | no |
| `c00c5680` (lock) | `c00a2ee0` local channels 0,1,3,(5) = 0; stop 0x4b/0x52; TXSUB = 8; step 10 ms | | no |
| sub 8 → `c00c5700` | **`c00632cc` → `c00ac9f0`: `'D'` = table `0xC00ACB38[pwr*8+range]`** (0x4B/0x4B/0x53/0x63 or 0x49/0x49/0x51/0x61; \|2 for DV/DR when bit 0x20 is set). RX value = **0x04**. TXSUB = 9 | **PA / TX switching ON** | **YES (H that this is the only `'D'` writer that sets TX bits. M for the bit → 45TXS/APCSW/band-switch mapping.)** |
| sub 9 → `c00c5716` | APC start: `c0092ed8`, `c009348e`, `c0092f54` (DAC `c00935e8`/`c0093602` = APC voltage), `c0092ec8`; periodic loops 0x10/0x0C/0x0B. TXSUB = 10 | **RF power level (gate bias)** | **YES (M)** |
| sub 10 → `c00c5738` | **DSP 2/4 = 1** (`c0060f16(1)`). Then `c00c39c8` replies `0xf20623` {0} (`c00c47dc(1,0)`), next = 10, lock monitor (`c00679a0(7,8)` or timer 0x52) | DSP TX audio/modulation enable | no |
| state 10 step (`c00c39b0`) | `c0092f90` (APC loop tick) | | APC |
| key-down `0xf20721` → `c00c341e` → `c00c57e0` | stop 0x4c/0x58; APC stop `c0092f0a`/`c00934c4`/`c0092fa8`; TXSUB = 12; `c00c5cce` | | off-going |
| 13 → `c00c585a` | `'D'` \|= 4 (`c00aca3e`), APC reset `c0092ff8` (DAC → 0) | | off-going |
| 14 → `c00c5874` | `'D'` &= 0xBC (`c00aca54`), `c00a2ee0(0,6)` | | off-going |
| 15 → `c00c5898` (trim `tx_off` BL `c00c582c`) | `'D'` = 0x04 (`c00aca24`), RX/TX flag = 1, **DSP 0/0x12 = 0** | | off |
| then `c00c3948` → `c00c3ed4` | RX re-tune, state 4 (`c00c4f1c` → `'E'` RX etc.; `c00c51bc` also forces flag 1 / 0x12 = 0) | | RX |

**Writers of `'D'` (0x44 via `c00aad7c`) (H):**
* `c00ac9f0` (PA on) ← `c00632cc` ← `c00c5700` only. This is the only writer that sets the TX bits.
* `c00aca24` / `c00aca3e` / `c00aca54` / `c00aca6a` are RX-ward: set to 4, `|4`, `&0xBC`, set to 4.

**The only way into the RF steps is the `c00c56c8` call sites `c00c399c` (state 8) and `c00c39d8` (state 9).**
`c00c55de` is reached only from handler 17 (`c00c3406`) (H).

## 2. How the TH-D75 does it (Q2) (H unless marked)

| Role | D74 | D75 |
|---|---|---|
| TX class (DV 2 / terminal 9) | `c00c86f8` | **`c00db0ec`**: modes 3/4 → `c00db498(band)` ? **9** : 2 |
| terminal flag | n/a | `c00db498(b)` = byte at chan struct (lit 0xC00DB638) + b·0x30 + 0xE3. 12 more callers in the D-STAR radio module (header/EOT handling) |
| TX prepare | `c00c55de` | **`c00d64c4`**: `c006de9a(1,1)` (= `c0063398`). **If class == 9** (`c00d64d2`): `c006dcfe(1,0xff)` (band-B `'K'` IF word + local register bits, no PLL), `c00d6d9e`, TXSUB(+0x19) = **20**, step(1,20). Else: normal (`c006dd86` TX PLL select …, sub 8) |
| `c00d6d9e` (terminal TX on) | part of `c00c5610` | tone fix-ups (+8), if flag ≠ 2 { flag = 2; **`c006b51a(struct,1,0x5f)` = DSP 0/0x12 = 1** (with class 9 in shm) } |
| step dispatch | `c00c56c8` | **`c00d65d4`**: 8→`c00d662a`, 9→`c00d6642`, 10→`c00d651c` (TX on), 12→`c00d6660` (**`'D'` PA, `c00c3540`**), 13→`c00d667c` (APC), 14→`c00d66a4` (2/4 = 1), **20→`c00d66b6`** |
| `c00d66b6` (sub 20) | none | **`c006b7fa(1)` = DSP 2/4 = 1; `c00d5644(1,0)` = reply 0 to requester; `c00d3526(1,10)` = next state 10; returns 0x7F** |
| step handlers | `c00c398c` (st 8), `c00c39c8` (st 9) | `c00d44fc`, `c00d4538` (same shape) |
| key-down | `c00c57e0` … `c00c5898` | `c00d6760` … `c00d681c`: **unchanged in terminal mode** |

So in terminal mode the D75 skips:
* the TX PLL/frequency (`'N'`/`'E'`/`'G'`/`'B'`);
* the lock wait and the 0x4b/0x52 timers;
* the PA `'D'` and the APC loop;
* the beep cancel.

It still sets RX/TX flag = 2, DSP 0x12 = 1 and 2/4 = 1, replies "TX OK", and reaches state 10 about 20 ms after the
request. The only class-9 test on the TX struct is `c00d64d2` (searched every literal use of 0xC23E5358 for
`ldrb #5; cmp #9`).

The D75 DSP sees class 9 in shm 0x80000624 and sends its frames as class-2 message 0xA3 (`mmdvm_modem.md` §2). **The D74
DSP must keep class 2**, so that the stock DV generator and encoder run and our hook taps the ring.

## 3. Proposed D74 patch (Q3)

The flag is `mmdvm_term` (mmdvm.c). The latch is `rf_inhibit`, decided once per key-up in task 0xF.

```
--bl c00c3406=term_tx_prep:c00c55de     # handler 17: TX prepare            bytes 02 f0 ea f8  (bl c00c55de)
--bl c00c399c=term_tx_step:c00c56c8     # state-8 step handler c00c398c     bytes 01 f0 94 fe  (bl c00c56c8)
--bl c00c39d8=term_tx_step:c00c56c8     # state-9 step handler c00c39c8     bytes 01 f0 76 fe  (bl c00c56c8)
--bl c00c5702=term_pa_on:c00632cc       # interlock: 'D' PA on in c00c5700  bytes 9d f7 e3 fd  (bl c00632cc)
existing: --bl c00c561e=tx_freq:c00632c4 (9d f7 51 fe)  -> add PLL interlock
existing: --bl c00c582c=tx_off:c00c5898  (00 f0 34 f8)  -> clear the latch
```
All bytes and targets were checked against `re/v111/00_FIRMWARE_00200000.bin`. None of the four new sites is patched
today (H).

```c
#define TXP        ((volatile uint8_t *)0xC235D940u)   /* +5 class, +8 tone type, +0x15 TXSUB */
#define RXTX       (*(volatile uint8_t *)0xC235D580u)  /* 1 RX, 2 TX */
#define PENDING    (*(volatile uint16_t *)0xC235E2C4u) /* bit 1 = TX reply owed (handler 17 sets it) */
#define TX_PREP    ((void (*)(void))0xC00C55DFu)
#define TX_STEP    ((uint32_t (*)(void))0xC00C56C9u)
#define PA_ON      ((void (*)(void))0xC00632CDu)
#define SUBMPU_REQ ((void (*)(uint32_t, uint32_t))0xC0063399u)  /* optional, the D75 does it; sends nothing */
#define DSP_TXON   ((void (*)(volatile uint8_t *, uint32_t, uint32_t))0xC0060C7Bu)
#define DSP_TXLIVE ((void (*)(uint32_t))0xC0060F17u)
#define STEP       ((void (*)(uint32_t, uint32_t))0xC00C58BFu)
#define REPLY      ((void (*)(uint32_t, uint32_t))0xC00C47DDu)  /* -> 0xf20623 {status} to requester */
#define SET_NEXT   ((void (*)(uint32_t, uint32_t))0xC00C2A1Bu)
#define TERM_SUB   20u

extern uint8_t mmdvm_term;
uint8_t rf_inhibit, rf_blocked;                 /* rf_blocked: debug count of suppressed RF actions (must stay 0) */
static uint8_t term_live;

void term_tx_prep(void)                         /* every slot-1 TX request, task 0xF */
{
    rf_inhibit = mmdvm_term ? 1u : 0u;          /* any class: in terminal mode nothing keys RF */
    if (!rf_inhibit) { TX_PREP(); return; }
    term_live = 0;
    SUBMPU_REQ(1, 1);
    uint8_t t = TXP[8];                         /* tone fix-ups as c00c5610 / D75 c00d6d9e */
    if ((uint8_t)(t - 1u) < 2u) TXP[8] = 1; else if (t == 3u) TXP[8] = 2;
    if (RXTX != 2u) { RXTX = 2u; DSP_TXON(TXP, 1, 0x5F); }   /* DSP 0/0x12 = 1: DV generator + encoder */
    TXP[0x15] = TERM_SUB;
    STEP(1, 20);
}
uint32_t term_tx_step(void)                     /* both c00c56c8 sites */
{
    if (!rf_inhibit) return TX_STEP();
    if (TXP[0x15] != TERM_SUB) rf_blocked++;    /* hijacked by a stray sub-MPU reply (see 4) */
    if (!term_live && (PENDING & 2u)) { term_live = 1; DSP_TXLIVE(1); REPLY(1, 0); SET_NEXT(1, 10); }
    else if (term_live) SET_NEXT(1, 10);
    return 0x7F;                                /* callers then do nothing: no 0x52 watchdog, no lock check */
}
void term_pa_on(void) { if (rf_inhibit) { rf_blocked++; return; } PA_ON(); }   /* unreachable while inhibited */
/* trim.c:  tx_freq(): if (rf_inhibit) { rf_blocked++; return; }  ...   (also unreachable while inhibited)
            tx_off():  TX_OFF(); rf_inhibit = 0; ...                                                    */
```

**What stays stock:**
* handler 17 (pending bits, payload copy, requester);
* the whole key-down (`c00c57e0` … `c00c5898`, then RX re-tune);
* radio-task PTT/DV logic, TOT (timer 0x39/0x3a), UI;
* the D-STAR end (DSP EOT): the generator runs normally, so the release gating works as for a real DV TX.

**Key-down `'D'` writes are harmless (H/M):**
* The shadow `0xC235D36C` is 0x04 in RX (`c00aca24`/`aca6a`).
* Key-down sends `0x04|4`, `0x04&0xBC`, then 0x04, the same RX value three times, as after every stock TX. The D75 does
  the same in terminal mode.
* The APC stop/reset is also D75-identical: it writes APC = 0, and the RX re-tune follows.

**Optional, not needed for RF safety:**
* the D75 also sends band-B `'K'` (`c00abde4(1)`) in terminal mode, probably to mute band B. Add it only if band-B
  audio bleeds during terminal TX;
* GPIO 50 and `c008f83e` are skipped, as in the D75.

## 4. Failure modes and edge cases

| Case | What happens | Safe? |
|---|---|---|
| PTT while an RX re-tune is in flight (states 4/5): its sub-MPU `'"0'` reply lands in state 8 | `c00c3c6a` → `c00c5680` → TXSUB = 8, next = 9, step 10 ms. The step in state 9 goes to `term_tx_step` (inhibited), which goes live once, forces 10 and never calls stock `c00c56c8`. `c00c5680` also stops 0x4b/0x52. **Without the state-9 wrapper this race would reach `c00c5700` = PA on**, which is why both sites are wrapped and `term_pa_on` exists | yes (H for the path) |
| Stray `'"1'` in state 8 | Stock error `0xf21c02` + reply 0x7F, which clears pending bit 1. The wrapper sees bit 1 clear and does not go live; the radio ends the TX. The DSP 0x12 = 1 is cleared by the key-down (`c00c34ac` → `c00c5898` or RX re-tune `c00c51bc`) | yes (M) |
| Key-down within the first 20 ms (state 8) | handler 194 `c00c34ac` → `c00c58aa` + state 13 → `c00c5804` (TXSUB 20 → else) → `c00c5898`; or RX re-tune → `c00c51bc` (flag 1, 0x12 = 0) | yes (H) |
| Lock IRQ `0x00c08002` in state 10 | `c00c36a0`: only if the (RX) lock reads unlocked → timer 0x52 → `c00c32ca` → error + normal key-down. The band-B PLL stays on its RX channel, so it should stay locked | yes (M) |
| 0.9 s TX-on watchdog 0x52 | never started (it is started only when `c00c56c8` returns 0) | n/a (H) |
| Sub-MPU watchdog | no traffic during terminal TX, like a long RX idle. The D75 does the same | M |
| `mmdvm_term` toggled during TX | the latch keeps the decision until `tx_off`; the next request re-decides. A stale latch can only suppress RF | yes |
| Other TX sources (APRS/GPS beacon, data/KISS, walk re-key) | all go through handler 17, so they are RF-off while terminal mode is on (beacons are silently lost) | yes |
| DSP modulator | the class-2 generator still drives VCO_MOD and TCXO VCON. With no PA and the PLL on the RX LO, this only FM-wobbles the receivers' references and the normal RX-LO leakage. Optional: have `hook.c` zero the TX DAC samples while `HS[62]` (terminal) is set | yes (M) |
| Busy lockout / DV TX-wait (`c00f0920`) | still applies at the radio task (the D75 has `c00db498` checks there; not ported) | functional only |
| TX icon / LED / PO meter | the UI gets the normal "TX OK" (`0xf20623` {0} → radio → `0x300401`), so the TX icon shows. The LED depends on whether it follows 45TXS (unknown). PO should read 0 (no APC) | observe |

## 5. Verification plan (Q4), in order of increasing risk

0. **Bench setup.**
   * Dummy load (≥10 W) on the SMA. Low power (EL) on the PTT band.
   * Bench PSU with an ammeter. The TX DC switch and the PA draw far more than RX, so current is an independent RF
     indicator.
   * An SDR or monitor receiver coupled loosely: an antenna near the load, or a tap plus ≥30 dB attenuation.
   * Record baselines with the radio unpatched:
     * RX current and the SDR floor at the TX frequency;
     * the RX-LO leakage;
     * a 1-s stock key-up into the load at EL (the level and current that mean "RF on").
1. **Patched image with `mmdvm_term = 0`.** Regression: stock FM and D-STAR key-ups and our digital modes are unchanged
   (memory: stock-modes regression). This proves the four wrappers pass through.
2. **`mmdvm_term = 1`, still before any long PTT.** Use debug CAT (ZR) to watch:
   * `rf_inhibit`, `term_live`, `rf_blocked` (must stay 0);
   * TXSUB `0xC235D955`, SM1 `0xC235CB12`, RX/TX `0xC235D580`;
   * the `'D'` shadow `0xC235D36C` (must stay 0x04), the band-B `'G'` shadow `0xC235BBBC` and the TX-freq shadow
     `0xC235D350` (must not change);
   * the hook's ring-tap counter.

   Do a **0.5 s PTT tap**. Expected: SM1 8 → 10 → 13 → 4/5/6; TXSUB 20 → 12..15; flag 2 → 1; the SDR stays at the RX
   baseline; the current stays at the RX level.
3. **Edge cases at EL:**
   * double-taps (PTT during the RX re-tune; watch `rf_blocked` for the hijack path);
   * release within 20 ms;
   * TOT at 30 s;
   * band A and band B as the PTT band;
   * DV and FM mode with terminal on;
   * an APRS beacon while terminal is on.

   Every case must show no SDR or current change.
4. **Long PTT (30 s) with High power selected.** No current rise proves the APC and PA are off at any power setting.
   Sweep the SDR across 144/220/430 and the 2nd/3rd harmonics. Check the level at the TX frequency against the RX-LO
   leakage baseline.
5. **Only then, an antenna instead of the load.** Use a monitor receiver on the channel at short range (test calls to
   parrots only).
6. **Terminal off again.** Repeat the stock FM, D-STAR and digital-mode key-up regression.

## 6. Open items

* The `'D'` bit → 45TXS/APCSW/144TS/220TS/430TS mapping (needs the sub-MPU firmware or probing). The patch does not depend
  on it.
* The meaning of GPIO 50 (GP7[13]) and of band-B `'G'` |= 0x3820 / `'K'`. Both are skipped in terminal mode.
* Which sub-MPU command elicits the `'"'` reply: most likely the frequency set (RX re-tune also waits for it). This is
  why the stray-reply race exists.
