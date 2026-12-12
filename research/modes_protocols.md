# More digital modes on the TH-D74A (V1.11): YSF/Fusion, DMR cross-mode and DMR TX, M17, POCSAG, NXDN

Research report, 2026-11-24. Scope: what each mode needs on the air, which vocoders and open-source code exist (with licences), what the user's MMDVM hotspot expects, how much DSP time each mode costs on the C674x, and an implementation order. No hardware, serial ports or flashing tools were touched for this report. Scratch downloads are in `research/scratch_protocols/`.

Confidence markers: **[verified]** = read in primary source or reference code during this research; **[ref-code]** = taken from MMDVM/MMDVM-Host source, which is the de-facto reference; **[est]** = engineering estimate; **[unverified]** = from memory or secondary sources, check before relying on it.

---

## 0. Executive summary

* **How the request reads.** "ysf/fusion" means Yaesu System Fusion C4FM: DN = V/D mode 2, VW = voice full-rate, V/D mode 1, data FR. "dmr xmode" most likely means the MMDVM/Pi-Star cross-mode programs (DMR2YSF, DMR2NXDN, YSF2DMR, DMR2M17, ...), which run on the hotspot. To use them, the radio must transmit in the source mode, so the real work item is **DMR TX**. "m17 net" means M17 RF (4FSK + Codec2) to the hotspot, which links to M17 reflectors. "pocasg" means POCSAG/DAPNET paging, which the hotspot only transmits, so the radio only receives. "nxdn" means NXDN48 (6.25 kHz, 2400 sym/s), the only NXDN variant the MMDVM ecosystem supports.
* **Every 4FSK mode is the same receiver with different constants.** DMR, YSF and M17 are 4800 sym/s (10 samples/symbol at our 48 kHz). NXDN48 is 2400 sym/s (20 samples/symbol). POCSAG is 1200 bit/s 2FSK (40 samples/bit). All are designed for FM-discriminator reception, which the DSP already has on both bands. **YSF, NXDN and M17 use the same K=5 rate-1/2 convolutional code** (G1 = 1+D³+D⁴, G2 = 1+D+D²+D⁴) [verified: MMDVM-Host YSFConvolution.cpp, NXDNConvolution.cpp; M17 spec §Convolutional Encoder], so one Viterbi decoder covers all three. YSF DN, NXDN and DMR all carry the same AMBE+2 3600x2450 vocoder, which we already decode on the DSP. Voice frames are 49 bits; DMR, NXDN and YSF V/D mode 1 even use the same 72-bit Golay/PRNG FEC.
* **AMBE+2 encoder: yes, a usable open-source one exists, and it is new.** **mbelib-neo** (github.com/arancormonk/mbelib-neo, GPL-2.0-or-later, ISC mbelib core, active in Nov 2026) has native encoders for AMBE+2 3600x2450, IMBE 7200x4400 and D-STAR AMBE 3600x2400. It is written in C99 float, uses pffft, and is validated against DVSI's AMBE-3000 test vectors: level within 0.1 dB of DVSI's encoder, log-spectral distance 4.7 dB against DVSI's 4.8, and DVSI's P25 and rate-33 frames reproduced bit-for-bit from parameter bits. Its own README says "on-air interoperability has not been verified". It is a fork of the mbelib we already vendor, so it is the natural choice. The older option is **OP25's `ambe_encoder.cc`** (Max Parke, GPL-3.0+, 2016). It sits on Pavel Yazev's fixed-point IMBE analysis (`imbe_vocoder/`, 2009, no licence header in its files, shipped inside GPL-3 OP25) and is used by `dv_tx.py` for DMR (base-station framing only), YSF (DN and VW), D-STAR and P25. **md380tools/md380_vocoder is excluded**: it runs DVSI's copyrighted code lifted from TYT firmware, and it is Cortex-M4 Thumb-2 code that cannot run on either our ARM926EJ-S (ARMv5, no Thumb-2) or the C674x. Patent caveat: mbelib-neo's own review lists US 8,359,197 (AMBE+2 half-rate) as "Active", projected to expire 2028-05-20.
* **Codec2 for M17:** **Codec2-mod** (github.com/M17-Project/Codec2-mod, LGPL-2.1, 3200 bit/s only, bit-exact with libcodec2, static memory, 19.5 KiB flash) encodes in 4.17 ms and decodes in 5.47 ms per 20 ms frame on a 100 MHz Cortex-M4F. That is about 21 and 27 Mcycles/s on the M4, comfortably real-time on our 278 MHz C674x.
* **Biggest leverage: DMR TX.** With DMR TX, the hotspot's existing cross-mode programs take the radio to DMR, YSF (DMR2YSF), NXDN (DMR2NXDN) and, with transcoding on the Pi, to M17 and P25 (DMR2M17, DMR2P25). The radio's native D-STAR already reaches URF/XLX transcoding reflectors that bridge DMR, YSF and M17, today, with no firmware work.
* **The TX hardware path looks good.** The service manual says the TX baseband is DSP-generated (9600 bit/s packet gets "baseband filter only") and uses **two-point modulation** (MOD VCO AMP → VCO and MOD TCXO AMP → reference oscillator X362, both through IC720). That is the arrangement that gives flat FM down to very low frequencies, which 4FSK needs. The open items for the TX-path RE agent are in §8.
* **Recommended order (§10).** Run two parallel tracks. **RX track:** YSF RX (DN, then VW) → NXDN48 RX → POCSAG RX → M17 RX, with auto-detect across modes. **TX track:** TX-path RE → replay of pre-encoded test frames → DMR TX (simplex hotspot first) with the mbelib-neo encoder → YSF DN / NXDN TX (same encoder) → M17 TX (Codec2-mod) → optional YSF VW (IMBE encoder, which also unlocks YSF2P25).

---

## 1. Interpreting the request, and where each mode actually runs

| User's term | Most likely meaning | Alternatives considered | What the radio must do |
|---|---|---|---|
| ysf/fusion | Yaesu System Fusion (C4FM) on RF to the hotspot (MMDVM YSF → YSFGateway / DGIdGateway → YSF/FCS reflectors) | Only receiving Fusion repeaters | RX: decode DN (V/D2), VW (FR voice) and V/D1. TX: DN at minimum, so YSF2DMR and YSF2NXDN work. VW TX is needed only for YSF2P25. |
| dmr xmode | MMDVM_CM cross-modes on the Pi: **DMR2YSF, DMR2NXDN**, DMR2M17, DMR2P25, YSF2DMR, YSF2NXDN, YSF2P25, NXDN2DMR, M172DMR, M172YSF (all exist in github.com/g4klx/MMDVM_CM [verified]) | (a) SharkRF openSPOT "cross-modes", same idea on different hardware. (b) The URF/XLX reflector transcoding modules. (c) Plain DMR TX. | **DMR TX** with MS-sourced framing. Cross-mode is then a hotspot config choice: DMRGateway routes TG prefix "7" to DMR2YSF or DMR2NXDN, e.g. YSF room 39804 → TG 7039804, NXDN TG 1200 → TG 7001200 [unverified, forum/WPSD manual]. |
| m17 net | M17 RF (4FSK 4800 sym/s, Codec2 3200) to an M17-capable hotspot → M17 reflectors (mrefd/URF) | Reaching M17 reflectors through DMR2M17, or through D-STAR into a URF reflector | RX + TX of M17 stream mode. **Hotspot software is a risk**, see §5.4. |
| pocasg | POCSAG paging from DAPNET via the hotspot (439.9875 MHz, 1200 bit/s) | Commercial paging RX (512/2400 bit/s) | RX only. The hotspot transmits pages; the radio decodes them and shows the ones for its RIC(s). |
| nxdn | NXDN48: 6.25 kHz, 4800 bit/s, 2400 sym/s, AMBE+2 half-rate | NXDN96 (12.5 kHz, 9600 bit/s): not supported by MMDVM and rare on amateur bands | RX + TX of NXDN48 conventional voice (RAN, unit ID, TG). |

**Mode-to-network reachability through the hotspot** [ref-code: MMDVM_CM READMEs]:

| Radio speaks on RF | Native networks | Via cross-mode on the hotspot (no vocoder transcoding) | Via transcoding (CPU on the Pi, md380_vocoder/imbe/codec2) |
|---|---|---|---|
| D-STAR (stock today) | D-STAR reflectors (REF/XRF/DCS/XLX) | — | URF/XLX reflectors with a transcoder (tcd + DVSI hardware) bridge to DMR, YSF and M17 |
| **DMR (needs TX)** | BrandMeister, TGIF, DMR+, XLX | **DMR2YSF, DMR2NXDN** (AMBE+2 passes through unchanged) | DMR2M17, DMR2P25 |
| YSF DN (needs TX) | YSF/FCS | YSF2DMR, YSF2NXDN | — |
| YSF VW (needs IMBE TX) | YSF/FCS | YSF2P25 (IMBE passes through) | — |
| NXDN48 (needs TX) | NXDN reflectors (NXDNGateway) | NXDN2DMR | — |
| M17 (needs TX + Codec2) | M17 reflectors | — | M172DMR, M172YSF |

**Conclusion.** DMR TX alone reaches DMR, YSF and NXDN networks with no transcoding loss. Native M17 is the only way to get M17 without a transcoding hop.

---

## 2. Shared receive architecture (applies to YSF, NXDN, M17, DMR-MS and POCSAG)

What exists today [PLAN.md]: per-band 48 kHz FM-discriminator samples in 24-sample (0.5 ms) blocks, an 81-tap RRC (α=0.2) matched filter, a variance-normalised BS-sync correlator, LS level fit, a flywheel with auto polarity (band A natural polarity +1, band B internal −1), AMBE+2 de-interleave and Golay, and the mbelib decoder rendered just-in-time at 8 kHz into the speaker channel (frame struct +24). Measured cost: ~12k cycles per block per band for RX, ~15k per block for the vocoder during voice, worst block ~104–114k out of 139.2k.

Proposed generalisation:

1. **Front-end per band (runs always).** One RRC α=0.2 matched filter at 4800 sym/s, shared by DMR and YSF and acceptable for M17 (see below). A separate 2400 sym/s path for NXDN: halfband decimation 48→24 kHz, then a 10-sps RRC α=0.2 with an inverse-sinc-matched RX filter. POCSAG needs only a simple integrate-and-dump over 40 samples.
2. **Sync correlators on the symbol stream (cheap; all can run at once, giving auto-detect like MMDVM):**
   * DMR BS voice/data. **Add DMR MS voice/data**: a simplex hotspot transmits MS-sourced syncs (MMDVM-Host `CSync::addDMRDataSync(data, m_duplex)` uses MS sync when Duplex=0 [verified]), so our BS-only correlator would be deaf to a simplex hotspot.
   * YSF FS (20 symbols).
   * M17 LSF / stream / packet / EOT (8 symbols each, outer symbols only).
   * NXDN FSW (10 symbols, on the 2400 sym/s path).
   * POCSAG sync codeword (32 bits, on the 1200 bit/s path).
3. **Per-mode decoders**, scheduled like today's DMR burst decode: at most one heavy job per block.
4. **Vocoder slot:** AMBE+2 (mbelib, existing), IMBE (mbelib `imbe7200x4400.c`, already in `ref/mbelib_src`), or Codec2 3200 decoder. Only one voice decoder is active at a time per call. All render 8 kHz PCM into the existing just-in-time speaker path.
5. **Display:** reuse the caller-ID path (DSP→ARM class-0 cmd 0x5A, about 9 usable columns on the narrow band line). YSF callsigns (≤10 chars) and M17 callsigns (≤9 chars, base-40) are text and fit directly. NXDN shows numeric unit IDs and TGs. POCSAG message text needs a better UI (§7.6).

**M17 with the α=0.2 filter.** M17 specifies RRC α=0.5 at both ends. Receiving it through an α=0.2 RRC causes a small ISI/eye loss. That is fine for detection, but a dedicated α=0.5 filter (also 81 taps at 10 sps) should be switched in once M17 sync is detected. Cost is the same as the existing FIR.

---

## 3. YSF / System Fusion (C4FM)

### 3.1 Air interface

| Item | Value | Source |
|---|---|---|
| Modulation | C4FM: 4-level FSK, 4800 sym/s, 9600 bit/s, RRC-shaped (MMDVM TX uses `rcosdesign(0.2, 8, 5, 'sqrt')` at 24 kHz) | [ref-code: MMDVM YSFTX.cpp] |
| Deviation | ±2.7 kHz outer / ±0.9 kHz inner. "Half deviation" option: ±1.35 / ±0.45 kHz (MMDVM `LowDeviation`, FICH `Dev` bit) | MMDVM levels YSF_LEVELA_HI 1893 vs DMR 1362 (DMR = ±1944 Hz) → 2.70 kHz; inner 900 Hz / 450 Hz half confirmed by SharkRF forum [verified ratio + secondary] |
| Channel | 12.5 kHz | |
| Symbol map | dibit 01→+3, 00→+1, 10→−1, 11→−3 (same as DMR/M17) | [ref-code YSFDefines.h comment] |
| Frame | 100 ms = 480 symbols = 960 bits: **FS 40 bits + FICH 200 bits + payload 720 bits** | [ref-code] |
| Sync (FS) | `0xD471C9634D` = symbols −3 +3 +3 +1 +3 −3 +1 +3 −3 +1 −1 +3 +3 −1 +3 −3 +3 +1 −3 +3 | [verified MMDVM YSFDefines.h] |
| FICH | 32 info bits + CRC-CCITT16 → 4 × Golay(24,12) = 96 bits + 4 tail → K=5 r½ conv → 200 bits → 20×5 dibit interleave | [ref-code YSFFICH.cpp] |
| FICH fields (byte:bits) | b0: FI[7:6] (0 hdr, 1 comm, 2 term, 3 test), CS[5:4], CM[3:2] (group/individual), BN[1:0]; b1: BT[7:6], FN[5:3], FT[2:0]; b2: Dev[6], MR[4:3] (direct/not busy/busy), VoIP flag, DT[1:0] (0 V/D1, 1 Data FR, 2 V/D2, 3 Voice FR); b3: **DG-ID [6:0]** | [verified YSFFICH.cpp getters] |
| V/D mode 2 ("DN") | 5 × [DCH 40 bits + VCH 104 bits]. VCH = AMBE+2 49 bits: 27 bits × 3 repetition (81) + 22 unprotected + 1 pad = 104, whitened (20-byte table 0x93 0xD7 0x51 …), 26×4 *bit* interleave. DCH per frame: 100 bits → conv → 200 (5×20 interleave) | [ref-code YSFPayload.cpp processVDMode2Audio/Data] |
| V/D mode 1 | 5 × [DCH 72 + VCH 72]; VCH uses the **DMR AMBE+2 72-bit FEC** (Golay(24,12) + PRNG-masked Golay(23,12) + 25 raw) | [verified: AMBEFEC::regenerateYSFDN uses DMR A/B/C tables] |
| Voice FR ("VW") | 5 × 144-bit **IMBE 7200x4400** frames (P25 Phase-1 FEC: Golay(23,12) ×4, Hamming(15,11) ×3, PN-modulated), FN 0 carries CSD data instead of 3 voice frames | [ref-code processVoiceFRModeAudio2/5, regenerateIMBE] |
| Data FR | 720 bits = 2 × (20 bytes + CRC16 + tail → conv → 360 bits, 9×20 interleave, whitened) | [ref-code] |
| Callsign/text fields | Header/terminator CSD1 = Dest(10) + Src(10); CSD2 = Downlink(10) + Uplink(10); CSD3 = Rem1–4. In V/D2 comm frames the DCH carries these per FN (Dest, Src, Down, Up, …). Yaesu GPS position and radio ID ride in DCH/Data FR | [ref-code; per-FN mapping is unverified] |

Primary specification: Yaesu has not published a full YSF air-interface spec. The de-facto references are MMDVM-Host (`YSFFICH.cpp`, `YSFPayload.cpp`, `YSFConvolution.cpp`, contributed partly by HB9FRV), OP25 (`ysf_tx_sb_impl.cc`, `ysf_const.h`) and DSD-FME/dsd-neo.

### 3.2 Vocoder

* DN (V/D 1 and 2): AMBE+2 3600x2450, the **same 49-bit frames as DMR**. 5 frames per 100 ms = 50 frames/s, the same rate as DMR.
* VW: IMBE 7200x4400 (P25 Phase 1 full-rate).
* Decode: mbelib (ISC, already vendored; `mbe_processAmbe2450Data`, `mbe_processImbe4400Data` in `ref/mbelib_src/imbe7200x4400.c`) or mbelib-neo (GPL-2.0+).
* Encode: AMBE+2 and IMBE through mbelib-neo `mbe_encodeAmbe2450Parms` / `mbe_encodeImbe4400Parms`, or OP25 `ambe_encoder.cc` + `imbe_vocoder/encode.cc` (§9).

### 3.3 Reference implementations

| Piece | Repo / file | Licence |
|---|---|---|
| Modem RX/TX (24 kHz, CMSIS q15) | github.com/g4klx/MMDVM `YSFRX.cpp`, `YSFTX.cpp`, `YSFDefines.h` | GPL-2.0 |
| Hotspot modem (ADF7021) | github.com/juribeparada/MMDVM_HS `YSFRX.cpp`, `YSFTX.cpp` | GPL-2.0 |
| Protocol (FICH, payload, Viterbi, DG-ID) | github.com/g4klx/MMDVM-Host (repo renamed from MMDVMHost) `YSFFICH.cpp`, `YSFPayload.cpp`, `YSFConvolution.cpp`, `YSFControl.cpp`, `AMBEFEC.cpp` | GPL-2.0 |
| TX generator incl. VW | github.com/boatbod/op25 `op25/gr-op25_repeater/lib/ysf_tx_sb_impl.cc`, `ysf_const.h`, `apps/tx/dv_tx.py -p ysf [-R]` | GPL-3.0 |
| RX decoders | github.com/lwvmobile/dsd-fme (ISC + GPL-2 parts), github.com/arancormonk/dsd-neo (GPL-3.0) | |
| SDR | github.com/f4exb/sdrangel (DSD demod plugin) | GPL-3.0 |

### 3.4 Hotspot side

* MMDVM-Host `[System Fusion] Enable=1`, `LowDeviation=0`. YSFGateway or DGIdGateway handles reflector/DG-ID routing. Simplex and duplex both work, with no timing constraints: YSF is continuous FDMA.
* The radio's TX must send: several header frames (FI=0, CSD1/CSD2 with its callsign), communication frames (FI=1, DT=2 for DN) with FN cycling, then a terminator (FI=2).
* **DG-ID** (FICH b3) selects the network on DGIdGateway setups. Use 0 for the default/"pass-all" route.
* Reflector change normally goes through Wires-X data frames, which are complex. Simpler alternatives: hotspot dashboard or startup reflector. YSF2DMR/YSFGateway-style **DTMF commands** (`DTMF.cpp` exists in YSF2DMR/YSF2NXDN [verified file list]) can also work, because mbelib-neo's AMBE+2 encoder can emit DTMF *tone frames*.
* YSF2DMR maps the YSF callsign to a DMR ID through DMRIds.dat [verified README].

### 3.5 Feasibility notes

* RX: almost entirely reuse. New pieces: FS correlator, FICH (Viterbi + Golay + CRC), V/D2 VCH un-whiten / de-repeat, DCH callsign decode, and an IMBE decoder hookup for VW.
* TX: needs the generic 4FSK TX path (§8) plus the AMBE+2 encoder (DN) or IMBE encoder (VW). YSF TX framing is simpler than DMR because there is no TDMA.

---

## 4. DMR TX, and what "DMR xmode" requires

### 4.1 Air interface reminders (ETSI TS 102 361-1)

* 4FSK 4800 sym/s, ±1944/±648 Hz, RRC α=0.2, 12.5 kHz, 2-slot TDMA, 30 ms slots, 60 ms frame per slot.
* Burst = 264 bits (27.5 ms): 108 payload + 48 sync-or-EMB + 108 payload. The BS adds a 24-bit CACH; the MS has 2.5 ms of guard/ramp instead.
* **Sync patterns (48 bits)** [verified MMDVM DMRDefines.h]:
  * BS voice `0x755FD7DF75F7`, BS data `0xDFF57D75DF5D`
  * **MS voice `0x7F7D5DD57DFD`, MS data `0xD5D7F77FD757`**
  * Voice sync is the bitwise complement of the matching data sync.
  * ETSI also defines DMO TS1/TS2 direct-mode syncs (TS 102 361-1 §9.1.1). MMDVM does not accept these; it correlates only MS-sourced patterns in both DMO and duplex RX [verified `DMRDMORX.cpp`, `DMRSlotRX.cpp`, `DMRIdleRX.cpp`].
* **Voice call sequence (MS):**
  1. Voice LC Header: data sync, Slot Type DT=1, Full LC 72 bits + RS(12,9) parity masked 0x969696, BPTC(196,96).
  2. Voice superframes of 6 bursts A–F. Burst A carries MS voice sync. B–F carry EMB (CC 4 + PI 1 + LCSS 2 → QR(16,7,6)) plus 32 bits of embedded signalling: the embedded LC (72-bit LC + 5-bit checksum → BPTC 128 bits) is split across B–E; F carries null, RC or talker-alias data.
  3. Terminator with LC: DT=2, mask 0x999999.
  * Each burst carries 3 AMBE+2 frames (72-bit FEC'd), so 50 vocoder frames/s.
* LC contents: FLCO (group 0x00 / private 0x03), FID, service options, 24-bit destination (TG), 24-bit source (DMR ID).

### 4.2 What the MMDVM hotspot accepts

**Simplex hotspot (MMDVM-Host `Duplex=0`, DMO):**
* `CDMRDMORX` correlates **MS data and MS voice** syncs anywhere in the stream; no slot timing is needed [verified].
* Everything received is delivered as **slot 2** (`serial.writeDMRData(true, …)` [verified]). The radio's call is therefore TS2.
* Colour code must match (default `ColorCode=1`). The hotspot also transmits MS-sourced syncs back (needs the RX change in §2).
* Continuous carrier with bursts every 60 ms, or a carrier held during the gaps, is fine: the TH-D74 cannot ramp its PA per burst and does not need to.

**Duplex hotspot (the user's: TX 438.725 / RX 433.725, `Duplex=1`):**
* `CDMRRX` has two per-slot receivers. Their windows are started by `MARK_SLOT1/2` marks that the modem's *own TX* writes when it emits each CACH (`CDMRTX::createCACH` → `m_markBuffer[2] = MARK_SLOTx`), delayed by `DMRDelay` [verified].
* So **uplink bursts must be time-aligned to the hotspot's downlink framing**. When the BS is idle, `CDMRIdleRX` looks only for an MS *data* sync with the right CC (wake-up / header) [verified]. MMDVM-Host comments "Wakeups always come in on slot 1".
* Required MS behaviour:
  1. Send a data burst (e.g. Voice LC header or BS-activation CSBK) to wake the BS.
  2. Switch to RX and acquire the downlink CACH/BS sync. **We already decode BS bursts; we need the CACH TC bit for slot identity.**
  3. Key up on the uplink frequency and transmit voice bursts every 60 ms at the slot offset, free-running on the DSP's 0.5 ms block clock. Drift between two TCXO-referenced clocks over a 3-minute over is well under 1 ms; this needs to be measured.
  * The TH-D74 cannot receive while transmitting; that is acceptable.
* **Recommendation:** bring DMR TX up against the hotspot in **simplex mode first**, a configuration change on the Pi. Then implement the duplex wake-up and timing.

**Routing/identity** (both modes):
* Source ID = the user's DMR ID. BrandMeister requires it to be registered and to match the hotspot owner or callsign.
* Destination = TG; group call is FLCO 0. Static or dynamic TGs per BrandMeister.
* Cross-mode: DMRGateway routes the TG prefix to DMR2YSF / DMR2NXDN (both prefix "7", so only one can be active in DMRGateway at a time per WPSD/Pi-Star notes [unverified]).
* DMR2M17 and DMR2P25 transcode on the Pi with md380_vocoder, which is ARM-only on the Pi side.

### 4.3 Radio-side TX work list

1. Mic PCM → 8 kHz (decimate 48→8 kHz) → AMBE+2 encoder (mbelib-neo) → 49-bit frames → DMR AMBE FEC (Golay 24/23 + PRNG + interleave; inverse of our existing RX tables).
2. Burst assembly: LC header, superframe A–F with EMB / embedded LC, terminator. All encoders are cheap: BPTC, RS(12,9), QR(16,7,6), Golay(20,8) for the slot type.
3. 4FSK modulator: polyphase RRC α=0.2, 10 samples/symbol, into the modulator DAC channel (frame struct +28) during TX (§8).
4. TDMA scheduler: 27.5 ms of symbols every 60 ms. In duplex, slot alignment from the last received downlink.
5. UI: TG, colour code, slot and own ID. Initially compile-time or from a reused memory field. ARM work.

### 4.4 References

| Piece | Repo / file | Licence |
|---|---|---|
| MS framing as received by the hotspot | MMDVM `DMRDMORX.cpp`, `DMRSlotRX.cpp`, `DMRIdleRX.cpp`, `DMRDefines.h`; MMDVM-Host `DMRSlot.cpp`, `Sync.cpp` (BS vs MS choice), `DMRFullLC.cpp`, `DMREMB.cpp`, `DMREmbeddedData.cpp`, `BPTC19696.cpp`, `RS129.cpp`, `QR1676.cpp`, `AMBEFEC.cpp` | GPL-2.0 |
| TX modulator reference | MMDVM `DMRDMOTX.cpp` (RRC 0.2, levels ±1362/±454) | GPL-2.0 |
| A DMR transmitter (BS-sourced) | OP25 `lib/dmr_bs_tx_bb_impl.cc`, `dmr_const.h`, `apps/tx/dv_tx.py -p dmr` | GPL-3.0 |
| Cross-mode programs | github.com/g4klx/MMDVM_CM `DMR2YSF/`, `DMR2NXDN/`, `DMR2M17/`, `DMR2P25/`, `YSF2DMR/` … | GPL-2.0 ("amateur and educational use") |
| Spec | ETSI TS 102 361-1 v2.7.1: https://www.etsi.org/deliver/etsi_ts/102300_102399/10236101/ | |

---

## 5. M17

### 5.1 Air interface (M17 spec v2.1.1, 2026-11-19, github.com/M17-Project/M17_spec `M17_spec.tex`) [verified]

* 4FSK, **4800 sym/s (9600 bit/s), h = 1/3**, 9 kHz occupied, ≥12.5 kHz spacing.
* Dibit 01→+3 (+2.4 kHz), 00→+1 (+0.8), 10→−1 (−0.8), 11→−3 (−2.4).
* **RRC α=0.5** at TX and RX; ×10 upsampling (48 kHz) recommended, ≥8-symbol span (81 taps).
* Transmission = preamble 40 ms (192 symbols, alternating ±3) + sync burst + payload … + **EOT** 40 ms of repeating `0x555D`.
* Frame = 16-bit sync + 368-bit payload = 384 bits = 40 ms.
* **Sync words:**
  * LSF `0x55F7` (+3 +3 +3 +3 −3 −3 +3 −3, preamble +3,−3)
  * Stream `0xFF5D` (−3 −3 −3 −3 +3 +3 −3 +3)
  * Packet `0x75FF`
  * BERT `0xDF55` (preamble −3,+3)
  * EOT `0x555D`
* **Randomizer:** payload bits XOR a fixed 46-byte (368-bit) sequence starting 0xD6 …, ending 0xC3. Interleaver: QPP π(x) = (45x + 92x²) mod 368.
* **LSF:** DST 48 + SRC 48 + TYPE 16 + META 112 + CRC16 (poly 0x5935, init 0xFFFF; test "123456789" → 0x772B) = 240 bits + 4 flush → K=5 r½ (G1 = 1+D³+D⁴, G2 = 1+D+D²+D⁴) → 488 → **P1** puncture (61-entry partial matrix, 46 ones, ×8) → 368.
* **Stream frame:**
  * LICH 48 bits (40-bit chunk of the LSF + 3-bit LICH_CNT mod 6) → 4 × Golay(24,12), g = 0xC75 → 96 bits.
  * Plus FN 16 bits (MSB = last frame) + 128-bit payload = 144 + 4 flush → conv → 296 → **P2** (drop every 12th) → 272.
  * 96 + 272 = 368.
* **TYPE:** packet/stream bit, data type (01 data, 10 voice, 11 voice+data), encryption type/subtype, signed-stream bit, **CAN (4 bits)**.
* **META:** text (4 × 13-byte UTF-8 blocks, ≤52 chars), GNSS, extended callsign, or crypto nonce. v2.1.0 adds a SHA-256 stream hash and an authentication frame.
* **Addresses:** base-40 callsign (space, A–Z, 0–9, '-', '/', '.'), ≤9 chars in 48 bits, broadcast `0xFFFFFFFFFFFF`. The text displays directly with no ID database.

### 5.2 Vocoder: Codec2

| Item | Value |
|---|---|
| Voice | 3200 bit/s: 2 × 64-bit frames (20 ms each) per 40 ms M17 frame |
| Voice + data | 1600 bit/s: 64 bits speech + 64 bits data per frame |
| Implementations | drowe67/codec2 (LGPL-2.1, all modes); **M17-Project/Codec2-mod** (LGPL-2.1, 3200 only, embedded) |
| Codec2-mod on Cortex-M4F @100 MHz | encode 4.17 ms avg / 4.55 ms max, decode 5.47 / 6.61 ms (`split-no-doubles` branch) |
| Codec2-mod memory | 19.5 KiB flash, encoder state 19.6 KiB, decoder state 16.2 KiB, decode stack 5.1 KiB, no heap |
| Reference codec2 on the same chip | 14.5 ms encode, 167 KiB flash |

Source: https://github.com/M17-Project/Codec2-mod README [verified]. The `split-no-doubles` branch also removes double-precision promotion. That matters on the C674x: we already had to remove software double-division from mbelib.

### 5.3 Reference implementations

| Piece | Repo / file | Licence |
|---|---|---|
| Spec | github.com/M17-Project/M17_spec (`M17_spec.tex`; spec.m17project.org) | text GFDL-1.3, code GPL-2.0+ |
| C library (encode/decode, Viterbi, Golay, interleave) | github.com/M17-Project/libm17 | GPL-2.0 |
| Full radio firmware doing M17 over an FM radio's baseband (closest analogue to us) | github.com/OpenRTX/OpenRTX `openrtx/src/protocols/M17/` (`Demodulator.cpp`, `FrameDecoder.cpp`, `FrameEncoder.cpp`, `Modulator.cpp`, `Golay.cpp`, `LinkSetupFrame.cpp`, `MetaText.cpp`), `include/protocols/M17/Viterbi.hpp`, `Correlator.hpp`, `ClockRecovery.hpp`, `DevEstimator.hpp`, `rtx/OpMode_M17.cpp`; codec2 via `subprojects/codec2.wrap` | GPL-3 (REUSE `LICENSES/`) [unverified exact SPDX] |
| Demodulator | github.com/mobilinkd/m17-cxx-demod | GPL-3.0 |
| Hotspot modem | MMDVM_HS `M17RX.cpp`, `M17TX.cpp`, `M17Defines.h` (still present [verified]); **removed from g4klx/MMDVM** | GPL-2.0 |
| Hotspot hosts | WPSD **M17 community fork** (DK1MI et al.); github.com/n7tae/mspot (GPL-3.0; CC1200 hat, with an `mmdvm` branch for MMDVM firmware 1.6); N1ADJ m17-gateway | |
| Reflectors | mrefd; github.com/nostar/urfd (GPL-3.0, M17 plus XLX superset with transcoding) | |
| Cross-mode | MMDVM_CM `M172DMR/`, `M172YSF/`, `DMR2M17/`, `USRP2M17/` | GPL-2.0 |

### 5.4 Hotspot side (important risk)

* **G4KLX removed M17 from MMDVM-Host on 2025-07-07** ("Make space for dPMR") and announced it on 2025-07-12. M17Gateway/M17Client were removed from his GitHub, and M17 was later removed from the g4klx/MMDVM firmware. The current tree has no `M17*.cpp` [verified tree listing]. Sources: radioreference forum thread, ICQ Podcast, m17project.org WPSD community-fork post.
* Whether the user's "Pi-Star-like" hotspot can do M17 depends on its MMDVM-Host build:
  * WPSD community fork: M17 present, needs modem firmware ≥1.6.
  * Pi-Star / upstream: likely no M17.
  * MMDVM_HS firmware still contains M17.
* **Open question for the user:** which host image and version they run.
* Settings: hotspot M17 **CAN** (0–15) must match the radio's LSF TYPE CAN. The hotspot links to a reflector module. The radio's DST is the reflector/module or a command callsign (e.g. "ECHO", "UNLINK", "INFO" — exact command set per gateway [unverified]).
* No TDMA, no timing constraint; simplex or duplex both work.

### 5.5 Feasibility

* RX: easy. New RRC (α=0.5), correlators, Viterbi (shared with YSF/NXDN), Golay (shared), P1/P2 depuncture, QPP de-interleave, derandomiser, then the Codec2 decoder.
* TX: modulator (α=0.5) plus Codec2 encoder. Simplest TX framing of all modes: one LSF, then continuous frames.

---

## 6. NXDN (NXDN48 = 6.25 kHz; NXDN96 noted)

### 6.1 Air interface

| Item | NXDN48 (amateur/MMDVM) | NXDN96 |
|---|---|---|
| Rate | 4800 bit/s, **2400 sym/s** | 9600 bit/s, 4800 sym/s |
| Deviation | **±1050 / ±350 Hz** | ±2400 / ±800 Hz [unverified] |
| Channel | 6.25 kHz | 12.5 kHz |
| Shaping | RRC α=0.2 **combined with an x/sin(x) (inverse-sinc) TX filter**. MMDVM: `rcosdesign(0.2, 8, 10, 'sqrt')` then a 22-tap `NXDN_SINC_FILTER` [verified] | same family |
| Frame | 80 ms = 384 bits = 192 symbols | 80 ms = 768 bits |
| Voice | AMBE+2 3600x2450 "EHR", 4 VCH per frame (49 bits → 72 bits, **identical Golay/PRNG FEC to DMR** [verified NXDNAudio.cpp PRNG_TABLE + Golay24128]) | EHR or EFR (AMBE+2 full-rate 7200) |

* Deviation check: MMDVM NXDN level 735 vs DMR 1362 → 1944 × 735/1362 = 1049 Hz, which confirms ±1050.
* NXDN48 frame layout [ref-code MMDVM-Host NXDNDefines.h, NXDNSACCH.cpp, NXDNFACCH1.cpp, NXDNLICH.cpp]:
  * **FSW** 20 bits `0xCDF59` = −3 +1 −3 +3 −3 −3 +3 +3 −1 +3.
  * **LICH** 16 bits = 8 info bits (RFCT 2, FCT/USC 2, Option/steal 2, Direction 1, even parity 1), each sent as one dibit with a fixed '1' second bit.
  * **SACCH** 60 bits: 18 data + RAN(6) + structure(2) = 26, + CRC6 + 4 tail = 36 → K=5 r½ → 72 → puncture 12 (positions 5, 11, … 71) → 60 → 12×5 interleave.
  * **4 × VCH 72 bits**, or **FACCH1** (80 info + CRC12 + 4 tail → 192 → puncture 48 → 144, 9×16 interleave) stealing VCH pairs.
  * Everything after the FSW is **scrambled with PN9** (`SCRAMBLER[]` in NXDNControl.cpp).
* Signalling: **RAN** 6 bits (SACCH). The VCALL layer-3 message (type 0x01) gives call type, **source unit ID (16 bits), destination group ID (16 bits)**, cipher type and key ID. TX_REL (0x08) ends the call. The SACCH superframe (SR 4/4…1/4) spreads the VCALL over 4 frames for late entry.
* Primary spec: NXDN Technical Specifications Part 1-A, Common Air Interface (NXDN Forum; v1.3 mirrored at qsl.net/kb9mwr/projects/dv/nxdn/NXDN-TS-1-A_v0103.pdf, HTTP 200 checked). The CAI is also summarised in ITU-R Report M.2014-3.

### 6.2 Vocoder

AMBE+2 3600x2450: the same mbelib decode path as DMR, and the same encoder as DMR TX.

### 6.3 References

| Piece | Repo / file | Licence |
|---|---|---|
| Modem | MMDVM `NXDNRX.cpp`, `NXDNTX.cpp` (RRC + sinc), `NXDNDefines.h`; MMDVM_HS same names | GPL-2.0 |
| Protocol | MMDVM-Host `NXDNControl.cpp` (scrambler, RAN filter), `NXDNLICH.cpp`, `NXDNSACCH.cpp`, `NXDNFACCH1.cpp`, `NXDNUDCH.cpp`, `NXDNLayer3.cpp`, `NXDNConvolution.cpp`, `NXDNCRC.cpp`, `NXDNAudio.cpp`, `NXDNKenwoodNetwork.cpp`, `NXDNIcomNetwork.cpp` | GPL-2.0 |
| RX reference already in our repo | `ref/dsd_src/src/nxdn_voice.c`, `nxdn_data.c`, `nxdn96.c` (original DSD) | ISC |
| Also | DSD-FME / dsd-neo, SDRangel | ISC+GPL-2 / GPL-3 |

### 6.4 Hotspot side

* `[NXDN] Enable=1, RAN=1`. MMDVM-Host drops frames whose RAN ≠ configured RAN unless the received RAN is 0 [verified NXDNControl.cpp: `if (ran != m_ran && ran != 0U)`].
* NXDNGateway handles TGs. The radio needs an **NXDN ID** (16-bit, radioid.net NXDN database) and a TG as the VCALL destination.
* Simplex or duplex; no TDMA.
* MMDVM's NXDNTX sends a preamble (`0x57 0x75 0xFD`) before frames [verified]. The radio's TX should do the same.

### 6.5 Feasibility

* **RX:** the IF path is fine. The service manual gives one channel-selectivity figure (−6 dB ≥12 kHz) for FM/NFM. A 6.25 kHz signal through a 12.5 kHz IF only costs some noise bandwidth before the discriminator; the DSP's matched filter removes the out-of-band noise afterwards. Expect a ~1–2 dB sensitivity penalty versus a dedicated 6.25 kHz radio [est]. NFM mode (±2.5 kHz rated) is the right RX setting.
* The discriminator signal is about 55% of DMR's amplitude. The LS level fit handles that, and the FIR runs at 24 kHz after decimation, so cost stays similar.
* **TX:** a small deviation (±1050 Hz) is easy. Needs the inverse-sinc shaping and good low-frequency response, because the symbol period is twice DMR's.

---

## 7. POCSAG (DAPNET paging)

### 7.1 Air interface

| Item | Value | Source |
|---|---|---|
| Modulation | 2FSK NRZ, **±4.5 kHz**, higher frequency = 0, lower = 1 [secondary: Wikipedia; check M.584] | ITU-R M.584-2: https://www.itu.int/dms_pubrec/itu-r/rec/m/R-REC-M.584-2-199711-I!!PDF-E.pdf |
| Rates | 512 / 1200 / 2400 bit/s; **DAPNET = 1200** | MMDVM_HS README "POCSAG 1200" |
| Preamble | ≥576 bits of 1010… | MMDVM `POCSAG_PREAMBLE_LENGTH_BYTES = 18 × 4` = 576 bits [verified] |
| Batch | sync codeword **0x7CD215D8** + 8 frames × 2 codewords; idle codeword 0x7A89C197 [unverified] | |
| Codeword | 32 bits = flag(1) + 20 data + BCH(31,21) 10 check bits + even parity | |
| Address codeword | flag 0, 18 address bits, 2 function bits. RIC = (address << 3) \| frame number (position in batch) | |
| Message codeword | flag 1, 20 bits. Numeric = 4-bit reversed BCD; alphanumeric = 7-bit ASCII LSB-first packed across codewords | |
| MMDVM TX shaping | rectangular NRZ through a 6-tap moving average at 24 kHz, level ±1700 | [verified POCSAGTX.cpp] |

### 7.2 DAPNET / hotspot

* MMDVM-Host `[POCSAG] Enable=1, Frequency=439987500` (example config [verified]). DAPNETGateway connects with the transmitter callsign + **AUTHKEY** from hampager.de registration. A POCSAG **whitelist of RICs** is optional; it also suppresses group and time messages unless those RICs are listed (hampager.de/dokuwiki mmdvm page [verified]).
* The hotspot **only transmits** POCSAG. It retunes to the POCSAG frequency between other-mode traffic (MMDVM `POCSAGTX.cpp`, hotspot firmware ≥1.4.1).
* The user needs a DAPNET subscriber registration (own RIC). The radio filters on that RIC plus chosen rubric/group RICs.
* DAPNET also broadcasts time and rubric (news) pages [unverified RIC numbers]. Optional: show rubrics or set the clock.

### 7.3 Radio side

* RX only. The radio sits on 439.9875 on one band (wide FM preferred: Carson BW ≈ 2 × (4.5 + 1.2) = 11.4 kHz, fine in FM; NFM may clip the discriminator slightly) while the other band works the hotspot or anything else.
* Our DSP already processes both bands every block, so POCSAG can run concurrently with any voice mode.

### 7.4 Reference implementations

| Piece | Repo / file | Licence |
|---|---|---|
| RX decoder | github.com/EliasOenal/multimon-ng `pocsag.c` | GPL-2.0 |
| Hotspot TX | MMDVM `POCSAGTX.cpp`; MMDVM_HS `POCSAGTX.cpp`, `POCSAGDefines.h`; MMDVM-Host `POCSAGControl.cpp`, `POCSAGNetwork.cpp` | GPL-2.0 |
| SDR | SDRangel POCSAG demod plugin | GPL-3.0 |

### 7.5 Cost

Negligible: integrate-and-dump plus a DPLL at 1200 bit/s, a 32-bit sync correlator, and a BCH(31,21) syndrome table (1–2 bit correction). Well under 1 Mcycles/s, under 4 KB code.

### 7.6 UI caveat

The current caller-ID path gives about 9 columns. Page text (up to ~80 chars) needs either a scrolling/alternating ticker on that line or reuse of the **APRS message list screen**, which would make pages browsable. The second option is a separate ARM RE task.

---

## 8. TX path: what is known and the questions for the TX-path RE agent

Known [PLAN.md + service manual `ref/service_manual/sm.txt` lines ~160–170 and 1067–1076]:

* TX baseband is generated in the DSP. Mic goes IC881 → codec → McASP → DSP. The DSP outputs via McASP AXR1.R (frame struct **+28 "modulator DAC"**, generator at 0x118047c0, zeroed on RX in 0x1180b5a0) → codec IC707 → split into **MOD VCO AMP (IC720) → DAC IC671 → VCO** and **MOD TCXO AMP (IC720) → reference oscillator X362**. This is **two-point modulation**, which keeps FM response flat into the PLL loop bandwidth: the requirement for 4FSK and G3RUH 9600.
* The DSP already produces "1200/9600 bit/s data" and "DV GMSK" baseband. The manual says 9600 packet is "subjected to the baseband filter only", i.e. a flat data path exists.
* Rated deviation: FM ±5.0 kHz, NFM ±2.5 kHz. D-STAR GMSK peak is ±1.2 kHz (h=0.5). 4FSK peaks with RRC overshoot: DMR ≈ ±2.3 kHz, M17 ≈ ±2.9 kHz, YSF ≈ ±3.2 kHz, NXDN ≈ ±1.3 kHz [est]. All fit within the ±5 kHz design.
* The 48 kHz output rate gives integer samples per symbol: 10 (DMR/YSF/M17), 20 (NXDN48), 40 (POCSAG).

Questions for the TX-path RE agent:

1. In DV mode TX, can the +28 channel be overwritten with our own 48 kHz baseband after (or instead of) the stock GMSK generator? Is any filtering, limiting or pre-emphasis applied downstream inside the DSP?
2. **Scale factor:** DAC full-scale ↔ deviation in Hz for each band. Is it the same in DV, FM and NFM? Is there a per-band or per-frequency calibration table in the ARM/EEPROM (TX deviation adjust items in the service manual's adjustment section)?
3. **LF response:** is the codec/IC720 path AC-coupled, and at what corner? Test with a long +3 run or a 10–50 Hz square wave, checked with an SDR or the hotspot's MMDVMCal deviation/BER readout.
4. **TX polarity** per band. RX polarity differs per band (A +1, B −1), and TX may too. Detect it by trying both and watching the hotspot dashboard or MMDVM debug.
5. **Key-up latency** (PTT → stable carrier on frequency) and **TX↔RX turnaround**, needed for the DMR duplex wake-up then listen then transmit sequence.
6. How to stop the stock D-STAR state machine (header, slow data, DVSI encoder) without breaking PTT/keying. Alternatively, a cleaner hook on the ARM side to key TX in a "data" state.
7. Where mic PCM is available pre-vocoder in DV mode (48 kHz from McASP RX?) so our encoder can tap it.
8. ARM UI: piggyback new modes on DV mode with a flag (e.g. a reserved memory field), or add a real mode value (MD).

**Bootstrap idea (no vocoder needed):** first TX tests can replay pre-encoded frames from a file stored in DDR, e.g. a recorded AMBE+2 voice sequence or a Codec2 test vector, framed as DMR, YSF or M17. That proves modulator, deviation, polarity and framing against the hotspot before any encoder port.

---

## 9. Vocoders: decode and ENCODE availability

| Codec | Used by | Open decoder | Open **encoder** | Licence | Notes |
|---|---|---|---|---|---|
| AMBE+2 3600x2450 (half-rate) | DMR, YSF DN/V/D1, NXDN48, P25 P2, dPMR | mbelib (szechyjs; **vendored**); mbelib-neo | **mbelib-neo** `mbe_ambe2450EncoderAlloc / mbe_encodeAmbe2450Parms / mbe_encodeAmbe3600x2450Frame` (`src/ambe/ambe3600x2450_enc.c`, `ambe_encoder.c`, `ambe_enc_search.c`, `src/core/mbe_speech_analysis.c`, `mbe_encoder.c`, `mbe_tone_detect.c`); **OP25** `gr-op25_repeater/lib/ambe_encoder.cc` (Max Parke 2016) | mbelib ISC; mbelib-neo GPL-2.0-or-later (+ ISC core, + pffft-neo GPL-2.0+/PFFFT notice); OP25 GPL-3.0+ | mbelib-neo: DVSI-vector parity documented in `docs/dvsi-parity.md`, tone frames (DTMF etc.), "on-air interoperability not verified". OP25: quality reported as intelligible but below DVSI [unverified]. |
| IMBE 7200x4400 (full-rate) | YSF VW, P25 Phase 1 | mbelib `imbe7200x4400.c`; mbelib-neo; OP25 `imbe_vocoder/decode.cc` | **mbelib-neo** `mbe_encodeImbe4400Parms / mbe_encodeImbe7200x4400Frame`; **OP25** `imbe_vocoder/` (Pavel Yazev, fixed-point, `encode.cc`, `pitch_est.cc`, `sa_encode.cc`, `v_uv_det.cc`) | GPL-2.0+ / GPL-3 (Yazev files carry only "(c) 2009", no licence text) | Yazev's code is fixed-point ETSI-basic-op style, a good fit for a DSP if intrinsics are mapped |
| AMBE 3600x2400 (D-STAR) | D-STAR | mbelib | mbelib-neo `mbe_encodeAmbe2400Parms`; OP25 `ambe_encoder` dstar mode | as above | Not needed: the stock DVSI vocoder in our DSP does D-STAR |
| Codec2 3200 / 1600 | M17 | codec2, Codec2-mod | codec2, **Codec2-mod** | LGPL-2.1 | No patents asserted; open design |
| DVSI binary (md380_vocoder, md380-emu) | — | — | — | DVSI proprietary | **Excluded**: copyright, plus Cortex-M4 Thumb-2 code that cannot execute on ARM926EJ-S or C674x |

**Licence compatibility.** Our repo already mixes ISC (mbelib, DSD) and GPL-3.0 code.
* mbelib-neo (GPL-2.0-*or-later*), Codec2/Codec2-mod (LGPL-2.1, which may be relicensed to GPL), MMDVM/MMDVM-Host (GPL-2.0, check each file for "or later"; most G4KLX headers say "either version 2 of the License, or (at your option) any later version"), OP25 (GPL-3.0+), libm17 (GPL-2.0) and multimon-ng (GPL-2.0) can all be combined into a GPL-3.0 DSP image, provided GPL-2.0-*only* files are avoided or the whole image is kept GPL-2-compatible.
* **Action:** check each MMDVM-family file header for "or later" before porting code verbatim. Re-implementing from the spec tables avoids the question.
* mbelib-neo's TETRA tables are ETSI data with unresolved redistribution permission. Do not import `src/tetra/`.

**Patents.** mbelib-neo's dated review (2026-10-17) flags US 8,359,197 (projected expiry 2028-05-20) and US 8,595,002 (half-rate family, open). Hobbyist amateur use is the user's call; note it in the README the same way mbelib-neo does.

**Speculative alternative for AMBE+2 encode.** The stock DSP contains DVSI's **D-STAR AMBE 3600x2400 encoder** (API task 0x11818260; codebooks at file 0x7edd8). Both codecs share the MBE model, so transcoding at the parameter level is possible: run the stock DVSI encoder, decode its 49 bits to MBE parameters with mbelib's 2400 decoder, then re-quantise with mbelib-neo's 2450 quantiser, skipping speech analysis entirely. The cost is a second quantisation loss, but it uses DVSI-grade analysis and very little CPU. Worth an experiment if the mbelib-neo analysis is too slow or sounds poor. Needs RE of the stock encoder's input path.

---

## 10. DSP cost estimates (C674x @ 278.4 MHz; 139.2k cycles per 0.5 ms block)

Baseline measurements from PLAN.md:
* DMR RX ≈ 12k cycles/block/band (≈ 24 Mcycles/s per band, ~9%).
* AMBE+2 decode + synthesis ≈ 15k/block average during voice (≈ 30 Mcycles/s), heavy stages ≤ 57k, spread across blocks.
* Worst block today ≈ 104–114k (75–82%) = two RX baselines plus one heavy job.
* Stock firmware's own per-block load has **not** been measured separately. This should be measured, since it bounds everything.

| Function | Estimate (Mcycles/s) | Reasoning |
|---|---|---|
| 4800-baud RRC matched filter + correlators, per band | 20–24 (measured for DMR) | Shared by DMR, YSF and M17. Extra correlators (YSF 20 sym, M17 4 × 8 sym, DMR MS 2 × 24) add < 1 |
| NXDN48 front end (decimate to 24 kHz + RRC/sinc) | 10–14 | Half the FIR rate, double the taps per symbol |
| POCSAG front end | < 1 | 40-sample integrate and dump |
| Viterbi K=5 (YSF FICH+DCH, NXDN SACCH/FACCH, M17 LSF/stream) | < 1 | 16 states × ~150–250 steps per 40–100 ms frame × ~10 cycles |
| Golay/BCH/CRC/de-interleave/derandomise | < 0.5 | Table driven |
| AMBE+2 decode (DMR/YSF DN/NXDN) | ~30 (measured) | 50 frames/s in every mode |
| IMBE decode (YSF VW) | ~30–40 [est] | Same mbelib synthesis, up to 56 harmonics, 50 frames/s |
| Codec2 3200 decode (M17) | 15–30 [est] | 547k cycles/frame on M4F (Codec2-mod) × 50 frames/s = 27 Mcycles/s on M4. The C674x has 2 SP MACs/cycle but GCC c6x scheduling is weak, so assume 0.5–1.0× of the M4's cycle count |
| AMBE+2 / IMBE **encode** (mbelib-neo) | 25–70 [est, **benchmark first**] | Per 20 ms: 256-point windowed FFT(s), pitch search, spectral amplitude estimation, V/UV, then a codebook search with two refinement passes. Roughly 3–4× decoder parameter work. Run `bench_encode` from mbelib-neo on a host and on the DSP early |
| OP25 Yazev IMBE/AMBE encode | 30–80 [est] | Fixed-point basic ops. Cheap only if `L_mac` etc. map to C6x intrinsics (`_sadd`, `_smpy`); GCC c6x may lack them, giving a 3–5× penalty |
| Codec2 3200 encode (M17) | 10–25 [est] | 417k cycles/frame on M4F = 21 Mcycles/s |
| Mic 48→8 kHz decimation | 1–2 | ~64-tap polyphase |
| 4FSK modulator (polyphase RRC, 10 sps) | 0.5–1 | ~8 MACs per output sample |

**What fits together:**
* **RX, any one voice mode on one band + monitoring on the other band:** 2 × 24 (front ends) + ≤ 40 (vocoder) ≈ 90 Mcycles/s average (~32%). Peaks are controlled by the existing one-heavy-job-per-block scheduler. Fits, and matches today's DMR load.
* **POCSAG concurrently with any of the above:** adds < 1%.
* **TX (half-duplex, so RX demod and vocoder decode are idle; the RX front end on the other band can keep running):** encoder ≤ 70 + mod/decimation ≤ 3 + one RX front end 24 ≈ ≤ 100 Mcycles/s (~35%). Fits even with a pessimistic encoder.
* **Memory:**
  * L2 has only about 3.4 KB free (L2 end 0x1183F270), so new code goes to **DDR** (cached; MAR194=1), about 420 KB free after DMR.
  * Per-mode needs: Codec2-mod ~20 KB code + 36 KB state + 5 KB stack. mbelib-neo encoder plus pffft plus tables, estimated 60–120 KB. IMBE decode tables ~10–20 KB. YSF/NXDN/M17 framing ~10–20 KB each. POCSAG ~4 KB.
  * Only one voice mode is active at a time, so use a **per-mode L2 overlay**: copy the active mode's hot loops (FIR, synthesis or analysis inner loops) from DDR into a shared L2 window on mode switch.
  * Move cold DMR code out of L2 to make that window, e.g. 16–24 KB.

---

## 11. Comparison table

| Mode | RX difficulty | TX difficulty | Vocoder (decode / encode) and licence | CPU (avg, active) | Hotspot prerequisites | Value to user |
|---|---|---|---|---|---|---|
| **DMR TX** (MS) | — (RX done; add MS sync for simplex hotspots: trivial) | **High**: TX path RE, TDMA timing, duplex wake-up and slot alignment, encoder port | AMBE+2: mbelib (ISC) / **mbelib-neo** (GPL-2.0+) | TX ≈ 30–75 | ID registered, CC match; simplex = TS2 | **Highest**: DMR + YSF + NXDN networks via cross-mode |
| **YSF DN** | **Low**: shared front end and vocoder; FICH Viterbi | Medium: same encoder as DMR, no TDMA, simpler | AMBE+2 (as DMR) | RX ≈ 55 | `[System Fusion]` on; DG-ID | High: big network, YSF2DMR/YSF2NXDN |
| **YSF VW** | Low–medium: IMBE decode hookup | Medium: IMBE encoder (mbelib-neo) | IMBE: mbelib ISC / mbelib-neo or OP25 Yazev | RX ≈ 60 | same | Medium: VW traffic on reflectors, YSF2P25 |
| **NXDN48** | Medium: new 2400-baud front end, scrambler, SACCH/FACCH | Medium: same encoder; inverse-sinc shaping; tight LF response | AMBE+2 (as DMR) | RX ≈ 45 | RAN match, NXDN ID | Medium: smaller amateur network |
| **M17** | Medium: new RRC, Viterbi/depuncture, **Codec2 port** | Medium: Codec2 encode; simplest framing | Codec2-mod (LGPL-2.1), no patent issues | RX ≈ 45–55, TX ≈ 35–50 | **M17-capable host** (WPSD fork / mspot); CAN | Medium–high: open mode, callsigns on display, reflectors |
| **POCSAG** | **Very low** | n/a (hotspot TX only) | none | < 1 | DAPNET registration + AUTHKEY; POCSAG freq | Medium: pages on the radio; needs message UI |
| (bonus) P25 Phase 1 RX | Low once YSF VW + NXDN exist (C4FM ±1.8 kHz, IMBE) | (later) | IMBE | ≈ 60 | — | Scanner value |
| (bonus) dPMR | Low (NXDN-like 2400 sym/s 6.25 kHz, AMBE+2) | | AMBE+2 | ≈ 45 | (G4KLX is adding dPMR to MMDVM-Host) | Low |

---

## 12. Recommended implementation order

The TX-path RE is a separate agent's work and gates all TX, so run **two tracks in parallel**.

**RX track** (each step reuses the previous one; each is shippable on its own):
1. **Generic multi-mode detector refactor**: shared 4800-baud front end with a correlator bank (DMR BS + **MS**, YSF, M17) and per-mode decoders behind one interface. Add DMR MS-sync RX immediately (needed for simplex-hotspot testing of our own DMR TX later).
2. **YSF RX (DN first, then VW).** Maximum reuse: same filter, same AMBE+2 vocoder. New: FICH Viterbi/Golay/CRC, V/D2 de-repeat, DCH callsigns on the display (≤10 chars fits). Then VW via mbelib IMBE decode (already in `ref/mbelib_src`, ISC). Validate with captures from the hotspot running YSF2DMR in reverse, or from a Fusion repeater.
3. **NXDN48 RX.** New 2400-baud path plus scrambler/LICH/SACCH/FACCH1; same vocoder. `ref/dsd_src/src/nxdn_*.c` (ISC) is a ready template.
4. **POCSAG RX** on the other band. Cheap; the main work is a page-display UI (ticker, or APRS message list RE).
5. **M17 RX.** Port Codec2-mod (`split-no-doubles` branch) to the C674x (DDR, L2 overlay for hot loops), α=0.5 RRC, LSF/LICH decode, callsign + META text on the display.

**TX track:**
1. TX-path RE answers (§8 Q1–Q8).
2. **Pattern TX**: replay pre-encoded frames (DMR MS voice from a file, then M17 Codec2 frames) to calibrate deviation and polarity and to prove the hotspot accepts them. Use **hotspot in simplex** first.
3. **Port mbelib-neo's AMBE+2 encoder** (benchmark on host and DSP first; fall back to OP25 or the stock-DVSI-transcode idea if needed). Then **DMR TX simplex TS2**, then **duplex** (wake-up, downlink-timed slots). This unlocks the DMR2YSF / DMR2NXDN cross-modes, the "dmr xmode" deliverable.
4. **YSF DN TX** and **NXDN TX**: same encoder, simpler framing.
5. **M17 TX**: Codec2 encode. Needs an M17-capable hotspot build.
6. Optional: **YSF VW TX** (IMBE encoder) → YSF2P25.

Rationale: RX modes are low-risk and immediately useful, and they build the shared infrastructure (Viterbi, Golay, multi-correlator, vocoder slot) that TX reuses. DMR TX has the highest payoff per unit of work, because cross-mode multiplies it, and it shares the encoder with YSF DN and NXDN. M17 is the only mode needing a second vocoder family and is the one with hotspot-software uncertainty, so it goes last on both tracks unless the user prioritises it.

---

## 13. Open questions

1. **Hotspot software/firmware:** Pi-Star version vs WPSD (community M17 fork), MMDVM_HS or full MMDVM, firmware version (M17 needs ≥1.6), simplex/duplex configurability. Is DMRGateway with the DMR2YSF/DMR2NXDN networks installed?
2. **Stock DSP per-block load** (excluding our hooks), to get the true headroom.
3. **TX-path questions** in §8 (scale, LF response, polarity, keying, mic tap, UI mode).
4. **DMR duplex uplink/downlink slot offset:** exact ETSI timing between inbound and outbound slots, as compensated by MMDVM `DMRDelay`. Verify against TS 102 361-1 §5 and on hardware.
5. **mbelib-neo encoder CPU and quality on the C674x** (float, pffft has no C6x SIMD path, so scalar). Interoperability with real DVSI decoders (BrandMeister → commercial radios) has not been verified upstream. Test via the hotspot's parrot TG (e.g. BM 9990).
6. **POCSAG polarity** per ITU-R M.584-2. Handle it with auto-polarity on the sync codeword anyway.
7. **YSF V/D1 vs V/D2 usage:** which radios send V/D1 today [unverified]. Implement V/D2 first.
8. **Licence hygiene:** GPL-2.0-only vs "or later" per MMDVM-family file if code is copied verbatim; do not import mbelib-neo `src/tetra/`.
9. **Legal TX:** all of these are permitted amateur emissions in the US 70 cm band. The operator is responsible for spurious emissions and occupied bandwidth of the modified transmitter, so verify with an SDR before on-air use.

---

## 14. Sources

Primary specifications:
* ETSI TS 102 361-1 (DMR air interface): https://www.etsi.org/deliver/etsi_ts/102300_102399/10236101/ (v2.7.1 latest listed)
* M17 Protocol Specification v2.1.1: https://github.com/M17-Project/M17_spec (`M17_spec.tex`), https://spec.m17project.org
* NXDN TS 1-A Common Air Interface (mirror): https://qsl.net/kb9mwr/projects/dv/nxdn/ ; ITU-R Report M.2014-3: https://www.itu.int/dms_pub/itu-r/opb/rep/R-REP-M.2014-3-2016-PDF-E.pdf
* ITU-R M.584-2 (POCSAG): https://www.itu.int/dms_pubrec/itu-r/rec/m/R-REC-M.584-2-199711-I!!PDF-E.pdf
* TIA-102.BABA / BABA-1 (IMBE / AMBE+2 half-rate): referenced by mbelib-neo docs
* Kenwood TH-D74 service manual: `ref/service_manual/sm.txt` (modulation circuit, deviation, selectivity)

Code and projects:
* MMDVM firmware: https://github.com/g4klx/MMDVM (GPL-2.0): `YSFRX/TX.cpp`, `NXDNRX/TX.cpp`, `POCSAGTX.cpp`, `DMRDMORX/TX.cpp`, `DMRSlotRX.cpp`, `DMRRX.cpp`, `DMRTX.cpp`, `DMRIdleRX.cpp`, `*Defines.h`
* MMDVM_HS: https://github.com/juribeparada/MMDVM_HS (GPL-2.0, still has `M17RX/TX.cpp`)
* MMDVM-Host: https://github.com/g4klx/MMDVM-Host (GPL-2.0; renamed from MMDVMHost; no M17)
* MMDVM_CM cross-modes: https://github.com/g4klx/MMDVM_CM
* mbelib-neo: https://github.com/arancormonk/mbelib-neo (README, `legal/patents.md`, `legal/status.md`, `docs/architecture.md`, `docs/dvsi-parity.md`)
* mbelib: https://github.com/szechyjs/mbelib (ISC)
* OP25 (boatbod): https://github.com/boatbod/op25 (`gr-op25_repeater/lib/ambe_encoder.cc`, `imbe_vocoder/`, `dmr_bs_tx_bb_impl.cc`, `ysf_tx_sb_impl.cc`, `apps/tx/dv_tx.py`, `apps/tx/readme.md`)
* DSD-FME: https://github.com/lwvmobile/dsd-fme ; dsd-neo: https://github.com/arancormonk/dsd-neo (GPL-3.0); original DSD in `ref/dsd_src` (ISC)
* Codec2: https://github.com/drowe67/codec2 (LGPL-2.1); Codec2-mod: https://github.com/M17-Project/Codec2-mod (LGPL-2.1, speed/memory tables); release note: https://m17project.org/2025/12/29/codec2-mod-released-for-testing/
* libm17: https://github.com/M17-Project/libm17 (GPL-2.0); OpenRTX: https://github.com/OpenRTX/OpenRTX ; m17-cxx-demod: https://github.com/mobilinkd/m17-cxx-demod (GPL-3.0); mspot: https://github.com/n7tae/mspot (GPL-3.0); urfd: https://github.com/nostar/urfd (GPL-3.0)
* multimon-ng: https://github.com/EliasOenal/multimon-ng (GPL-2.0); SDRangel: https://github.com/f4exb/sdrangel (GPL-3.0)

M17 removal from MMDVM and its aftermath:
* https://forums.radioreference.com/threads/removal-of-m17-from-the-mmdvm-project.490480/
* https://www.icqpodcast.com/news/2025/7/27/mmdvm-project-drops-support-for-m17-mode
* https://www.icqpodcast.com/news/2025/7/27/m17-foundation-responds-to-statements-made-by-mmdvm-project-maintainer
* https://m17project.org/2025/07/21/wpsd-m17-community-fork/
* https://w0chp.radio/wpsd-faqs
* https://www.darc.de/fileadmin/filemounts/distrikte/p/Distrikt_P/Vortr%C3%A4ge/IU2KWO_M17_MMDVM.pdf

YSF deviation and hotspot usage:
* https://forum.sharkrf.com/d/2530-c4fm-inner-deviation
* https://utahvhfs.org/c4fm_channel_spacing.html
* https://manual.wpsd.radio/modes/dmr_operations/
* https://forum.pistar.uk/viewtopic.php?p=10647 (DMR2YSF/DMR2NXDN prefix "7")

DAPNET:
* https://hampager.de/dokuwiki/doku.php?id=mmdvm
* https://en.wikipedia.org/wiki/POCSAG
* https://en.wikipedia.org/wiki/DAPNET

Codec2 on STM32 (older data point):
* https://sourceforge.net/p/freetel/mailman/message/53611287/
