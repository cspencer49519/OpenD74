# OpenD74 main screen ("skin")

Our own main VFO/MR screen, drawn over the stock one (layout after WaveX's ideas, own design and code; fonts made
from Inter, SIL OFL 1.1, `fonts/inter/`). Code: `dmr/arm/skin.c` (hooks, radio state), `dmr/arm/skin_draw.c`
(renderer, no radio dependencies), `tools/mkfont.py` (Inter -> 4-bit glyphs, `build/skin_font.c`),
`tools/skin_sim.c` + `tools/skin_sim.py` (host preview: `cc -O2 -I dmr/arm tools/skin_sim.c dmr/arm/skin_draw.c
build/skin_font.c -o build/skin_sim`). Linked at 0xC01C0000 (SKIN region, FIRMWARE image padding up to 0xC0280000).

## How it draws

* The display task (task 6) owns the framebuffer 0xC22C7818 (240x180 RGB565, top-down) and sends changed rects
  with `c007907e(desc, rect)` -> `c007833e` (msg 0x306001A1). desc: +4 image, +12 stride, +14 height, **+16/+18
  source x/y** of the rect (the rect is the LCD destination; sending sy = 0 for a lower rect copies the top rows).
* Hooks: `bl @ c00790c6` -> `skin_post` (swallows stock main-screen blits), `ptr c014fe88` (0x600021 refresh) ->
  `skin_refresh` (stock, then our frame), `bl @ c00733d0` -> `skin_widget` (copy of every text widget), `bl @
  c003957e` -> `skin_dispatch` (after any group-6 message on the main screen, queue one 0x600021 into mailbox 6:
  stock updates icons / S-meter without a refresh of its own).
* Frame: render all into a back buffer, copy the whole frame into the framebuffer (so screenshots match the LCD),
  blit only the rows that differ from the last frame. The main screen: DISP_MODE 0 (0xC235E2FC) with the overlay flag
  0xC235E2FE clear, in task 6; menus: see Menus. When a render is skipped and stock drew into the framebuffer, our
  last frame is copied back (screenshots match the LCD). F, key lock and single-band toggles pass through mode 3 (lists / F screen); the 1.2 s
  "locked" / "unlocked" messages set 0xC235E2FE with mode 0, so stock draws them. A new APRS message or a page sets
  mode 0x20 (full pop-up, about 14 s; drawn by us, see Menus); a repeated APRS message sets 0xC235E2FE (one-line banner
  over the top bar, "dM" + sender, about 10 s). Under that overlay stock also blits the APRS band's S-meter row
  (x 4, w 146, h 12: a black fill, then its "5 7 9" scale) over our card; that rectangle is swallowed and our last
  frame put back into the framebuffer in its place (debug log skin_ovl: every stock blit under a main-screen overlay).
* Render only when the gathered state changed (byte compare with the last frame's): stock posts the S-meter, icons
  and scan text many times a second. Blits outside a refresh queue one refresh (no render of their own). During a
  scan this went from 65 renders/s and about 1.4 steps/s to about 39 renders/s and 9 steps/s (counters
  skin_gathers / skin_frames / skin_blits).
* While active, stock blits from images other than the framebuffer are swallowed too (logged in skin_olog,
  skin_other; poke skin_pass_other = 1 to let them through). During a scan stock sends about 130/s of a fill with no
  image (msg+16 = 0) at (76,102) 12x48, which showed as a black box over the lower card.
* Widget text: a post from column 0 replaces the whole line (stock posts names with col 0, len 0; a shorter name
  after "Group Link Scan" otherwise kept its tail).
* `DISP_REFRESH` (c0037d4c) from task 6 runs the refresh synchronously (c007833e calls the handler directly); from
  other tasks it is queued. To queue from task 6: `MB_ALLOC(POOL_OF(6), 12, &b)` + `MB_SEND(6, b)`.

## Radio state used

| what | where |
|---|---|
| frequency | widget text type 0 (A) / 3 (B) (TX frequency while transmitting, direct entry), else 0xC235C1A0 + b*0x28 |
| D-STAR fields | widget types (side A / B): 2 / 5 channel number, 6 / 10 name, 8 / 12 UR, 9 / 13 RPT |
| band icons | 0xC235A324 + b*0x6E + i*2, (v >> 1) & 3 != 0 = on: 3..6 H/M/L/EL, 7..15 FM NFM DR DV LSB USB CW AM WFM, 17..23 T CT DCS D/O T/D D/C T/C, 29 + 30 - 31 ± 32 =, 33 R, 35 ATT, 41 GPS, 45..48 DR repeater icons |
| S-meter | u16 0xC235E1C8 + b*2: high byte level 0..9 (0x13 while transmitting), bits 3-7 style, bits 1-2 state (1 drawn, 0 erased = idle; the level byte keeps its last value) |
| status icons | u16 0xC235D45C + i*2 (bit 0 suppressed, bits 1-2: 1 on, 2 blinking, 0/3 off): 0 message, 2..4 voice recorder, 5 GPS (2 fix, 4 blinking = searching), 8/9 Bluetooth, 10/11 SD, 12 'P' (6), 13 key lock, 14 W. In mode 3 every slot gets bit 0 |
| scan | the stock name widget (type 1 / 4) shows the scan kind ("Group Link Scan") while it steps channels; the real name comes back when it stops |
| APRS etc. | band icons 37 BCON, 42 CCS, 43 DCS, 44 DATA, 49..54 APRS / NAVITRA / KISS 1200 / 9600 |
| battery | 0xC235E1C5 = status image slot: 18 full .. 29 empty, 30..33 charging; shown as (29 - slot) * 100 / 11 % (steps of ~9 %), green while charging, red at 15 % or less |
| clock | `c003b328(buf)` = 0 ok, buf[3] hour, buf[4] minute. Stock always sends format 0 (24 h); GPS sets the RTC with the time zone |
| D-STAR RX | dualdv.c wrappers of ED0002 (start) / ED0102 (subtype 1/8 header: MY +2, suffix +10, UR +0x1e; 2 = message +0x26) / ED0302 (end); payload = *msg + 0xC |
| our modes' calls | `sk_call` (ui.c), filled by ui_dmr / ui_ysf / ui_nxdn / ui_m17 / ui_p25 / page_done (kind 5, "PG" + RIC) |
| band name | the name widget (type 1 / 4 row 0, also 6 / 10) is used only while it belongs to what the band is on: `nm_vm[b]` / `nm_ch[b]` record VFO/memory and the channel when it was posted (a channel's name stayed after going to VFO); ui.c's DMR target label in VFO is posted the same way |
| TX | trim.c tx_freq / tx_off -> skin_tx_band |

## Settings (Digital > 65x "OpenD74", items 217..218, list editors 139 / 140)

Settings bytes 0x1C00 (650 Clock Format, 1 = 12 hour) and 0x1C01 (651 Main Screen, 1 = stock); erased 0xFF = default.

## Menus

Stock display modes (0xC235E2FC; 0xC235E2FE is 1 on every menu screen): **5** group grid and the Digital Function
Menu, **1** one-line lists (subgroups, value editors and others), **4** item list (and some editors, e.g. Programmable
VFO, Set Property), **2** context menus. Headers are text widgets (0x6000f1, +0 type, +6 row, +4 flags, +15 style, +20
text): type 0 title, 1 menu number ("1--", "10-", "101"), 2 group / subgroup name ("<RX>", or the channel line of Set
Property), 3 body rows 0..5 (flag 0x01 = a value line under the row above, 0x02 = centred), 4 the footer text between
the soft keys ("14/59", "1/3"), 5 the Programmable VFO range ("410 - 469"). A body row ending in `\r` is drawn by stock
with a "USE" badge (Packet Path, APRS Object, NAVITRA Message). The rows come in their own messages, with pointers to
texts on the sender's stack (valid only while the display task handles the message; logged with skin_llog):

| msg | stock handler | payload (after the 12 B header) |
|---|---|---|
| 0x600191 one-line list | c0073589 | u16 total (padded to 6), u16 first row, u16 cursor, u16 lines per entry (2 = label + value line), +10 kind (2 = checkboxes), +12 image id, +13 its column, +14 its row (the APRS symbol on Icon, 34 x 32, drawn by c0075088 into FB at layout 3's cell), +16 6 align bytes, +22 6 attribute bytes (07 normal; checkboxes 01 on / 00 off), +28 6 text pointers |
| 0x600101 item list | c00733f5 | u16 total (at least 3), u16 first row, u16 cursor, ..., 3 label pointers at +20, 3 value pointers at +36 |
| 0x6000e1 soft keys | c0073233 | u16 left id, u16 right id: image 0xC0132FF8[id] (texts in skin.c `softkey[]`), 0x44 bar only, 0x45 none. The last message of every stock redraw |
| 0x600281 text entry | | +4 cursor position, +8 text pointer |
| 0x600241 balance | | [1] band A, [2] band B |
| 0x600201 battery gauge | | (we show the level of the top bar) |
| 0x6001d1 message | c0070b85 | [0] icon + 1, [1] its side, [2] its line, +4 6 align bytes (2 = centred), +10 6 indents, +28 6 line pointers: confirmations ("Are you sure?", the microSD format question) |
| 0x600231 range | c0071cb5 | +8 / +12 band limits high / low, +16 / +20 the range high / low (kHz), +24 3 text pointers: unit, low limit, high limit (the range itself is widget type 5) |
| 0x6002e1 microSD usage chart | | not drawn (its text rows are) |
| 0x600151 / 0x600031 | | start of a redraw / the clear before a screen changes |

The item list builder c012ef30 (UI task) formats 3 rows with `c012f0e8(item, buf)` (label, T0 via c0000238) and
`c012f100(item, buf)` (value: the item's own formatter from the item table, +12). `skin_mlist` (bl @ c012f006, instead
of its post) formats a 6-row window the same way first, in the same task. Menu state: 0xC235DE43 [0] subgroup, [1]
subgroup list top, [2] cursor, [3] first row, [4] 0x5F at subgroup level / 0 at item level; group 0xC235E332; current
item 0xC235ABAC; group table 0xC012F07C (12 B, +8 subgroup table of 8 B: u16 first item, +4 u8 count); items hidden
per model as c012ecb4 ([3] / [4] = 0x7f; menu.c clears [4] of 586..589 so NAVITRA shows on every model).

A **session** starts at the menu grid (mode 5) or when a list / editor opens from the main screen (Memory Channel List:
OK on a channel; Set Property: its Edit key), and ends on the main screen. In a session we draw a screen when its data
is ours (`menu_up`): a title and rows, a list, text entry, a gauge, a message or a range; a display message we do not
know (`mc.other`) leaves the screen stock. The kind follows from the data: grid; our item list (the 0x600101 rows
skin_mlist made); a subgroup list (state [4] = 0x5F, or the title is the grid's group name: chevrons); an option list
of a kind-0 item (its title is the item's label: the row the cursor starts on gets the tick); checkboxes; two-line
lists; widget rows (one row = a large value card, several = rows, value lines joined); text entry; message; range.

**Call pop-up (mode 0).** A call addressed to us opens stock's call pop-up without leaving mode 0 and without the
overlay flag: state byte 0xC235D510 = 2 (3 also open), record 0xC235CAD0 (+4 MY, +0xC suffix, +0x10 / +0x18 RPT1 / 2,
+0x20 UR, 8 each, suffix 4; +0x28 message, 20). jcmerg's ds_call (ui.c) puts our modes' calls in the same record (the
suffix is the mode: "DMR ", "YSF ", "NXDN", "M17 ", "P25 "), and stock opens the pop-up for them too. While it is open
(about 22 s or until a key) stock clears the band's icon states and stops updating the S-meter, and the first key only
closes it. screen() returns 2 then and menu_build draws a call card (SK_M_CALL): title "Call · mode", the time it
opened, the caller, the name (sk_call for our modes, else the message line), the target or UR / RPT, and the soft keys
stock posted on the main screen (0x6000e1 in mode 0: Back / OK).

**Message pop-up (mode 0x20).** A page or a new APRS message: 0x600141 / 0x600011 / 0x600041 (icons, ignored here),
then type-3 text rows: row 0 " \x1c\x1a" + sender ("PG" + RIC for a page) + the time "hh:mm", rows 1..5 the text cut
every 19 characters; soft keys Back / Detail. With 0x1c in row 0 (`mc.pop`) the session starts from the main screen
and we draw a card: title "Page · RIC" or "Message · sender", the time (12 / 24 h as the clock) in the pill, the rows
joined (runs of blanks collapsed) and wrapped by word, in the mid font if four lines hold it, else the 13 px one.
Other mode-0x20 screens stay stock.

**Hold.** A stock redraw is a burst of messages (0x600151 / 0x600031 first, the soft keys last), and a refresh in the
middle of it used to show stock's half-drawn screen for one frame when scrolling fast. From 0x600151 / 0x600031 (and a
mode change) in a session we keep the LCD on our last frame: stock blits are swallowed, no frame is rendered and no
refresh of ours is queued. The hold ends at the soft keys, at stock's own refresh (screens without soft keys, such as
Bluetooth "Detecting..."; a refresh of ours queued before the hold does not count), or after ~250 ms (timer 0x01F0D010,
Timer64P3 TIM12, free-running at ~89 MHz). If the finished screen is not one we draw, stock's whole frame goes to the
LCD at once (`flush_stock`). Debug counters: skin_mpass (stock blits that reached the LCD in a session, with
skin_mpass_id / skin_mpass_r), skin_mflush, skin_mhold_to. Fast scrolling, backing out and in/out cycling: 0 / 0 / 0.

## Not done yet

Checked on the radio: key-lock icon and messages, SCAN label, F screen, single band (RECENT card), shift label.
Checked with HackRF packets (`tools/aprs_gen.py`, `-x 20` a metre away; `-x 0` was too weak): the APRS message pop-up
and banner, and the APRS pill on the big card and on the strip. Not checked: beacon labels on air,
priority scan, TR / VA / VAR icons, band B as the active band with DV, direct frequency entry. Menus: the Bluetooth
connect / pairing screens, microSD load / save, Partial and Full Reset prompts (same message as VFO Reset, not opened),
the Memory Channel List's Display view, other lists opened from the main screen (APRS station / message lists, TX /
RX history).

Seen while testing (not a skin issue as far as we know): CAT `TN 1,1` while band B was in AM (VFO 159.820) left the
USB CAT port dead (no reply to anything) until a power cycle; the UI kept working and the TNC stayed off. With band
B in FM first, `TN 1,1` works. Not yet tried with 651 = Stock or with stock firmware.
