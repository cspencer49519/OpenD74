# TH-D75 standalone APRS digipeater: behavioural spec (for a clean D74 re-implementation)

Static work only. Sources:
* D75 V1.03 ARM `re/d75/v103/sec_00200000.bin` @ 0xC0000000 (Thumb), read with `tools/thumb_dis.py` / `thumb_xref.py`.
* TH-D75E user manual (kasc.kenwood.com …/THD75E_User_manuals_English.pdf), "SETTING DIGIPEATER", pp. 14-21..14-23, and the
  menu list p. 6-4.

Confidence: **H** = read in the code; **M** = inferred from code, or one method only; **L** = guess.
No Kenwood code is reproduced here. The pseudocode restates behaviour. Addresses are given so each step can be re-checked.

## 1. Settings

All the values are bytes in settings memory, read with SET_RD 0xC0011610 / written with SET_WR 0xC00116C6 (same API as
the D74). Menu items 105..113 in the item table 0xC014C1A8 carry T0 labels 0xAC..0xB4. Factory defaults come from a
default-image block at 0xC0047B78..0xC0047BB8. That block agrees with the getter fallbacks and with the manual (**M**
for the block, **H** for the fallbacks).

| menu | label | item | setting addr | type / range (stored encoding) | default | editor / accessor |
|---|---|---|---|---|---|---|
| 580 | Digipeat(MyCall) | 105 | **0x146C** | u8, 1 = On, anything else = Off | Off | list ed 65 (get 0xC000F580/set 0xC000F55A); digi getter 0xC004B8C0 |
| 581 | UIcheck | 106 | **0x146D** | u8 seconds, 0..250. A value >250 reads as 28 | **28** | numeric ed 18 (desc 0xC00741D8+18*28: min 0, max 250, dflt 28); getter 0xC004B8E2 |
| 582 | UIdigipeat | 107 | **0x146E** | u8, 1 = On | Off | list ed 66; getter 0xC004B90C |
| 583 | UIdigi Aliases | 108 | **0x146F..0x1495** | 39 chars, NUL padded: up to 4 aliases, comma separated. Charset A-Z 0-9 '-' | empty | string ed 27 (maxlen 39) get/set 0xC006B3B2/0xC006B3C0; digi reader 0xC004B92E |
| 584 | UIflood | 109 | **0x14A6** | u8, 1 = On | Off | list ed 67; getter 0xC004B97C |
| 585 | UIflood Alias | 110 | **0x14A7..0x14AB** | 5 chars, A-Z 0-9 | empty | string ed 28 (maxlen 5); reader 0xC004B99E |
| 586 | UIfloodSubstitution | 111 | **0x14AC** | u8 raw: **0 = ID, 1 = NOID, 2 = First** (the menu shows First/ID/NOID as 0/1/2 and remaps) | **First** (raw 2) | list ed 68 (set 0xC000F62C remaps); digi getter 0xC004B9B0 returns the raw value |
| 587 | UItrace | 112 | **0x14A0** | u8, 1 = On | Off | list ed 69 (get/set at 0xC000F6B6/0xC000F694); getter 0xC004B940 |
| 588 | UItrace Alias | 113 | **0x14A1..0x14A5** | 5 chars, A-Z 0-9 (the manual also lists ',' '-') | **"TEMP"** | string ed 29; the setter 0xC006B3FC writes "TEMP" when the first char is NUL; reader 0xC004B964 |

Other settings the digipeater uses:
* APRS My Callsign (menu 500) at 0x1200: 6-char call plus a 3-char "-SSID" at 0x1206 (reader 0xC004B59C). **H**
* Data Band (menu 506) at 0x120B: 0 = A, 1 = B (getter 0xC004AD42). **H** for the getter, **M** for the menu link.

Manual vs. code:
* The menu table gives UIcheck as "1 - 28 - 250". The text section and the code both give **0..250**.
* **0 disables duplicate recording** (§3 step 7). **H**
* The D74 V1.11 has no literal references to 0x1462..0x14AF (only 0x149D at 0xC013FC20, probably not a settings
  access). The same addresses therefore look free on the D74 (**M**; whether the MCP writes them is unchecked).

## 2. Where it sits in the D75 (for the D74 comparison)

| step | D75 address | note | conf |
|---|---|---|---|
| TNC→APRS-task event handler | 0xC0049E4C → **0xC008BEF8** | mode = byte 0xC23E59A4 (`c003dcd0`). Mode 1 = APRS: the payload is a **raw AX.25 frame** (no FCS), length at +2. Mode 2 = KISS: the frame is KISS-wrapped and sent to the host on port 3, **no digipeating**. Any other mode: dropped. | H (KISS: FEND 0xC0 framing seen) |
| raw frame → parsed struct F | 0xC008C112 → F = 0xC23A555C | see §4. The TNC2 text for the APRS decoder is then built from F (0xC008C1F8) | H |
| APRS decode / lists | 0xC003E724 | called before the digipeater. Its result is **not** used, so Packet Filter, Position Limit and the message logic do not gate digipeating | H |
| **digipeater** | **0xC008B53A (F, ctx)** | | H |
| TX queue → TNC TX | 0xC008B664 → 0xC00251B8(band, len, frame) | posts msg **0xEE0A02** to task 14 | H |
| TX request (APRS TX arbiter) | 0xC0087DA6 → 0xC0087DE4 | digipeat is pending kind "7" (flag 0xC23E56B8). It is the **last/lowest** priority in the selector 0xC008803A | H (code) / M (meaning) |
| queued-frame sending on TX events | 0xC008B6B4 (event, msg[13]==1) and 0xC008B68E (msg[13]==0), called via 0xC008BFC8/0xC008BF9A | these send the queue head while state 0xC23E56AD == 7 | M |
| dupe-timer tick | timer id 0x93, period 10 (100 ms units → **1 s**, M) → 0xC017AA52 → 0xC008BC88 | | H / M |
| init (clears dupe table + TX queue) | 0xC008B528 (from 0xC003E254 and 0xC008BEF0←0xC00547EC) | | H |

**D74 V1.11 comparison (important for the port):**
* **TX primitive (H).** The D74 has the same function: 0xC0022664 posts msg 0xEE0A02 to task 14 with
  {band, len, raw frame}, and its body is identical. The D74 KISS-TX caller 0xC007E4EC mirrors D75 0xC008AFF0. Raw
  AX.25 frames can be sent the same way.
* **RX is different (H).** In APRS mode the D74 APRS handler 0xC003A1F0 gets **TNC2 text** ("SRC>DST,PATH:info\r";
  it scans for CR). It does not get the raw frame. Only in KISS mode (mode 2) is the payload raw and KISS-wrapped.
  The D75 moved the raw→text step into the APRS task.
* For the D74 we therefore need raw frames in APRS mode. There are two options:
  1. Find where the D74 TNC builds the TNC2 text and tap the raw frame there (still open).
  2. Re-parse the TNC2 text. This is lossy: it depends on how Kenwood's text marks H bits, and on whether the info
     field is passed through 1:1. This is unverified.
* The D74 settings/MyCall/data-band addresses are the same (0x1200, 0x120B; 5 literal uses each in both images).

## 3. Algorithm (D75 0xC008B53A and helpers)

Terms used below:
* AX.25 address = 7 bytes. Byte 6 holds H (0x80), reserved (0x60), SSID (bits 1..4) and the extension bit (0x01).
* `path[i]` = digipeater i, `n` = number of path entries.
* `cmp(a,b)` (0xC008BA06):
  * returns 0 if the first 6 (shifted) callsign bytes differ;
  * returns **1** if the callsign is equal and the SSID differs;
  * returns **2** if the callsign and the SSID are both equal.
  * The H, reserved and extension bits are ignored.
* `ax(str)` (0xC008C014): converts a string to an address.
  * The result starts as six spaces plus byte6 = 0x60.
  * Up to 6 chars before '-' are taken and shifted left by 1. **No upper-casing.**
  * "-N" gives SSID N. "-1x" with x in 0..5 gives 10+x.
* `MYCALL` = ax(APRS My Callsign).

```
digi(F, ctx):                                                        0xC008B53A
 1  mycall_str = APRS MyCall (0x1200/0x1206)                         B548            H
 2  enMy=0x146C==1; enDigi=0x146E==1; enFlood=0x14A6==1; enTrace=0x14A0==1   B54E..B560   H
    if none: return  (no hashing, no dupe recording, no queue cancel)  B566..B578     H
 3  idx = first_unused(F)                                            B57E -> 0xC008B93A H
      i = 0..n-1: if !path[i].H -> return i
                  else if !path[i+1].H -> return i+1   (NB: may return n, the zeroed slot after
                                                         the last entry, when every entry has H set)
      n == 0 -> 0xFF
    if idx == 0xFF: return     (frames with no digipeater path are ignored completely)   B584  H
 4  if enMy:                                                          B588 -> 0xC008B6F4 H
      if cmp(MYCALL, path[idx]) == 2 (call AND SSID equal):
          path[idx].H = 1;  goto TX       // NB: no loop check, no dupe check, no dupe record
 5  if !(enDigi||enFlood||enTrace): goto NO_TX                        B598..B5A6        H
    h1 = CRC16(source[7 raw bytes] ++ info[0 .. strnlen(info,312)])   B5AA -> 0xC008BCC4 H
    h2 = CRC16(path[0..n-1], 7 raw bytes each, incl. H bits)          B5B4 -> 0xC008BD0C H
      CRC16 = reflected poly 0x8408, init 0xFFFF, no final xor (0xC008BD52)          H
      (the destination, control and PID are NOT hashed)
 6  if source == MYCALL (cmp==2)  -> NO_TX   (own packet)             B5C0 -> 0xC008B978 H
    if any path[0..idx-1] == MYCALL (cmp==2) with H set -> NO_TX (already digipeated by me)  H
 7  if h1 in dupe table -> NO_TX                                     B5CC -> 0xC008B9C4 H
    if UIcheck != 0: dupe_add(h1, UIcheck)                            B5D4..B5E0 -> 0xC008BB82 H
      // recorded BEFORE any alias test: a heard copy that we do NOT relay still blocks
      // later copies for UIcheck seconds. UIcheck == 0 means no dupe filtering at all.
 8  if enDigi  && uidigi(F,idx)==ok  -> TX                            B5E4 -> 0xC008B724 H
    if enFlood && uiflood(F,idx)==ok -> TX                            B5F6 -> 0xC008B7FC H
    if enTrace && uitrace(F,idx)==ok -> TX                            B608 -> 0xC008B8B0 H
    -> NO_TX                                                          (the order is fixed: digi, flood, trace; first match wins)
TX:                                                                   B61E
 9  if mycall_str == "NOCALL": error indication (c00282bc; c0049070(15); c0027d64(14,0) - L: beep/pop-up),
                               then queue_cancel(h1,h2) and return    0xC00880B0       H (NOCALL test)
10  enqueue(F, h1, h2): serialize dest(7) src(7) path[n'](7 each) ctrl pid info(strnlen(info,312))
       into a 13-slot queue (0xC23BA734, 340-byte slots {h1,h2,len,data[...]}, FIFO);
       queue full -> frame silently dropped;                          0xC008BAAE/0xC008BDA4 H
    request APRS TX (kind 7, lowest priority)                         0xC0087DA6         H
NO_TX:                                                                B656
11  queue_cancel(h1, h2):                                             0xC008B9D6         H
      s = first queued slot with slot.h1 == h1
      if s exists and s.h2 != h2: remove s; if the queue is now empty, cancel the TX request (0xC0087DBE)
      // i.e. if, before we transmit, the same packet (source+info) is heard again with a DIFFERENT
      // path (someone else relayed it), our pending copy is dropped. Same path (e.g. the originator's
      // own retry) does not cancel.                                  semantics M
```

### 3.1 Alias handlers

```
uidigi(F, idx):                                                       0xC008B724        H
  s = UIdigi Aliases string (39 B); split at ',' into entries of <=10 chars (the end of the
  string also counts as an entry, so "" -> one empty alias, which can never match a real address)
  for each alias a (in order):
     if cmp(ax(a), path[idx]) == 2:                // exact call AND SSID; "RELAY" matches only SSID 0
         path[idx] = MYCALL with H=1, keeping path[idx]'s original extension bit
         return ok
  return no
  (only path[idx], the first unused hop, is examined)

common prefix for uiflood/uitrace (0xC008B7FC / 0xC008B8B0):           H
  A = ax(alias)                   // flood 0x14A7 / trace 0x14A1, 5 chars, SSID 0 (no '-')
  T = copy of path[idx]
  k = strip_digit(T)    0xC008BAFE: the last non-space char of the 6-char call; if '1'..'7' it is
                        replaced by a space and k = its value, else k is invalid (>=8 or 0)
  N = SSID of T
  if n >= 8                      -> no      // a full 8-entry path is never flooded/traced (all modes)
  if !(1 <= N <= k <= 7)         -> no      0xC008BB2E: "CA3-3","CA3-1" ok; "CA3-0","CA2-3","CA8-8" rejected
  if cmp(A, T) == 0              -> no      // call compare only, SSID ignored: "CA" matches "CA3-2"
  M = MYCALL with H=1

uiflood: sub = 0x14AC raw
   ID   (0): if idx == 0: insert M at path[0], idx++      else: path[0] = M  (overwrite FIRST entry,
                                                          not path[idx-1])
   First(2): if idx == 0: insert M at path[0], idx++      else: nothing
   NOID (1): nothing
   decrement(path[idx]); return ok
uitrace:
   insert M at path[idx]; decrement(path[idx+1]); return ok

insert(F,pos,addr) 0xC008BA56: shift path[pos..n-1] up by one, path[pos]=addr, n++ (refuses if n>=8)
decrement(a)       0xC008BA34: SSID -= 1; if SSID becomes 0, set H. (H is set ONLY when N reaches 0)
```

Worked examples (MYCALL = N0DIG-1):

| received path | settings | transmitted path |
|---|---|---|
| WIDE1-1,WIDE2-1 | UIdigi "WIDE1-1" | N0DIG-1\*,WIDE2-1 |
| N0DIG-1,WIDE2-1 | Digipeat(MyCall) On | N0DIG-1\*,WIDE2-1 (no dupe check) |
| WIDE2-2 | UItrace "WIDE" | N0DIG-1\*,WIDE2-1 |
| X\*,WIDE2-1 | UItrace "WIDE" | X\*,N0DIG-1\*,WIDE2\* |
| CA3-3 | UIflood "CA", First | N0DIG-1\*,CA3-2 |
| X\*,CA3-2 | UIflood "CA", First | X\*,CA3-1 |
| X\*,CA3-2 | UIflood "CA", ID | N0DIG-1\*,CA3-1 |
| X\*,Y\*,CA3-1 | UIflood "CA", ID | N0DIG-1\*,Y\*,CA3\* |
| CA3-2 | UIflood "CA", NOID | CA3-1 |
| WIDE1-1,WIDE2-1 | UIdigi "WIDE1-1" + UItrace "WIDE" | the UIdigi result (UIdigi is tried first) |

## 4. Frame parsing and limits (0xC008C112, H)

Parsed struct F (0x194 bytes, zeroed for every frame):
* `+0x00` dest (8 B slot)
* `+0x08` source
* `+0x10 + 8*i` path[i], i < 8
* `+0x50` control
* `+0x51` PID
* `+0x52` info (max 312 B)
* `+0x18C` u16 n (path count)
* `+0x18E` info length (strnlen)

Parsing rules:
* Frame length must be **17..335 bytes** (without FCS). Anything else is ignored: no APRS decode, no digi.
* Path entries are read until one has the extension bit set, up to 8. If 8 entries are read and none has the
  extension bit set, n is left at **0** and control/PID are taken from the wrong place. Net effect: such frames are
  never digipeated.
* **Control and PID are not checked anywhere** (parser, digi main or handlers). Non-UI frames that reach the APRS task
  are handled like UI frames. Which frames the TNC passes up in APRS mode is not known (L).
* On re-transmission the info field is re-measured with **strnlen(info, 312)**. **Info is truncated at the first 0x00
  byte**, and anything over 312 bytes was already cut by the parser.
* The serialized frame keeps dest, source, control and PID unchanged. Only the path changes. No FCS is added (the TNC
  adds it).
* Kenwood bug, for awareness only: queue slots hold 330 data bytes, but a maximal frame is 7·10+2+312 = 384 bytes. The
  copy is not bounded. Size our buffers properly.

## 5. Duplicate table (H)

* 32 entries × 8 B at 0xC23DFBE0: `{u16 h1; u8 seconds_left; u8 state(0xFF = free); u8 prev; u8 next}`.
* Head and tail are at 0xC23DFCE0, kept as an oldest→newest list.
* When the table is full, the **oldest entry is evicted**.
* An entry starts at UIcheck. A 1 s tick (started when the list becomes non-empty, restarted while non-empty)
  decrements it, and the entry is freed at 0. The effective window is therefore (UIcheck−1, UIcheck] seconds.
* A duplicate hit does **not** refresh the entry.
* What is compared: only the 16-bit CRC of source(7 raw bytes)+info.
  * The destination is not part of it, and neither is the path.
  * CRC collisions count as dupes.
* The table and the TX queue are cleared by 0xC008B528.

## 6. Timing, band and interaction notes

* **Band (M).** Frames are received from the APRS TNC on the data band and transmitted with band = Data Band setting
  0x120B (menu 506). The digipeater has no band setting of its own.
* **TX timing.** The digi module adds **no delay, randomisation or rate limit** of its own (H). It queues the frame
  and raises an APRS TX request. Digipeat is the **lowest-priority** pending TX kind (H).
  * The actual keying goes through the stock APRS TX path, presumably honouring menu 507 DCD Sense and 508 TX Delay
    (M; not traced into the TNC).
  * While the TX is granted (state 7), queued frames are sent one after the other (M).
* **KISS mode (H).** No digipeating.
* **APRS off / other modes (M).** The handler does nothing (mode is neither 1 nor 2).
* **Beacons.** Beacons share the TX arbiter and have higher priority (H for the order in 0xC008803A, M for the names of
  the other kinds).
* **NOCALL (H).** With MyCall "NOCALL" nothing is ever digipeated. An error indication is raised instead.
* **Own packets (H).**
  * With UI* functions, frames whose source equals MYCALL (call+SSID) are never relayed.
  * Digipeat(MyCall) has no such check, but it only fires when MYCALL is the next unused hop.
* **Independence of the functions (H).** All four switches are independent, as the manual says. Digipeat(MyCall) is
  tried first and bypasses UIcheck.
* **Power save (L).** When any digi function is on, or in KISS mode, 0xC003DDA0 programs APRS timer 0x87 with a 1 s
  period instead of 7–8 s. The meaning is probably to keep the receiver/APRS polling awake (battery saver).
  Not needed for behaviour.

## 7. Edge cases (summary)

* Empty UIdigi alias list: nothing matches. The manual says "When no alias is set (default), My Callsign is applied".
  In code that sentence only describes what replaces a matched alias. It does **not** turn an empty list into a MYCALL
  alias; that is Digipeat(MyCall). (H for the code, M for the reading of the manual.)
* UIdigi needs an exact SSID: alias "WIDE1-1" does not match "WIDE1-2". "RELAY" matches only RELAY-0.
* UIflood/UItrace ignore the alias SSID and need a trailing digit 1..7 with 1 ≤ N ≤ n.
  * "WIDE" as a flood/trace alias matches WIDE1-1 … WIDE7-7.
  * A bare "WIDE-1" (no digit) never matches.
* Path entries with N > n (e.g. WIDE2-5) or with n ≥ 8 are never flooded/traced.
* Path already 8 entries long: never flooded/traced, even in NOID mode. UIdigi replacement and Digipeat(MyCall) still
  work, because they do not insert.
* All-used path (every H set): `first_unused` returns n. Nothing can match, but the frame still passes the
  own/loop checks, the dupe check and **dupe recording** (H).
* A dupe entry is recorded for every heard frame with a path that is not from/through us, even if no alias matched.
* Flood ID mode overwrites `path[0]`, whatever it was, when idx > 0.
* The manual lists ',' as a UItrace alias character. The code treats the whole 5-char field as one alias, so a comma
  just becomes part of the name (H).
* `ax()` does not upper-case and keeps only 6 call chars. "-1x" SSIDs are limited to 10..15. The editors only allow
  A-Z, 0-9 and '-'.
* Info containing NUL bytes is truncated on retransmission (Kenwood quirk; our port may fix it).
* Uninitialised h1/h2 are queued after a Digipeat(MyCall) match. This only affects the cancel logic (Kenwood bug,
  harmless).

## 8. Not determined

* Which frame types the D75 TNC passes to the APRS task in APRS mode (UI only? also I/S frames?), and whether
  FCS-bad frames are filtered (assumed: TNC/DSP only passes good frames).
* The exact TX keying timing (DCD wait, TX Delay, how a burst of queued digipeats is ended). It lives in the stock TNC
  TX path (task 14) and was not traced.
* The precise meaning of TX-request kinds 1..6 and of the error indication for NOCALL.
* D74: where the TNC2 text is produced from the raw frame (needed to get raw frames in APRS mode). See §2.
