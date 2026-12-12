# TH-D74 V1.11 ARM: LCD driver, framebuffer and screen capture

Source: V1.11 FIRMWARE (`re/v111/00_FIRMWARE_00200000.bin`, base 0xC0000000), headless Ghidra (read-only) plus raw
Thumb disassembly. Decompiles: `re/lcd_drv.txt`, `re/lcd_callers.txt`, `re/lcd_callers2.txt`, `re/lcd_fb.txt`.
(H) means hypothesis or not verified.

## TL;DR for a CAT screenshot command

* There is a **single full-screen RAM framebuffer**: **0xC22C7818**, **240 x 180**, **RGB565** (u16 per pixel,
  R in bits 15..11), **stride 480 bytes (0x1E0)**, top-down rows, size **86 400 bytes (0x15180)**, ending at
  0xC22DC997. It is not double-buffered. Accessor: `c00788c2(row, col)` returns `0xC22C7818 + row*0x1E0 + col*2`.
* All UI drawing goes into this buffer. The LCD is then updated by blitting dirty rectangles from it to the
  controller. The panel therefore always shows the framebuffer, apart from blits still waiting in the queue.
* The firmware **already has a screen-capture feature**, the "Screen Capture" PF-key function. It saves a 24-bit
  BMP to `/KENWOOD/TH-D74/CAPTURE/*.bmp`. Its capture function **`c00731c4`** runs in the display task, which
  owns the framebuffer. It converts the framebuffer to a bottom-up BGR888 BMP at **0xC3400000**: a 54-byte
  header followed by 129 600 bytes, 0x1FA76 bytes in total. It then asks the SD task to write the file.
* Simplest CAT implementation: copy 86 400 bytes from 0xC22C7818, ideally with IRQs masked, and send them as
  RGB565. Copy into your own buffer first if USB uses DMA.

## 1. Controller and panel

* Bus: EMIFA CS4, **16-bit**. Index/command register: `strh` to **0x64000000**. Data/GRAM: `strh` to
  **0x65000000**. Every access is a 16-bit store. The firmware never reads 0x64000000/0x65000000. The
  firmware never writes EMIFA CE4CFG either, so the bootloader probably sets up the bus timing (H).
* Controller: **Himax HX8347-D-class**, with index/data register access (not MIPI-DCS 0x2A/0x2B/0x2C).
  Evidence for this:
  * the init sequence starts with 0xEA/0xEB/0xEC/0xED/0xE8/0xE9/0xF1/0xF2 and 0x27, then gamma registers
    0x40..0x5D, then power registers 0x1B/0x1A/0x24/0x25/0x23/0x18/0x19/0x01/0x1F;
  * **0x17 = 0x05**, COLMOD = 16 bpp, 65K colours;
  * 0x36 = 0 (panel characteristics);
  * display control 0x28 = 0x38 and then 0x3C (display on);
  * **window registers 0x02/0x03 (column start H/L), 0x04/0x05 (column end H/L), 0x06/0x07 (row start H/L),
    0x08/0x09 (row end H/L)**;
  * **GRAM write = index 0x22**.

  This is the textbook HX8347-D sequence. The exact part number is H.
* Resolution: **240 x 180**. The window setter `c00b2d8e` rejects x >= 240, w > 240, y >= 180 and h > 180. The
  full-screen window is set by `c00b2d74` (0, 0, 240, 180). The clear loop writes 0xA8C0 = 43 200 pixels.
* Pixel format on the bus: one 16-bit write per pixel, RGB565.
* Driver functions (all in 0xc00b27xx..0xc00b2e5x):

  | addr | function |
  |---|---|
  | `c00b2e3c(reg, val)` | write register: idx to 0x64000000, then val to 0x65000000 |
  | `c00b2e32()` | idx = 0x22 (start GRAM write) |
  | `c00b2e4a(ms)` | delay (ms * 0x16A80, then `c004b544`) |
  | `c00b2d8e(rect*)` / `c00b2d74()` | set window / set full-screen window |
  | `c00b286e()` | **init**: GPIO 0x37 (LCD reset) 1, then 0, wait 120 ms, register list, clear to 0xFFFF, display on |
  | `c00b27fe(color)` | fill the full screen with one colour |
  | `c00b27a0(desc*)` | **rect blit** from an 8-bpp image plus palette (`c00b2bd4`) or from an RGB565 image (`c00b2ca4`) |
  | `c00b2768(desc*)` | 16-bpp image blit, bottom-up rows (`c00b2b76`) |
  | `c00b2a64` | display off / power down (backlight `c00a87ba(0)`, 0x28 = 0x38 then 0x04, 0x1F, 0x19, GPIO 0x37 = 1) |
  | `c00b2aa4` / `c00b2aec` | enter / leave standby (flag byte 0xC235E1B1) |
  | `c00b2b62(p)` | brightness: `c00a87ba(level)` if level < 65 |

* Blit descriptor (24 bytes plus an 8-byte rect at +0x18):
  * +0: `u8* img8`;
  * +4: `u16* img16` (the framebuffer);
  * +8: `u16* palette`;
  * +0xC: `u16 src_stride` (240);
  * +0xE: `u16 src_height` (180);
  * +0x10/+0x12: `u16 src_x, src_y`;
  * +0x14: `u8 invert`, which XORs each pixel with 0xFFFF on the bus;
  * +0x15: `u8` (unused by the driver);
  * +0x16: `u8 vflip`;
  * +0x18: `u16 x, y, w, h`, the destination window.

  The source and destination origins are the same in practice: dirty-rect flush of the framebuffer.

## 2. Framebuffer, flush path, ownership

* LCD driver "service" = message group 0x306, IDs relative to 0x30600091:

  | ID | handler | meaning |
  |---|---|---|
  | +0 | `c00b2738` | init, then notify |
  | +0xC0 | `c00b2b58` | 40 ms delay |
  | +0x100 | `c00b2768` | 16-bpp image blit |
  | **+0x110 = 0x306001A1** | `c00b27a0` | rect blit |
  | +0x130 = 0x306001C1 | `c00b2b62` | brightness |
  | +0x140 = 0x306001D1 | `c00b27fe` | fill |

  The dispatcher is `c0078fe4`. It is called from the display-task message switch `c00782f2`:
  * group 6 goes to `c003957c`, the UI/display handler table at 0xC014FE7C (pairs {msg id, handler},
    terminated by 0xFFFFFFFF);
  * group 0x106 goes to `c004f052`;
  * group 0x206 goes to `c00b2e96`;
  * group 0x306 goes to the LCD driver.
* Senders:
  * `c007907e(desc, rect)` posts 0x306001A1 (async rect blit). It is used by about 16 flush helpers in
    0xc0075a94..0xc00763b2, and every one passes `img16 = c00788c2(0)` (the framebuffer) with stride 240 and
    height 180.
  * `c00790d0` is the synchronous rect blit (used by `c00392c4`, the fatal-error screen).
  * `c0079056` is the synchronous 16-bpp blit (used by `c00a8c14`, a special 240x30 band at fb row 75).
  * `c0079134` posts a fill and `c00790f6` posts brightness; neither has callers.
* The posting helper is `c007833e(msg, len)`. If the current task ID (`c001d6a2()`) is **6**, it calls the
  handler directly. Otherwise it copies the message and sends it to **mailbox 6** (`c001c612` alloc,
  `c001c4e4` send).
  * So **task 6 is the display task**: it renders into the framebuffer and pushes to the LCD.
  * UI requests from other tasks arrive as group-6 messages through `c003965a`. `c003965a` drops them while
    gate byte 0xC235E2FA == 2.
* The display code has no mutex or semaphore around the framebuffer. Ownership is "only task 6 touches it".
* The only invert-flag caller that does not pass a constant 0 is `c00738ec` (handler 0x600301). It passes r5,
  which is also used as the framebuffer row argument (H: it is 0), so the panel is never inverted relative to
  the framebuffer.
* No GRAM readback is needed. HX8347-D can read GRAM (index 0x22, then a dummy read, then data reads), but
  the TH-D74 firmware never reads the bus. Whether /RD is wired, and whether EMIFA CS4 read timing is set up,
  is unknown (H). Do not rely on it.

### Consistent snapshot options

1. **Direct copy (recommended):** from the CAT handler, mask IRQs (CPSR I/F), `memcpy` 86 400 bytes from
   0xC22C7818 to a private buffer, then unmask. This is well under 1 ms. The worst case is a half-drawn widget
   if task 6 was pre-empted mid-render. It is the same CPU, so there are no D-cache issues for the copy. Clean
   the D-cache on the private buffer if the USB driver DMAs from it.
2. **Run in task 6:** post a group-6 message to mailbox 6 through `c003965a`. Task 6 handles messages one at a
   time, so a handler runs between renders and sees a complete frame. Use either the stock capture message
   (below) or a new handler patched into the table at 0xC014FE7C or into `c00782f2`.

## 3. Existing "Screen Capture" feature (stock)

* UI string "Screen Capture" (0xC0008838) is a PF-key function. Key-action table entry 0xC01415CC goes to
  **`c0031cdc`**:
  * if `c0078b8a()` (ready flag byte **0xC235E300**) == 1, it calls **`c0039498`**;
  * otherwise it returns status 10 (busy or no card, H).
* `c0039498`:
  * clears the ready flag: `c0078b84(0)`;
  * builds a 0x18-byte message {tid, 6, id **0x00600261**, len 0};
  * posts it with `c003965a`, which sends it to mailbox 6.
* Display task table: 0x600261 goes to **`c00731c4` = capture**.
  ```
  memcpy(0xC3400000, bmp_hdr@0xC014FE1C, 54);   // "BM", 0x1FA76, off 0x36, 240x180, 24bpp, img 0x1FA40
  out = 0xC3400000 + 54;
  for (r = 0; r < 180; r++) {                   // bottom-up
      p = c00788c2(179 - r, 0);
      for (c = 0; c < 240; c++, p++) { *out++ = *p << 3; *out++ = (*p >> 3) & 0xFC; *out++ = (*p >> 8) & 0xF8; }
  }
  c003bbb0(6);   // msg 0x01201601 {param 6} to task 0x12 (SD task)
  ```
* SD task:
  * `c00804d4`: if SD state byte 0xC235E005 == 2 (mounted), it calls
    `c0080ed6(folder 6 = "/KENWOOD/TH-D74/CAPTURE", buf 0xC3400000, len 0x1FA76, 1)`, extension ".bmp".
  * Path table 0xC0081A14: 0 REC, 1 GPS_LOG, 2 SETTINGS/DATA, 3 RPT_LIST, 4 CALLSIGN_LIST, 5 QSO_LOG, 6 CAPTURE.
  * Completion: the SD task sends 0x01200502, which the display task maps to `c0073228`. That handler sets the
    ready flag back to 1. It is H that the same message also signals "card ready" at mount.
* **libpng is not used for capture.** It only decodes the PNG/zlib images (IMAGE_DATA icons and bitmaps).
* Reuse for CAT:
  * (a) Simplest: read the framebuffer as above.
  * (b) Bit-exact stock BMP: post 0x600261 through `c003965a`, wait until it has been handled (poll, or wait
    about 50 ms), then send 0xC3400000..+0x1FA76.

    Side effects: the SD task saves a .bmp if a card is mounted. The stock ready flag is not cleared because we
    bypass `c0039498`. BMP conversion loses the low bits (24-bit from 565).

    No other code references 0xC3400000 (only two literal-pool refs, both capture), but whether that RAM is
    shared through other pointers is unverified (H).
  * (c) Best of both: add a new group-6 message handler that copies the framebuffer inside task 6 into a CAT
    buffer, then signals the CAT task.

## 4. Backlight and brightness

* Lamp on/off: GPIO logical pin **44** (GP7[6]) via `c00a8790(0 = on)`, which calls `c0067990(44, v)`. The call
  chain is in PLAN.md (`c003975c`, …, `c008f02e`, `c00a8790`). The LCD power-down path also calls
  `c00a87ba(0)`.
* Brightness level 0..64:
  * `c00a87da(level, flag)` (state struct 0xC235D288: +0x19, +0x24 holds the current level in the low byte)
    calls `c00a8714`, which drives a sequencer `c00c6b24(table, 0x44, 6 or 7, 0x16, …)`.
  * H: this is a software PWM / fade on the backlight pin.
  * LCD message 0x306001C1 goes to `c00b2b62`, then `c00a87ba(level)`.
* Contrast: there are no contrast or VCOM writes outside init (0x1B/0x1A/0x23-0x25 are fixed). Contrast is not
  user-adjustable at controller level (H).

## Key addresses

| what | addr |
|---|---|
| framebuffer (240x180 RGB565, stride 0x1E0) | **0xC22C7818** (literal at 0xC0078984) |
| fb accessor | `c00788c2(row, col)`; `c0039574` = wrapper |
| LCD cmd / data | 0x64000000 / 0x65000000 (16-bit) |
| LCD init | `c00b286e` |
| rect blit | `c00b27a0` (sync), `c007907e` (async msg 0x306001A1) |
| display task | task 6; dispatcher `c00782f2`; UI table 0xC014FE7C |
| post to display task | `c003965a(msg, len)` / `c007833e` |
| screen capture | `c00731c4` (msg 0x600261), request `c0039498`, PF handler `c0031cdc`, ready flag 0xC235E300 |
| BMP buffer | 0xC3400000, 0x1FA76 bytes; header template 0xC014FE1C |
| SD save | `c003bbb0(6)` → msg 0x01201601 → `c00804d4` → `c0080ed6` |
