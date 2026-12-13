# TH-D74 bootloader (flash 0x000000-0x1FFFFF): first-pass RE notes

Source: `backups/flash/thd74_bootloader_0-200000_20261213.bin`. This was a read-only analysis. Nothing was sent to the radio.
Confidence tags: **H** = read in the code, **M** = strong inference, **L** = guess.
The source is a full NOR dump made with `tools/flash_dump.py` (read-only, over the debug CAT link). The Ghidra
project used for it (`THD74_BOOT`) is local scratch and is not in the repo.

## 0. What is in the bottom 2 MB

| flash | runs at | what |
|---|---|---|
| 0x000000-0x00E4FF | XIP at **0x6000xxxx** | **Boot Program** "EX-4409 Boot Program", version `V1.01.00` at 0x60000040. ARM code, fonts and bitmaps, and an "INIT ERROR" screen. (H) |
| 0x020000-0x0464FF | copied to **0xC0000000** | **FldmLoader** "EX-4420 FldmLoader" `1.00.00.23`. eForce uC3 RTOS, mostly Thumb, with the USB CDC updater and the programming-mode screens. (H) |
| 0x0A0000-0x155100 | data | Blocks with headers like `8x 3F FF FF FF FF FF FF` followed by 16-bit entries. They look like a log-structured record store. The writer was not identified. (L) |

The FIRMWARE header layout (0x200000) is the same as the FldmLoader header (0x020000): vectors, then strings at +0x80/+0xA0, then descriptors at +0xC0/+0xE0. **Only +0xC8 and +0xD0 are ever read** (see section 2).

## 1. Boot flow (Boot Program)

| step | addr | detail | conf |
|---|---|---|---|
| ROM | 0x60000000 | NOR config word `0x00000011` (16-bit bus). The ROM then runs code at +4. | M (ROM semantics) |
| entry | 0x60000004 | `ldr pc,[pc,#-4]` jumps to **0x60000100**. It runs in place from NOR and **does not copy itself to RAM**. | H |
| 0x60000100 | | Switches to SVC mode, sets SP=0xFFFF0628 (ARM local RAM), turns D-cache off, then `bx 0x6000C638`. | H |
| main 0x6000C638 | | PLL0/PLL1 (`cc80`/`cdec`), PSC (`c6dc`), DDR/VTP (`c7bc`, table at 0x6000CBA0), and pinmux for PTT/I2C0/GP2 (`c850`). Then timer3 on, I2C0 init, and LM8325 init (`ba3c`). | H |
| | 0x6000CF0C | DDR write/readback and address-line test. On failure it shows "INIT ERROR nn" (`cb30`) and **halts**. There is no programming mode in that case. | H |
| | 0x6000D16C | MMU on with flat mapping. Page table at 0x80010000 (shared RAM). VA 0 maps to 0xC0000000 (vector page). DDR and boot flash are write-through cached. Flash from 0x60020000 upwards is uncached. | H |
| **decision** | **0x6000C974 / 0x6000CA78** | See below. | H |
| prog mode | 0x6000C9BC | `memcpy(0xC0000000, 0x60020000, 0x40000)` (all constants), then jump to 0xC0000000, which is the FldmLoader reset vector at 0xC0021D50. | H |
| normal | 0x6000C9DC/CA18 | `len = *(u32*)0x602000D0; dst = *(u32*)0x602000C8;` If `len != 0`, `memcpy(dst, 0x60200000, len)`. Then `blx dst`. Just before this it stops timer3, writes I2C 0x44 `{0x82,0x1B}` (LM8325 reset/clear, L), resets I2C0, and runs the full GPIO/pinmux init (`b610`). | H |

### 1.1 The decision (`0x6000CA78`, returns 1 = programming mode)
```
mode = 0
if ((IN_DATA23 @0x01E26048 & 1) == 0)  mode = 1      // GP2[0] low  -> programming mode, no keys needed
r5 = IN_DATA01 @0x01E26020
k  = lm8325_key1_down()                              // 0x6000C8EC
if (!(r5 & 0x80) && k == 1)            mode = 1      // GP0[7]=PTT (active low) AND key "1"
if (memcmp(0x60200040, "ZZzo..(-_- ) EX-4420 2013-04-01", 32) != 0) mode = 1   // literal at 0x6000CB80, NUL included
```
* **PTT** = GP0[7], active low. This matches the app (keypad_notes: logical pin 6). PINMUX1[3:0]=8 is set at 0x6000C850 just before the check. (H)
* **Key "1"**: `0x6000C8EC` does an I2C read of LM8325 (7-bit addr **0x44**) register **0x0B** (KBDCODE0). It then keeps reading 0x0C, 0x0D, ... while bit7 (MULTIKEY) is set. It returns 1 if any code has `(b & 0x7F) == 0x03`. Scan 0x03 is the "1" key in the app's scan table (0xC004AF1C). Holding extra keys does not matter. It is a single snapshot taken roughly 0.1-0.2 s after power-on, with no debounce. (H for the code, M for 0x03 = "1" via the app table)
* The **ON key is not read**. It only matters as the power latch. There is no other key combination. (H)
* **GP2[0] low alone forces programming mode.** It is configured as an input (PINMUX6[31:28]=8, DIR23 bit0=1). The app never reads it: the app's logical pin 17 (and 79) is never passed to the GPIO API. This is presumably a factory or test strap. Its physical location is unknown. (H for the logic, M for PINMUX6, L for its purpose)
* **Nothing else is consulted.** There is no read of RAM flags, reset type (PLLC0 RSTYPE), RTC scratch registers, CHECKBYTES, header checksum or version. A literal-pool scan of the whole Boot Program found no RTC (0x01C23000) and no UART references. (H)

### 1.2 ARM local RAM hand-off bytes (written, never read, by the Boot Program)

| addr | value | conf |
|---|---|---|
| 0xFFFF1FFB | 0 (always, written first) | H |
| 0xFFFF1FFD | 0xFF (both paths) | H |
| 0xFFFF1FFE | `(IN_DATA23 >> 5) & 0xF` = GP2[8:5] hardware-variant straps. The app reads it via `c006277c`. FldmLoader uses 0/1 to choose Japanese strings. | H / M |
| 0xFFFF1FFF | 0 on the normal path only. Left untouched on the programming-mode path. | H |

The app writes 0xFFFF1FFF/1FFD through `c0062868(a,b)` and then software-resets via PLLC0 RSCTRL (`c0049924`: key 0x5A69, clear SWRST bit 16). FldmLoader has the same pair (`c000f870` and `c000d27c`). These are reset-reason or diagnostic bytes. **The Boot Program overwrites them before it looks at anything, so they cannot select programming mode.** (H)

### 1.3 Can the running app force programming mode on the next reset?

| route | works? | notes / risk |
|---|---|---|
| RAM magic flag (ARM local RAM, DDR, shared RAM) | **No** (H) | The boot decision never reads RAM. The 0xFFFF1FFx bytes are overwritten first. |
| Reset reason / RTC / sub-MPU | **No** (H) | Not read. |
| Fake PTT / "1" | **No** (M) | GP0[7] is an OMAP input. KBDCODE is the LM8325's live matrix scan and cannot be written. GPIO direction resets on chip reset. |
| GP2[0] | **No** from software (M) | Hardware strap. It could make a **recovery jumper/test pad** once the ball/pad is located on the board. |
| **Clear the boot marker** at flash 0x200040 | **Yes** (H) | Program any '1' bits of the 32-byte marker to 0, e.g. `*(u16*)0x60200040 = 0x0000`. NOR programming can clear bits without an erase. The app has its own NOR driver (same S29GL driver as FldmLoader; word-program **`c0096fb0(u16 *addr, u16 val)`**, which only allows clearing bits; otherwise it calls fatal `c001adac`; M). Then reset with `c0062868`/`c0049924`. On the next boot the marker mismatch selects programming mode, and FldmLoader shows "Current Version V-.--". |
| Warm-jump into FldmLoader from the app (copy 0x60020000 to 0xC0000000 from a trampoline in local/shared RAM, with IRQs, DSP and DMA stopped) | Possible, untested (L) | Avoids any flash write. However, FldmLoader expects the Boot Program's PLL/DDR/pinmux/MMU state. It is fragile and not recommended. |

Risks of the marker route:
1. The radio then enters programming mode on **every** boot until a full FIRMWARE flash puts the marker back. A plain overlay cannot restore it, because 0 bits need the 128 KB sector 0x200000-0x21FFFF erased. Our `flashstock` path does that: the 0x42 erase covers 0x200040 and the final ZZZ overlay rewrites it. So the failure mode is "stuck in programming mode", which is the recoverable state. The Boot Program and FldmLoader are untouched.
2. The flash is a single-bank NOR (S29GL256, 128 KB sectors). While a word program is in progress (tens of µs), **any** read of flash returns status bits. The app reads IMAGE/FONT/DATA from flash. The program call must therefore hold off the other tasks (scheduler lock or IRQs off) and must not overlap the app's own settings writes (same chip, 0x1400000). Use the app's flash task/mutex, or call `c0096fb0` with interrupts masked.
3. Never write anything other than bit-clears inside 0x200000-0x21FFFF from the app. An erase there wipes the app's first 128 KB. The marker then still forces programming mode, which is recoverable, but this is pointless risk.

## 2. Hand-over to the application (H)
* The Boot Program reads only the **header +0xC8 (load/entry address, 0xC0000000)** and **+0xD0 (copy length, 0x300000)**. The source is the fixed address 0x60200000. +0xC0/+0xC4/+0xCC and the second descriptor at +0xE0 are ignored by the Boot Program and by FldmLoader.
  * **Only the first 0x300000 bytes of FIRMWARE are ever loaded.** Our 0x280000 images are fine. Anything placed beyond 0x300000 is not copied unless +0xD0 is changed.
* There is **no checksum, CRC or signature** on the FIRMWARE at boot. The only gate is the 32-byte marker compare. A corrupt image with a valid marker is copied and jumped to anyway. **PTT+1 still works**, because the key check runs before the copy.
* The MMU and caches are on at the jump (DDR is write-through, so no dirty lines). The app re-initialises them itself (`c00e7e00` area).
* On failure: a DDR test failure halts with "INIT ERROR". There is no other failure handling.

## 3. FldmLoader update protocol (runs at 0xC0000000)
Hello: `c00224e4`. It accepts `FPROMOD` (cleartext) or `??Thd74tw<y><z>` (XOR key derived by `c00226f4`) and replies 0x16. After that, bytes go through the parser state table at 0xC002271C.
Verb dispatch: `c00133e8`, using the table at **0xC00134E0** (`{u8 verb; handler-object*}`; handler = obj+4). A verb not in the table gets NAK `0x15 01`. A verb that arrives while another is still in progress gets `0x15 04`.

| verb | handler | behaviour (H unless noted) |
|---|---|---|
| 0x30 | c0025b56 | nouns[0]==0 → 06, else NAK `15 02` |
| 0x31 | c00259a4 | replies **0x32**, 17 bytes = two u64 values from 0xC2258298/0xC2258218 + 0 (V1.11: 2, 2; meaning L) |
| 0x33 | c0025c46 | `{baud, ack}` stored at 0xC2258328. ack≠0 → acknowledge every 0x43 |
| 0x40 | c0012f08 | segment setup (below), replies **0x41** |
| 0x42 | c0025692 | if `$EL != 0`, erase `[$SA, $SA+$EL)` (flash task) with BUSY 0x11 replies, then 06. If `$EL == 0`, 06 immediately |
| 0x43 | c0024ffe | `{u32 off, u32 len, data...}` (data may follow in the nouns or the payload, read contiguously). Queues a write of `len` bytes to **`$SA + off`** (16-slot queue, `c0013100`). Queue full → NAK `15 03` |
| 0x44 | c001588e | sync: 06 once no writes are pending (M). Not used by our tool |
| 0x45 | c0025712→c002572a | sum16 over `[$SA+$CS, +$CL)` compared with **$CA** (u16 at setup+0x1E). Replies **0x46 00** (match) or **0x46 01** plus the "Error / Data Error!!" screen |
| 0x50 | c00258dc | replies 06, shows "Information / Completed!!", stores nouns[0:2]. If a 0x60200000 segment was set up this session, it programs **0xFFFF at 0x60200060** (a NOR no-op). No marker or CHECKBYTES logic here |
| 0xA0 | c0025d3e | sets flag 0xC2258367=1, replies 06 (purpose L) |

**0x40 segment setup** (struct copied, 0x58 bytes fixed, to 0xC2242110; field names as in `thd74flash.py`):
* **Version check = byte equality only.** It compares `$VL` bytes of `$VA` with flash at `$SA+$VS` (loop in `c0012f08`). `$VS == -1` or `$VL == 0` means "update required". There is **no parsing and no numeric compare**, so "V0.01b" cannot break it. (H)
* If the versions are equal, it also sums the current flash `[$SA+$CS, +$CL)` and compares with **$CB** (u16 at setup+0x1C). Equal → `41 00` (no update needed), else `41 01`. `$CB=0xFFFF` therefore forces `41 01` unless the sum happens to be 0xFFFF. (H)
* The 0x41 answer is only advisory. 0x42/0x43 work regardless. (H)
* If `$SA+$VS` equals **0x602000A0**, it shows "New Version" + `$VA`. If it equals **0x60000040** (the Boot Program version), it shows **"New Boot Version"** + `$VA`. So Kenwood's loader is built to update the Boot Program too. (H)
* `thd74flash.py flashseg` sends `$VL=vlen` with an empty `$VA`. The loader then compares stale buffer bytes, which ends up harmless ("update required"). (M)

**$CA algorithm** = `c0016d50`: the 16-bit sum of LE u16 words over `[addr, addr+len)` (`len>>1` words). It returns 0 if `addr+len` is beyond the flash map. This matches `sum16le`. (H)

**Address limits: none below.** The only bound is an upper one (`addr+len < flash-map end`, `c0016bf2`/`c0016cf0`; the driver's sector table assumes 512 × 128 KB). `$SA`, `off` and `$EL` are used unchecked. **Erase and write below 0x200000, including the Boot Program at 0x60000000 and FldmLoader itself, are accepted.** Our tool's `MIN_WRITE_ADDR` guard is the only protection, so keep it. (H for the paths read: c0012f08, c0013100, c00130ec, c0016cf0, c0016bf2/c0016c18. The frame parser was not read in detail, M.)

Erase semantics (`c0016cf0`): it erases every 128 KB sector whose **start** lies in `[$SA, $SA+$EL)`. An unaligned `$SA` does not erase the sector that contains it. (H)

**NOR program semantics** (`c0016f1c` word, `c0016fac` 0x25/0x29 buffer program, command addresses 0x60000AAA/0x554): the result is `new & old`. If the new data needs a 0→1 change, it calls the error reporter `c000c3f0` and programs anyway. Depending on CPU state, that reporter can **software-reset the loader** (`c000d0c8` → `c000d27c`) (M). Consequences:
* An overlay only works on erased (FF) or bit-subset data. This is fine for ZZZ/CHECKBYTES right after a FIRMWARE erase.
* `flashseg` re-writes CHECKBYTES and ZZZ over an un-erased FIRMWARE sector. That is safe only if the bytes are identical to what is already there (same `--checkbytes`).

**Boot markers:**
* **FINAL_ZZZ @0x200040** is the only thing the Boot Program checks (section 1.1). The FIRMWARE erase (0x42) clears it, and only the final overlay restores it. An interrupted FIRMWARE flash therefore boots straight back into programming mode. (H)
* A data-segment-only flash does not touch the marker. If it is interrupted, the radio boots the app with partial data. (H)
* **CHECKBYTES @0x200062** is read by neither the Boot Program nor FldmLoader. No literal or base+0x62 access was found (H for the Boot Program, M for FldmLoader). It is also not used by the 0x50 handler. Whether the app reads it is unknown.

## 4. Programming-mode screen (FldmLoader)
* Item table **0xC0010894** (12-byte entries: English ptr, Japanese ptr, 4 layout bytes). The strings are at 0xC0024B4C.. (flash 0x044B4C): 0 "Firmware Programming Mode.", 1 "Current Version", 2 "New Version", 3 "New Boot Version", 4/5/6 version values (placeholders "V-.--.--"/"V-.--.---"), 7 "PROGRAM", 8 "Information", 9 "Completed!!", 10 "Error", 11 "Data Error!!". (H)
* Drawn by `c0010708(item, blank)` and sequenced by `c00105cc(screen)`: 0 = start, 1 = PROGRAM, 2 = Completed, 3/4 = Data Error, 5 = boot version, 6 = new FW version. (H)
* **"Current Version" text** comes from flash **0x602000A0**, but only if the ZZZ marker at 0x60200040 is valid; otherwise it shows "V-.--". It is 9 characters, and the last 4 are dropped if chars 6..8 are "000" (so "V1.11.000" displays as "V1.11", and "V0.01b   " shows in full). (H)
* Japanese strings are used when the hardware variant (`c000ca44`, from GP2[8:5]) is 0 or 1. (M)

## 5. Other findings
* **No serial console.** Neither image references any UART (0x01C42000/0x01D0C000/0x01D0D000). There is no debug or service menu in the Boot Program. (H)
* The only power-on combinations are PTT+"1", the GP2[0] strap, and an invalid marker. (H)
* FldmLoader contains a vestigial model check (`c000eba8`/`c000f884`) against "MNX 5700/5800/5900", "MTKD5888", "PNX 5200/5300/5400" and "PTKD5388". Its EEPROM read is a stub that fills with 0xFF, so it always fails and has no visible effect. (M)
* The app links the same S29GL NOR driver (literals at 0xC0097164.., sector table at 0xC009718x). FldmLoader's software-reset/error path writes reset-reason bytes 0xFFFF1FFF/1FFD (`c000f870`) like the app does. (H)
* The USB strings in FldmLoader are "JVC KENWOOD" and "TH-D74", plus the MatrixQuest USB stack ("MatrixQuestUSB func", CDC task `tCdcEvtChk`). (H)

## 6. Open items
* Physical location of GP2[0] (ball and test pad). The schematic text in `ref/service_manual/sm.txt` does not label it directly.
* What the 0x31 values and the 0xA0 flag mean, and what writes the 0x0A0000-0x155100 record store.
* Whether the app reads CHECKBYTES (0x200062).
* Exact CPU-state condition under which `c000c3f0` resets instead of logging.
