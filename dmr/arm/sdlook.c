/*
 * SD card services for the DMR/YSF UI (re/sd_notes.md):
 *  - DMR ID -> callsign / first name   /KENWOOD/TH-D74/DMR/USERS.DB  (tools/dmrdb.py)
 *  - talkgroup -> name                  /KENWOOD/TH-D74/DMR/TGS.DB    (tools/dmrdb.py --tg)
 *  - last-heard log (CSV, appended)     /KENWOOD/TH-D74/DMR/LASTHEARD.CSV
 *  - received pager messages (CSV)      /KENWOOD/TH-D74/DMR/PAGES.CSV
 *
 * Databases: 16-byte header (magic "DMRU" / "DMRT", u32 count, u32 record size 24, u32 0), then records sorted by
 * id: u32 id + 20 bytes of text (USERS: call[8] name[12]; TGS: name[20]), ASCII, space padded.
 *
 * The callers run in the DSP-message task (caller ID) and the UI task (UR line); only the Fs task (0x12) touches
 * the card in stock firmware, so every job is a message to it: our hook on its dispatcher call (bl @ 0xC01644B8 ->
 * fs_hook) handles events 0x01208001 (lookup {u32 id, u32 kind}) and 0x01208002 (append {text}); all other events
 * go to the stock dispatcher 0xc007fef0. Lookup results (found or not) are cached.
 */
#include <stdint.h>

#define FS_OPEN     ((int  (*)(const char *, int, int))        0xc00ba3e1u)
#define FS_CLOSE    ((int  (*)(int))                            0xc00ba437u)
#define FS_READ     ((int  (*)(int, void *, unsigned))          0xc00ba453u)
#define FS_WRITE    ((int  (*)(int, const void *, unsigned))    0xc00ba477u)
#define FS_LSEEK    ((int  (*)(int, int, int))                  0xc00ba49bu)
#define FS_MKDIR    ((int  (*)(const char *))                   0xc00ba4c1u)
#define SD_POWER    ((void (*)(int))                            0xc0080955u)   /* MMCSD1 clock on/off bracket */
#define SD_STATE    (*(volatile uint8_t *)0xc235e005u)                         /* 2 = mounted, not USB mass storage */

#define FS_DISPATCH ((void (*)(void *))0xc007fef1u)                            /* stock Fs-task dispatcher */
#define TASK_ID     ((uint32_t (*)(void))0xc001d6a3u)
#define MBOX_OF     ((uint32_t (*)(uint32_t))0xc001d5c1u)                     /* task/address -> mailbox (low byte) */
#define MSG_POOL    ((uint32_t (*)(uint32_t))0xc001d5fdu)
#define MSG_ALLOC   ((int (*)(uint32_t, uint32_t, void **))0xc001c613u)
#define MSG_SEND    ((int (*)(uint32_t, void *))0xc001c4e5u)
#define MSG_DONE    ((void (*)(void))0xc001ada1u)                              /* called by stock after alloc / send */
#define FS_TASK     0x12u
#define EV_LOOKUP   0x01208001u
#define EV_APPEND   0x01208002u
#define EV_APPEND_PG 0x01208003u

static const char dir_path[] = "/KENWOOD/TH-D74/DMR";
static const char *const db_path[2] = { "/KENWOOD/TH-D74/DMR/USERS.DB", "/KENWOOD/TH-D74/DMR/TGS.DB" };
static const char db_magic[2] = { 'U', 'T' };
static const char log_path[] = "/KENWOOD/TH-D74/DMR/LASTHEARD.CSV";
static const char log_head[] = "time,mode,freq_mhz,src_id,callsign,name,dst_type,dst,seconds\r\n";
static const char pg_path[] = "/KENWOOD/TH-D74/DMR/PAGES.CSV";
static const char pg_head[] = "time,band,freq_mhz,bit_rate,ric,function,type,errors,text\r\n";

typedef struct { uint16_t src, dst; uint32_t ev; uint16_t rsv, len; } msg_hdr_t;
typedef struct { msg_hdr_t h; uint32_t id, kind; } lookup_msg_t;
#define APPEND_MAX 200
typedef struct { msg_hdr_t h; char text[APPEND_MAX]; } append_msg_t;

/* result cache (written by the Fs task, read by the requesting tasks) */
#define NCACHE 24
typedef struct { uint32_t id; uint8_t kind, state; char a[9], b[21]; } entry_t;   /* state 1 found, 2 not found */
static entry_t cache[NCACHE];
static unsigned cache_next;
static uint32_t pending_id[2];

void ui_dmr_name(uint32_t id, const char *call, const char *name);        /* ui.c */
void ui_tg_name(uint32_t id, const char *name);

static void trim_copy(char *d, const uint8_t *s, int n)
{
    int k;
    for (k = 0; k < n; k++) d[k] = (char)s[k];
    while (n > 0 && (d[n - 1] == ' ' || d[n - 1] == 0)) n--;
    d[n] = 0;
}

static entry_t *cache_find(int kind, uint32_t id)
{
    unsigned i;
    for (i = 0; i < NCACHE; i++) if (cache[i].state && cache[i].kind == kind && cache[i].id == id) return &cache[i];
    return 0;
}

/* ---- Fs task ---- */

/* binary search; 1 found, 0 not in the database, -1 no card / no file */
static int db_search(int kind, uint32_t id, uint8_t rec[24])
{
    uint8_t h[16];
    int fd, r = -1;
    uint32_t lo, hi;
    if (SD_STATE != 2) return -1;
    SD_POWER(1);
    fd = FS_OPEN(db_path[kind], 0, 0);
    if (fd >= 0) {
        if (FS_READ(fd, h, 16) == 16 && h[0] == 'D' && h[1] == 'M' && h[2] == 'R' && h[3] == db_magic[kind] && h[8] == 24) {
            hi = (uint32_t)h[4] | (uint32_t)h[5] << 8 | (uint32_t)h[6] << 16 | (uint32_t)h[7] << 24;
            lo = 0; r = 0;
            while (lo < hi) {
                uint32_t mid = lo + (hi - lo) / 2, v;
                if (FS_LSEEK(fd, (int)(16u + mid * 24u), 0) < 0 || FS_READ(fd, rec, 24) != 24) { r = -1; break; }
                v = (uint32_t)rec[0] | (uint32_t)rec[1] << 8 | (uint32_t)rec[2] << 16 | (uint32_t)rec[3] << 24;
                if (v == id) { r = 1; break; }
                if (v < id) lo = mid + 1; else hi = mid;
            }
        }
        FS_CLOSE(fd);
    }
    SD_POWER(0);
    return r;
}

static void do_lookup(uint32_t id, int kind)
{
    uint8_t rec[24];
    int r = db_search(kind, id, rec);
    entry_t *e;
    pending_id[kind] = 0;
    if (r < 0) return;                                  /* no card / no file: asked again next time */
    e = &cache[cache_next++ % NCACHE];
    e->state = 0;
    e->id = id; e->kind = (uint8_t)kind;
    e->a[0] = 0; e->b[0] = 0;
    if (r && kind == 0) { trim_copy(e->a, rec + 4, 8); trim_copy(e->b, rec + 12, 12); }
    if (r && kind == 1) trim_copy(e->b, rec + 4, 20);
    e->state = r ? 1 : 2;
    if (!r) return;
    if (kind == 0) ui_dmr_name(id, e->a, e->b); else ui_tg_name(id, e->b);
}

static void do_append(const char *path, const char *head, unsigned head_n, const char *text, unsigned n)
{
    int fd;
    if (SD_STATE != 2) return;
    SD_POWER(1);
    FS_MKDIR(dir_path);                                 /* "exists" error ignored */
    fd = FS_OPEN(path, 0x202, 0);                       /* RDWR | CREAT, as stock */
    if (fd >= 0) {
        int end = FS_LSEEK(fd, 0, 2);
        if (end == 0) FS_WRITE(fd, head, head_n);
        FS_WRITE(fd, text, n);
        FS_CLOSE(fd);
    }
    SD_POWER(0);
}

/* our events first, everything else to stock (the main loop frees the message) */
void fs_hook(void *m)
{
    msg_hdr_t *h = (msg_hdr_t *)m;
    if (h->ev == EV_LOOKUP) { lookup_msg_t *q = (lookup_msg_t *)m; do_lookup(q->id, q->kind & 1); return; }
    if (h->ev == EV_APPEND || h->ev == EV_APPEND_PG) {
        append_msg_t *q = (append_msg_t *)m;
        unsigned n = h->len < APPEND_MAX ? h->len : APPEND_MAX;
        if (h->ev == EV_APPEND) do_append(log_path, log_head, sizeof log_head - 1, q->text, n);
        else do_append(pg_path, pg_head, sizeof pg_head - 1, q->text, n);
        return;
    }
    FS_DISPATCH(m);
}

/* ---- requesters (any task except the Fs task) ---- */

static void *msg_new(uint32_t ev, unsigned payload)
{
    msg_hdr_t *q = 0;
    MSG_ALLOC(MSG_POOL(MBOX_OF(TASK_ID())), sizeof *q + payload, (void **)&q);   /* as stock c003bbb0 */
    MSG_DONE();
    if (!q || q == (msg_hdr_t *)-1) return 0;           /* c001c612 reports failure as -1 */
    q->src = (uint16_t)TASK_ID(); q->dst = FS_TASK; q->ev = ev; q->rsv = 0; q->len = (uint16_t)payload;
    return q;
}
static void msg_send(void *q) { MSG_SEND(FS_TASK, q); MSG_DONE(); }

/* cached answer now (returns 1), or ask the Fs task (the answer arrives via ui_dmr_name / ui_tg_name) */
static int lookup(int kind, uint32_t id, const char **a, const char **b)
{
    entry_t *e = cache_find(kind, id);
    lookup_msg_t *q;
    if (e) {
        if (e->state != 1) return 0;
        if (a) *a = e->a;
        if (b) *b = e->b;
        return 1;
    }
    if (pending_id[kind] == id || SD_STATE != 2) return 0;
    q = (lookup_msg_t *)msg_new(EV_LOOKUP, 8);
    if (!q) return 0;
    q->id = id; q->kind = (uint32_t)kind;
    pending_id[kind] = id;
    msg_send(q);
    return 0;
}
int sd_dmr_lookup(uint32_t id, const char **call, const char **name) { return lookup(0, id, call, name); }
int sd_tg_lookup(uint32_t id, const char **name) { return lookup(1, id, 0, name); }

/* queue one line for LASTHEARD.CSV / PAGES.CSV */
static void log_line(uint32_t ev, const char *s, unsigned n)
{
    append_msg_t *q;
    unsigned i;
    if (SD_STATE != 2 || !n) return;
    if (n > APPEND_MAX) n = APPEND_MAX;
    q = (append_msg_t *)msg_new(ev, n);
    if (!q) return;
    for (i = 0; i < n; i++) q->text[i] = s[i];
    msg_send(q);
}
void sd_log_line(const char *s, unsigned n) { log_line(EV_APPEND, s, n); }
void sd_page_line(const char *s, unsigned n) { log_line(EV_APPEND_PG, s, n); }
