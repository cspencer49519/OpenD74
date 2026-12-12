# TH-D74 multi-mode roadmap (YSF, NXDN, M17, POCSAG, DMR TX / cross-mode)

Synthesis of the overnight research (2026-11-24). Detail and sources:
- `modes_protocols.md` — air interfaces, vocoders (decode + **encode**), hotspot behaviour, CPU estimates, licences (web research; claims tagged verified / reference-code / estimate / unverified).
- `arm_modes_ui.md` — ARM side: mode representation, TX key-up sequence, ARM→DSP command map, D-STAR callsign UI, APRS message UI (paging), menus/CAT, mode icons (static RE, high/medium/low confidence marked).
- `dsp_tx_path.md` — DSP side: modulator output path and TX dispatcher (**partial** — see "Open DSP items").
- Scratch (git-ignored, regenerable): `scratch_arm/` (full 13k-function decompile via `DumpAll2.java` + lookup scripts), `scratch_dsp/` (constant indexer, xref, function dumps), `scratch_protocols/` (downloaded references).

Nothing here has been tried on hardware yet.

## 1. What the request maps to

| Ask | What it really needs on the radio |
|---|---|
| YSF / Fusion | YSF RX (DN first, then VW) and YSF TX |
| "DMR xmode" | MMDVM cross-modes (DMR2YSF, DMR2NXDN, YSF2DMR, …) run **on the hotspot**; the radio only needs **DMR TX** (plus the RX we have) to use them |
| M17 net | M17 RX/TX on RF; the hotspot must run an M17-capable stack (G4KLX MMDVMHost dropped M17 in 2025 — WPSD fork / mspot / m17-gateway; MMDVM_HS firmware still has it) |
| POCSAG | **RX only** on the radio (hotspot transmits DAPNET pages, 439.9875 MHz, 1200 bit/s); show pages like APRS messages |
| NXDN | NXDN48 (6.25 kHz, 2400 sym/s — the only variant MMDVM does), AMBE+2 voice |

Already possible without firmware work: the radio's native D-STAR reaches DMR/YSF/M17 through transcoding reflectors (URF/XLX).

## 2. Key findings

**Receive is mostly shared work.** DMR, YSF and M17 are 4FSK at 4800 sym/s (10 samples/symbol at our 48 kHz), NXDN 2400 sym/s, POCSAG 2FSK 1200 bit/s — all designed for FM-discriminator reception, which is exactly what our DMR receiver uses. YSF, NXDN and M17 share the K=5 rate-1/2 convolutional code (one Viterbi). YSF DN, NXDN and DMR carry the **same AMBE+2 3600x2450 voice we already decode** (mbelib). M17 needs Codec2 (LGPL-2.1).

**An open-source AMBE+2 encoder exists:** mbelib-neo (GPL-2.0-or-later, fork of the mbelib we use) encodes AMBE+2 3600x2450, IMBE and D-STAR AMBE; tested against DVSI test vectors, but on-air interoperability is not yet proven by its authors. Fallback: OP25 `ambe_encoder.cc` (GPL-3.0+). md380_vocoder is out (DVSI code, wrong CPU). Note: mbelib-neo's own review lists US 8,359,197 as active until ~2028-05.

**TX looks feasible by piggy-backing on DV (D-STAR) mode** — ARM and DSP findings agree:
- The ARM keys the transmitter the same way for FM and DV; it never programs RF chips directly (ASCII commands over UART0 to the sub-MPU). Key-up: event `0x00f20521` → `0xc00c5610` (TX on: sub-MPU 'N'/'E'/'G'/'B', GPIO 50 = 1, **DSP class 0 cmd 0x12 = 1** with `0x80000624` = TX class) → PA on → power loop → DSP class 2 cmd 4 = 1. Release: `0x00f20721` → `0xc00c5898` (PA off, cmd 0x12 = 0). D-STAR frame timing lives in the DSP; the ARM only waits fixed delays.
- Emphasis, filtering, GMSK and deviation are all done in the DSP; the radio uses two-point modulation (VCO + reference oscillator), which keeps the modulator DC-flat — the requirement for 4FSK.
- DSP output: the modulator DAC slot (frame +28) gets `(gain × buf[i]) >> shift` from the 48 kHz buffer 0x118273C0, with no filtering after it. The TX dispatcher 0x1180bbe0 selects D-STAR (TX-object mode byte = 2) vs analog FM, then writes `buf[i] = -out[i]` for 24 samples (loop 0x1180bd98–0x1180bdc8). **Hook: replace out[] there in DV TX with our 4FSK baseband.**
- Mic audio: likely RX-struct ch2 → biquads → decimate to 16 kHz (medium confidence) — the encoder input.

**UI reuse:** D-STAR callsign display/RX history can show YSF/M17/NXDN callsigns (`0xc00250a1` display-only, or post the D-STAR RX events `0xED0002/0xED0102/0xED0302`). POCSAG pages can enter the APRS message list (`0xc007c868` add, `0xc007ca08` unread/icon, UI event `0x2102ae01` pop-up + backlight, beep `0xc0043518(0x24)`) — build our own message block (stock builders share a global pointer). Mode selection: repurpose a menu setting (e.g. "Meter Type", 0x1064) or add a CAT command (dispatcher `0xc002a798`). Mode icons are 24×12 bitmaps in IMAGE_DATA (~34 KB free) — "YSF/M17/NXDN/DMR" icons possible later.

**Hotspot facts that matter:**
- DMR on a **simplex** hotspot accepts MS-sourced sync with no slot timing (everything goes to TS2) — start DMR TX there. A **duplex** hotspot needs slot-aligned uplink (wake burst, listen for timing, then aligned bursts).
- Our DMR RX only knows BS syncs; a simplex hotspot transmits MS syncs → small RX addition.
- NXDN needs matching RAN (0 passes), M17 needs matching CAN, YSF DG-ID routing, POCSAG needs a DAPNET AUTHKEY on the hotspot.

**CPU/memory:** any one voice mode RX ≈ today's DMR load (~30–35% avg); TX with encoder estimated ≤35% (RX decode idle while transmitting) but the encoder figure is the least certain (25–70 Mcycles/s) — benchmark first. L2 is nearly full (~3.4 KB): new code in DDR (~420 KB free) with a per-mode L2 overlay for hot loops (one voice mode active at a time).

## 3. Recommended plan

Two tracks; RX gives quick wins and builds the shared demodulator that TX testing also needs.

**RX track**
1. Refactor `dmr_rx` into a multi-mode 4FSK front end (shared RRC/sync/timing; per-mode sync tables + frame handlers); add DMR MS-sync reception. *Low risk, testable on the host with recordings + on the radio via the debug status packets.*
2. **YSF DN** (AMBE+2 reuse, callsigns from FICH/DCH → display), then **YSF VW** (IMBE decode via mbelib).
3. **NXDN48** (2400 sym/s path, LICH/SACCH, AMBE+2).
4. **POCSAG** on either band → APRS-style message with alert.
5. **M17** RX (Codec2 port, LSF callsign display).

**TX track**
1. Finish the DSP TX RE (open items below), then a **test-tone / known-pattern TX in DV mode** into a dummy load or low power, measured on the hotspot / an SDR, to settle deviation scaling, polarity and low-frequency response.
2. Replay pre-encoded DMR voice frames (MS sync) to the hotspot **in simplex mode** → confirm it decodes (parrot TG 9990).
3. Port mbelib-neo's AMBE+2 encoder; benchmark on the DSP; mic capture → encoder → DMR TX on TS2. **This unlocks the hotspot cross-modes (DMR2YSF, DMR2NXDN, …).** Then duplex slot timing.
4. YSF DN and NXDN TX (same encoder, different framing). 5. M17 TX (Codec2 encode). 6. Optional YSF VW TX (IMBE encode; also YSF2P25).

## 4. Open items / decisions for the user

1. **Hotspot details:** which image/version (Pi-Star, WPSD, …) and modem (MMDVM_HS simplex or duplex board)? Split TX/RX frequencies (438.725/433.725) are used by both kinds. Decides M17 availability, DMR TX timing, and which cross-mode tools are installed.
2. **Open DSP items** (the DSP agent was stopped twice by an automated safety classifier mid-analysis and handed back; I did not push further without your input): GMSK modulator internals / deviation constants, the DSP side of cmd 0x12 / class 2 cmd 4 and the other ARM→DSP commands (the ARM side of all 37 commands is mapped in `arm_modes_ui.md`), analog FM TX chain, the stock AMBE encoder's cost, per-mode RX filtering. Much of the deviation question can instead be answered empirically (step TX-1).
3. **TX testing:** needs your involvement each time (keying the radio, low power / dummy load, checking the hotspot dashboard). Amateur use only; transmit only on frequencies/modes you're licensed for.
4. **Licensing:** adding mbelib-neo (GPL-2.0+) and Codec2 (LGPL-2.1) fits the repo (now GPL-2.0-or-later overall; `tools/thd74fw.py` GPL-3.0, mbelib ISC); don't import mbelib-neo's TETRA tables; check "or later" wording per MMDVM file before copying.
5. Pending from before: flash the caller-ID **release** images (`build/fw_callerid_release_v1.bin`, `build/dsp_dmr_release_v2.bin`).

## 5. Revisit list (2026-12-11, after M17 RX)

Measured with the per-component DSP profile (`tools/dmr_pkt.py`, records 0xA5000028-2A). Budget: 139.2k cycles
per 0.5 ms block, our hook only; the stock DSP code also needs time.
Idle total is ~84k: front end 56k, NXDN 14k, POCSAG 4k, M17 3k, YSF 2k, rest 4k.
During an M17 call: ~86k mean, 117k worst.

- **NXDN decode-stage spikes**, ~40-60k cycles: split like M17's Viterbi.
- **NXDN 12 kHz front end**, ~14k per block: optimize so it no longer has to pause during M17 calls.
- **4800 sym/s front end**, still 56k for 2 bands. The 81-tap FIR runs at 48 kHz on every sample. Candidates: register-accumulator restructuring (the C674x GCC does not software-pipeline float loops), or running the matched filter / sync search at a lower rate.
- **YSF FICH decode spike** of ~82k cycles.
- **During an M17 call**, DMR/YSF/NXDN voice on the other band is detected but not decoded until the call ends.
- **Squelch-based idle skipping never triggers.** The DSP gets the raw discriminator even with FM squelch closed, so both bands are processed full-time. Find a real squelch/busy flag for the band.
- **Status batch overflows the 24-entry USB packet queue.** The last records of each 2 s batch are dropped; spread them over the 4 status ticks.
- **DSP memory is nearly full** (L2 ~0.9 KB, DDR ~2.4 KB free). Candidates: trim the 16 KB TX stack after measuring it, and share receiver buffers with TX-only state.
- **Codec2 output level** (`C2S_OUT_GAIN` 2.0) is an estimate: compare loudness with DMR/YSF on air.
