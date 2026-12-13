# Data over our digital modes: text messages, APRS positions, a raw pipe

Protocol and network survey for a general data pipe (mainly APRS positions and text messages) over the modes OpenD74
already does in voice. Covers DMR Tier II, YSF, NXDN48, M17 and P25 Phase 1, with D-STAR for comparison. This file
covers the air, the hotspot and the network only. The stock ARM/DSP data path is being covered separately.

Evidence tags:
- **[src]** read in source. `MH` = `ref/MMDVMHost` (HEAD b18e6f9). `MH-M17` = `ref/MMDVMHost_218a017`. `HS` =
  `ref/MMDVM_HS` (183a03f). `M17GW` = `ref/M17Gateway_072b0ad`. The gateway files were read from GitHub on
  2026-12-13: g4klx DMRGateway dba831c, YSFClients b709e41, NXDNClients 4286c0a, P25Clients 9893f49, APRSGateway
  1421dbe, M17-Project/WPSD_CustomBinaries-Source 788f4f5, jancona/m17 26ac997.
- **[spec]** from `research/scratch_protocols/m17_spec.tex` (rev 2.1.1, 2026-11-19), or from ETSI TS 102 361 as
  quoted by the sources below.
- **[web]** from a web page or a third-party project's notes. The URL is given.
- **[inf]** inferred, not checked.

---

## 0. Summary

| Use | 1st choice | 2nd | 3rd | Zero-effort baseline |
|---|---|---|---|---|
| (a) APRS position | **YSF GPS in DT1/DT2** of voice calls (YSFGateway gates it to APRS-IS) **or M17 GNSS META** (M17Gateway / m17-gateway gate it) | DMR **LRRP** to BrandMeister `<MCC>999` | NXDN Kenwood/Icom GPS data call (NXDNGateway) | Stock **D-STAR D-PRS**: ircDDBGateway/DStarGateway already gate it |
| (b) APRS-style text messages | **DMR Motorola TMS via BrandMeister**: the only production network with two-way APRS-IS messaging | **M17 packet SMS (0x05)**: simplest to build; APRS bridging exists only in jancona's m17 server | – (YSF, NXDN and P25 have no gateway support) | stock APRS on AFSK |
| (c) raw binary pipe | **M17 packet mode** (RAW 0x00, ≤823 B, 5 kbit/s, carried end to end through packet-capable gateways and reflectors) | YSF **Data FR** (3.2 kbit/s; MH, YSFGateway and reflectors pass it unchanged) | DMR IP/UDP in data blocks; NXDN data call | – |

Details and reasoning are in §7.

---

## 1. Air-interface capacity

| Mode | Data container | Payload per unit | Net rate | Max per transmission | Integrity |
|---|---|---|---|---|---|
| DMR | Data header (BPTC 1/2) + blocks, 1 burst / 60 ms per slot | Rate 1/2: 12 B (10 B confirmed); rate 3/4: 18 B (16 B); rate 1: 24 B (22 B) | 1.6 / 2.4 / 3.2 kbit/s minus preambles | 127 blocks (7-bit count, MH `DMRDataHeader.cpp`) | header CRC-CCITT; CRC-9 per confirmed block; CRC-32 at the end |
| DMR | UDT (DPF 0) | 1–4 rate-1/2 blocks (`(d[8]&3)+1`) | – | ≈46 B | CRC-16 |
| DMR | Embedded LC in voice: GPS Info LC FLCO 0x08 | 7 B: pos. error 3 b, lon 25 b, lat 24 b (MH `DMRSlot::logGPSPosition`) | 72 bits per superframe (360 ms) | one fix | 5-bit checksum |
| DMR | Talker Alias LC FLCO 4–7 | 7 B header + 3×7 B blocks | same | ≈27 8-bit / 31 7-bit chars | – |
| YSF | V/D mode 2 DCH | 10 B per frame (100 ms). FN 6/7 = DT1/DT2 | 20 B per 8-frame superframe | – | CRC-16 per DCH |
| YSF | V/D mode 1 DCH | 20 B per frame. FN 3+ = DT | ≈1.6 kbit/s | ≈100 B per superframe | CRC-16 |
| YSF | Data FR | 2 × 20 B per 100 ms frame | 3.2 kbit/s | FN×BN blocks | CRC-16 per half |
| NXDN48 | UDCH data call (DCALL_HDR, DCALL_DATA, TX_REL) | 184-bit (23 B) Layer 3 per 80 ms frame, ≈20 B user (NXDNGateway `NXDN_DATA_LENGTH`) | ≈2.0 kbit/s | 16 blocks = 320 B (`getDataBlocks` 4-bit+1) | CRC-15 per frame |
| M17 | Packet mode | 25 B per 40 ms packet frame | 5 kbit/s (4.5 kbit/s net on long packets) | **823 B** + CRC-16, 1–33 frames [spec] | CRC-16 over the packet |
| M17 | LSF/LICH META (voice) | 14 B per 6 stream frames (240 ms) | – | Text ≤52 B (4×13); GNSS 14 B; extended callsign | LSF CRC |
| M17 | Voice+data stream (type 11) | 8 B per 40 ms beside Codec2 1600 | 1.6 kbit/s | unbounded | none defined |
| P25 Ph1 | PDU (header + trellis blocks) | 16 B (confirmed 3/4) / 12 B (unconfirmed 1/2) per 196-bit block | ≈4.7 / 3.5 kbit/s raw | 127 blocks | CRC-9 / CRC-32 |
| P25 Ph1 | LSD in LDUs | 2 B per 180 ms LDU | 89 bit/s | – | (16,8) cyclic code |
| D-STAR | Slow data in voice | 3 B per 20 ms minus sync frames | ≈1 kbit/s useful | – | none (application CRC in D-PRS) |
| D-STAR | DV Fast Data | replaces AMBE, ≤28 B blocks (`0x81..0x9C`) | ≈3.5 kbit/s | – | – |

**Example air times** [inf]:
- A 40-character BrandMeister TMS message is ≈125 B of IPv4+UDP+TMS+UTF-16. As rate-3/4 confirmed data that is
  8 blocks + 1 header + **≈15 preamble CSBKs**, about 1.5 s.
- The same text as M17 SMS is 3 packet frames + LSF + preamble + EOT, about 0.24 s.

---

## 2. DMR (Tier II)

### 2.1 Air formats

- **Data header DPFs** (MH `DMRDefines.h`, `DMRDataHeader::put`): UDT 0, response 1, unconfirmed 2, confirmed 3,
  defined short data 13 (DD_HEAD), raw/status 14, proprietary 15. The SAP sits in octet 1 bits 7:4: 4 = IP,
  3 = compressed UDP/IP, 10 = short data [web RF].
- **Text formats in use** [web: RadioFoundry `docs/spec/dmr-data.md`, ok-dmr/dmr-kaitai, dmrgo]:

| Format | Transport | Payload | Who uses it |
|---|---|---|---|
| **Motorola TMS** | IPv4/UDP 4007→4007, SAP 4 (or compressed SAP 3); radio IDs as 12.x.y.z, groups as 225.x.y.z | `len16be`, hdr `0xE0` (text, ACK wanted) / `0xA0` (no ACK) / `0xBF` (ACK), addr-len `00`, seq octet(s), encoding 4 = UTF-16LE, text (MOTOTRBO prefixes CR LF `0d 00 0a 00`) | MOTOTRBO, Anytone "M-SMS", **BrandMeister** |
| ETSI IP text (TS 102 361-3 §5.7.1) | UDP 5016, UTF-16BE | text | spec |
| Anytone "DMR Standard" | UDP 5016 | `00 0d 00 0a` + UTF-16LE (+NUL), not BE as ETSI says | Anytone, other Chinese radios |
| ETSI defined short data | DD_HEAD DPF 13, SAP 10, DD format code (0x02 7-bit, 0x03.. 8859-x, 0x12 UTF-8, 0x14 UTF-16BE, 0x15 UTF-16LE) + CRC-32 | text | some radios |
| Hytera "H-SMS" | HDAP over IP/UDP: `0x09` TMP, service 0xA1/0xB1 private/group, request-id, dst/src radio-IP, UTF-16LE, footer `0x03` | text | Hytera (UDP port not checked) |

- **Positions**:
  - Motorola **LRRP** on UDP 4001 (BrandMeister gates it).
  - Hytera location protocol (HDAP 0x08; BrandMeister gates it).
  - Anytone/others: **NMEA `$GPRMC` on UDP 10110**, compressed header, private call to the APRS ID [web RF `aprs.md` §8.2].
  - ETSI UDT location.
  - **GPS Info LC (FLCO 8)** embedded in voice [src MH].

### 2.2 What MMDVMHost / DMRGateway do

- **RF data → network is passed through transparently** [src MH `DMRSlot.cpp` ~426-475, 595-650]:
  - MH decodes the data header, checks src/TG access, regenerates the header with BPTC, rate-1/2 BPTC and rate-3/4
    trellis (rate 1 is only dumped), and sends each burst to the network as `DMRD` with its data type.
  - With `m_duplex` it also repeats the bursts on RF.
  - CSBKs (including preamble CSBKs) are forwarded too (`writeNetworkRF(data, DT_CSBK, …)`).
  - **There is no CRC-32 check and no reassembly**: block-count bookkeeping only.
  - Proprietary-DPF headers have no IDs, so `m_blocks = 0` and the call ends at once (edge case).
  - UDT headers are converted to outbound (`m_data[9] &= 0xFE`).
- **Network → RF** [src MH `DMRSlot.cpp` 1377-1430, 1702-1750]:
  - The data header is queued after 2 idle bursts.
  - A data-preamble CSBK from the network is expanded to `NO_PREAMBLE_CSBK = 15` + CBF preambles.
- **In-call GPS / talker alias** [src MH `DMRSlot.cpp` 742-800, `DMRNetwork::writeRadioPosition`/`writeTalkerAlias`]:
  - Embedded GPS Info LC → `DMRG` packet (ID + 7 B). Talker alias → `DMRA`.
  - DMRGateway forwards both to **every** configured network (`DMRGateway.cpp` 1417-1450).
- **DMRGateway `[APRS]`** only beacons the hotspot's own position (`APRSWriter`); it does not convert radio GPS
  [src]. `DMRD` data bursts are routed like voice: private calls go through the PC rewrite and pass rules [inf].
- **APRSGateway** (g4klx, MQTT topic `aprs`) is **uplink-only**: it forwards lines to APRS-IS and delivers nothing
  back to RF [src `APRSGateway.cpp`].

### 2.3 Networks

- **BrandMeister positions**:
  - LRRP or Hytera GPS as a private data call to **`<MCC>999`** (e.g. 310999, 234999). It appears on APRS-IS as
    `CALL-SSID>APBM1D,…` with the SSID, symbol and comment from SelfCare.
  - 5057 (and 5050-5059) were retired in 2019; 5057 now belongs to Phoenix UK.
  - Sources [web]: RadioFoundry `aprs.md` §8 (on-air test via a hotspot, 2026); https://www.qsl.net/m5mat/gps-and-sms-messaging-via-aprs-on-motorola-mototrbo-radios.html;
    https://github.com/BrandMeister/bm-pos2aprs.
- **BrandMeister SMS**:
  - Service ID **262993** speaks TMS on UDP 4007. Confirmed rate 3/4 downlink, N(S) always 0, 1 preamble down.
  - **Uplink data is only answered after ≥12 (use ≈16) preamble CSBKs.**
  - It sends a link-level ACK and then a TMS ACK (`00 03 BF 00 <seq>`). It resends the text after ≈28 s if no
    TMS ACK arrives, and the radio's TMS ACK must itself be *confirmed* data.
  - It takes ETSI IP text on 5016 but answers in TMS.
  - It **does not relay data between two radios on the same hotspot login**.
  - Text Capture (SelfCare) gives store-and-forward for up to 7 days.
  - Sources [web]: RadioFoundry `docs/spec/dmr-data.md` §5.1.1 and RadioFoundryGateway `docs/spec/fw/brandmeister.md`
    §7 (captures 2026-11);
    https://news.brandmeister.network/?p=865.
- **DMR → APRS messages**: send an SMS to the gateway ID with the text `CALL-SSID message`
  [web m5mat]. APRS → DMR: messages to the SelfCare callsign-SSID are delivered as TMS to the radio's ID
  (findu.com send works) [web m5mat, bm-pos2aprs README].
- 262994 and 262995 are reported as DAPNET/repeater-query/SMSC inbox services; the sources contradict each other
  [web, unverified]. SMSGTE (SMS to phone) is reported via `<MCC>999` [web, unverified].
- **Embedded GPS LC (`DMRG`) → APRS on BrandMeister: unknown.** The BM wiki says BM passes embedded talker alias
  and GPS in-band [web search snippet; wiki behind a bot wall]. RadioFoundryGateway lists "does BM take
  `DMRA`/`DMRG`" as open.
- TGIF, DMR+, FreeDMR: no SMS/APRS service found [unverified]. HBlink-based hbnet has an SMS/APRS gateway
  (third-party).

### 2.4 Interop with commercial radios

- Anytone: M-SMS (TMS) or "DMR Standard" (5016 UTF-16LE). Set M-SMS and SelfCare "Brand = Motorola" for BM
  (https://www.bridgecomsystems.com/blogs/bridgecom-tx-rx-blog/send-sms-messages-on-dmr-using-your-anytone).
  Receives ≈127 characters at most [web DARC 262995.pdf].
- Motorola: TMS only, confirmed data, waits for both ACKs.
- Hytera: H-SMS, or M-SMS on newer models.
- **To interoperate, decode all of TMS, 5016 BE/LE, DD short data and Hytera; send TMS by default.**

---

## 3. YSF (C4FM)

### 3.1 Air formats

- **GPS in voice calls**:
  - Yaesu radios put a ≤20 B blob in **DT1/DT2 = V/D-2 DCH at FN 6 and 7** (V/D-1: FN 3+, 20 B each).
  - Layout [src YSFGateway `GPS.cpp`]: byte 1-2 `0x22 0x62` (short) or `0x47 0x64` (long); byte 4 = radio model
    (0x24 FT-1D, 0x25 FTM-400D, 0x28 FT-2D, …); bytes 5-10 = **Mic-E-style destination digits** (`0x3x`/`0x5x`
    nibbles carry lat digits plus N/S and E/W flags); bytes 11-13 = Mic-E longitude bytes; end marker `0x03`
    then an 8-bit CRC (`CCRC::addCRC`).
  - Our `ysf_tx.c` uses **FT=6** (FN 0-6), so it would need FT=7 and FN 6/7 filled.
- **Data FR** (DT=1) [src MH `YSFPayload::processDataFRModeData`]: FN0 = CSD1 (dest+src)/CSD2, FN1 = CSD3/DT1, then
  DT2, DT3 and so on, 20 B per half-frame.
  - Yaesu's own **message/picture (snapshot) and Wires-X news** formats run on this. They are **proprietary and not
    documented**; Wires-X news/messages need a Yaesu HRI node.
- **Wires-X in YSFGateway** handles only DX/CONN/DISC/ALL/CAT requests (`WiresX.cpp`), with no messages [src].

### 3.2 Hotspot and network

- MH passes V/D-1, V/D-2 and Data FR from RF to the network [src `YSFControl.cpp` 200-215, 700-830].
  DCH is decoded and re-encoded unchanged, except that FN 2/3 down/uplink callsigns are replaced when not a gateway
  (`YSFPayload.cpp` 469-575).
- **YSFGateway → APRS-IS**: `CGPS::data` runs on every RF frame (`YSFGateway.cpp:337`). One position per
  transmission (`m_sent`), only from FI = communications, and only if the source callsign is set. It writes
  `CALL>APDPRS,C4FM*,qAR,GW:!lat/lon… via MMDVM` to MQTT `aprs-gateway/aprs` → APRSGateway [src].
  DGIdGateway has the same `GPS.cpp`.
- YSF reflectors, FCS and DG-ID rooms forward frames unchanged, so DT GPS and Data FR reach other Yaesu radios [inf].
  End-to-end Yaesu messages/pictures over reflectors are not documented [web search, nothing found].

### 3.3 Interop

Yaesu radios read the GPS blob for distance/bearing (sending it costs little). Yaesu text/picture interop needs
captures of the Data FR application format first.

---

## 4. NXDN48

- **Air**:
  - Data call on UDCH (LICH USC = 1): `DCALL_HDR 0x09` (src/dst IDs, block count), `DCALL_DATA 0x0B`, `DCALL_ACK
    0x0C`, `TX_REL 0x08`.
  - There are also short-data call types `SDCALL_REQ_HDR 0x38` / `_DATA 0x39` / `_RESP 0x3B` and status
    messages [src MH `NXDNDefines.h`].
  - UDCH = 184 bits + CRC-15 → K=5 r½ → punctured → 348 bits (`NXDNUDCH.cpp`), the FACCH2 path.
  - We encode SACCH and FACCH1, **not UDCH** yet.
- **MH** [src `NXDNControl::processData` 594-700]:
  - In LISTENING it only accepts a valid `DCALL_HDR`, then forwards every UDCH frame (header/body/trailer) to the
    network and repeats on RF if duplex.
  - **NXDNGateway** forwards data frames to the linked reflector (`NXDNGateway.cpp` ~513). Data frames do not
    trigger a TG switch; only voice headers do.
- **GPS → APRS** [src NXDNGateway `GPSHandler.cpp`]:
  - It collects `DCALL_DATA` blocks (20 B + 1 B block number) until block number 0.
  - **Icom**: first byte `0x06`, then `$GxRMC…*hh` NMEA.
  - **Kenwood**: binary, first byte 0x00 full / 0x01 short / 0x02 very short, with lat/lon in fixed offsets.
  - Output: `CALL>APDPRS,NXDN*,qAR,GW:!…`.
- **Text messages**: Kenwood and Icom short-message formats differ and are not interoperable. Icom calls its format
  SDM [web: https://groups.google.com/g/ni4ce-nxdn-users/c/74f8R0qQgOY]. No MMDVM gateway converts NXDN text.
  Kenwood NX-5000 documents "Short Data Call (Extended)" [web: JVCKenwood NX-5x00 NXDN function PDF].

---

## 5. M17

- **Packet mode** [spec §Packet Mode]:
  - Frame sequence: LSF (TYPE bit 0 = packet), then 1-33 packet frames (sync `0x75FF`; 206 bits = 200 data +
    EOF + 5-bit counter → K=5 r½ → **P3** puncture → 368 bits), then EOT.
  - Payload: a UTF-8-varint **protocol ID** + data + CRC-16 (≤823 B). IDs: `0x00` RAW, `0x01` AX.25, `0x02`
    APRS, `0x03` 6LoWPAN, `0x04` IPv4, **`0x05` SMS (NUL-terminated UTF-8)**, `0x06` Winlink.
  - Since rev 2.1.1 the packet LSF may carry META (e.g. GNSS) as well.
  - A gateway that inserts an extended callsign **replaces** the originator's META.
- **META in voice**: Text (4×13 B, control byte), **GNSS**, extended callsign.
  - **The GNSS layout changed in spec v2.0.0 (Aug 2025)**: 24-bit two's-complement lat/lon, validity nibble,
    3-bit radius, 9-bit bearing, altitude (0.5 m, +500 m offset), 12-bit speed. Send at most once every 5 s.
- **MMDVMHost**:
  - Upstream G4KLX removed M17 in July 2025 (`research/modes_protocols.md`); MH HEAD has no M17 [src].
  - `MH-M17` (218a017) **rejects packet mode**: `processRFHeader` returns false if `getPacketStream() ==
    M17_PACKET_TYPE` [src `M17Control.cpp` ~739].
  - In voice it keeps the original LSF (with META) for the network, and puts the extended-callsign META only on its
    RF repeat (`createRFLSF`).
  - HS firmware has `MMDVM_M17_PACKET 0x47` and a packet-sync state [src `HS/SerialPort.cpp:65`, `M17RX.cpp:74`].
- **WPSD M17 fork (2026)**:
  - "M17 packet mode (SMS) works from end to end: radio, hotspot, gateway, reflector and dashboard". There is a new
    `M17Packet` message, and M17Gateway carries **M17P** between the hotspot and packet-capable reflectors. ECHO
    returns packets.
  - It needs modem firmware with packet support: MMDVM_HS_Hat/Dual Hat/repeater yes; ZUMspot, Nano hotSPOT,
    NanoDV and SkyBridge not yet.
  - ADF7021 boards scan one mode at a time, so **enable only M17** for reliable SMS.
  - Mainline WPSD has M17 again, with SMS, since 2026-11-29 [web: https://m17project.org/author/n1adj/].
  - mrefd supports stream and packet [web: https://github.com/n7tae/mrefd].
- **GNSS → APRS**:
  - `M17GW` calls `m_gps->process(lsf)` on every LSF from the hotspot (`M17Gateway.cpp:391`).
  - **The WPSD M17Gateway `GPSHandler.cpp` still decodes the *old* (pre-2.0) layout**: byte0 client, byte1 type,
    deg + 16-bit fraction, flag byte 8 [src WPSD 788f4f5]. Its output is `SRC>APDPRS,M17*,qAR,GW:!…`.
  - **jancona/m17** (m17-gateway / server `aprs_module.go`) decodes the **new** layout (`NewGNSSFromMeta`), sends
    positions to APRS-IS (≤1 per 5 min per user), and **bridges SMS both ways**: M17 SMS → APRS message (dst
    callsign); APRS-IS message to a known M17 user → M17 SMS packet, with the APRS ack sent [src jancona 26ac997;
    web https://m17project.org/2026/03/02/m17-gateway-now-supports-three-hardware-platforms-including-sx1255-hat/].
  - **Open choice: which GNSS layout to send.** It depends on which gateway the target hotspot runs [inf].
- **Interop**: OpenRTX (Module17, MD-UV380 etc.) is the main M17 radio; its SMS support is "in progress" (Oct
  2026) [web]. M17 has no commercial radios.

---

## 6. P25 Phase 1 and D-STAR

- **P25**:
  - MH handles PDUs on RF only. It reassembles the header plus 1/2 or 3/4 trellis blocks, regenerates them, logs
    LLID/SAP, and repeats on RF if duplex. **It never writes a PDU to the network** [src `P25Control.cpp` 601-700;
    `writeNetwork` is only called for HDU/LDU/TERM].
  - The P25 network protocol (P25Gateway/P25Reflector, DFSI-style `0x62..0x73` records) is voice-only.
    P25Gateway `[APRS]` only beacons the hotspot [src].
  - LSD (2 B per LDU) is used by MH for "SoftId" callsigns.
  - Motorola/Harris P25 text needs SNDCP context activation on an FNE. **P25 is not usable as a data pipe through
    MMDVM.**
- **D-STAR (comparison)**:
  - The TH-D74's stock DV mode already sends GPS in slow data (D-PRS/GPS-A).
  - MH passes slow data and detects **fast data** (`DStarControl.cpp` ~394-446), so AMBE regeneration does not
    corrupt it.
  - ircDDBGateway (`Common/APRSCollector.cpp`, `APRSWriter.cpp`) gates D-PRS to APRS-IS, and has an
    `APRSTransmit` tool (APRS-IS → D-STAR RF) [src file list; behaviour inf].
  - Slow-data "TX message" is only 20 characters.
  - **Positions over D-STAR work today with no code, given a hotspot with D-STAR + APRS enabled.**

---

## 7. Recommendation (ranked)

Effort is relative to what exists in `dmr/`:
- DMR: BPTC(196,96), CSBK, slot type, embedded LC.
- YSF: V/D-2 DCH encoder (`put_vd2_dch`).
- M17: LSF with META, K=5 conv, P1/P2.
- NXDN: SACCH/FACCH1.
- No DMR 3/4 trellis yet, no CRC-32, no NXDN UDCH, no M17 P3.

### (a) APRS position beacons

1. **YSF DT1/DT2 Yaesu GPS blob in voice transmissions.**
   - Effort: very low. Set FT=7, fill FN 6/7 with the Mic-E-style 20 B, and reuse the existing DCH encoder.
   - Reach: any YSF hotspot with YSFGateway and APRS on. Every Yaesu radio and reflector sees the position.
   - Limit: one fix per key-up. A position-only key-up can be a short V/D-2 burst with silence frames.
2. **M17 GNSS META in voice** (and in the packet LSF).
   - Effort: very low. The LSF already has a META field.
   - Limits: it needs an M17 host with APRS on, and the gateway's layout question (old for WPSD M17Gateway, new for
     jancona m17-gateway) must be settled. Ideally detect which, or make it a menu option.
3. **DMR LRRP to `<MCC>999` on BrandMeister** (private, confirmed or unconfirmed data, UDP 4001).
   - Effort: medium. Needs data header + rate-1/2 blocks (BPTC exists), CRC-32, IPv4/UDP, LRRP token encoding,
     ≈16 preamble CSBKs.
   - Reach: BrandMeister, the largest network, with proper `CALL-SSID` from SelfCare.
   - The cheaper alternative, GPS Info LC in voice superframes (trivial for us), has **unverified** BM APRS gating.
     Try it first on the bench since it is nearly free, but don't rely on it.
4. NXDN Kenwood/Icom GPS data call. It needs a UDCH encoder and NXDNGateway with APRS on; few users.
5. (Already there) stock D-STAR D-PRS.

### (b) APRS-style text messages (fits the stock APRS message list; APRS text ≤67 characters)

1. **DMR Motorola TMS on BrandMeister.**
   - **Reach**: the only production network with **two-way APRS-IS messaging** (`CALL-SSID text` to the gateway;
     replies arrive as TMS to our ID), plus store-and-forward, plus direct interop with Motorola/Anytone/Hytera
     radios on simplex.
   - **Cost**: confirmed data with link ACK + TMS ACK, **≈16 preamble CSBKs**, a **rate-3/4 trellis decoder** (BM
     downlink is 3/4 confirmed; `MH DMRTrellis.cpp` is the reference), CRC-9/CRC-32, sequence/duplicate handling,
     and the timing gotchas in §2.3.
   - **RX**: TMS + 5016 BE/LE + DD short data + Hytera. **TX**: TMS.
2. **M17 packet SMS (0x05).**
   - Effort: low. The framing is LSF + P3-punctured packet frames + CRC-16, the decoder already exists in our M17
     RX chain, and there are no ACK layers.
   - Reach: needs a packet-capable hotspot (WPSD M17 fork/mainline with current modem firmware, M17-only scan on
     ADF7021 boards). Delivery goes to M17 callsigns through mrefd, the ECHO service, and OpenRTX radios.
     **APRS-IS bridging exists only in jancona's m17 server/m17-bridge** (experimental).
   - Build it **first as the reference implementation** (cheapest, and it proves the APRS-message-list hook), then
     DMR TMS for reach.
3. YSF/NXDN/P25 text: not recommended until someone captures the Yaesu Data FR message format. The Kenwood/Icom
   NXDN formats are vendor-specific with no gateway; P25 is not networked.

### (c) Raw binary pipe

1. **M17 packet mode, protocol RAW (0x00), or IPv4/AX.25 IDs.** Spec-defined, 823 B per burst, 5 kbit/s, CRC-16,
   and it crosses hotspot → gateway → reflector (WPSD fork).
2. **YSF Data FR.**
   - 3.2 kbit/s, carried unchanged by MH, YSFGateway and reflectors (verified for MH).
   - Yaesu radios ignore or misread unknown content, so it is OpenD74-to-OpenD74 only. Use a private DG-ID/room.
3. **DMR IP/UDP data** (any UDP port, rate 3/4 or 1).
   - Works radio-to-radio on simplex and via hotspots.
   - On BrandMeister: private data is routed by ID, but radios on the same login are not relayed, and
     radio-to-radio between logins is untested [web RFG].
4. NXDN data call (≤320 B, reflector-forwarded).
5. P25 PDU (local RF only).

### Cross-cutting notes

- **Hotspot scan**: on simplex ADF7021 hotspots with several modes enabled, a short data burst can be missed while
  the modem is on another mode (WPSD note). Send a longer preamble (DMR: the 15-16 preamble CSBKs help with this
  too) or ask users to enable one mode.
- **Test destinations**: use only parrots, echo and service IDs (BM 262993 echo replies, M17 ECHO), per the
  project rule.
- **Open questions for the bench**:
  - Does BM gate `DMRG` (embedded GPS LC) to APRS?
  - Which M17 GNSS layout does the user's hotspot's gateway decode?
  - Does the user's modem firmware support M17 packets?
  - Does the hotspot run YSFGateway/NXDNGateway with `[APRS] Enable=1` and APRSGateway?

## Sources (web)

- RadioFoundry DMR data spec (TMS/ETSI/LRRP formats, BM captures): https://github.com/RadioFoundry/RadioFoundry/blob/main/docs/spec/dmr-data.md, `docs/spec/aprs.md`
- RadioFoundryGateway BM notes: https://github.com/RadioFoundry/RadioFoundryGateway/blob/main/docs/spec/fw/brandmeister.md
- ok-dmr dmr-kaitai (Motorola/Hytera TMP layouts): https://github.com/ok-dmr/dmr-kaitai
- dmrgo SMS formats (Anytone DMR Standard): https://github.com/USA-RedDragon/dmrgo/blob/main/v2/sms/formats.go
- BrandMeister APRS (MCC999, SMS-to-APRS): https://www.qsl.net/m5mat/gps-and-sms-messaging-via-aprs-on-motorola-mototrbo-radios.html ; https://github.com/BrandMeister/bm-pos2aprs ; https://wiki.brandmeister.network/index.php/APRS (bot-walled)
- BrandMeister Text Capture: https://news.brandmeister.network/?p=865
- Anytone SMS setup: https://www.bridgecomsystems.com/blogs/bridgecom-tx-rx-blog/send-sms-messages-on-dmr-using-your-anytone ; https://www.darc.de/fileadmin/filemounts/distrikte/q/ortsverbaende/03/Fragen_und_Antworten/262995.pdf
- M17 WPSD/packet/SMS status: https://m17project.org/author/n1adj/ ; https://github.com/n7tae/mrefd ; https://github.com/jancona/m17
- NXDN text format differences: https://groups.google.com/g/ni4ce-nxdn-users/c/74f8R0qQgOY
