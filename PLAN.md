# TH-D74 Firmware Reverse Engineering & Modification Plan

Target: `TH-D74_V111_E/TH-D74_V111_e.exe` (V1.11, E model)
SHA-256: `e49daee8e34b1fa59470c59a41b3c9e64cd043810f96b36f0992e725322e6582`

## What we already know (verified or from prior work)

| Item | Detail | Source |
|---|---|---|
| SoC | TI OMAP-L138 = **ARM926EJ-S (ARMv5TE)** + C674x DSP | recessim wiki |
| Boot | NOR flash (BGA-64), boot pins strapped for NOR | recessim wiki |
| Memory map | NOR flash at `0x60000000` (EMIFA CS2), DDR at `0xC0000000` | KK4VCZ + OMAP-L138 TRM |
| Flash layout | `0x000000` Boot Program, `0x020000` FldmLoader, `0x200000` main firmware | KK4VCZ (V1.10) |
| Updater | .NET exe; firmware is an ASCII-hex, obfuscated, Intel-HEX-like text blob | DD4CR `cr/thd74` |
| Extraction | Marker `"TH-D74 Firmware Updater"` + 24 → u32 length → text. **Confirmed on V1.11**: offset `0x22462`, 19,544,234 bytes, 434,478 lines | checked locally |
| Obfuscation | Per-line arithmetic stream (`z_ij`), per-section "permute" offsets. Decrypt only in DD4CR code; it is trivially invertible | DD4CR |
| Sections | FIRMWARE `0x200000` (2.5 MB), IMAGE DATA `0x600000`, DATA `0xE00000`, DATA `0x1000000`, FONT `0x1500000`, CHECKBYTES `cd b6` @ `0x200062`, trailer `"ZZzo..(-_- ) EX-4420 2013-04-01"` @ `0x200040` | DD4CR |
| Flash protocol | USB CDC (VID `0x2166` PID `0x600b`), boot with **ON + PTT + 1**, `FPROMOD` = cleartext mode, frames `ab ab …` + sum8 checksum, verbs 0x30/0x40/0x43/0x45/0x50 | DD4CR `flash_update_protocol.md` |
| Useful firmware addrs (V1.10) | string table `0xC000026C`, `localize_string` `0xC0000238`, CAT tables `0xC002A828` / service `0xC006 4EDC` | KK4VCZ |

Note: KK4VCZ mentions Thumb-2, but ARM926EJ-S only supports ARM + Thumb-1. In Ghidra use `ARM:LE:32:v5t`.

Important for safety: **the updater never writes `0x000000–0x1FFFFF`** (Boot Program + FldmLoader). The ON+PTT+1 programming mode lives there, so a bad main firmware should still be recoverable by re-flashing stock. Phase 0 must confirm this before we flash anything.

---

## Phase 0: Safety net (do this before anything touches the radio)

1. Save all radio settings and memories with MCP-D74 and copy the SD card.
2. Practise a **stock** reflash of V1.11 with the official updater, so recovery is known to work on your setup (Windows machine or VM with USB passthrough).
3. Confirm from the protocol capture and code that no segment targets `< 0x200000`. Find where calibration and serial-specific data live (probably DATA `0xE00000` / `0x1000000`) and **never overwrite those** with data from another radio.
4. Hardware fallback, recommended before risky patches:
   - Identify the JTAG pads (pinout image on recessim wiki) and test with an XDS110 or J-Link plus OpenOCD (`ti_omapl138` target config). JTAG lets us dump and rewrite flash and inspect RAM live.
   - Last resort: a BGA-64 flash reader (FlashcatUSB + socket, about $330) or OMAP UART boot via the boot pins.
   - Ideally, get a cheap broken TH-D74 as a test board.

## Phase 1: Extraction & round-trip tooling (`tools/`)

1. Write a clean Python tool, based on DD4CR's GPL-3 code and kept GPL-3:
   - `extract`: exe → text blob → per-section decrypted records → raw `.bin` per section, plus a full 32 MB sparse flash image.
   - Check every record checksum. 100 % passing is our proof the decryption is right for V1.11. Update the version-length discrepancy (9 vs 15).
2. Write `encrypt`/`pack`, the inverse of `z_ij`.
   - **Gate:** extract → pack must reproduce the original text blob **byte for byte**. Nothing moves forward until this passes.
3. Write `repack-exe`: replace the blob in the .NET updater (same length-prefixed slot) so we can reuse Kenwood's proven flasher. Also emit a cleartext-mode payload for our own flasher later.
4. Get V1.10 too (DD4CR's `fw.zip`, or a V1.10 updater) for diffing.

## Phase 2: Static analysis (Ghidra; available locally)

1. Load the FIRMWARE section.
   - Find the real load/run address: the vector table points to `0xC015xxxx`, so the image is probably copied from `0x60200000` to `0xC0000000`. Confirm by finding the copy loop and checking absolute pointers.
   - Add an OMAP-L138 peripheral memory map (SYSCFG, EMIFA, UART, SPI, MMC/SD, McASP, GPIO, PSC) as labelled blocks.
2. Port KK4VCZ's V1.10 labels to V1.11 with Ghidra Version Tracking or BinDiff.
3. Identify the main subsystems:
   - RTOS: likely µITRON from a Japanese vendor. Look for `cre_tsk`/`wai_sem` style call patterns and the task table.
   - libc/libpng (via `png_*` error strings), FAT/SD driver, LCD driver and framebuffer, keypad (LM8325 over I²C), UI menu tables, CAT parser, APRS/KISS TNC, D-STAR, GPS NMEA, Bluetooth.
   - DSP boot/IPC: how the ARM loads C674x code (likely one of the DATA sections). Leave the DSP and AMBE+2 alone at first.
   - Transceiver-board serial link (SCTX/SCRX `B…`/`G…` commands per wiki). This controls tuning and band limits.
4. Integrity checks: find who reads `0x60200062` (`cd b6`) and the ZZzo trailer. Work out whether boot or FldmLoader checksums the image. That decides whether patches need a checksum fix-up.
5. Output: a symbol file (`symbols_v111.txt`) for the patch toolchain.

## Phase 3: First live patch (proof of pipeline, near-zero risk)

1. Patch one string in the localization table, e.g. a menu label, and keep the same length.
2. Repack → flash with the stock updater → verify on the radio → reflash stock to prove recovery.
3. Then a tiny code patch: a new CAT command (e.g. `ZZ`) added to the CAT command table that **peeks and pokes memory**. This gives a live RAM/flash dump over USB without JTAG and is the main debugging tool for everything after this.

## Phase 4: Patch framework (md380tools-style)

- Toolchain: `arm-none-eabi-gcc -mcpu=arm926ej-s -marm` (installed), plus a linker script with firmware symbols from Phase 2.
- Find free space: padding at the end of the 2.5 MB FIRMWARE section, plus unused DDR for `.bss`.
- Hook mechanism: patch `BL`/function-pointer sites (CAT table, menu tables, task entry) to jump into our code. Keep a manifest of patch sites so it can be re-applied to future versions.
- Optional: unit-test hooks with Unicorn emulation of isolated functions. A full-system emulator for OMAP-L138 doesn't exist, so most testing stays on hardware.
- Distribute **patches, not Kenwood binaries**: the user supplies the stock updater and tools patch it locally (the md380tools model). This respects the copyright notice in `Readme.txt` as far as practical.

## Phase 5: Features

Ordered roughly by difficulty. To be chosen by you.

| Feature | Difficulty | Notes |
|---|---|---|
| UI tweaks (labels, defaults, menu items, display info) | Low | Tables plus small hooks |
| Extra CAT commands (memory names, full config R/W, screenshots) | Low–Med | Fills known gaps in the CAT command set |
| Larger/better D-STAR repeater & callsign DB loaded from SD | Med | Reuses existing FAT driver |
| APRS improvements (more message slots, digipeat/filter options, SmartBeaconing tweaks, KISS fixes) | Med | |
| GPS logging enhancements, waypoint/grid display | Med | |
| Scan improvements (priority, custom scan lists) | Med | |
| Extended **receive** coverage | Med–High | Depends on transceiver-board command limits |
| Bluetooth fixes (audio/HFP, BT-KISS) | High | BT stack is likely a vendor blob |
| New digital modes via DSP (e.g. DMR using the existing AMBE+2) | Very high | Needs DSP reverse engineering; long-term research |

Transmit outside amateur allocations should stay disabled. Changing TX limits is a regulatory issue, not just a technical one.

## Open questions for you

1. ~~Which model?~~ **Answered: TH-D74A (Americas).** `_E` = **English** updater (vs Japanese), shared by A and E radios; this is the correct build. The region is presumably selected by factory/destination data stored on the radio, not in this image. Phase 2 should confirm the image contains the A (K-type) band plan, and find where region data lives so we never overwrite it.
2. Do you have a Windows machine or VM for the stock updater, and are you willing to open the radio (JTAG) or buy a donor unit?
3. Which features from Phase 5 matter most to you?

## Immediate next steps

1. Phase 1.1–1.2: build the extractor and the byte-exact round-trip packer for V1.11.
2. Load the FIRMWARE section into Ghidra and confirm the load address.

---

## Progress log

### 2026-11-23: Phase 1 core done (V1.11)
- `tools/thd74fw.py` (`extract` / `repack` / `selftest`). **Selftest passes:** all 434,294 records decrypt with valid checksums, re-encrypt identically, and the rebuilt exe is byte-identical to the original.
- Extracted to `re/v111/`:

  | Section | Flash range |
  |---|---|
  | FIRMWARE | `0x200000–0x480000` |
  | IMAGE_DATA | `0x600000–0x660000` |
  | DATA_00E0 | `0xE00000–0xF00000` |
  | DATA_0100 | `0x1000000–0x1200000` |
  | FONT | `0x1500000–0x15C0000` |
  | CHECKBYTES | `0x200062` |
  | FINAL_ZZZ | `0x200040` |

- DD4CR bug/quirk: in the tiny CHECKBYTES/FINAL_ZZZ blobs, some records' checksum byte is off by a fixed constant. The tool preserves it.
- **CHECKBYTES = `15 bc` in V1.11** (`cd b6` in V1.10), so it is version-dependent, likely a checksum.
  - Not matched by: sum8, sum16 LE/BE, xor16, CRC-16/XMODEM (init 0 or FFFF), CRC-32 halves, over the firmware section alone or all sections combined.
  - TODO (Phase 2): find the verifier, which reads `0x60200062`, either in the main firmware or the FldmLoader (not in the updater).
- Firmware header facts:
  - `0x40–0x63` is `FF` in the image. The ZZzo trailer and CHECKBYTES are written into it separately, likely as a "flash complete" commit marker.
  - `0x80` "EX-4409 Firmware", `0xA0` "V1.11.000".
  - `0xC0`/`0xE0`: copy descriptors (`0x60200000`, `0x61000000`/`0x60600000`, `0xC0000000`, `0x500000`, `0x300000`).
  - Reset vectors point to `0xC015xxxx`, so the **load/run address is `0xC0000000`**. Code ends around offset `0x16DE24`; the rest is FF, about 1.1 MB of free space for patches.
- 184 `$`-prefixed lines in the blob are not yet decoded (`re/v111/dollar_lines.txt`). They are probably the updater's segment script and version strings.
- The V1.10 zip (= DD4CR `fw.zip`) is password-protected. It contains the V1.03/V1.09/V1.10 updaters and USB flash captures (pcapng). Ask DD4CR for the password.

### 2026-11-23: Phase 2 (Ghidra static analysis) — first pass done
Headless Ghidra project at `re/ghidra_proj/THD74_V111` (separate from the user's open GUI projects; those were not touched). Firmware imported as `ARM:LE:32:v5t` (ARM926EJ-S) at `0xC0000000`. Auto-analysis found **6,947 functions**. Scripts in `re/ghidra_scripts/`.

**Load address confirmed.** Header copy descriptor at `0xC00000C0`: src `0x60200000` → dst `0xC0000000`, len `0x500000`. So the NOR firmware section is copied to DDR `0xC0000000` and runs there. Good.

**Tables located in V1.11 (saved to `re/`):**
| Table | Address | Count | File |
|---|---|---|---|
| Standard CAT commands | `0xC002A82C` | 53 | `cat_std_v111.txt` |
| Service-mode CAT commands | `0xC0064F74` | 32 | `cat_service_v111.txt` |
| Localization strings (20B En + 20B Ja, `0x28` stride) | `0xC000026C` | 377 | `localization_v111.txt` |

These match KK4VCZ's V1.10 structure, so his notes port directly. CAT handlers are Thumb (low bit set). The standard table is the **hook point for the Phase 3 debug (peek/poke) command**; English localization strings are the **first-patch target**.

**Region question resolved.** The image contains both `Data For TH-D74A` (`0xC0008158`) and `Data For TH-D74E` (`0xC0008180`), plus `World Region`, `Market Code`, `Destination Select`, and `TH-D74A`/`TH-D74E` at `0xC013941B`. **One binary serves both models; the market/destination is read from data on the radio, not baked into the image.** This confirms the English updater is correct for the A radio.
  - The version/info function `FUN_c0027a50` reads `hdr_version` and flash regions `0x60E00000` and `0x61C00000`. Those flash regions are **not in the updater** → they are per-radio calibration/region data. **Never overwrite them.**

**Checkbyte (`15 bc`) verifier is NOT in this image.** The only true code reference to the checkbyte area is benign info code; the `0xC0150374` hit was a false positive (a glyph/menu `{pair,count}` table, not the flash address). Conclusion: any integrity check lives in the **Boot Program / FldmLoader** (`0x0`–`0x200000`), which the updater never transmits and which we don't have. **This cannot be resolved from the updater alone.**
  - Plan: get the boot/loader code by (a) the Phase 3 peek command once it exists, or (b) JTAG, then find the checksum algorithm. Also: with V1.09/V1.10/V1.11 firmware + their checkbytes we have 3 data points to constrain/brute-force the algorithm offline (needs the V1.10 zip password, or extracting V1.09/V1.10 updaters).

**Remaining Phase 2 work (optional, lower priority):**
- Port KK4VCZ V1.10 symbol names via BinDiff/Version Tracking.
- Identify RTOS, FAT/SD driver, LCD, APRS/KISS, D-STAR paths for Phase 5 features.
- Decode the custom Japanese codepage (not needed for English-only patches).

### 2026-11-23: Checksum investigation — conclusions
**Two independent integrity values exist (from `flash_update_protocol.md`, the V1.10 capture):**
1. **Per-segment checksum** — a field in each verb-`0x40` segment-setup command, "dependent on segment data content". The FldmLoader checks it (verb-`0x41` reply `01` = mismatch/reject). Values seen (V1.10): FIRMWARE segment = **`ab 66 03 1f`** (32-bit `0x1f0366ab`), checkbyte write (`cd b6`) = `ce 36 ce 36` (16-bit `0x36ce` duplicated), ZZzo trailer = `a8 c7 a8 c7` (`0xc7a8`).
2. **The `0x200062` checkbyte** (`cd b6`→V1.10, `15 bc`→V1.11), written as the commit marker. May *also* be verified by the Boot Program at every startup — unknown.

**The updater does NOT compute these.** monodis CIL of the V1.11 exe has only 5 `xor` + 10 shift ops total, no CRC table/loop. So the checksums are **precomputed by Kenwood and stored in the firmware package** (likely the 184 `$`-prefixed script lines in the blob, which use an encoding we haven't cracked and which are NOT z_ij data records).

**Consequence:** patching firmware data and flashing with the **official updater** will send the **stale stored segment checksum** → the FldmLoader rejects the FIRMWARE segment. This fails *safely* (nothing is committed; the radio stays in programming mode), but it means **no firmware patch can be flashed until we can recompute the 32-bit FIRMWARE-segment checksum** — whether we use the official updater or our own.

**Algorithm not yet recovered.** Ruled out by offline sweeps (all fail on the known small pairs and on whole-firmware):
- CRC-16: full 65536-polynomial × init/reflect/xorout sweep — no fit to the two known small pairs.
- Sums (8/16-bit, LE/BE, one's-complement/Internet, Fletcher, Adler), rolling/polynomial hashes `C*M+b` — no fit.
- 20 standard CRC-16 presets, CRC-32 halves — no fit over any of 14 firmware ranges.
- Likely reasons: the field may fold address+data, or be a genuine 32-bit algorithm the small 16-bit pairs can't constrain.

**The decisive unlock: V1.10 firmware DATA.** The doc already gives V1.10's FIRMWARE-segment checksum (`ab 66 03 1f`). Pairing it with the actual V1.10 firmware bytes gives a full `0x280000`-byte matched pair to solve the 32-bit algorithm directly. V1.10 firmware is in the **password-protected `TH-D74_V110E.zip` / DD4CR `fw.zip` / `110e.asc`**. → **Action: get the zip password from DD4CR** (GitHub issue/contact). Alternatively, dump the FldmLoader/Boot code via JTAG and read the algorithm there.

**Chicken-and-egg note:** the Phase 3 peek/poke CAT command would let us dump the boot code to find the algorithm — but installing it requires flashing a patch, which requires the checksum. **JTAG (or the V1.10 pair) breaks this cycle.** So JTAG moves up in priority if we can't get the V1.10 password.

### 2026-11-23: String-patch prep
Pipeline is ready at the data level (`tools/patch_string.py`): edit an English localization entry, repack to a new updater. **Flashing it is gated on the segment-checksum unlock above.** The patched updater is still useful now as a pipeline/round-trip proof and will be flash-ready the moment the checksum is solved.

### 2026-11-23: Older updaters sourced + checksum-storage located (important correction)
**Got V1.03E and V1.08E** from the Internet Archive (`archive.org/details/Kenwood-THD74-Firmware`), unencrypted. Archive holds V1.03–V1.08 only (no V1.09/1.10). `tools/thd74fw.py selftest` passes on both (byte-identical rebuild) → tooling generalises across versions. Saved to `re/archive_fw/`.

**Where the stored checksums live:** differential of the 184 `$` command-script lines across V1.03/V1.08/V1.11 shows they are **identical except for per-segment groups** (indices 12-13, 33-35, 57-59, 81-83, 105-106, 153-154). Each group = one segment's setup command; the version-varying bytes are exactly the data-dependent checksum (+ version string). So the checksums ARE stored here, confirming the updater doesn't compute them.

**Correction to the unlock plan:** the archive versions do **not** by themselves crack the checksum, because we have **no reference checksum value** for V1.03–V1.08. The only known firmware checksum (`ab 66 03 1f`) is **V1.10's** (from the doc), and the archive has no V1.10. To solve the 32-bit algorithm we need a matched (data, checksum) pair, which requires either:
  1. **V1.10 firmware data** → pairs with the doc's known value. The user's locked `TH-D74_V110E.zip` contains `fw110e.json` — a *decoded* capture that would list the checksum in **plaintext** (no exe-cipher needed). This is the shortest path despite earlier preference to avoid the password.
  2. **Cracking the `$`-line cipher** → read stored checksums out of the archive exes directly (self-contained, but the cipher is not z_ij and not single-byte XOR; uncracked so far). Note: z_ij-style additive ciphers cancel in cross-version *differences*, so if the `$` cipher is additive we can get checksum *differences* for free and need only one absolute anchor.
  3. **JTAG** dump of the FldmLoader/Boot code → read the algorithm directly (also breaks the peek-command chicken-and-egg).

**Ruled out this session:** standard CRC-16 (full 65536-poly sweep), sums, Fletcher/Adler, rolling hashes, CRC-32 — none fit the known small pairs or whole firmware. Checksum is custom and/or stored, not a textbook algorithm.

### 2026-11-23: V1.10 obtained; cipher cracked; checksum algorithm still open
**V1.10 updater acquired** (unencrypted `TH-D74_V110_E.zip`), validated genuine (checkbyte `cd b6` matches doc). `thd74fw.py` selftest passes. Firmware extracted to `re/archive_fw/v110_sec/`. We now have 4 full firmware images: V1.03/1.08/1.10/1.11.

**`$`-script cipher cracked (structurally):** it is an **additive, position-keyed stream cipher** (NOT z_ij records, NOT single-byte XOR). Proof: cross-version ciphertext differences are zero on all shared bytes and non-zero only on version-specific tails. Consequences:
- 10-byte `$` lines carry a **4-byte (32-bit) segment checksum** in their last 4 bytes.
- Using V1.10's known firmware checksum (`ab 66 03 1f`, from the doc) as a plaintext anchor, the keystream at those positions is recoverable, letting us decode the other versions' stored checksums.
- Firmware checksum line = `$` index 12 (varies every version, as firmware must); segments unchanged between versions show zero diff (consistent).

**The 32-bit algorithm is NOT identified.** With the confirmed V1.10 pair (firmware ↔ `0x1f0366ab`/`0xab66031f`) ruled out: all named CRC-32 variants (poly/init/reflect/xorout), CRC-16-in-32, sum8/16/32 (LE/BE, word sums), Fletcher-32, Adler-32, xor-word — over 7 ranges. Also **not sum-linear or CRC-linear** (tested via cross-version differences, which would cancel any additive constant/seed). So it is a **custom and likely non-linear** routine. It lives in the **FldmLoader** (flash `0x20000`), which verifies received-segment data — code we do not have.

**Important nuance / possible escape:** the doc only *speculates* this field is a checksum ("possibly checksum or signature"), and the verb-`0x41` reply is documented as a **version** check (`01` = version mismatch). It is **not confirmed that the field is integrity-verified against data at all.** If it isn't, patched firmware flashes without needing the algorithm. This is only testable empirically.

**Decision:** matched-pair cryptanalysis is not converging. Two productive paths:
1. **Build our own flasher** (user's stated preference; Linux/Mac; from DD4CR's `flash_update_protocol.md` + `protocol.py`). Then empirically probe whether the segment-checksum field is verified — safely, since mismatches are rejected non-destructively (nothing commits). This answers the core question AND builds the flasher we need.
2. **JTAG** dump the FldmLoader → read the algorithm directly (also needed as the recovery backstop for own-flasher work).

### 2026-11-23: Linux/macOS flasher built & validated (`tools/thd74flash.py`)
Complete FWPROG-mode client from DD4CR's protocol. **Validated entirely offline (no radio):**
- `selftest` passes: XOR-key formula matches all 3 doc examples; frame bytes match documented `0x30/0xA0/0x31/0x33/0x42/0x45` commands; `0x43` data-packet header correct; encrypted round-trip parse OK.
- **End-to-end proof:** the generated V1.10 FIRMWARE `0x40` setup frame reproduces the documented capture **exactly, byte-for-byte** (address, sizes, segment ID, embedded checksum `ab 66 03 1f`, version string `V1.10.000`, trailing frame checksum `0x11`). So frame construction is correct against ground truth.

**Capabilities:** `selftest`, `detect` (read-only mode probe), `flash` (stock reflash from an extracted sections dir), `probe` (stock data + deliberately wrong `0x40` checksum on the FIRMWARE segment, to learn empirically whether the field is enforced).

**Safety model:** dry-run by default (never opens the port); `--execute` + typed confirmation required to touch hardware; **writes below `0x00200000` refused** (protects Boot+FldmLoader recovery path); `probe` stops before finalizing a segment (nothing commits); `0x50` commit never sent automatically.

**To actually use it, still needed:**
1. Radio physically connected and booted to FWPROG mode (**ON + PTT + 1**); it enumerates as USB CDC serial (VID `0x2166` PID `0x600b`). `pip install pyserial`.
2. Correct segment checksums for a real stock reflash. V1.10's are known (doc) and the flasher reproduces them exactly; other versions decode from the `$` script (method established, firmware line = `$`12, additive cipher).
3. The **probe experiment** to resolve the open checksum question: flash stock FIRMWARE data with a wrong `0x40` checksum and observe whether the FldmLoader rejects it. Rejection ⇒ checksum is enforced (need the algorithm / JTAG). Acceptance ⇒ checksum not verified ⇒ patched firmware flashes freely. Safe either way (no commit on a rejected segment).

**Note:** this protocol has no documented arbitrary-memory *read*, so it can't dump the FldmLoader/Boot code — that still needs JTAG if we end up needing the checksum algorithm.

### 2026-11-23: Hardware handshake SUCCESS + cipher fully validated
**Flasher validated against the real radio.** Radio connected (`/dev/cu.usbmodem834401`, `0x2166:0x600b`), booted to FWPROG mode. `tools/thd74flash.py handshake` (safe: stops before any segment setup, no erase) completed:
- `FPROMOD` accepted (`0x16 0x06`), cleartext mode, xor key 0.
- `0x30` -> OK, `0xA0` -> OK, `0x31` -> `0x32` info reply `0200000000000000020000000000000000`, checksum valid — **matches the documented V1.10 capture byte-for-byte.**
- Confirms cleartext-mode entry, framing, checksums, and XOR all work on real hardware. Nothing erased. (pyserial lives in project `.venv`; run the flasher with `.venv/bin/python`.)

**`$`-script cipher fully cracked & validated.** It is additive with **alternating per-position parity** (even pos: cipher = key - plain; odd pos: cipher = plain + key), constant per-line keystream across versions. Validated independently: the firmware version digits at `$` line 13 decode to exactly `03/08/10/11` for the four versions.

**Stored firmware checksums decoded** (`$` line 12, pos 6-9, wire order; anchored on V1.10 `ab 66 03 1f` from the doc):
- V1.03 `aa 61 02 14` · V1.08 `9e 69 06 0b` · V1.10 `ab 66 03 1f` · **V1.11 `ab 73 f1 10`**

So we can now produce the correct stored checksum for a **stock V1.11 reflash**. (Still TODO for a full stock reflash: decode the other segments' checksums — FONT/DATA/IMAGE + commit markers — the same way; the firmware one is done.) The checksum *algorithm* (for arbitrary patched data) remains unknown — but if the wrong-checksum probe shows the field isn't enforced, we won't need it.

**Open decision:** next hardware step — (a) finish decoding all V1.11 segment checksums offline, then a non-destructive stock reflash to validate the full write path; or (b) the wrong-checksum probe to answer the patching question directly. Both carry erase risk (Windows recovery confirmed available).

### 2026-11-23: Stock reflash blocked on checkbyte; pivot to probe
Decoded/sourced all V1.11 segment checksums EXCEPT the checkbyte commit marker:
- FIRMWARE `ab 73 f1 10` (decoded, reliable; setup frame validates byte-exact vs doc)
- IMAGE_DATA/DATA_00E0/DATA_0100/FONT/ZZZO: byte-identical to V1.10 -> use doc wire values (`c4 0f c4 0f`, `5e 40 5e 40`, `68 fa 68 fa`, `62 af 62 af`, `a8 c7 a8 c7`)
- CHECKBYTE: **unknown** — not stored as a 4-byte tail; only a guess (`16 3c 16 3c` via `0xdata+0x80`, single data point, unverified).
Full doc setup params extracted (addr/xfer/write/segid/voff/vlen/vstr). Note IMAGE_DATA xfer `0x58000`<write `0x60000`; FONT xfer `0xb8000`<write `0xc0000` (transfer < section; rest erased/padded).

**Pivot:** the checkbyte blocker only matters IF checksums are enforced — which is the open question. So the wrong-checksum firmware probe should come first: it either (a) shows checksums aren't verified -> checkbyte irrelevant, patching unblocked, stock reflash trivial; or (b) shows they are verified -> need JTAG for the algorithm. Erases firmware block; recover via Windows (confirmed available). Awaiting user go/no-go.

### 2026-11-23: PROBE RESULT — checksum appears ENFORCED
Ran the firmware wrong-checksum probe on hardware (`tools/thd74flash.py probe --erase`):
- Stage 1 (no erase): `0x40` setup with wrong checksum `ab73f111` -> `0x41` nouns `01` (proceed). Version gate passes even for same-version; no spoof needed. Checksum NOT checked at setup.
- Stage 2 (erase + data): `0x42` erased the firmware block; streamed stock V1.11 firmware (CORRECT data, only the setup's checksum field wrong). **Radio displayed "Error - Data Error!!"** and halted.
- Since the data sent was correct and USB CDC provides transport flow control, the radio most likely computed `ab73f110`, compared it to the declared `ab73f111`, and rejected -> **the segment checksum IS enforced.**
- Caveat: not yet 100% distinguished from a transfer-corruption error. Confirming run = SAME transfer with the CORRECT checksum (`--correct`); if it reports `0x46` accepted, the checksum was the gate (and our write path works). If it also errors, suspect transfer.
- Firmware block is now ERASED/incomplete -> radio needs recovery (Windows updater). FldmLoader (<0x200000) intact, so FWPROG mode still works.

**Implication if confirmed:** patched firmware requires a valid 32-bit segment checksum, whose algorithm is custom, not derivable from matched pairs, and lives in the FldmLoader. -> **JTAG dump of the FldmLoader is the route to the algorithm.** Flasher streaming fixed to continuous/USB-paced (per-packet ack-wait was wrong).

### 2026-11-23: Probe inconclusive; radio needs Windows recovery
Second (correct-checksum) run FAILED at `0x42` erase (timeout, before any data) with the radio again showing "Data Error". This differs from the wrong-checksum run (which erased fine and errored after data). So:
- The clean accept/reject verdict is NOT established — correct-checksum run never streamed data.
- Likely cause: radio is in an error state after repeated partial erases (firmware erased -> boots FWPROG already flagging invalid firmware), and/or flasher flow-control reliability is insufficient.
- **Confirmed:** the radio DOES perform data-integrity checking (rejects bad/incomplete flashes). NOT cleanly confirmed whether it's the 32-bit checksum specifically.
- **Action: recover via official Windows updater** (our reserved backstop). Our own flasher cannot currently restore a bootable image (flow-control issues + unknown commit-marker checksums).

**Next phase recommendation: JTAG.** Gives (a) the FldmLoader/Boot code to read the checksum algorithm directly, and (b) a reliable recovery/debug channel independent of the fragile USB flash path. USB-flash probing has reached its useful limit.

**Flasher status:** handshake/setup/erase/stream all functional and validated against doc; data-transfer flow control needs real work (periodic-ack cadence unknown; per-packet wait and naive continuous blast both had issues). Recovery-to-bootable also blocked on commit-marker (checkbyte) checksum.

### 2026-11-23: Offline checksum attack — progress + wall
- Assembled 8 versions (V1.03-08,10,11); decoded each firmware checksum from the `$` script (line 12) using the validated cipher. 8 candidate matched pairs.
- Confirmed NOT: standard CRC-32 (12-poly difference sweep), sum8/16/32 (LE/BE), Fletcher, Adler. The V1.10 low-half == sum16le turned out to be a 1/65536 coincidence (no other line/version reproduces it).
- It is most likely a **non-standard CRC-32** (custom polynomial). Reversing it from the 8 pairs is the right method but:
  - `reveng` (purpose-built CRC reverser) can't be auto-downloaded/compiled here (blocked).
  - Pure-Python polynomial GCD is intractable: every version differs across the WHOLE firmware (no narrow diffs), so codeword-difference polynomials are ~21M bits; GCD times out.
- **Confidence caveat:** only V1.10's checksum (`ab66031f`) is rock-solid ground truth (from the DD4CR capture). The other 7 are decoded and unconfirmed; if line 12 isn't the checksum field, they're wrong and reveng would find nothing.

**Realistic paths (no JTAG):**
1. Build `reveng` (user runs it — their machine) on the 8 firmware+checksum codewords; it searches all CRC polynomials efficiently in C. Best shot.
2. Get more GROUND-TRUTH checksums to de-risk: DD4CR's decoded captures `fw103e.json`/`fw109e.json` (in the password-locked zip) hold real V1.03/V1.09 checksums.
3. A single destructive radio experiment to confirm V1.11's real checksum (vs our decoded `ab73f110`).

### 2026-11-23: *** CHECKSUM SOLVED *** (via TH-D75 sibling RE)
The user pointed to github.com/swiftraccoon/thd75-fw (TH-D75 = D74's successor, shared firmware structure). Its `kex.py::firmware_checksum` and `flash/segments.py` gave the complete, confirmed recipe:

**The `0x40` setup "checksum" field is TWO u16s: `[$CB][$CA]` (little-endian each).**
- **`$CA` (expected_after_checksum) = `sum16le(segment image padded with 0xFF to the erase span) & 0xFFFF`** — the value the radio verifies after flashing. THIS is the algorithm.
- **`$CB` (expected_before_checksum)** = sum16le of the CURRENT on-radio image (compatibility gate); **set to `0xFFFF` to force the update** (wildcard, per `for_flat_image`).
- Finalization overlays (CHECKBYTES @0x200062, FINAL_ZZZ @0x200040): set **`$CL`(checksum_length)`=0` to SKIP verify** and `erase_length=0` (program 0xFF→value, no erase). Their special checksum is never needed.

**VALIDATED against all 5 V1.10 data segments** (not just firmware): sum16le(padded) == doc `$CA` for FIRMWARE(`1f03`), IMAGE_DATA(`0fc4`), DATA_00E0(`405e`), DATA_0100(`fa68`), FONT(`af62`). 5/5 exact.

**Consequences:**
- Earlier probe "Data Error" explained: I sent a bogus `$CA` (`ab73f111`/decoded `ab73f110`); real V1.11 `$CA`=`sum16le(V1.11)`=`0x244b`. The `$`-script decode of per-version checksums was wrong/irrelevant — we COMPUTE `$CA` directly now.
- **PATCHING IS UNBLOCKED.** For any (patched) firmware: `$CA = sum16le(image padded to 0x280000)`, `$CB=0xFFFF`, flash. No JTAG, no algorithm mystery.
- D74 descriptor layout already known from the doc; D75 field names ($SA/$DL/$EL/$TT/$ET/$CB/$CA/$CS/$CL/$CT/$VS/$VL/$VA) map onto it.

### 2026-11-23: Flash validation — checksum PROVEN, but hand-rolled flasher unreliable
- `flashstock` with the CORRECT `$CA`=`0x244b` still hit "Data Error" — but at chunk 0 (during streaming), NOT at the `0x45` verify. So this is a streaming/flow-control bug, not the checksum.
- Root causes (from D75 `flash/` code): the loader's ACK policy is mode-dependent (`BAUD_AND_ACK` 0x33). The D75 hardware-PROVEN profile = per-packet ACK (ack_each=1), 256-byte chunks, with `END_TRANSFER` (0x44) before VERIFY. My flasher used ack_each=0 + 1024-byte chunks + no 0x44 — mismatched the loader.
- Radio erased again; recover via Windows.

**Conclusion:** the hard problem (the checksum) is SOLVED and validated in software (5/5 V1.10 segments == sum16le). The remaining work is purely reliable DELIVERY. Two robust options instead of debugging the hand-rolled flasher:
1. **Patched official updater (recommended):** patch the firmware DATA records (thd74fw.py) AND re-encrypt the `$`-script `$CA`→sum16le(patched) and `$CB`→0xFFFF (cipher is cracked). Run the OFFICIAL Windows updater — vendor-reliable streaming, built-in recovery. Delivers a real modified-firmware flash without my flasher's bugs.
2. **Adapt the D75 proven flasher** (`swiftraccoon/thd75-fw flash/`) for the D74 field layout — more work, native Linux/Mac, but robust.

### 2026-11-23: *** FIRST SUCCESSFUL FLASH FROM LINUX/MACOS *** 
Full `flashstock` of stock V1.11 SUCCEEDED on hardware:
- FIRMWARE segment streamed (10240 x 256B chunks), then **`0x46 nouns=00` — FIRMWARE VERIFIED OK**. This proves `$CA = sum16le` is correct on real hardware.
- CHECKBYTES + FINAL_ZZZ overlays written; COMPLETE_UPDATE (0x50) sent. "DONE."

**The winning recipe (all required):**
1. ENCRYPTED mode (never cleartext) — firmware has 49 raw `0d0a` that break cleartext framing.
2. Auto-select a magic whose XOR key has **0 CRLF collisions** in the transmitted stream (k=0x57 / "gd" magic for V1.11).
3. `0x33` BAUD_AND_ACK = **`0a 01`** → **ack-each-packet mode** (per-chunk ACK = flow control). ack=0 blast overflows; too-slow gaps underrun.
4. **256-byte** SEND_CHUNK, wait for ACK (through BUSY) after EACH.
5. `$CA = sum16le(image padded to erase span)`, `$CB = 0xFFFF` wildcard.
6. Overlays: `$EL=0`, `$CL=0` (skip verify), data carried in nouns.
7. No baud switch needed (USB CDC ignores it).

**Known issues / TODO:**
- SLOW (~45 min): `recv()` calls `read(64)` which blocks the full 0.3s timeout per ACK. Fix: read `in_waiting` bytes, don't block for 64. With that + larger chunks (1024), expect a few minutes.
- `0x50` COMPLETE ack came back verb `0x41` not `0x06` — flash still completed; investigate.
- Awaiting confirmation the radio boots normally after this stock reflash.

### 2026-11-23: Radio BOOTS after macOS flash — full success + flasher sped up
- User confirmed: after the macOS `flashstock`, the radio **boots normally into working V1.11**. End-to-end pipeline proven: decrypt -> compute sum16le checksum -> flash (encrypted, clean key, ack-each-packet, 256B chunks) -> verify -> boot. No JTAG, no Windows.
- **Speed fix:** `recv()` now reads `in_waiting` (or 1) bytes instead of `read(64)`, which was blocking the full 0.3s serial timeout per ACK (~0.3s x 10240 ≈ the whole 45 min). Expect <1 min now. `--chunk` configurable (default proven 256).

**STATUS: the project's core goal is achieved** — we can decrypt, modify, re-checksum, and flash TH-D74 firmware from macOS/Linux. Remaining: build real feature patches (the fun part), using the patch targets already mapped (localization strings @0xC000026C, CAT table @0xC002A82C, etc.) + `tools/patch_string.py` + `thd74fw.py repack` + `thd74flash.py flashstock`.

### 2026-11-23: *** FIRST CUSTOM MOD CONFIRMED ON HARDWARE ***
User confirmed the radio's main menu now shows **"Config (MOD)"** (was "Configuration"). Full modification pipeline proven end to end:
  patch firmware .bin -> thd74flash computes new $CA=sum16le(patched)=0x6e4f -> flash -> radio VERIFIES (0x46 nouns=00) -> boots -> mod visible.

**PROJECT GOAL ACHIEVED.** We can decrypt, modify, re-checksum, and flash TH-D74 firmware from macOS/Linux with no JTAG and no Windows. Complete toolchain in `tools/`:
  - `thd74fw.py` — extract/repack updater (byte-exact)
  - `patch_string.py` — edit the 377 localization strings
  - `thd74flash.py` — flash (detect/handshake/flashstock/probe/diag)
All findings, the checksum algorithm, the flash recipe, and patch-target addresses are documented above.

**Future feature ideas (now unblocked):** UI/string tweaks, extra CAT commands (add to table @0xC002A82C), SD-loaded repeater/callsign DB, APRS tweaks, scan improvements, GPS logging, etc. Build patches against the mapped targets, flash with flashstock.

### 2026-11-23: Flasher speed + 0x50 ack FIXED
- **Speed: ~45 min -> ~20s.** Root cause was `recv()` doing `read(64)` which blocked the full 0.3s serial timeout per ACK; now reads `in_waiting` (or 1) bytes. (Tried 1024B chunks for extra speed but the radio won't ACK >256B in ack-each mode — ack-each is coupled to 256B chunks. Reverted to 256.)
- **0x50 ack:** overlays now read their data ACK (0x06) after the 0x43 write, so the RX buffer stays in sync; COMPLETE_UPDATE (0x50) now returns the real `0x06` OK (was a stale `0x41`). Overlay setups ACK 0x41, overlay data ACKs 0x06, firmware verify 0x46 nouns=00 — all clean.
- Full flash log: erase + 10240x256B stream + verify + 2 overlays + complete, ~20s total.

### 2026-11-23: DSP CODE CRACKED OPEN (C674x)
- **DATA_00E0 (0xE00000, 1MB) = the C674x DSP firmware.** Loads/runs at **0x11800000** (confirmed: all branch targets land in 0x11800000-0x118fffff). Starts with the DSP reset/boot: clear IER/CSR, set stack B15=0x11833334, data-page B14, clear FADCR/FMCR, branch to C runtime.
- **DATA_0100 (0x1000000, 2MB) = data** (monotonic offset table + waveform-like bytes — likely voice prompts/audio tables), NOT DSP code.
- Tooling: installed **geepot/ghidra-c6000** v1.3.0 (Apache-2.0) into Ghidra 12.2 Extensions; `C6000:LE:32:default` disassembles the DSP cleanly. Ghidra project `re/ghidra_proj/THD74_DSP`, DSP imported at 0x11800000.
- ARM<->DSP interface (from ARM side): DSP powered via PSC1; ARM signals DSP by `*CHIPSIG(0x01C14174) |= 8` (FUN_c00a6dce); shared RAM at 0x80000000 (182 refs) carries the data; ARM maps DSP L2 via MMU (table @ 0xc00e8130).
- This is the prerequisite for any new-mode work (demod/vocoder). Next: map the DSP's signal-processing routines (demod per mode, AMBE+2 chip interface, the shared-RAM IPC command structure).

### 2026-11-23: DSP exploration — summary + new-mode implications
- DSP (DATA_00E0 @ 0x11800000, 1MB) disassembles cleanly with ghidra-c6000. Contains a TI runtime (exception handler: "Internal exception: IERR=0x%x" + A0-A31/B0-B31 register dumps) and numeric signal-processing code (no mode/codec text strings — stripped math code). 325 strings total, mostly binary.
- **DSP is patchable via our existing pipeline:** it's in flash section DATA_00E0, which `thd74fw.py` extracts and `flashstock` flashes; its segment checksum is sum16le like the others. So DSP modifications are technically deliverable.
- **New-mode feasibility (for P25 etc.):** the DSP does the real-time demod + talks to the AMBE+2 chip. Adding a mode = writing C674x DSP code + hooking the RX sample path + ARM IPC. Major effort. P25 Phase 2 still gated by RX modulation (H-DQPSK) regardless of DSP. Next deep-dive to answer feasibility: find (a) where the DSP reads RX baseband/IQ samples and what demod it runs (FM/GMSK), (b) the AMBE+2 chip interface, (c) the shared-RAM(0x80000000) IPC command structure.

### 2026-11-24: DSP signal-path mapping — findings so far
**Tools added:** `tools/c6k_consts.py` (recover MVK/MVKH 32-bit constants -> peripheral histogram), `tools/c6k_calls.py` (C6000 CALLP/B targets -> function seeds), Ghidra scripts `C6kSeedDecomp`, `C6kWindow`, `PeriphRefs`, `CallersDecomp`.
**DSP image layout:** file 0x00000-0x1FFFF = L2 code (correct at 0x11800000; 804 fns seeded); 0x20000-0x3FFFF = L2 data/bss; 0x40000+ = 2nd code region NOT at a flat L2 address (no constant points into 0x11840000+) — DDR section or overlays, TBD; C-init table @ file 0x84018 (63 recs, inits L2 data 0x1182f750+ AND shared RAM 0x8000xxxx). DSP runs **TI SYS/BIOS** (self-linked list heads). Compact 16-bit packets break single-step disassembly (`??`).
**Vocoder:** Kenwood Readme: AMBE+2 is "embedded in the firmware" -> almost certainly DVSI software on the DSP, NOT a separate chip.
**ARM I/O (Ghidra-resolved):** I2C0 driver (6 fns; codec/keypad-expander control), UART0/1/2 (DMA TX via EDMA ch 9/13/31, bufs @0xC3E20000; = transceiver board / GPS / BT), EMIFA CS4 0x64000000/0x65000000 (parallel LCD cmd/data; on-chip LCDC unused), EDMA CC1 for MMCSD1 (SD), USB0, TIMERs, PSC, CHIPSIG. **No McASP / McBSP / uPP use by ARM or DSP** (DSP's lone "McASP" hit was data).
**ARM->DSP IPC:** mailbox @0x80000000. `FUN_c00a6bfc` = send: wait bit7 clear, header `[len:8][b2:8][b1:8]..[type:4]`, payload, D-cache clean, set bit7, `CHIPSIG|=8`. 20-byte messages via ring queue (`FUN_c00a6b94` send/enqueue, `FUN_c00a6e88` drain, 20 slots). DSP->ARM: CHIPINT on ARM IRQ 29/30 (`FUN_c00a6db0`).
**DSP command set (37 builders, `FUN_c00a6b38(&p, CLASS, CMD, LEN)`):** class0 {10,11,12:1}; class1 {1:2,4,5,6,7,8,9,10:1,11:1,12:1,14:1,15:1,16}; class2 {0,1:1,2,3:1,4:1,5:1,6:1,10,11:4,20,22}; class3 {0,1:1,10,20}; **class4/5 = same set selected by 0/1 arg** {0,1,10,11,12:1,20:1} -> likely band A / band B (dual receive). Meanings TBD (need caller context).
**Sample path candidate: SPI0.** `FUN_c00e8b50`: EDMA ch14 (SPI0 RX: SPIBUF -> buf, 16-bit, BCNT words, TCC14) + ch15 (buf -> SPIDAT0, 16-bit) full-duplex one-shot blocks, ARM-region interrupt. Either PCM codec (mic/spk) or baseband IC (RX samples/TX mod). Deciding which = the P25 feasibility answer.

### 2026-11-24: DSP SIGNAL PATH — COMPLETE (RE + Kenwood service manual)
Service manual: `ref/service_manual/THD74E_SM.pdf` (archive.org), text in `sm.txt`.
**Block diagram (IC702 = OMAP-L138 @139.2 MHz; IC705 32MB NOR; IC701 64MB mDDR):**
- **McASP0 (x2 serializer groups) <-> IC707 CODEC** (+ FM-tuner IC674 digital audio `TU_AUD_DI`, + BT audio `BT_AUD_DI/DO`). Shared I2S clocks `AMCLK/BCLK/WCLK`; codec data `AUD_DO/AUD_DI`. **= the sample path.**
- **SPI1 -> /CODEC_CS** (codec register control).
- **SPI0 -> IC725 16-ch 8-bit ADC (/EVCS) + IC671 8-ch 8-bit DAC** (control voltages, metering, APC, VCO_MOD/TCXO trim). These are the 2 SPI0 chip-selects found in RE (CS0/CS1 msg bus).
- **UART0/1/2 -> IC661 sub-MPU (PLL + IF-IC control), IC935 GPS/BT, PC port.**
- IC281 = Band A IF IC, IC284 = Band B IF IC, IC364 PLL, IC730 I/O expander, IC880 AF PA, IC881 MIC amp, IC720 MOD amp/DAC.
**RX chain:** both bands double-superhet (1st IF 57.15/58.05 MHz, 2nd IF 450 kHz) with **FM detection in the analog IF ICs** -> `AFA` / `AFB_FM` -> codec -> McASP -> DSP (dual channel = DSP cmd classes 4/5). **Band B only**: AM/SSB/CW triple-superhet, **3rd IF 10.8 kHz fed raw to the codec** (`AFBS`) -> DSP does AM/SSB/CW demod + "IF DSP" filtering. Channel selectivity -6 dB >=12 kHz, -50 dB <=30 kHz. DV spec: GMSK 4.8 kbps through the FM path.
**DSP side confirmed:** DSP programs McASP0 (4 `MVKH 0x01D0` sites missed by pair-scan because low half is zeroed with short MVK/ZERO) and EDMA PaRAM with McASP as SRC + **link sets 32/33 (ping-pong)** at 0x11807294 -> continuous sample DMA into DSP buffers.
**TX chain:** mic -> IC881 -> codec -> McASP -> DSP (pre-emph, tones, DTMF, 1200/9600 data, DV GMSK mod) -> McASP -> codec/IC720 DAC -> IC671 -> modulator.

### P25 FEASIBILITY (grounded)
- **P25 Phase 1 (C4FM) RX: FEASIBLE IN PRINCIPLE.** C4FM is designed for discriminator reception; the DSP already gets discriminator audio for both bands and demodulates 4800-baud GMSK (D-STAR) from it — same symbol rate. Needs: C4FM symbol recovery + P25 NID/FEC/framing (port RadioFoundry core/p25, MIT) + **software IMBE** decoder (RadioFoundry/mbelib) in C674x code + IPC cmds + ARM UI. Possible on either band.
- **P25 Phase 2 (H-DQPSK TDMA): NOT physically ruled out on Band B** — unlike RadioFoundry's DMR radios, the TH-D74 digitizes a real **10.8 kHz IF** (AM/SSB path) -> DSP can derive I/Q. Conditions to verify: (1) codec sample rate on that channel >= ~34 kHz (10.8 kHz IF + ~12 kHz signal), (2) AM-path analog BW ~12 kHz (spec suggests yes), (3) vocoder: P2 = AMBE+2 half-rate — Kenwood's DVSI build may be D-STAR-rate only; open decoders (mbelib) exist but licensing/patent caveats, (4) CPU: C674x @139.2 MHz (chip rated 456 MHz).
- **Trunking idea:** P25 P2 systems usually carry an FDMA (C4FM) control channel -> Band A (FM path) follows control channel while Band B (IF path) demods the TDMA voice channel. Retune latency via sub-MPU UART TBD. Simulcast CQPSK/LSM control channels are harder via discriminator.
- **Legal:** RX of unencrypted P25 = scanner use (generally legal in US); never decode encryption; TX only where licensed (amateur bands).

**Next to firm up:** (a) McASP + codec config (sample rate, channels) from DSP McASP init / ARM SPI1 codec writes; (b) locate DSP FM/DV demod chain consuming the McASP ping-pong buffers (= hook point); (c) find DVSI vocoder in DSP + supported rates; (d) C674x toolchain (TI CGT or GCC c6x) for new DSP code.

### 2026-11-23: STEP 1 DONE — sample rate = 48 kHz (proven 3 ways)
Tooling: **binutils tic6x objdump** (`brew install binutils`; `/opt/homebrew/opt/binutils/bin/objdump -D -b binary -m tic6x -EL --adjust-vma=0x11800000`) decodes C674x compact/header fetch packets correctly — ghidra-c6000 does NOT (source of all `??`). Full L2 listing: `re/dsp_objdump.txt`. New tools: `tools/c6k_trace.py` (straight-line C6x emulator that resolves MMIO stores), `tools/fs_fingerprint.py`, `tools/prop_table.py`.
Memory map addition: **DSP file 0x40000+ = shared RAM 0x80000000+** (86/86 code refs land on real data).
1. **McASP0 init @0x11812900** (DSP): RFMT/XFMT=0x80F0 (32-bit slots, MSB first), AFSxCTL=0x112 (2-slot I2S, word FS, internal FS), ACLKXCTL=0xA3 (BCLK=AHCLK/4, sync RX/TX), **AHCLKXCTL=0 → AHCLK is external input (AMCLK)** ⇒ fs = AMCLK/256. Serializers: RX AXR0/AXR4/AXR12 (codec, FM tuner, BT), TX AXR1/AXR14. RTDM/XTDM=3 (L+R).
2. **Schematic:** `AMCLK 12.288MHz` (generated on TXRX board next to TCXO/IF_LO_REF/460.8 kHz) ⇒ **fs = 48 000 Hz**, 24-bit codec in 32-bit slots.
3. **CTCSS detector @0x11813100**: phase step = tone*0.1*0.0070685833 = 2π/888.89 → 48000/54 (i.e. 48k ÷6 → 8k ÷9).
EDMA @0x118071a0: RX PaRAM0 (McASP evt 0) SRC=0x01D02000, A=4,B=3 serializers,C=48 → links 32/33 ping-pong; TX PaRAM1 B=2, C=48, links 34/35. ⇒ DSP block interrupt every 24 stereo frames = **0.5 ms**.
Codec IC707: stereo ADC with input mux (IN1L/IN2L/IN1R/IN2R), controlled over **SPI1 (SCK1/SDO1/SDI1, /CODEC_CS)** — no SPI1 base literal in ARM or DSP image, so codec setup is elsewhere (bit-bang/GPIO or table-built); not needed for fs.

**Consequence for P25 Phase 2 (Band B 10.8 kHz IF into a 48 kHz ADC):** IF occupies ~10.8±6 kHz = 4.8–16.8 kHz < 24 kHz Nyquist → a full 12.5 kHz channel fits digitally. P25 P2 downlink H-DQPSK = 6000 sym/s, RRC α=0.2 → ~7.2 kHz occupied; radio already offers AM DSP filters up to 7.5 kHz, so the analog 450 kHz/10.8 kHz chain passes ≥7.5 kHz. Remaining unknown: exact analog IF filter width in AM mode (450 kHz ceramic on Band B) — measure on hardware or read from schematic filter part (CF on TXRX board).
Codec mux implies: Band A = discriminator audio (FM), Band B = AFB_FM or AFBS IF depending on mode → **Band A on C4FM control channel + Band B on IF for TDMA voice is physically consistent.**

### 2026-11-23: STEP 2 (DSP processing chain) + vocoder identification
**DSP memory map (complete):** file 0x00000-0x1FFFF = L2 code @0x11800000; 0x20000-0x3FFFF = L2 data; **0x40000-0x5FFFF = shared RAM @0x80000000** (code 0x80002000-0x8000C000 + data/tables, e.g. CTCSS x10 table @0x8000cbd8); **0x60000-0x85FFF = DDR @0xC2000000 = AMBE vocoder** (code + Q11 codebooks + C-init @0x84018); 0x86000-0xFFFFF zero (free?). Listings: `re/dsp_objdump.txt`, `re/dsp_shram_objdump.txt`, `re/dsp_ddr_objdump.txt`. L2 reaches far code via 69 `mvk/mvkh/b b10` trampolines @0x1181f5c0-0x1181fea0. DP(B14)=0x11833808.
**Real-time chain:** McASP0 → EDMA (TCC0, region 1) → ISR 0x1181b0c0 (IPR/ICR, calls fn ptr @0x118286e8 = 0x1181c960) → Swi_post(0x11817000) → **Swi body 0x11814e20 every 0.5 ms (24 frames @48k)**:
  mode=0x11813300() (255=idle); pp=0x1181caa0() (PaRAM0 LINK==0x4400?); **RX unpack 0x11812d00** (bufs 0x118289F0/0x11828C30, 6 words/frame [AXR0L,AXR4L,AXR12L,AXR0R,AXR4R,AXR12R] → 6 channel ptrs @struct 0x118273F0+0..20 = ch0/1 AXR0 L/R, ch2/3 AXR4, ch4/5 AXR12; ptrs set at runtime);
  shared-RAM stages 0x80006640, 0x80005ee0, 0x80002aa0 (ARM mailbox 0x80000000), 0x80003460, 0x80005da0, 0x80006180; 0x11808da0;
  if byte 0x11826712==0: 0x1180ecc0, 0x1181e040, **0x11805700 (big fixed-pt)**, **0x1181b5c0 = D-STAR RX** (0x1180b9e0 run on per-band objects **0x11821170 (band?) and 0x11823C38** → 0x118077e0 → sync detectors: frame sync 0xAAB468 @0x118000c0/0x11808340, hdr sync 0x7650 @0x11807ae0), **0x1181e540 = D-STAR TX** (0x1180bbe0 → 0x1180d620 → 0x11812c00 → 0x118018a0 hdr sync), 0x118047c0 (float); else 0x1180b5a0 (float, analog-only path?);
  **TX pack 0x11815120** (bufs 0x118286F0/0x11828870, 4 words/frame from ptrs @struct+24..36).
**Vocoder = DDR blob**, API task 0x11818260 (Mailbox pend; msg 6 → 0xC2024FC0 enable/select table; msg<6 → table @0xC2025A78[sub](payload): 0xC2024C00, 0xC2024680 (uses 72,160 = frame bits/samples), 0xC2024A80, 0xC2024E40, 0xC2024EC0, 0xC20248C0). Init via 0x1181fbe0 → 0xC2021B60 from audio init 0x118166a0.
**Codebook fingerprint (`tools/codebook_match.py` vs mbelib):** D-STAR AMBE 3600x2400 tables PRBA24/PRBA58/HOCb5-8 present as Q11 s16 @file 0x7edd8.. ; **AMBE+2 3600x2450 (DMR/P25P2/NXDN/YSF) tables ABSENT; IMBE ABSENT.** ⇒ any DMR/P25 voice needs our own vocoder (mbelib decode port).

### 2026-11-23: PIVOT → DMR first (P25 Phase 2 tabled by user)
DMR = 4FSK ±1944/±648 Hz, 4800 sym/s, 2-slot TDMA (30 ms bursts), AMBE+2 3600x2450. RX via FM discriminator is standard (DSD). Fits TH-D74: 48 kHz = 10 samples/symbol on discriminator audio of either band, same slot in the chain as the per-band D-STAR RX objects.
Plan: (1) resolve runtime pointers (init of 0x118273F0 table + per-band objects; which AXR/slot = band A/B discriminator); (2) toolchain for C674x (TI CGT or GCC c6x) + linker script targeting free DDR (file 0x86000+ if loader copies whole DATA_00E0 — verify ARM loader length) ; (3) first DSP patch = harmless observable change (e.g., CTCSS table entry) to validate DSP patch→flash loop; (4) DMR RX: 4FSK symbol recovery + sync (BS/MS voice/data sync 48-bit) + slot/CACH/EMB + BPTC/Golay FEC + mbelib-style AMBE+2 decode → PCM into the band's audio channel; ARM: mode select + display (IPC cmd); (5) TX later (needs AMBE+2 encoder + TDMA burst keying — open question).
**Reference added:** `ref/LA3QMA_TH-D74/` (github.com/LA3QMA/TH-D74-Kenwood, CAT command docs, fw V1.10). Key: **`IO p1` / menu 102 USB audio output: 0=Off, 1=IF, 2=Detect**; `SH` filter widths (AM high-cut up to 7.5 kHz); `MD` modes 0..9 (FM,DV,AM,LSB,USB,CW,NFM,DR,WFM,R-CW).
⇒ The DSP already streams the band-B **detector (discriminator) output** and **raw IF** to the ARM/USB audio. (a) That stream is the natural DMR hook point inside the DSP. (b) **Stock-firmware feasibility test:** set IO 2 (Detect), tune a DMR repeater, record USB audio on the Mac → analyse the 4FSK eye/deviation/symbol timing (and IO 1 = IF to measure the real analog IF bandwidth for P25 P2 later).

### 2026-11-23: Radio set up for user's MMDVM hotspot (DMR RX test rig)
Hotspot: TX 438.725 MHz / RX 433.725 MHz (duplex). Via CAT (`tools/thd74cat.py`, port /dev/cu.usbmodem*):
- Memory **467** = 438.725, shift Down 5.000 MHz (TX 433.725), FM, 25k step, no tone (`ME 467,...`). (CAT `VM`/`MR` set refused on V1.11 → recall manually.)
- **Band B VFO** = same (`FO 1,0438725000,0005000000,8,8,0,0,1,0,0,0,0,0,2,08,08,000,0,CQCQCQ,0,00`); previous VFO B was 445.500 FM simplex.
- `BC 1` (band B = PTT/ctrl), `IO 2` (USB audio = Detect). Was: BC 0, IO 0.
Mac sees radio USB audio as AVFoundation device **[1] "ADC stream IN"** (1 ch, 48 kHz; verified silent with IO 0).
`tools/dmr_probe.py record SECS [out.wav]` → RRC matched filter + DMR sync search + eye stats; self-tested (synthetic 100/100 bursts, eye σ 0.17; noise → no false hits). First live try: hotspot idle, no DMR. Need hotspot to TX (BM static TG or MMDVMHost DMR beacons).

### 2026-11-23: DMR RX PROVEN on stock hardware + D-STAR hotspot setup
**Hotspot DMR beacon capture** (`captures/hotspot_beacon1.wav`, 116 s, band B FM 438.725, IO 2 Detect): 278 DMR syncs on 30 ms grid (276 "BS data" = idle/beacon bursts ⇒ **discriminator polarity NORMAL**), correlation mean 0.989 / min 0.965, per-burst fitted residual σ 0.287 symbol units (~11 dB symbol SNR, raw SER ~1e-4 with crude integer timing). ⇒ TH-D74 FM detector output is good enough for a DMR demodulator.
CAT lessons: **IO 1/2 (IF/Detect) forces single-band B; while on, BC/MD for band A are refused (`N`)**. `MD 0,7` refused, but **`VM 0,3` enters DR mode** (then MD 0 → 7). CAT cannot select DR FROM/TO repeaters (keypad only: FROM via Repeater List / TX History / Direct Input(RPT1); manual 16-7). Band A DR FROM was 147.290 MHz.
Current radio state: IO 0, BC 0 (band A ctrl), DL 1, band A DR, band B VFO 438.725 FM −5 MHz, mem 467 = hotspot FM.
To return to DMR capture: `IO 2` needs band B as control first: `BC 1` then `IO 2`.
Manual: `ref/thd74_manual/thd74ae_manual.pdf` (+ manual.txt).

### 2026-11-23: ARM DSP LOADER (FUN_c00a68a8) — DSP patching is unconstrained
- Holds DSP in local reset (PSC0 MDCTL15 0x01C10A3C bit8), KICK-unlocks SYSCFG, **HOST1CFG(0x01C14044) = 0x11800000** (DSP boot addr), enables LPSC15, waits MDSTAT.
- Image base from getter 0xc0027a70 → **0x60E00000** (flash 0xE00000; alt 0x61C00000 compiled out).
- Copies: **0x40000 → L2 0x11800000**, **0x20000 → shared RAM 0x80000000**, **0xA0000 → DDR 0xC2000000** (= file 0x60000-0xFFFFF, the entire remainder). **No checksum/signature.** (A debug path fills memory with a pattern instead if byte [0xc235d98a]==0.)
- ARM memory: MMU maps 0xC0000000-0xC3BFFFFF; ARM region table @0xc001c3a8 ends a pool at 0xC2000000; ARM .data/.bss pointers start at 0xC2200000. ⇒ **0xC2026000-0xC20A0000 (~488 KB) = free DSP DDR, loaded at boot** → home for DMR code/data.
**Correction:** earlier note (line ~149) calling 0x60E00000 per-radio calibration is WRONG — it is DATA_00E0 (DSP image), shipped in every updater. (0x61C00000 remains unknown/untouched.)
**DSP flash path ready:** `tools/thd74flash.py flashseg --segment DATA_00E0 --image <1MB> [--port P --execute]` (same proven sequence as flashstock; refuses <0x60200000). Stock DATA_00E0 reproduces doc $CA 0x405e. First test image `build/dsp_null_v0.bin` = stock + 64-byte ASCII marker @file 0x86000 (DDR 0xC2026000, unreferenced) → $CA 0x1fd9. Recovery if anything goes wrong: `flashseg` with stock `re/v111/02_DATA_00E0_00e00000.bin`, or Windows updater.
**2026-11-23: FIRST DSP FLASH OK** — `flashseg DATA_00E0 build/dsp_null_v0.bin`: 4096×256B chunks, 0x46=00 (verified $CA 0x1fd9), overlays ACK, 0x50 → 0x06. Awaiting boot check.
**Boot check PASSED** after DSP null-patch flash: radio boots, CAT OK, settings intact; Detect-path capture (`captures/post_dspflash.wav`) 1033 DMR syncs (985 BS data, 48 BS voice = live traffic), corr 0.988, σ 0.291 — identical to pre-flash ⇒ DSP image modify→flash→run loop VALIDATED. Radio restored to IO 0 / BC 0 (band A DR).

### 2026-11-23: First functional DSP patch (USB-audio 2 kHz test tone) + toolchain
- **Toolchain:** binutils 2.47 `--target=tic6x-elf` built into `toolchain/bin/` (as/ld/objcopy/objdump). Assemble `-mlittle-endian -march=c674x`; link with `-EL -T`. Absolute branch targets → define symbols in the linker script.
- **DSP memory facts:** BIOS cache setup @0x11811cd0 writes L2CFG←[0x118321D4]=**0 (all 256 KB L2 = SRAM)**, L1PCFG←4, L1DCFG←4 (32 KB caches). Highest referenced L2 addr 0x11833953 (stack top 0x11833334 grows down). ⇒ **0x11834000-0x1183FFFF (48 KB) free fast SRAM, loaded from image, callp-reachable from all L2 code.** (L2 "gap" 0x1181FEC0+ is NOT free: runtime vars 0x1181FEC0-0x1181FF0F, 0x11820030+. 0x11802224-0x1180223F is only unexecuted padding.)
- **USB audio path found:** feeder **0x11815420(A4=ring desc, B4=24×s16 src)** copies each 0.5 ms block into ARM ring **0xC3D30000** (2 halves × 24000 B = 250 ms @48 kHz; half flip → 0x1181bd80 notify). Ring init 0x1181e780. Callers: 0x11804c54 (in 0x118047c0) and 0x1180b790 (in 0x1180b5a0). Other DSP↔ARM rings: 0xC3D10000/17D00 (ARM→DSP, 2000×16 B) & 0xC3D20000/27D00 (DSP→ARM) used by ARM subsystem @0xc0048xxx (likely voice recorder); 0xC3D40000/41000 too. IPC message queues at 0x80000C00 / 0x80001000 (index sync fns 0x800064a0/0x80006500/0x80006560/0x800065c0).
- `tools/dsp_patch.py stock.bin patch.elf out.bin --callp SITE=SYM` (places ELF sections at run addresses, refuses to overwrite non-zero bytes, re-encodes CALLP, verifies via objdump).
- **Patch `dsp_patches/usbtone/`** → `build/dsp_usbtone_v1.bin` ($CA 0x9358): both feeder callsites → 0x1183F000, which sets B4 = 24-sample ±8000 square table (2 kHz @48 kHz) and tail-jumps to 0x11815420. Expected: USB audio = clean 2 kHz square; speaker/RF unaffected.
**2026-11-23: USB TONE PATCH WORKS ON HARDWARE** (`build/dsp_usbtone_v1.bin`): radio boots; USB audio (IO 0/AF) = only values ±8000, 99.68% of half-periods exactly 12 samples, peak 2003.8 Hz. ⇒ **our own C674x code executes in the DSP real-time chain.** Rare 4/8-sample runs + 0.19% freq offset = USB-side rate matching (radio 48 kHz vs host clock), not the patch. Capture: `captures/usbtone_af.wav`. USB audio is unusable while this patch is installed → reflash stock/null DSP before further Detect captures.

### 2026-11-23: DMR receiver v1 (host-validated) + on-DSP hook image
- **Toolchain:** GCC 15.3 `tic6x-elf` (C only, freestanding, libgcc) in `toolchain/` (built with Apple clang + `--with-system-zlib`; bundled zlib breaks on macOS 27 SDK). Flags: `-O2 -march=c674x -mlittle-endian -msdata=none -ffreestanding -fno-common` (**-msdata=none mandatory: B14 is the firmware DP**). zsh: use `${=CF}` to split flags.
- **USB audio is lossy:** radio drops 512-sample chunks (~9% of samples, ~8 drops/s) on the USB stream (values bit-exact). Host recordings can't validate flywheel bursts; on-DSP stream is continuous.
- `dmr/dmr_rx.[ch]`: freestanding DMR RX (RRC 81 taps from `dmr_rrc.h`, variance-normalised BS sync correlator, LS level fit on sync, 60 ms flywheel B–F with ±3 sample search + decision-directed refit, AMBE+2 de-interleave rW/rX/rY/rZ from DSD (ISC)). Host test `dmr/test/dmr_test` (+ mbelib, ISC): burst A frames 85–92% FEC-clean on USB capture; B–F limited by USB gaps (wide ±16 search was harmful: symbol-slips).
- `dmr/dsp/hook.c`: replaces feeder callsites; runs RX on the 24 feeder samples (Detect when IO 2) and emits CRC16 packets over USB audio (1 bit/sample ±12000, preamble 0x5DA17E36; type1 voice frame 96 bits, type2 status every 0.5 s: syncs voice/data, voice bursts, max TSC cycles/block). Host chain verified: `hook_sim` → `tools/dmr_pkt.py` (1439/1439 packets CRC-OK) → `dmr/test/ambe_file` (mbelib stats per burst).
- DSP build: `dmr/dsp/link.ld` → L2 0x11834000–0x1183AA98 (text 7.2 KB, rodata 1 KB, bss 19 KB), 0 B14 uses, 0 undefined. Image `build/dsp_dmrhook_v1.bin` ($CA 0x93f1), callsites 0x11804c54/0x1180b790 → dmr_hook 0x11834288. Budget concern: 69.6k cycles per 0.5 ms block total at 139.2 MHz — status packets report our max cycles.
**2026-11-23: ON-RADIO DMR RX WORKS** (`build/dsp_dmrhook_v1.bin` flashed; boots, speaker audio normal). Detect capture `captures/dsp_dmr_status1.wav` (20 s, live hotspot traffic): DSP reported 19 voice superframes / 249 data syncs / 113 voice bursts; 334 packets OK (17 lost to USB drops, CRC-rejected); **300 AMBE+2 frames from the DSP: 100% FEC-clean on ALL bursts A–F (errs2 = 0)** → mbelib → `captures/dsp_voice1.wav`.
Load: status "max TSC cycles/block" ≈120k during voice, ≈52k idle (budget 69.6k/block @139.2 MHz if TSC = CPU clock). Max likely includes pre-emption; need avg + measured TSC rate (v2 status). Note: with hook installed, status packets (every 0.5 s) replace 208 USB-audio samples → periodic clicks on USB audio only.
**v2 (`build/dsp_dmrhook_v2.bin`, $CA 0x176a):** symmetric FIR over mirrored input (41 MACs), per-phase mirrored symbol rings for the correlator (contiguous 24-tap dot product), division-free threshold; GCC now emits 4 SPLOOPs. Status type2 = voice syncs, voice bursts, AVG cycles/block (+max in extra); type3 every 2 s = TSC ticks per 1000 blocks (→ clock MHz), data syncs, frames. Host-sim equivalent (1314 frames, 1470/1470 packets).
**2026-11-23 v2 ON HARDWARE** (`captures/dsp_dmr_v2.wav`, 40 s live traffic): **DSP clock = 278.41 MHz** (TSC 139,204,878 ticks per 1000 blocks = 0.5 s; service manual's 139.2 MHz is half) ⇒ budget 139.2k cycles per 0.5 ms block. Our RX: **avg 39.5k cycles/block (28%)**, max ~106–109k (burst-decode blocks, ~78%). 1092 packets OK / 51 lost to USB drops; **1008 frames, 96–99% FEC-clean on every burst A–F** → `captures/dsp_voice2.wav`. Radio restored to IO 0 / BC 0.
Still to understand: idle cost ~1650 cycles/sample is ~5× my estimate (FIR/corr reduction chains with 4-cycle ADDSP latency, L1D misses on 21 KB state, or HWI pre-emption counted by TSC). Peak blocks should be split (decode burst over several blocks) before adding mbelib.
**v3 (`build/dsp_dmrhook_v3.bin`):** v2 FIR loop was not software-pipelined (~18 cyc/tap: float reduction chain + nops). Now 4 partial sums + `-O3 -ffast-math` (~5 cyc/tap), correlator fully unrolled (2 accum sets, M1/M2), pending-decode service once per block with at most ONE burst decode per call (bounds worst-case block). Host-sim equivalent. text 15.3 KB, bss 21.6 KB.
**v3 ON HARDWARE** (`captures/dsp_dmr_v3.wav`): avg **13.5k cycles/block (9.7%)** (v2 39.5k), max ~70k (v2 ~107k) in burst-decode blocks. Short traffic window: 133 frames, 85–95% clean (v2 run 96–99%) — small sample; re-check with longer capture. Next: mbelib port with JUST-IN-TIME synthesis (4 output samples @8 kHz per 0.5 ms block) so vocoder cost is flat per block, not bursty.

### 2026-11-23: On-DSP AMBE+2 vocoder (dmr/vocoder) — image `build/dsp_dmrvoice_v1.bin` ($CA 0xe7d6)
- mbelib (ISC) vendored in `dmr/vocoder/` with `mini_libc.[ch]` (freestanding cosf/sinf/sincosf/sqrtf/expf/logf/powf/fabsf/rand; ≤1.3e-5 abs err).
- `voc.c`: mbelib decode path unchanged; **synthesis re-expressed as phasor-oscillator bank** (every cosf(a·n+b) in mbe_synthesizeSpeechf is linear in n; quadratic branch is commented out in mbelib), prev/cur groups × Ws windows, per-harmonic uniform noise → one source per group with equal mean/var. Rendered just-in-time 4 samples @8 kHz per block (FIFO, start after 3 queued frames, ≤1 heavy job per block via rx.busy), linear-interp ×6 to 48 kHz. **Host check vs mbe_synthesizeSpeechf (deterministic rand): 64.7 dB SNR over 1008 real frames.** `dmr/test/voc_compare`.
- Hook: `entry.S` switches to a private 8 KB stack (DDR) → `dmr_process()` → restores SP → tail-jumps stock feeder. USB carries decoded audio while voice active, else input; status every 2 s: types 2/3 (RX, load, clock), 4 (voc frames in/prepared/underruns, max prepare cycles), 5 (errs2 sum, silent frames, stack bytes used).
- Layout: L2 0x11834000–0x1183E0E8 (RX, hook, render, osc banks, libgcc); DDR 0xC2026000–0xC2037204 (mbelib code/tables, queue, stack). `-mlong-calls`. 0 B14, 0 undefined.
**Voice v1 ON HARDWARE** (`captures/dsp_voice_v1.wav`, listen: `captures/dsp_voice_v1_listen.wav`): DSP decodes & synthesizes DMR voice (1953 frames in, 1868 synthesized, 2 underruns/40 s), private stack peak **2024 B** (justifies stack switch). BUT one-shot prepare up to **~340k cycles** (> 139k block) → block overruns (TSC/1000 blocks read +1 block), errs2 mean 0.6 (was 0.1).
**Voice v2 (`build/dsp_dmrvoice_v2.bin`, $CA 0x5887):** root cause = mbelib inverse-DCT loops computing ~850 cosf with DOUBLE M_PI (software double divide) per frame → precomputed `ambe_dct_tab.h` (DCT8 + DCTJ for ji≤17, 1849 floats) + float M_PI/M_E/M_SQRT2 (0 __c6xabi_divd left). Look-ahead staged preparation: next frame decoded/set up while current plays (stage_decode, then 8-harmonic setup chunks), ≤1 stage per block, never in burst-decode blocks; double-buffered oscillator banks (L2). Host: still 64.7 dB vs mbelib. Status type6 = MAR194/MAR195/L2CFG/L1D/L1P (DDR cacheability diagnostic). L2 ends 0x1183F868.
**Voice v2 ON HARDWARE** (`captures/dsp_voice_v2.wav`, listen `_listen.wav`): light traffic, 198 frames: **errs2 sum 0, 0 underruns**, clock steady (no overrun), avg 14.2k cycles/block, stack peak 1548 B. Cache: **MAR194=1 (0xC2 DDR cacheable)**, MAR195=0 (ARM-shared 0xC3 uncached), L2CFG=0x01010000 (no L2 cache), L1D/L1P=32 KB. Decode stage still **~104k cycles**, setup stage 42k (8 harmonics) → worst block ~113k/139k. Likely L1P misses (36 KB DDR code + stock code, no L2 cache) → split stages finer (v3).
**Voice v3 (`build/dsp_dmrvoice_v3.bin`):** decode split into 3 stages (ECC+demod / decodeParms+repeat / enhance+header), setup chunk 4 harmonics (≤17 stages per 40-block frame). Host still 64.7 dB.
**Voice v3 ON HARDWARE** (`captures/dsp_voice_v3.wav`, listen `_listen.wav`, 60 s heavy traffic): decode stage max **55.5k** (v2 104k), setup stage **29.5k** (v2 42k); 1695 frames, errs2 mean 0.04, 3 silent; clock steady (no overruns); avg ~29k cycles/block during voice (~21%), 13.5k idle; worst block ~89k (~64%) = RX burst-decode block (~70k) — next optimisation target (branch-free slicing, ±1 flywheel search). Stack peak 1492 B.

### 2026-11-23: DMR voice to the SPEAKER — image `build/dsp_dmrspk_v1.bin`
Output-channel map (frame struct 0x118273F0, int32 ×24 each, TX pack 0x11815120): **+24 = AXR1.L = speaker AF** (written from the float AF buffer ×2^31 by 0x1181a9c0 in both RX paths), **+28 = AXR1.R = modulator DAC** (zeroed on RX in 0x1180b5a0; generator in 0x118047c0 — NEVER touched), +32 = AXR14.L = AF copy (BT audio), +36 = AXR14.R. AF buffer format float [-1,1).
Patch: 3rd redirect — Swi body's only TX-pack call `0x11814ec0 callp 0x11815120` → `dmr_txpack(fs, pp)`: while vocoder active, ch+24 ← decoded voice (int16 << SPK_SHIFT=15, i.e. -6 dB vs USB level), then tail-calls stock pack. Dual-watch band A audio is replaced too while DMR voice plays. Volume-knob behaviour unknown (if volume is applied inside the DSP upstream of the AF buffer, our audio bypasses it).
**Speaker v1 ON HARDWARE** (`captures/dsp_spk_v1.wav`, 40 s): 1713 frames prepared, errs2 0, silent 0, underruns 6 (per-block counter), avg 28.7k cycles/block, max ~90k, clock steady. Awaiting user's listening report (audible? level? volume knob?). Radio left in BC 1 / IO 2 for the test.
**User report speaker v1:** DMR voice audible on speaker; **volume knob ineffective** (min = silence (ARM amp mute), any other position = full) ⇒ radio's digital volume is applied inside the DSP upstream of the AF buffer; our ch+24 overwrite bypassed it.
**Speaker v2 (`build/dsp_dmrspk_v2.bin`, $CA 0x7fa2):** volume tracking without RE: during DMR the stock ch+24 carries the FM-demodulated DMR buzz AFTER volume, Detect input carries it BEFORE ⇒ gain = sqrt(E_af/E_det) (1-pole ~100 ms) applied to decoded voice (× SPK_TRIM 0.7). Follows knob taper, amp mute and squelch. Status type 7 = gain×65536, AF rms, Detect rms. L2 end 0x1183FCA8 (~850 B free).
**Speaker v2 ON HARDWARE — WORKS (user):** DMR voice on the speaker, "audio is good, volume works" (volume tracking via sqrt(E_af/E_det)). Status: 672 frames, errs2 0, 0 underruns; measured gain ~2.8–3.1 at low volume (stock AF ≈ -63 dBFS). Initial "no voice" resolved itself (low knob level and/or traffic gap).
MILESTONE: TH-D74 receives & decodes DMR voice to its own speaker (DSP-only patch, stock ARM firmware + Config(MOD)), band B in Detect mode (menu 102).
Next candidates: (1) run RX on the internal codec channel (band B FM discriminator) so DMR works in normal FM mode without Detect/USB, auto-switching speaker to decoded voice when DMR sync is present; (2) burst-decode CPU optimisation + move cold RX code to DDR (L2 has ~850 B left); (3) DMR LC decode (source/talkgroup IDs) + ARM display; (4) TX (encoder + TDMA keying) — much later.
Volume-tracking capture `captures/dsp_spk_v2b.wav`: measured gain followed the knob 2.08 → 6.88 → 9.64 with Detect rms constant ~1850; 2457 frames, 49 silent, 30 underrun counts (more than earlier runs — watch).

### 2026-11-23: Normal-FM-mode DMR — step 1: channel probe image `build/dsp_probe_v1.bin`
Speaker v2 + `-DDMR_PROBE`: `dmr/dsp/probe.c` (DDR) runs 2 sync-only dmr_rx instances (new `sync_only` flag: count syncs, no burst decode) on RX-struct codec channels ch0/ch1 (int32>>16) + RMS of ch0..ch5; status types 8/9/10. L2 end 0x1183FF18 (232 B free!). Test in NORMAL mode (IO 0) with band B on the hotspot: the channel with syncs = band B FM discriminator.
**Probe results (normal mode IO 0):** RX struct **ch0 (AXR0.L) = band A FM discriminator, ch1 (AXR0.R) = band B FM discriminator** (confirmed by swapping the hotspot frequency between bands: syncs ~22/s on the tuned band's channel only). ch2–ch5 (tuner/BT) silent. Noise false-sync rate at 0.8 threshold ≈ 2.7/s on an idle band → raise threshold for normal-mode auto-detect. In IO 0 the main RX on the AF-fed USB feeder also caught some syncs (AF path partially decodable) — irrelevant now.
**Normal-mode auto-detect v1 (`build/dsp_dmrauto_v1.bin`):** `dmr/dsp/hook.c` rewritten (Detect version kept as `hook_detect_v2.c`): inputs = RX struct ch0 (band A) / ch1 (band B) int32>>16; rxB in L2, rxA in DDR; token = ≤1 burst decode/block across both (`allow_decode`); vocoder owner = first band with a cleanly sliced voice burst (slice err < 0.30), released 360 ms after last frame; speaker override (voice or silence = buzz mute) while any band has syncs in last 360 ms or voice plays; volume ref = owner band channel energy. SYNC_THR 0.86 (noise band: 0 false syncs in sim). USB untouched except status (types 2–5,7,8,9). Cold code → `.ddrtext`. Host sim (`hook_sim in usb spk [A|B]`) symmetric on both bands. L2 end 0x1183FD00.
**auto v1 on HW: 0 syncs on both bands at SYNC_THR 0.86** (probe saw ~22/s at 0.80 on ch1) ⇒ internal codec channel correlates worse than Detect (suspect de-emphasis/band-limiting in AFB_FM path). Tap image `build/dsp_tapB_v1.bin` (-DDMR_TAP_BAND=1): USB = band B internal channel (s16) for analysis.
**Root cause of auto v1 "0 syncs":** radio was in single-band mode (DL 1) with BC 0 ⇒ band B not receiving (its internal channel = constant DC ≈ -7288 >>16). With **DL 0 (dual band)** the band B internal channel (`captures/tapB_v2_clean.wav`) is a clean DMR signal: corr mean 0.989 (min 0.902), eye σ 0.284 (= Detect quality) — but **polarity INVERTED vs Detect** (idle/data bursts read as "voice" 398:46). Fix: negate internal channel samples. Image `build/dsp_dmrauto_v2.bin`. Radio now DL 0 (dual: A = D-STAR DR, B = hotspot FM).
**auto v2 ON HARDWARE:** band B (DL 0 dual, menu 102 Off): user "everything sounds good, volume works"; 1934 frames errs2 0; avg 49k / max 109k cycles. **Band A (hotspot moved to A): polarity opposite to B** (voice:data 564:67 ⇒ garbage, errs2 5250) — polarity depends on band/frequency range (upper vs lower heterodyne per service manual).
**auto v3 (`build/dsp_dmrauto_v3.bin`):** automatic per-band polarity in dmr_rx: "voice" syncs repeating at 60 ms (same slot; compare with last two same-sign syncs since slots interleave at 30 ms) ⇒ inverted ⇒ flip after score 3 (data-sign 60 ms pairs decrement). Initial pol A=+1, B=-1. Host sim: correct band never flips (62 s incl. voice); wrong band flips after ~12 syncs (USB-gap recording). Status type9 extra = flips + polarity bits.
**auto v2 ON HARDWARE:** band B (DL 0 dual, menu 102 Off): user "everything sounds good, volume works"; 1934 frames errs2 0; avg 49k / max 109k cycles. **Band A (hotspot moved to A): polarity opposite to B** (voice:data 564:67 ⇒ garbage, errs2 5250) — polarity depends on band/frequency range (upper vs lower heterodyne per service manual).
**auto v3 (`build/dsp_dmrauto_v3.bin`):** automatic per-band polarity in dmr_rx: "voice" syncs repeating at 60 ms (same slot; compare with last two same-sign syncs since slots interleave at 30 ms) ⇒ inverted ⇒ flip after score 3 (data-sign 60 ms pairs decrement). Initial pol A=+1, B=-1. Host sim: correct band never flips (62 s incl. voice); wrong band flips after ~12 syncs (USB-gap recording). Status type9 extra = flips + polarity bits. L2 overflow fixed by moving RX cold code (init, on_sync, add_pend, emit_frames, near60) to DDR with noinline (RX_COLD).
**auto v3 ON HARDWARE — BOTH BANDS WORK (user: "sounds good, volume works").** Band A (hotspot on A, DL 0, menu 102 Off): 892 frames, errs2 0, silent 0, underruns 0; voice:data syncs 56:539 with pol A=+1, 0 flips (band A natural polarity +1; band B internal = -1). avg 41k, **max ~114k cycles/block (~82%)** — needs optimisation. Radio restored: A = D-STAR DR, B = 438.725 FM, dual band, IO 0.
MILESTONE: normal-mode automatic DMR receive on either band, speaker output with working volume, no Detect/USB needed.

### 2026-11-24: Git repo + CPU profiling
- Repo initialised and pushed to a private git server (main). `.gitignore` excludes toolchain/.venv/vendor firmware/build/captures/ref clones/Ghidra DBs. Added README.md, requirements.txt, scripts/build_toolchain.sh, dmr/dsp/Makefile (`make -C dmr/dsp image` reproduces auto v3 byte-exact), dmr/test/Makefile.
- **Profile v1** (`build/dsp_dmrprof_v1.bin`, `captures/dsp_prof_v1.wav`): rx A 14.2k, rx B 14.2k cycles/block avg EACH even when idle (~590 cyc/sample; DDR placement of rxA no slower than L2); voc 0.4k idle / ~15k voice; txpack 1.1k; **worst burst decode 60.5k (band B, L2 code)**; worst vocoder decode stage 50k; overall max ~105k = 2×RX baseline + one heavy job.
- **Profile v2** (`build/dsp_dmrprof_v2.bin`): DSP flywheel/sync timing search ±1 (was ±3; continuous stream ⇒ exact), FIR pair loop `#pragma GCC unroll 10`, idle-band gating (block variance < 50 for 10 ms ⇒ skip that band's RX; `dmr_rx_restart` on resume, polarity kept), per-stage vocoder maxima (type 13), skipped-block counters. Host sim decode identical.
- **Profile v2 ON HW** (`captures/dsp_prof_v2.wav`, call at 40–53 s, 594 frames errs2 0): rx A/B avg 11.8k/12.0k (FIR unroll −15%), worst burst decode **39.8k** (was 60.5k), idle gating rarely triggers (band A in DR keeps audio active; 2299 blocks skipped/min), vocoder stages: dec1 11k, **dec2 (params) 57k, dec3 (enhance) 56k**, setup 24k ⇒ overall max still ~104k. Diagnosis: per-frame mbelib code in DDR runs with a cold L1P each frame (rxA in DDR runs at L2 speed because its code stays warm).
- **Profile v3** (`build/dsp_dmrprof_v3.bin`): rxB state → DDR (no penalty measured for rxA); mbe_decodeAmbe2450Parms, mbe_spectralAmpEnhance, moveMbeParms, useLastMbeParms, mini_libc and the 3 mbe_parms structs → L2 (`-ffunction-sections` + explicit sections in link.ld); prep_step noinline (stays DDR; GCC had inlined 9 KB into voc_block); ECC funcs stay DDR. L2 end 0x1183F810. Host sim + voc_compare unchanged.
- **Profile v3 ON HW** (`captures/dsp_prof_v3.wav`, call 39–52 s): dec2 57k→**29–39k**, dec3 56k→**40–46k**, setup 24k→**15.7k**; burst decode 44k (rxB in DDR, +4k); rx A/B avg 13.2k/12.3k; **overall max during voice 80–92k (58–66%)** (was ~104–114k); avg ~39k voice / ~26k idle; clock steady (no overruns). errs2 65 late in the call (RF/call, not overrun).
- **Release v1:** `make -C dmr/dsp image EXTRA=-DDMR_STATUS=0 IMAGE=build/dsp_dmr_release_v1.bin` (no USB status packets; USB audio untouched). Debug build (`build/dsp_dmr_debug_v1.bin`) = profile v3.
**Release v1 ON HW:** user 'sounds fine'; USB audio check (`captures/release_usb_check.wav`, 10 s): 0 status packets.

### 2026-11-24: Caller ID / talkgroup — DSP side
- `tools/dmr_lc.py`: prototype LC decoder (data-sync bursts → slot type → Voice LC Header (dt1) / Terminator with LC (dt2) → BPTC(196,96) de-interleave (a·181 mod 196) + data bits 4–11,16–26,…,121–131 → CRC mask 0x969696/0x999999 → RS(12,9) syndromes α¹..α³ over GF(256)/0x11D). **Validated on hotspot captures: "group TG 91 from 2230922 / 3223779", RS OK** (hotspot repeats Terminator-with-LC during hang time). No Hamming correction yet (errored bursts rejected by RS).
- Ported to `dmr_rx.c` (RX_COLD, DDR): data syncs schedule a data-burst decode (burst = -1); slot type sliced first, full slice + LC only for dt 1/2; `lc_cb(ctx, dt, flco, fid, dst, src)`. Hook keeps last LC per band; status types 14/15 (src, dst, flco|fid<<8|dt<<16, count). Host sim: TG 91 from 2230922, 166 LCs. Debug image `build/dsp_dmr_lc_debug_v1.bin`.
- Next: ARM side — how to show text on the LCD (reuse an existing banner/popup, e.g. D-STAR caller display) + DSP→ARM IPC path for the IDs.
- **LC on HW** (`captures/dsp_lc_v1.wav`): "group TG 91 from 3211712 (terminator)", "… from 3340566 (header)", 109 LCs.
### Caller ID — ARM display path (RE)
- Text UI = widget messages: `0xc00304ec(w, type, text)` inits a 24-byte widget (+0 type, +3 flags, +4/+6 pos, +16 text ptr); `0xc0038264(w)` validates and SENDS it (0x28-byte msg, type 6) to the display task (`FUN_c003965a`) — message passing, safe from task context. "<< Tuned >>" pop-up = type 1, flags low bits 2.
- DSP→ARM: mailbox 0x80000080 (hdr: class nibble + valid bit7, cmd byte, seq byte, len byte; payload 0x80000084). ARM ISR `FUN_c00a6d2c` routes by class via table 0xC00A6EF0 (classes 0–5 only!) to task mailboxes 0xfe0002/12/22. DSP-message task `FUN_c00c2930` (state struct 0xC235CB10, msg hdr copy at +0x24) runs a table-driven state machine (states 0xc0119e94, handlers 0xc0119ee8); **handler #92 = 0xc00c2cc9 handles DSP messages in states 1–19 and IGNORES cmd < 0x80**.
- Shared RAM is uncached on the ARM (plain memcpy reader 0xc00a6aac), cacheable on the DSP (stock does L1DWB 0x01845040 before sending). Stock DSP send: payload → `0x1181fe00` (L1DWB) → `0x1181fde0`→0x800043c0 (seq from 0x8000CA60, valid bit, CHIPSIG=4 → ARM IRQ 30). All stock sends happen in the per-block Swi.
- FIRMWARE header @0xC00000C0: loader copies flash 0x60200000 → RAM 0xC0000000 (≥3 MB) ⇒ the 1.12 MB 0xFF padding 0xC016DE24–0xC027FFFF is in RAM at runtime = code cave.
- **Implementation:** `dmr/arm/callerid.c` (Thumb, arm-none-eabi-gcc, @0xC0170000; wrapper passes r0–r3 through, returns r0:r1; formats "TG<dst> <src>" / "PC<dst> <src>"; posts type-1 widget; tail-calls 0xc00c2cc9). `tools/arm_patch.py` installs it into `re/mod1/fw_patched.bin` (Config (MOD)) + handler-table word 0xc011a058: 0xc00c2cc9 → 0xc017004b ⇒ `build/fw_callerid_v1.bin` ($CA 0x729b). DSP `hook.c`: on new talker/TG (or new call after 2 s) queue a class-0/cmd-0x5A message; send when stock seq counter quiet ≥2 blocks and mailbox free (after L1DWBINV 0x01845044), via stock writeback + send routines ⇒ `build/dsp_dmr_callerid_v1.bin`. Safe in either flash order (stock ignores cmd 0x5A; ARM wrapper passes everything else through).
- **v1 (no display):** DSP sent 7 announcements, ARM showed nothing. **v2** (debug record @0x80001F00 written by ARM, reported by DSP as status type 0): handler 92 runs, widget post returns 1, gate byte 0xC235E2FA = 1 (2 = drop), screen ids 0x5f — yet nothing drawn.
- **Root cause:** display task handler for event 0x006000f1 (`0xc00732e0`, table 0xc014fef4) silently drops a text widget unless `FUN_c00789c8(type)` returns a region descriptor ({x16,y16,rows,cols}) and the text (`FUN_c0077bba`, chars) fits `cols`. Region tables 0xc013db54 (selected side) / 0xc013db94 (other side), indexed by per-side layout bytes 0xC235E1C0/1; types 0–2 (+6–9) = side A, 3–5 (+10–13) = side B. Type 1 ("<< Tuned >>") only exists on side A in layouts 2/3 → our band-B pop-ups were dropped.
- **v3 (working, 2026-11-24):** ARM picks the widest existing region among the call's side (A: 1,0,2; B: 4,3,5) and fits the text ("TG91 3211712" → "91 3211712" → "3211712"). On HW: band B layout 2 (non-selected side) → type 3, 10 cols, user sees "91 322716x" on band B's line during the call. Images: `build/fw_callerid_v3.bin` ($CA 0xe011) + `build/dsp_dmr_callerid_v2.bin` ($CA 0xc6d3, debug status build).
- **v4:** HW shows only 9 of the 10 region columns → reserve one; when "dst src" doesn't fit, alternate src / "TG<dst>" — DSP re-announces every 1.5 s while the call's band is present (payload[10] = phase). hook.c `COLD` now also `noinline` (status_tick had been inlined into L2: freed ~3 KB, L2 end 0x1183F270).
- **Backlight located by measurement:** ARM debug record snapshots GPIO OUT_DATA (pairs 0–4) + Timer2/3 each DSP message; user pressed keys → only **bank pair 3 bit 22 = GP7[6]** follows the lamp. Driver: logical pin table 0xc0067c34 → pin **44**; write `0xc0067990(pin, v)`. Chain: `0xc003975c(a, b)` (a=0 on / else off; b=0 → start auto-off timer 0x8f, b=0x5f → no timer; used by key handlers) → `0xc003980c` → `0xc003978c(setting)` → `0xc00391f4` (display msg) + `0xc00397fa` → `0xc004f186(1)` → `0xc008f02e` → `0xc00a8790(0)` → gpio(44, 1). Timer expiry target comes from the static per-timer owner table (task 5 forwards), so calling from the DSP-message task is fine.
- **v5:** `LAMP_REQUEST(0, 0)` after each caller-ID post → display wakes per Backlight Control setting, kept lit by the 1.5 s repeats, auto-off after the call. `build/fw_callerid_v5.bin` ($CA 0x2ce6).
- **Confirmed on HW (v5):** display wakes on a DMR call, alternates "T 91" / 7-digit ID on band B's narrow line (that line's font has no 'G' glyph → blank), full "TG91 3340637" in the other display mode; backlight returns to normal timeout.
- **Release:** `build/fw_callerid_release_v1.bin` ($CA 0xdb66; `CALLERID_DEBUG=0` — no shared-RAM record / HW snapshot) + `build/dsp_dmr_release_v2.bin` ($CA 0x8af2; `DMR_STATUS=0`, announcements kept). Debug variants: `make -C dmr/arm image EXTRA=-DCALLERID_DEBUG=1` + DSP default build (status type 0 decodes with `dmr_pkt.py [--hw]`).

## Multi-mode research (2026-11-24, overnight)
User goal: "support everything we can on this radio" — YSF/Fusion, DMR cross-mode (needs DMR TX), M17, POCSAG, NXDN. Three research agents (protocols/codecs, DSP TX path, ARM modes/TX/UI). Synthesis + plan: **`research/ROADMAP.md`**; details in `research/modes_protocols.md`, `research/arm_modes_ui.md`, `research/dsp_tx_path.md` (partial — DSP agent stopped by a safety classifier, open items listed). Headlines: AMBE+2 *encoder* exists (mbelib-neo, GPL-2.0+); TX by piggy-backing DV mode (ARM key-up `0xc00c5610`, DSP TX dispatcher 0x1180bbe0 writes 0x118273C0 → modulator DAC, DC-flat two-point modulation); YSF/NXDN/DMR share AMBE+2; DMR on a simplex hotspot needs MS sync, no slot timing.
