# Battery saver (menu 920) vs. our digital modes on a DV/DR band (TH-D74 V1.11 ARM)

Static analysis only (Ghidra decompiler and Thumb disassembly of `re/v111/00_FIRMWARE_00200000.bin` @ 0xC0000000).
Band numbers below are **radio-task band numbers: 1 = A, 2 = B, 3 = third column**, as returned by `c00aaa7e()`.

## 1. Summary

* The radio task (0xe) decides whether to sleep. It asks **each band's mode module** for a saver status through vtable
  slot **+0x20** and sleeps only when **every** band answers **1 = idle**. A band that answers **2 = busy** wakes the radio.
  **3 = undecided** neither starts nor stops the saver. (H)
* **FM module** (`c00eac54`): a carrier with no tone squelch gives **2**, so the radio stays awake. (H)
* **DV/DR module** (`c00eb838`, shared by DV and DR): a carrier gives **2 only for D-STAR**, which means DV-active
  `0xC2352984+b*0x94+1 == 1` (A0), the sync-hunt flag `+0 == 1` (AC, 140 ms), or FM Auto Det. on DV (menu 617) with DSQ off.
  For any other carrier the status is **3 for the first 2 s and then 1 (idle)**: the DV sub-SM timer 0x2D/0x2E (200 ticks)
  expires, `c00effac` sets "DV-active" to **2 = "carrier, not D-STAR"**, and from then on the band counts as idle. (H)
* **So with YSF, DMR or NXDN on a DV/DR band, the stock code is working as designed: "not D-STAR" counts as idle**, and
  the saver puts the receiver to sleep. Each periodic sleep request turns the RF off, so the S-meter and the busy LED collapse;
  then the radio wakes and the same thing happens again. When band A (FM) has a carrier, band A answers 2, which blocks
  sleep. That matches the hardware test exactly. (H logic; M for the exact timing of the cycle)
* **Recommended fix:** a 1-word ARM patch of DV vtable slot +0x20 (`0xC0162F98`, currently `0xC00F23E9`). Point it at a
  wrapper that returns 2 when the band is configured for one of our modes and has a carrier (or a live call). That
  gives FM-identical saver behaviour, with no effect on the D-STAR state machine, AF, the call screen or the RX history.

## 2. State machine

### 2.1 Radio task (0xe): decision (`0xC235E224`: +0 saver-active flag, +1 state, +2)

| function | role |
|---|---|
| `c00ea070` | **Evaluate.** For b = 1..3: `st[b] = (c00c8730(b)==1 ? analog tbl 0xC235C3BC : digital tbl 0xC235C3CC)[b]->vt[+0x20](b)`, 0 → 1. Then: state 0: all 1 → state 1, `c00ea430(0)` = UI `0x00E20002 {0,0}`. State 2: any 2 → state 0 + `c00ea430(0x5F)` (wake request to UI). Otherwise, if all are 1, or (A==3, B==1, C==1 and `c00c89dc(2)` ∈ {2,4}), call `c00ea464()` (= sleep) + UI `0x00E00802 {b,0x5F,0,1,..}` (LED off) per band. Any other mix: nothing. State 1/3: a non-1 status → state 0 + `c00ea430(0x5F)`. (H) |
| callers of `c00ea070` | `c00cbcae` (after **every** module event routed by `c00cb9d8`, i.e. every DSP/timer event of a band: squelch F203x2, F202x2, timers 0x540202 …), `c00cbf20`, `c00ea2c4(0)` (H) |
| `c00ea2c4(x)` | x==0: `+0=1, +1=2` (arm) and evaluate. x≠0: `c00ea348` (stop) (H) |
| `c00c9234` | handler of UI → radio **`0x00E20001`** (built by `c0022244`, [1]=x): if the saver is not active (`+0==0`), `c00ea2c4(0)` and set `+0=1` if sleep started; else if [1]==0x5F, `c00ea2c4(0x5F)` = wake (H code, M meaning) |
| `c00ea464` | **Start sleep.** Setting **0x1076** (`c00ea3dc`) → period 0x14/0x28/0x3C/0x50/100/200/300/400/500 (10 ms units = 0.2..5.0 s; 0 = Off → no-op, returns 0x7F). If band 1 or 2 is digital (`c00c8730==2`), the period is forced to **0x0C**. Sends **`0x00F240y1 {0, u16 period}`** to task 0xf (y = band set: 1 A, 2 B, 3 …), then calls vt[+0x24] on both modules (`c00ea798` + clean-ups). (H) |
| `c00ea348` | **Stop.** If state==2: `0x00F240y1 {0x5F, 0}` → state 3 (H) |
| `c00ea2f4` | F202x2 (`c00c9dd8`): in state 2/3, call vt[+0x28](2 or 1) (busy-LED refresh `c00ea948`); state 3 → 1 (M) |
| user activity | UI `c0043698`: if S1076≠0 and `c0061528()==0x5F`, send `0x00E20001` (`c0022244(0x5F)`) and (re)start UI timer **0x5F** (0x32). Timer expiry `c004de00(0x5F)` sends it again. This periodic E20001 toggles arm/sleep ↔ wake. (M) |

### 2.2 Task 0xf: execution (M)
* `0xF24001` (band bits masked) in DSP-task states 2/4/5/6 → `c00c3714`: payload[0]==0 → `c0093bf2(period)` →
  `c0093c06`: timer **0x4D** = period and `c00c45ee` (per active column: `c0063230(col,0xFF)`, `c009216c(col)` squelch
  reset; sub-MPU char cmd **0x29** `| 0x30|cols` via `c006329c`); period 0xFFFF → DSP shm 0x8000012C=1. All columns go to
  **state 17** (saver). In state 17 most events are deferred (`c00c38bc`).
* Wake: timer 0x4D (`0x540202`, `c00c30d0`) or `0xF24001 {0x5F}` (`c00c37d2`) → `c0093c36`: stop timer 0x4D,
  CPU clock divider back (`c00a8384` → `0x01C11128`), DSP shm 0x8000012C=0 if it was set.

### 2.3 Per-band saver status (vt +0x20), b = band (H)
Common gates (both modules): `c00c888e()≠0` (channel +0xA8/+0x138) → **2**; monitor byte
`0xC235CFA8+b*0xC+9 ≠ 0x5F` (MONI, `c00ea6ba`) → **2**. Busy byte `B = 0xC235CFA8+b*0xC+1` (F203x2: 1 carrier, 2 none, 0 reset).

| module (vtable) | B = 0 | B = 2 (no carrier) | B = 1 (carrier) |
|---|---|---|---|
| FM `0xC0162EE8` → `c00f206d` → `c00eac54` | 3 | 1 | tone type `c00c894c(b)` ∈ {0,1} → **2**; CTCSS/DCS: tone state `0xC235D6D4[b*8]` 0 → 3, 2 → 1, else 2 |
| DV/DR `0xC0162F78` → **`c00f23e9`** → `c00ee00c` → `c00eb838` | 3 | D[1]==1 or D[0]==1 → **2**, else 1 | D[1]==1 or D[0]==1 → **2**; else D[0xC]==0 (FM auto-detect) → 2 (DSQ `c00c8764(b)` ≠ 0 → 1); else D[1]==0 → **3**; D[1]==2 → **1** |
| null `0xC0162F30` | 0 → treated as 1 | | |

D = `0xC2352984 + b*0x94`: **+1 DV-active** (0 none, 1 D-STAR call: A0 `c00ef894`/`c00efd10`; **2 = carrier, no
D-STAR after 2 s**: `c00effac` on timer 0x2D (A) / 0x2E (B), 200 ticks, started by the carrier event `c00ef634` via
`c00ebd00(0)`); **+0 sync-hunt hold** (AC message → F611x1 → `c00eedce/c00eedf4`: =1 for timer 0x3F/0x40 = 14 ticks, then 0;
it is read **only** by `c00eb838`); **+0xC FM-auto-detect** (0 = active; `c00ee398`/`c00effac`, needs menu 617
`0x1A05`=On, mode R==3 (DV, **not DR**), DSQ off).

## 3. Why our case sleeps (H)
Band B is DV/DR and receives YSF/DMR. Squelch → B=1, DV SM substate 1, D[1]=0 → status 3 (2 s). With no A0, the timer
expires: D[1]=2 → **status 1**. Band A is FM without a signal → 1. So all bands are idle, and the next evaluation in state 2 (the timer event itself,
or the periodic UI E20001) calls `c00ea464`, which turns the RF off for the menu-920 period → dropout. On wake the squelch reports
again and the cycle repeats. FM carrier on A → A = 2 → no sleep. Battery Saver Off → `c00ea464` returns early.
`dmr/arm/*.c` does not touch the saver (no reference to 0x1076, the busy struct or the module vtables).

## 4. Fix options (ranked)

1. **ARM: wrap DV vtable +0x20 (recommended; most stock-like, lowest risk).**
   `--ptr c0162f98=dv_saver:c00f23e9` (arm_patch.py sets the Thumb bit). Runs in the radio task (0xe), r0 = band 1..3; the
   only caller is `c00ea070` (no other user of slot +0x20, H). Sketch:
   ```c
   #define DV_SAVER_ORIG ((int (*)(int))0xc00f23e9u)
   #define BUSYB(b)      (*(volatile const uint8_t *)(0xC235CFA8u + (b) * 0xCu + 1))
   int dv_saver(int b)
   {
       int r = DV_SAVER_ORIG(b);
       if (r != 2 && (b == 1 || b == 2) && RXCFG[0] == RXCFG_MAGIC) {
           uint32_t m = RXCFG[b] & 0x3Fu;                  /* rx_mode() published by ui.c, [1]=A [2]=B */
           if (m != RXM_DSTAR && m != RXM_FM && (BUSYB(b) == 1 /* || our call live on b-1 */)) r = 2;
       }
       return r;
   }
   ```
   Effect: identical to an FM carrier. The squelch event F203x2 that sets B=1 already runs `c00ea070`, so an active saver is
   woken through the stock path (state 0 → UI E20002 {0,0x5F} → E20001 → `c00ea348`) and no new sleep starts while the
   carrier lasts. A D-STAR UR keeps the stock behaviour. Optional "|| call live" covers decoding below the squelch.
   Risks: a non-matching carrier on one of our channels also keeps the radio awake (same as FM, accepted). A different FW version
   needs a new address (patch checks the expected value).
2. **DSP: post A0 (`0x1181B000(v, band)`) while our decoder has sync, and A1 at the end.** It is robust (D[1]=1 → 2), but it drives the
   D-STAR call SM: state 2, ED0002 "RX start" to the UI (D-STAR call screen), header-wait timer 0x3D, the AF getter opens
   (conflicts with `amp_sync`), A1 → ED0302 → **RX history `c0018b38` and SD log `c0018ed4`** with an empty header,
   DSQ handling. Not recommended.
3. **DSP: post AC (`0x1181CC20(band)`) periodically.** It is side-effect-free (D[0] is read only by the saver), but the 140 ms
   hold is not retriggered while it runs. At its expiry (`c00effac`) D[0]=0 and `c00ea070` runs in the same event → status 1 →
   sleep. **Unreliable; reject.**
4. Writing D[0xC]=0 or the monitor byte from our code: it works for the saver, but the stock AF getter `c00eb640` then opens the AF (and
   MONI also posts F209x1 to the DSP). Reject.
5. User workaround: menu 920 Off. Menu 617 "FM Auto Det. on DV" = On helps only in **DV** (not DR) with DSQ off, and makes the
   stock treat the signal as FM (AF open, FM indication).

## 5. Verification (no code)
* With menu 617 = On, band B in **DV** (not DR), DSQ off: YSF should give **no** dropouts (status 2 via D[0xC]=0). In DR
  the dropouts stay.
* The dropout length should follow menu 920 (0.2 s vs 1.0 s). The first dropout should come ≥ 2 s after the carrier appears.

## 6. Address table

| item | address |
|---|---|
| setting Battery Saver | 0x1076 (radio getter `c00ea3dc`, UI getter `c00243e0`) |
| saver SM | `0xC235E224` (+0 active, +1 state 0/1/2/3); evaluate `c00ea070`, arm/stop `c00ea2c4`, sleep `c00ea464`, stop `c00ea348` |
| module tables | `0xC235C38C+0x30` analog / `+0x40` digital (= `0xC235C3BC` / `0xC235C3CC`), selector `c00c8730(b)` = `0xC2356730+b*0xC+0x1C6` (1 analog, 2 digital) |
| DV vtable slot +0x20 | **`0xC0162F98` = 0xC00F23E9** (FM: `0xC0162F08` = 0xC00F206D) |
| busy struct | `0xC235CFA8+b*0xC` (+1 busy, +5 LED state, +9 monitor 0x5F=off) |
| DV RX flags | `0xC2352984+b*0x94` (+0 sync-hunt hold, +1 DV-active 0/1/2, +0xC FM-auto 0=active) |
| timers | radio 0x2D/0x2E "no D-STAR" 200 ticks; 0x3F/0x40 AC hold 14; UI 0x5F saver re-arm 0x32; task 0xf 0x4D sleep period |
| messages | UI→radio `0x00E20001`; radio→UI `0x00E20002 {0,0|0x5F}`; radio→0xf `0x00F240y1 {0|0x5F, u16 period}` |
