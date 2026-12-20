# D-STAR received-call display, reused for DMR / YSF / NXDN / M17 / P25 (TH-D74 V1.11 ARM)

Static analysis on 2026-12-20, extending `arm_modes_ui.md` Q3. Implemented in `dmr/arm/ui.c` (`ds_call` / `ds_end`).

## How the stock firmware posts a call
The D-STAR protocol task (src 0x0e) builds messages with `0xc00c7a92(&p, event, dest, len)` and sends them with
`0xc00c7b16(p, dest)`.
- `0xc00c7a92` allocates `len + 12` bytes with `0xc001c612(0x0e, …)`.
- The header is `{u16 src, u16 dest, u32 event, u16 0, u16 len}`, and the payload starts at +12.
- `0xc00c7b16` calls `0xc001c4e4(dest, hdr)`.

| event (to task 0x10) | payload | handler | effect |
|---|---|---|---|
| `0x00ED0002` | {band 1/2, 1, x, 0} | `0xc00173e8` | clears the RX state at `0xc235bc94` (`0xc001856c`), RX start |
| `0x00ED0102` kind 1 / 8 | 0x3E bytes, layout in `arm_modes_ui.md` | `0xc0017422` | stores the callsigns (`0xc00186c0`) and shows the record (`0xc0019192(band,1)`) |
| `0x00ED0102` kind 2 | text at +0x26 (20 chars) | `0xc0017422` | stores the message (`0xc001870e` → `0xc235d9e8`) and shows it again |
| `0x00ED0302` | {band, 1 (A1 end) / 2 (A2 lost), 0/0x5F} | `0xc0017524` | hides the record, writes the RX history (`0xc0018b38`) and the SD log (`0xc0018ed4`) |

Band: `0xc00aaa7e()` gives 1 for A and 2 for B. `0xc001154a` maps 1 to VFO 0 and 2 to VFO 1.

## When the record is shown (`0xc0019192`)
The record is shown only if all of these hold:
- No TX or overlay: `0xc0020960(0)|0xc0020960(1)` is 0.
- The band is the **operating band** (`0xc0011562(0xc0010dec())`).
- `0xc0019ebe(band)` is not 1.
- "RX Callsign Display" (`0xc0024244`) is not 0 (Off). Value 2 also requires `0xc0034ac0` to return 0. Value 3 shows the record only if UR matches my call.

In the kind 1 handler, payload byte +0x3d minus 1 is the code-squelch type (`0xc0018724`). When it is nonzero, the UR check `0xc0019b1c` can suppress the record. We send 0.

## Callsign charset
- `0xc0019c18`: valid characters are A–Z, 0–9, space and `/` (and NUL).
- `0xc0019bde`: the callsign needs at least one alphanumeric character.

## What we post
| mode | MY | sfx | UR | message |
|---|---|---|---|---|
| DMR | callsign from USERS.DB, else the ID | `DMR ` | as the channel's UR: `TG91/1`, `T2625099`, `PC…` | `Alex (Worldwide)` (name, TGS.DB name) |
| P25 | callsign from USERS.DB, else the ID | `P25 ` | `P2510`, `U1234567` | `Alex (NAC 293)` |
| YSF | source callsign | `YSF ` | `YSF10` (received DG-ID) | `DG-ID 10` |
| NXDN | source ID (NXDN ID database: later) | `NXDN` | `NX202`, `NX202/5`, `NXPC…` | `RAN 1` |
| M17 | source callsign | `M17 ` | `M17ALL`, `M17ECHO`, `M17672E`, else the callsign | `CAN 0` (+ ` ENC`) |

RPT1 and RPT2 are `DIRECT  `, the stock default at `0xc0165034`. Free text there does not work: in DR/DV the stock
looks RPT1/RPT2 up in its repeater list (`0xc0019b1c` against `0xc001a6f0`) and shows the match. A test with
"WORLDWIDE" showed "DE". A changed callsign or message is posted again. A band change ends the old record first.
