# TH-D74 V1.11: microSD file access (ARM side)

Sources: static RE of `re/v111/00_FIRMWARE_00200000.bin` (base 0xC0000000, Thumb), the existing full Ghidra dump
`research/scratch_arm/all2_annot.c` / `callers2.txt`, and read-only RAM peeks on the radio (`thd74dbg.py peek`).
Confidence: unmarked = read from code or confirmed on HW; **(H)** = hypothesis.

## 0. TL;DR

* The file system is **not FatFs**. It is a vendor (Japanese, SJIS-aware) POSIX-style stack:
  VFS (`open/read/write/lseek/ioctl` on device-prefixed paths, per-task errno)
  → FAT12/16/32 driver (no exFAT)
  → 3-pool sector cache
  → SD/MMC host driver (MMCSD1 + EDMA3, 4-bit bus, 25/50 MHz).
* The card in the radio is **FAT32 with 32 KB clusters** (512 B sectors, 0x03B70400 sectors ≈ 29.7 GiB). These
  values were read from the live volume object.
* The radio's own Format writes SD-Association-style geometry: FAT12/16/32 picked from a capacity table, no exFAT.
* The FS layer has its own recursive mutexes (a global one, one per volume and one per open node), and errno is
  kept per task. It is technically re-entrant.
* All stock callers live in the **"Fs" task (id 0x12)**. Other tasks post request messages to it.
* Two things make "call it from any task" unsafe:
  1. **The MMCSD1 PSC power domain is gated off when the Fs task is idle.** It is enabled by a non-atomic busy
     counter, `c0080954(1/0)`.
  2. Mount, unmount and USB mass-storage switching happen asynchronously inside the Fs task.
* **Recommendation: add a handler to the Fs task** by retargeting the single `bl c007fef0` at **0xC01644B8**.

## 1. Layers and API

### 1.1 Wrappers called by the stock SD module

Every path is relative to the card root and starts with `/KENWOOD/...`. The wrapper prefixes `"/sdHd/0"`
(0xC00BA680). Each wrapper first checks `c00e5b14(0) != -1` (device present). It returns -1 on error; read the
error with `c00ba926()`.

| addr (Thumb, call with \|1) | proto | notes |
|---|---|---|
| `c00ba36c` | `int fs_mount(0, "/sdHd/0", 0, 0)` | used only by `c00815a8` |
| `c00ba39a` | `int fs_unmount("/sdHd/0")` | ioctl 0x17 then 0xC on the volume |
| **`c00ba3e0`** | `int open(const char *path, int flags, int mode)` → fd ≥ 3 or -1 | mallocs `strlen+8` from pool 0xC235E174 for the prefixed path |
| **`c00ba436`** | `int close(int fd)` | syncs the directory entry and cache |
| **`c00ba452`** | `int read(int fd, void *buf, uint n)` → bytes or -1 | clamps at EOF |
| **`c00ba476`** | `int write(int fd, const void *buf, uint n)` → bytes or -1 | updates the dir entry and **syncs the cache on every call** |
| **`c00ba49a`** | `int lseek(int fd, int off, int whence)` → new pos or -1 | whence 0 SET, 1 CUR, 2 END (VFS `c00e6ddc`: ioctl 1 = set pos, 2/3 = get pos/size) |
| `c00ba4c0` | `int mkdir(const char *path)` | ioctl 6 on a volume fd. Error 0x10000005 = already exists |
| `c00ba500` | `int unlink(const char *path)` | driver op +8 (`c00dfb88`). Refuses an open file (0x10000003) |
| `c00ba550` | `int format(void)` | `c00e6fd0("/sdHd/0",0,0,0x10)` |
| `c00ba570` | `int statfs(void *buf)` | used by `c0080a08`: free/total from words +4, +8, +0xC |
| **`c00ba590`** | `int stat(const char *path, struct st *st)` | `st_mode` is u16 at +0 (0x4000 dir, 0x8000 file); **`st_size` is u32 at +0xC**. Use a ≥ 0x40-byte buffer |
| `c00ba5e4` | `int fstat(int fd, struct st *st)` | ioctl 9, same layout |
| **`c00ba604`** | `DIR *opendir(const char *path)` → 0 on error | allocates a 0x70-byte DIR `{fd, 0, dirent…}` (VFS `c00e784c`) |
| **`c00ba65e`** | `char *readdir(DIR *d)` → name or 0 | ioctl 8; returns `d+8`, used directly as a NUL-terminated name. LFN works (stock names such as `00092012_134924.tsv`). Max length ≤ 0x67 (H) |
| **`c00ba656`** | `void closedir(DIR *d)` | |
| `c00ba926` | `int fs_errno(void)` | per task: table 0xC235BA6C[task-1] |
| `c00ba95c` | `void fs_set_errno(int)` | |

**open flags** (newlib-style; from FAT open `c00dfdac`):

* Access: 0 = RDONLY, 1 = WRONLY, 2 = RDWR.
* 0x0008 = APPEND: the position is set to the file size at open (H: only at open).
* 0x0100 = deny-share.
* 0x0200 = CREAT.
* 0x0400 = TRUNC.
* 0x0800 = EXCL.

Stock uses these values:

* `0`: existence probe (`c00823ac`).
* `2`: open an existing file R/W (`c0081608`).
* `0x202`: create (`c0081654`).
* `0x601`: creat (FAT `c00dfb54`).

**errno values seen:**

| value | meaning |
|---|---|
| 0x10000004 | medium / I/O error. Stock maps it to result 3, "card error" |
| 0x10000014 | disk full. Stock maps it to result 4 and shows a popup via `c0080904(0xff,2)` |
| 0x10000005 | already exists |
| 0x1000000E | not found (no CREAT) (H) |
| 0x10000001 | sharing / read-only attribute |
| 0x10000002 | wrong access mode |
| 0x1000000F | too many open files |
| 0x10000010 | write-protected |
| 0x1000001A | busy, files open on unmount (H) |
| 0x1000001F | lock failure |
| 0x16000001..8 | block device not ready / out of range / I/O |

Rename: not used by stock code; no wrapper exists. It is probably an ioctl in the FAT jump table (unverified).

### 1.2 VFS (`c00e6b5c` open, `c00e6c74` close, `c00e6cd8` read, `c00e6d30` write, `c00e6d84` ioctl, `c00e6ddc` lseek)

* Mount table at 0xC234C014, stride 0x28. Entry 0 = `{drv 0, "/sdHd/0", ..., vol 0xC235E69C}` (seen on HW).
* Driver table at 0xC2350BBC, stride 0x20. On HW, driver 0 = FAT:

  | slot | function | role |
  |---|---|---|
  | +4 | `c00dfb54` | creat |
  | +8 | `c00dfb88` | unlink |
  | +0xC | `c00dfdac` | open |
  | +0x10 | `c00e0398` | close |
  | +0x14 | `c00e0568` | read |
  | +0x18 | `c00e06ec` | write |
  | +0x1C | `c00e091c` | ioctl |

* VFS fd table at 0xC2320134: 32 entries × 0x108 bytes `{mount idx, driver handle, path[256]}`. fds 0..2 are
  stdio.
* FAT global object 0xC2214B04:

  | offset | content |
  |---|---|
  | +4 | timestamp callback `c00ba2e9`; file times are set automatically from the RTC |
  | **+8** | **max open files = 4** (HW) |
  | +0xC | FAT fd table (0x10 each: `{pos, flags, ?, node*}`) |
  | +0x10 | node table (0x28 each: `{vol, lock, isRoot, refcnt, denyShare, dirClus, dirIdx, startClus, curClusIdx, curClus}`) |
  | +0x14 | global lock |

  The Fs task itself may hold one long-lived handle (0xC2214C84, used for RPT/callsign import and export), which
  leaves **≤ 3 free handles**.
* Locking: `c01006ca(lock, -1, 0)` takes a lock and `c01007ac(lock)` releases it. Locks are recursive and record
  the owning task (bit 30 set).
  * Every op takes the global lock, then the node lock, then the volume lock (+0x70 in the volume object).
  * Concurrent calls from different tasks are therefore serialised.

### 1.3 FAT volume and cache

* Mount at card insert: `c00ba29c`:
  * `c00de38c(blkdev, 0x40000, 0x40000, 0x8000, 0x40, 0x40, 1)` creates the cache, buffers at 0xC3E70000.
  * Then `c00df9a0("/sdHd/0", cache)` creates the 0x7C-byte volume object, with an 8 KB and a 32 KB work buffer.
* FAT-type detection is in `c010c80c`. It needs boot signature 0x29 and fstype `"FAT12   "`, `"FAT16   "` or
  `"FAT32   "`. It rejects cluster sizes > 64 KB. There is **no exFAT** code or string.
* Volume 0xC235E69C (live values):

  | offset | value | meaning |
  |---|---|---|
  | +0xC | 3 | FAT32 |
  | +0x10 | 0x200 | bytes per sector |
  | +0x14 | 0x40 | sectors per cluster (32 KB) |
  | +0x20 | 0x03B70400 | total sectors |
  | +0x28 | 0x2000 | |

* Cache object 0xC235E5C4. The 8/8/0x40 entry counts are live values.

  | pool | entries × size | total |
  |---|---|---|
  | FAT | 8 × 64 sectors (32 KB each) | 256 KB |
  | directory | 8 × 64 sectors | 256 KB |
  | data | 64 × 1 sector | 32 KB |

  * The node remembers `curClusIdx/curClus`. A forward seek continues the cluster walk; a backward seek restarts
    from `startClus` (H).
  * With 32 KB clusters an 8 MB file is only 256 clusters. One 32 KB FAT-cache window holds 8192 FAT32 entries, so
    a chain walk is a few µs of CPU.
  * There is no FatFs-style CLMT/fast-seek table.
* Format geometry (`c00e74e8` with capacity table `c00e7418`, SD-spec style, reached from `c00e6fd0`):
  * For 32 GB SDHC it yields FAT32 with 64 sectors per cluster, which matches the card.
  * For a > 32 GB card the table has no exFAT row (H: format fails or it formats FAT32).
* Block device 0xC235E54C. Ops: `c00e8e15` read (`c00e64c4`), `c00e8e6d` write (`c00e65f4`).
* SD protocol: CMD17 single-block or CMD18 + stop for multi-block. **The transfer runs synchronously in the
  calling task.**
  * Data moves through the **EDMA3 CC1 ↔ MMCSD1 FIFO** (0x01E1B028/2C; refs at 0xC00E9DD8 in `re/arm_periph.txt`).
  * Card init (`c00e5b5c`) sets 400 kHz, then 25 MHz. It switches to 50 MHz high-speed (CMD6) if the card supports
    it, and to a 4-bit bus (`op(5,4)`) if the SCR allows it.

### 1.4 Cost estimate for one random 512 B read (H)

Each `read()` does this work:

* takes 3 locks;
* re-reads the file's directory entry from the dir cache (normally a hit);
* walks the cluster chain from the cached position or from the start (FAT cache hit, µs);
* does one CMD17.

At 25–50 MHz on a 4-bit bus, the 512 B transfer itself takes 10–20 µs. Command and card latency dominate,
typically 0.2–1 ms on a decent card. **Estimate about 1 ms per uncached sector, and ≪ 0.1 ms on a data-cache hit.**

A binary search over 250k records needs about 18 probes. The last 3–5 probes land in already-cached sectors, so
expect **≈ 15–25 ms** per lookup, plus about 1 ms for open and close if it is done per lookup.

Writes are much more expensive: each `write()` call rewrites the directory entry and syncs the FAT and directory
cache.

## 2. Tasks and messages

### 2.1 Tasks involved

* Task table at 0xC0151268+ (stride 0x1C `{0, entry, prio, stack, stackbase, name, …}`):
  * **"Fs" = task 0x12**: entry `c0164489`, priority 0x10 (lowest of the app tasks), **8 KB stack** at 0xC2326874.
  * **"Sd" = task 0x17**: entry `c00c7089`, the card-detect/host task. It sends **0x01702002** {inserted 1/0} to
    task 0x12.
* Fs main loop `c0164488`:
  * `c008071e()` initialises: state 0xC235E000 = 0, `+2 = 0x5F`, then clears the RAM file lists.
  * Loop:
    1. `c001c50a(0x12, &msg)` receives.
    2. If `msg->dst == 0x12` → `bl c007fef0` (**at 0xC01644B8**); otherwise it calls the error handler.
    3. The message is freed afterwards (`c001c67c`), or released with `c001d698` if bit 15 of `src` is set.
* Message header: `+0 u16 src, +2 u16 dst, +4 u32 event, +0xA u16 payload len, +0xC payload`.
* Posting a request (as in `c003bbb0`):

  ```c
  c001c612(c001d5fc(c001d6a2()), size, &p);   // allocate from the calling task's pool
  p->src = c001d6a2();
  p->dst = 0x12;
  p->ev  = …;
  c001c4e4(0x12, p);
  ```

* Replies come from `c00808be(ev, u8 result, dst)` with `src = 0x12`.

### 2.2 Fs state block 0xC235E000

| offset | meaning |
|---|---|
| +0 u16 | deferred-reply destination |
| +2 | deferred-reply kind |
| +3 | deferred result |
| **+4** | **USB mass-storage active** (0x5F while the PC owns the card, 0 otherwise) |
| **+5** | **card state**: 0 no card, 1 inserted / not mounted, **2 mounted**, 3 unmounted (USB or user), 4 error, 5 mount failed |
| +6 | busy counter for MMCSD power |
| +7, +8 | import/export "keep handle" flags |

### 2.3 Request table (dispatcher `c007fef0`)

The handlers return 1 if `+5 != 2`.

| event | request builder (other task) | Fs handler → worker | reply |
|---|---|---|---|
| 0x01200101 | `c003b976` | `c0080430` → `c0080a84`: new REC .wav (header) | 0x01200103 |
| 0x01200201 `{buf,len}` | `c003b9b4` | `c0080448` → `c0080aec`: append to the last .wav, patch the RIFF sizes | 0x01200203 |
| 0x01200301 `{u16 idx; off, buf, len}` | `c003ba3c` | `c0080478` → `c0080d22`: read REC file idx at offset | 0x01200303 |
| 0x01200401 | `c003bb6a` (USB code `c0150468`, …) | `c007fe7c(0x5F)`: **USB MSC on → unmount**, state 3 | 0x01200403 |
| 0x01200501 `{buf,len,u8 new}` | `c003ba8e` | `c0080494` → `c0080ed6(1,…)`: GPS_LOG .nme write/append | 0x01200503 |
| 0x01200601 `{buf,len,u8 new}` | `c003bada` (from `c00455d0` QSO log) | `c00804b8` → `c0080ed6(5,…)`: **QSO_LOG .tsv append** (new=1 → new timestamped file) | 0x01200603 |
| 0x01200701 / 0801 | `c003bbf4` / `c003bc48` | read SETTINGS/DATA .d74 (0801 = read + decode into 0xC3C00000) | 0x01200703 / deferred |
| 0x01200901 / 0a01 / 0b01 | `c003bcf0` / `c003bc9c` / `c003bd38` | config import/export (.d74) | deferred |
| 0x01200c01 / 0e01 | `c003bd78`/`c003bdd0` (RPT), `c003be7c`/`c003bed8` (callsign) | **line reader**: `c00813b4(3 or 4, …)` | 0x01200c03 / 0e03 |
| 0x01200d01 / 0f01 | `c003be28` / `c003bf30` | list export: `c0080fc8(3 or 4, …)` chunked append | 0x01200d03 / 0f03 |
| 0x01201003 | | ack of a deferred reply (`c00806c8`) | |
| 0x01201101 | `c003b7aa` | format | 0x01200102 → task 0x10 |
| 0x01201201 | `c003b832` | unmount (menu "Unmount") | 0x01200202 → task 0x10 |
| 0x01201301 `{u16 idx,u8 folder}` | `c003b8b6` | delete one file | 0x01200302 → task 0x10 |
| 0x01201401 `{u8 folder}` | `c003b900` | delete all files of the folder's extension | 0x01200402 → task 0x10 |
| 0x01201501 | `c003b9fe` | `c0080cf4` (drop an empty last .wav) | — |
| 0x01201601 | `c003bbb0` | screen capture → `c0080ed6(6, 0xC3400000, 0x1FA76, 1)` | 0x01200502 → sender |
| 0x01202102 `{u8 3 or 4}` | `c003bf84` | close the long-lived import/export handle | — |
| 0x01202201 | `c003b876` | mount (`c007fe1c`) | state notification |
| 0x01202202 | | close the handle (+8) | — |
| 0x01202301 | `c003bb2c` | `c007fe7c(0)`: **USB MSC off → remount** | state notification |
| 0x01702002 `{u8 in}` | task 0x17 | card insert/remove (`c007fdd8`) | state notification |

* State notifications: `c0080744(state)` sends 0x01201102 `{u8 state}` to task 0x10.
* Error popup: `c0080904(folder, kind)` sends 0x01201202 to task 0x10.

### 2.4 Who else touches the FS directly

Static callers of every `c00ba*` wrapper are confined to `c0080a08..c00823c8` (the SD module). Two functions run
from the UI task:

* `c003b7e8` → `c0080a08` (statfs for "free space");
* `c003b94a` (stat for file size). It wraps itself with `c0080954(1)/(0)`.

So Kenwood calls the FS from a second task in a few read-only places.

### 2.5 Repeater-list / callsign-list import, end to end

1. The UI task (0x10, import state machine at 0xC234A300) posts 0x01200C01 (RPT) or 0x01200E01 (callsign).
   * Payload: `{buf = 0xC234A338, len = 0x200, u16 fileIdx, u8 enc (0 = 8-bit/SJIS, 1 = UTF-16), u8 first}`.
   * The UI chooses `enc` with `c00244a4` (BOM check, H).
2. The Fs task runs `c00813b4`:
   * On the first call it opens the file by index from the RAM list (path = folder + name) and keeps the fd in
     0xC2214C84.
   * It seeks to the saved offset (0xC235E06C[0] for RPT, [1] for callsign), reads 0x200 bytes, and terminates the
     first line at CRLF (`c00814b8`).
   * It advances the offset by the line length.
   * Reply 0x01200C03/0E03 with result 0, or 2 at EOF.
3. The UI parses the line, stores the record in its own lists, and requests the next line. At the end it sends
   0x01202102 to close.

The cost is one seek + 512 B read per CSV line, and the parsing happens in the UI task.

## 3. Mount, unmount and USB mass storage

* Card insert: task 0x17 sends 0x01702002(1) → state 1.
  * If USB MSC is not active (`+4 == 0`), `c007fe1c` runs `c00ba29c` (block device, cache, FAT volume), then
    `c00815a8`:
    1. `fs_mount`;
    2. `c0081824` mkdirs `/KENWOOD`, `/KENWOOD/TH-D74`, `CAPTURE`, `GPS_LOG`, `QSO_LOG`, `REC`, `SETTINGS`,
       `SETTINGS/DATA`, `RPT_LIST`, `CALLSIGN_LIST`;
    3. `c0081a3c(0..5)` scans folders 0..5 into RAM lists.
  * Then state 2, and 0x01201102(2) is sent to the UI.
* **USB mass storage**:
  * Entry: 0x01200401 → `+4 = 0x5F`, `c007fe54` → `c00815ec` → `c00ba39a` unmount → **state 3**.
  * Exit: 0x01202301 → `+4 = 0`, remount → state 2.
  * A card insert while `+4 != 0` does not mount.
* **Rule for our code: touch the FS only when `*(u8*)0xC235E005 == 2`** (this also implies `+4 == 0`).
  * Running inside the Fs task makes the check race-free, because mount, unmount and the USB switch are all
    processed by that task.
  * From another task, an unmount can run between our check and our call. The unmount may also fail with files
    open (0x1000001A, H), which leaves the stock code in state 4.
* **MMCSD1 clock gating**: `c0080954(on)` increments or decrements the byte at 0xC235E006.
  * On 0→1 it calls `c00a8368(0,1)` → `c00a84b0`, which programs **PSC1 MDCTL[18] (MMCSD1) = 3 (enable)**.
  * On 1→0 it sets it back to 2 (disable).
  * On HW, idle MDSTAT[18] (0x01E27848) = 0x0E02, i.e. disabled.
  * Every stock handler brackets its FS work with `c0080954(1)` … `c0080954(0)`. **Our code must do the same.**
  * The counter is not atomic. Calling it from a second task carries a small race; stock `c003b94a` takes the
    same risk.

## 4. On-card data read at runtime

* At mount the firmware reads only directory listings, kept in RAM as 0x6C-byte records `{name[100], u32 size@+0x68}`
  (size filled lazily by stat). Counts are u16 at 0xC235DEE4[6].

  | folder | list address | max entries |
  |---|---|---|
  | REC | 0xC22F9678 | 255 |
  | GPS_LOG | 0xC230020C | 255 |
  | SETTINGS/DATA | 0xC2306DA0 | 255 |
  | RPT_LIST | 0xC230D934 | 255 |
  | CALLSIGN_LIST | 0xC23144C8 | 255 |
  | QSO_LOG | 0xC2214CB4 | 4000 |

  * On HW: QSO_LOG holds 0x1C6 = 454 files and DATA holds 2.
* There is no file content read at boot. RPT/callsign lists, config and voice files are read only on explicit
  import or playback. After import, the D-STAR repeater and callsign lists live in the radio's own memory, not on
  the card.
* New files are named `YYYYMMDD_HHMMSS.ext` (date order follows the menu setting, `c0082214`). On a collision the
  name gets `(n)` appended (`c00823c8`). Paths come from table 0xC0081A14 (`c0081764`), and the extension from
  `c0082194`.

## 5. Recipe for our patch code

```c
typedef int (*fs_open_t)(const char *, int, int);
#define FS_OPEN     ((int  (*)(const char *, int, int))   0xc00ba3e1u)
#define FS_CLOSE    ((int  (*)(int))                       0xc00ba437u)
#define FS_READ     ((int  (*)(int, void *, unsigned))     0xc00ba453u)
#define FS_WRITE    ((int  (*)(int, const void *, unsigned))0xc00ba477u)
#define FS_LSEEK    ((int  (*)(int, int, int))             0xc00ba49bu)
#define FS_MKDIR    ((int  (*)(const char *))              0xc00ba4c1u)
#define FS_STAT     ((int  (*)(const char *, void *))      0xc00ba591u)   /* size = *(u32*)(st+0xC) */
#define FS_OPENDIR  ((void*(*)(const char *))              0xc00ba605u)
#define FS_READDIR  ((char*(*)(void *))                    0xc00ba65fu)
#define FS_CLOSEDIR ((void (*)(void *))                    0xc00ba657u)
#define FS_ERRNO    ((int  (*)(void))                      0xc00ba927u)
#define SD_BUSY     ((void (*)(int))                       0xc0080955u)   /* 1 = power MMCSD1 on, 0 = off */
#define SD_STATE    (*(volatile unsigned char *)0xc235e005u)              /* 2 = mounted (and not USB-MSC) */
#define FS_REPLY    ((void (*)(unsigned, unsigned char, unsigned))0xc00808bfu) /* (ev, result, dstTask), src 0x12 */
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR   2
#define O_APPEND 0x8
#define O_CREAT  0x200
#define O_TRUNC  0x400
#define O_EXCL   0x800
```

### Read N bytes at offset

All paths are relative to the card root, e.g. `/KENWOOD/TH-D74/DMR/DMRID.BIN`.

```c
int sd_pread(const char *path, unsigned off, void *buf, unsigned n) {
    int fd, r = -1;
    if (SD_STATE != 2) return -1;
    SD_BUSY(1);
    fd = FS_OPEN(path, O_RDONLY, 0);
    if (fd >= 0) {
        if (FS_LSEEK(fd, off, 0) == (int)off) r = FS_READ(fd, buf, n);
        FS_CLOSE(fd);
    }
    SD_BUSY(0);
    return r;
}
```

For a binary search, open once per lookup, do about 18 seek+read probes of one record each, then close.
Fixed-size records aligned to a power of two avoid probes that straddle two sectors. A per-lookup open costs
little: 2–3 path components resolved through the dir cache.

### Append a line (creates the file if needed)

```c
int sd_append(const char *path, const void *line, unsigned n) {
    int fd, r = -1;
    if (SD_STATE != 2) return -1;
    SD_BUSY(1);
    FS_MKDIR("/KENWOOD/TH-D74/DMR");              /* ignore error (0x10000005 = exists) */
    fd = FS_OPEN(path, O_RDWR | O_CREAT, 0);      /* = 0x202, as stock */
    if (fd >= 0) {
        if (FS_LSEEK(fd, 0, 2) >= 0) r = FS_WRITE(fd, line, n);
        FS_CLOSE(fd);
    }
    SD_BUSY(0);
    return r;
}
```

Batch several lines into one write: every write and close syncs FAT and directory sectors. A new file's header
line can be written when `FS_LSEEK(fd,0,2) == 0`.

### List a directory

```c
SD_BUSY(1);
void *d = FS_OPENDIR("/KENWOOD/TH-D74/DMR");
char *nm;
while (d && (nm = FS_READDIR(d))) {
    /* skip "." / ".." if present (H) */
    /* FS_STAT(fullpath, st) for size and type */
}
if (d) FS_CLOSEDIR(d);
SD_BUSY(0);
```

### (a) Preferred: run inside the Fs task (task 0x12)

* Hook: replace the Thumb BL at **0xC01644B8** (`f71b fd1a` = `bl c007fef0`) with `bl fs_dispatch_hook` in
  padding (0xC0172000+ is in BL range).

  ```c
  void fs_dispatch_hook(struct msg *m) {
      unsigned ev = m->ev;
      if ((ev & 0xFFFF80FF) == 0x01208001) {   /* our ids: 0x0120 8x01.. (stock uses 0x0120 01..23) */
          int r = our_fs_job(m);               /* sd_pread / sd_append / list as above, with SD_BUSY */
          FS_REPLY(ev + 2, (unsigned char)r, m->src);   /* optional reply, like stock 0x0120xx03 */
          return;                              /* do NOT free m: the main loop frees it */
      }
      ((void (*)(void *))0xc007fef1u)(m);      /* stock dispatcher */
  }
  ```

* Request from any task, e.g. the DMR/UI code:

  ```c
  c001c612(c001d5fc(c001d6a2()), 0xC + payload, &p);
  p->src = c001d6a2();
  p->dst = 0x12;
  p->ev  = 0x01208001;
  p->len = payload;
  /* fill payload */
  c001c4e4(0x12, p);
  ```

  * Put the result in a shared static buffer and set a done flag, or handle the reply event in the requester's
    own dispatcher.
  * The Fs task has the lowest priority (0x10) and an 8 KB stack. Use static buffers and keep frames small.
    Stock FS paths already use about 0x300 bytes of stack.
  * Because requests are queued behind stock jobs (an import can take hundreds of messages), lookup latency is
    the queue wait plus about 20 ms.

### (b) Directly from another task

This works, with caveats: the FS locks make individual calls safe, and stock does it in `c003b94a` / `c003b7e8`.

* Check `SD_STATE == 2`.
* Bracket the calls with `SD_BUSY(1/0)` (small non-atomic race on 0xC235E006). To make the increment atomic,
  disable IRQs around the call.
* Keep the whole open→close sequence short. Never hold an fd across messages or across a USB/unmount event.
* Expect -1 from any call if the card disappears.
* Each call blocks the calling task for the SD I/O (up to the 1 s command timeout on errors). **Do not do this from
  the radio/DSP/timer tasks**; the UI or CAT task is acceptable.
* Do not use more than 1–2 fds: the FAT layer has 4 in total, and the import/export handle may hold one.
