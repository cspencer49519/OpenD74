# TH-D74 V1.11 CAT dispatcher: reverse-engineering notes

Image: `re/mod1/fw_patched.bin` (runs at 0xC0000000). Tools used: headless Ghidra `-readOnly` (ArmDecompAt), `tools/thumb_dis.py`, `tools/thumb_xref.py`, brute-force scans for literal and ADR references.
"(?)" marks anything not fully verified.

## 1. Table layout and dispatchers

**Entry (8 bytes):** `{ u32 handler|1 ; char name[2] ; u16 0 }`. The handler pointer comes first and the name sits at +4.
In `re/cat_std_v111.txt`, the address in each row is the address of the handler word, so the name is at that address + 4.
- Standard table: 0xC002A82C to 0xC002A9D3, 53 (0x35) entries. Code follows directly after it (the AI handler at 0xC002A9D4), so it cannot be extended in place. There is no sentinel; a count bounds the table.
- Service table: 0xC0064F74, 32 (0x20) entries, also followed directly by code.

**Lookup loop** (the same in all three dispatchers):
1. Upper-case `line[0..1]` in place (so `za` matches `ZA`).
2. `for i in 0..count-1`: compare with `memcmp(line, base+8*i+4, 2)` (0xC00105C4 returns 0, 1 or 2). On a match, call `(*(base+8*i))(line, len, &status)`.
3. If nothing matches, call 0xC002BF68, which sends `?\r`.

**The table base is referenced only by PC-relative ADR instructions.** A full scan found no literal word in the range 0xC002A700..0xC002A9D4, and these are the only ADRs:

| Dispatcher | Use | Count check | Base ADR |
|---|---|---|---|
| **D1 0xC002A6CC** | live CAT line | 0xC002A71A `2d35` cmp r5,#53 | 0xC002A720 `a042` adr r0,0xC002A82C (preceded by a nop at 0xC002A71E) |
| **D2 0xC002A798** | lines replayed from the deferred queue (from 0xC0163240 loop / 0xC00636A0) | 0xC002A7D6 `2c35` cmp r4,#53 | 0xC002A7DC `a013` adr r0,0xC002A82C (nop at 0xC002A7DA) |
| Service 0xC0064F08 | service mode only | 0xC0064F3C `2c20` cmp r4,#32 | 0xC0064F40 `a00c` adr r0,0xC0064F74 |

The index is a u8, so the count can be at most 255.

**Message routing:**
1. USB RX (task Udr, id 10) reads chunks of up to 64 bytes from 0xC3F10000 and sends them to Com (id 11) with `0xC0044A16`.
2. Bluetooth RX (task Bt, id 19) does the same from 0xC0070252.
3. Com (0xC008F340) picks a handler by per-port mode `0xC235E2C6[port]`. Port 0 is USB and port 1 is Bluetooth. Mode 1 is CAT, handled at 0xC00C25E2.
4. 0xC00C25E2 assembles lines in a **1024-byte buffer per port** (0xC2346DA4 + port*0x400). If the index reaches 0x400 it resets to 0 and the partial line is lost. On `\r` it posts message id 0x00B00102 to App sub-mailbox 0x110 with `0xC008F2CC(0x110, buf, len, port)`.
5. Message payload at +0xC: `u16 len` (includes the `\r`), `u8 port` at +0xE, line text at +0x10.
6. The App task main loop (0xC00A03C4) handles class 0x110 at 0xC00C7740. That function chooses a message table by UI mode (`*0xC0023AE8`, read with 0xC006463A) from the state list at 0xC0161B14:
   - Modes 1 and 2 (table 0xC0161A5C): 0xC0163241 calls **D1** (normal CAT).
   - Mode 3 (0xC0161A7C): 0xC0163277 calls the **service dispatcher** 0xC0064F08. So the service table is a separate mode.
   - Mode 4 (0xC0161AAC): 0xC006468A (other).
   - Modes 0, 5–11: CAT is ignored and nothing is replied.

**D1 details:**
- If any of the 32 "busy" flags (0xC002BE80) is set, the line is only queued.
- Otherwise the line is pushed into the deferred ring with `0xC00635F0(line, len, port)`. The ring holds **24 entries of 80 bytes** at 0xC2348DA4 and the line is truncated to 80 bytes. It also records `port` (0xC006350E stores it in 0xC235E2F2; 0xC0063514 reads it back).
- Then D1 calls the handler.
- The caller loop at 0xC0163240 keeps replaying queued lines through D2 while the result is 2.

## 2. Handler calling convention

```c
void handler(char *line, uint16_t len, uint8_t *status);
```
- `line` points at the 2-character command name (for example `"ID\r"`). It is not NUL-terminated and is modified in place (upper-casing). `len` includes the trailing `\r`, so `ID\r` has len 3 and `PC 0,1\r` has len 7.
- Parameters are parsed by hand at fixed positions, for example `line[2]==' '` and `line[4]==','`. Wrong length or format makes the handler call 0xC002BF68 (`?`). An out-of-range value calls 0xC002BF38 (`N`).
- **Set `*status = 2` (done).** Status 1 means "deferred". The stock set-commands (BC/PC/SQ/BE...) use it: they queue the line with 0xC00634CA to the App 0x210 handler 0xC004E550, and the CAT queue then stalls until message 0x11000101 arrives (0xC00634FA). Never return 1 from a custom command.
- `*status` is byte 0 of a 4-byte word. Byte 1 holds a snapshot of `0xC00279F0()`; if it is 1, D1 calls 0xC0023852 afterwards (side effect unknown). Do not write beyond byte 0.

**Reply functions (Thumb, call with |1):**
- `0xC002C134 cat_reply(const char name[2], const void *data, uint16 len)`
  - Builds `"NM data\r"` (or `"NM\r"` if data is NULL or len is 0) in a static buffer at 0xC23534C4 (cleared size 0x20C = 524 bytes, see 0xC00635A0). The actual build is in 0xC0063552.
  - **There is no bounds check, so keep data ≤ 520 bytes.**
  - It then calls 0xC006351A.
- `0xC002BF1E cat_send_raw(uint16 src=0x110, const void *buf, uint16 len)` calls `0xC006351A(src, buf, len, port)`.
  - That function builds the descriptor `{buf, len, src, type=2, port, 0x5F}` and calls 0xC00449AA.
  - **Raw bytes are sent and the caller adds its own `\r`.** Any length is accepted, up to the pool limit described below.
- `0xC002BF68` sends `?\r`. `0xC002BF38` sends `N\r`. `0xC002BF50(port)` sends `N\r` to an explicit port.
- Transport: 0xC00449B6 sends only if the port's Com mode matches. For CAT that means mode 1 and type 2.
  - Port 1 (Bluetooth) goes through 0xC0036B74 to the Bt task (id 0x13).
  - Any other port (USB) goes through 0xC009413E to the Udt task (id 9).
  - **Both copy the data into a message** from the sender's memory pool (`get_mpl`-style 0xC001C612 with TMO_FEVR, so it **blocks** when the pool is exhausted). Your buffer can be reused as soon as the call returns, and the call can be made repeatedly.
- The App pool (src 0x110, pool 0x10) is **0x1400 = 5120 bytes**, shared with all other App messages. The pool table is at 0xC0142630 with entries `{size, buf, name, attr}`. Each send uses about len+24 bytes.
- Udt (0xC0150468 and 0xC01505FA) copies the payload into 0xC3F00000 (the RX buffer is at 0xC3F10000, so this is 64 KB (?)) and calls USB write 0xC0146348, which has a driver timeout at +0x58. The data is dropped if the host does not read.
- Udt has priority 11, higher than App's 15, so it drains the pool while App blocks.
- **Recommendation for big dumps:** send chunks of ≤ 1–2 KB with `cat_send_raw` in a loop. A 100 KB framebuffer then needs about 50–100 calls. Do not request more than about 4 KB at once: a `get_mpl` larger than the pool cannot be satisfied (?), and 0xC001C612 then stores -1 into the message pointer, which leads to a crash.

## 3. Helpers and limits

- `0xC00633C4 parse_hex(uint32 *out, const char *s, u8 ndigits)` returns 1 on success, or 0 with `*out = -1`. It accepts 0-9a-fA-F and is used for decimal fields of 1 digit. No general decimal parser was identified (0xC0063416 is odd ARM-looking code), so write your own in C.
- `0xC0063480 fmt_dec(uint32 v, char *out, u8 width)` writes zero-padded decimal and returns the number of characters, without a NUL.
- libc-like functions: `0xC00105DE memcpy(d,s,n)`, `0xC001AD44 memset(d,v,n)`, `0xC0010762 strlen`, `0xC00105C4 memcmp(a,b,n)` (returns 0, 1 or 2).
- Limits:
  - RX line ≤ 1023 characters plus `\r` (Com line buffer).
  - Deferred queue copies are truncated to 80 bytes. If App was "busy" when the line arrived, D2 later calls the handler with the ≤ 80-byte copy. **Keep command lines ≤ 79 characters.**
  - Reply via `cat_reply` ≤ 520 bytes. Raw reply ≤ about 2 KB per call, repeatable.
- Transports: USB CDC (port 0, Udr/Udt) and Bluetooth SPP (port 1, Bt). Replies go to the port of the command currently being handled.

## 4. Execution context

Handlers run in the **App task**: task table index 15, id 16, entry 0xC00A03C4, priority 15, **stack 0x1000 (4 KB)**. The task table is at 0xC01512C0 with 0x1C-byte entries.

App is the main UI/application task, so a long handler freezes the display, keypad and CAT queue while it runs. A ~100 KB dump at USB speed is probably acceptable (well under a second of blocking (?)). Avoid long loops without sends, and keep stack use small; use static buffers in .bss instead. Whether a watchdog is serviced from App is unknown.

## 5. Recommended patch: relocate the table (5 edits, no code hooks)

Build a new table in the padding with the 53 stock entries copied unchanged, followed by the new entries. For example at 0xC0171000; do not collide with callerid at 0xC0170000..0xC01707C4. The whole image is copied to DDR at boot (0x500000 bytes), so all padding is live.

Then turn both ADRs into LDR-literal loads with the same imm8. `adr r0,X` (0xA0nn) and `ldr r0,[pc,#nn*4]` (0x48nn) compute the same address. The literal used is the old table's first word, which is dead once the table is relocated:

| Address | Old | New | Meaning |
|---|---|---|---|
| 0xC002A71A | `35 2d` | `NN 2d` | cmp r5,#N (D1 count) |
| 0xC002A720 | `42 a0` | `42 48` | ldr r0,[pc,#264] → loads the word at 0xC002A82C |
| 0xC002A7D6 | `35 2c` | `NN 2c` | cmp r4,#N (D2 count) |
| 0xC002A7DC | `13 a0` | `13 48` | ldr r0,[pc,#76] → loads the word at 0xC002A82C |
| 0xC002A82C | `d9 50 06 c0` (0xC00650D9) | address of new table (even, **no Thumb bit**) | literal |

N is 53 plus the number of new commands, for example 58 (0x3A) for 5 new commands. This was verified by disassembling a patched copy: both sites decode as `ldr r0,[pc,..] ; =<newtab>` and `cmp rX,#58`.

The service table and dispatcher are left untouched, so the new commands work in normal UI modes 1 and 2 only. No stock command name starts with `Z`.

C side (put the table in .rodata of the patch ELF):
```c
typedef void (*cat_fn)(char *line, unsigned short len, unsigned char *st);
struct cat_ent { cat_fn fn; char nm[2]; unsigned short z; };
#define cat_reply ((void(*)(const char*,const void*,unsigned))0xc002c135)
#define cat_raw   ((void(*)(unsigned,const void*,unsigned))0xc002bf1f)   /* first arg 0x110 */
#define cat_q     ((void(*)(void))0xc002bf69)   /* "?\r" */
#define cat_n     ((void(*)(void))0xc002bf39)   /* "N\r" */
#define parse_hex ((int(*)(unsigned*,const char*,int))0xc00633c5)
const struct cat_ent cat_table[58] = { /* 53 stock entries copied verbatim from 0xC002A82C */ ...,
  { zz_peek, "ZP" }, ... };
void zz_peek(char *l, unsigned short n, unsigned char *st) { ...; cat_reply("ZP", buf, k); *st = 2; }
```
The table must be copied from the image when the patch is built; the stock handler pointers already have the Thumb bit set.

`tools/arm_patch.py` needs two small additions, because `--ptr` ORs in the Thumb bit and the table address must stay even:
1. `--word ADDR=SYMBOL[:EXPECT]` writes the raw address, with old value 0xC00650D9.
2. `--half ADDR=VAL:EXPECT` for the 4 halfword edits.

Alternative with no relocation: redirect the two "not found" `bl 0xC002BF68` calls at 0xC002A76C (D1) and 0xC002A81C (D2) to a custom secondary lookup. This is fragile: the line pointer has to be recovered from r4/r6 and status handling is different. Not recommended.
