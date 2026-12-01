/*
 * Canon Cat floppy drive + Gate Array 3 floppy interface.
 *
 * ---------------------------------------------------------------------------
 * What is known (MAME cat.cpp, verified there against the Cat source/Forth):
 *
 *   fd.cont  800000 (R/W, high byte; all bits read back)
 *     b7 /DRIVESELECT (1 = drive 0)   b6 MOTOR ON      b5 STEP
 *     b4 /SIDESEL (1 = side 1)        b3 /DIRECTION (1 = in)
 *     b2 unknown                      b1 WRITE GATE    b0 unknown ("freeze")
 *
 *   fd.status 800008 (R, high byte)
 *     b7 unknown (see below)          b6 drive-select echo (?)
 *     b5 /INDEX (0 = index hole)      b4 /TRACK0 (0 = on track 0)
 *     b3 /WRITE PROTECT (1 = writable) b2 READY
 *
 *   fd.drd / fd.dwr 800006 (R/W, high byte): the data byte
 *
 * What is NOT publicly documented is the exact behaviour of the data
 * register (when a new byte is latched, how byte framing/sync is found,
 * how missing-clock sync marks are written). This file uses a deliberately
 * permissive model so the firmware can work whichever way it does it:
 *
 *   - The disk spins continuously; one decoded MFM byte passes the head every
 *     32 us (159.744 CPU cycles), 6250 bytes per 200 ms revolution.
 *   - Reading fd.drd returns the byte currently under the head, already
 *     byte-aligned (as if the gate array had found sync on the A1 marks).
 *   - Status b7 is modelled as "new byte since the last data access"
 *     (MAME notes it as an unknown that toggles during drive activity).
 *     Firmware that polls it, or that simply reads at the right pace, both work.
 *   - With WRITE GATE on, each byte written to fd.dwr is laid down in the next
 *     32 us slot; if the CPU is late, the previous byte repeats.
 *   - fd.cont b0, when set, freezes the data register (per MAME's notes).
 *
 * Run with --log-fdc to see how the real firmware drives the interface;
 * that's the place to refine this model.
 * ---------------------------------------------------------------------------
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "floppy.h"

floppy_t fd;

#define CTRL_FREEZE  0x01
#define CTRL_WG      0x02
#define CTRL_B2      0x04
#define CTRL_DIRIN   0x08
#define CTRL_SIDE1   0x10
#define CTRL_STEP    0x20
#define CTRL_MOTOR   0x40
#define CTRL_DRIVE0  0x80

#define INDEX_BYTES  62           /* ~2 ms index pulse */

/* ------------------------------------------------------------ helpers --- */

uint16_t fd_crc16(const uint8_t *p, int n, uint16_t crc)
{
    int i, b;
    for (i = 0; i < n; i++) {
        crc ^= (uint16_t)(p[i] << 8);
        for (b = 0; b < 8; b++)
            crc = (uint16_t)((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

static uint64_t slot_of(uint64_t now) { return now * 1000 / FD_CYCLES_PER_BYTE_X1000; }
static int pos_of(uint64_t slot) { return (int)(slot % FD_TRACK_LEN); }

static double ms(uint64_t cycles) { return cycles / 4992.0; }

/* -------------------------------------------- sector <-> track bytes --- */

typedef struct {
    uint8_t  c, h, r, n;
    uint8_t  st1, st2;          /* eDSK/uPD765 status: CRC errors, deleted mark */
    int      len;
    uint8_t  data[1024];
} sector_t;

#define MAX_SECTORS 32

/* Lay out an IBM System/34 style MFM track (as the Cat writes them). */
static void build_track(fd_track_t *t, const sector_t *s, int nsec)
{
    int pos = 0, i, k, need = 146, gap3;
    uint8_t *d = t->data;

#define PUT(b) do { if (pos < FD_TRACK_LEN) d[pos++] = (uint8_t)(b); } while (0)

    memset(t->data, 0x4e, FD_TRACK_LEN);
    t->formatted = nsec > 0;
    if (!nsec) { memset(t->data, 0, FD_TRACK_LEN); return; }

    for (i = 0; i < nsec; i++) need += 12 + 4 + 4 + 2 + 22 + 12 + 4 + (128 << (s[i].n & 3)) + 2;
    gap3 = (FD_TRACK_LEN - need) / nsec;
    if (gap3 > 84) gap3 = 84;
    if (gap3 < 4) gap3 = 4;

    for (k = 0; k < 80; k++) PUT(0x4e);           /* gap 4a */
    for (k = 0; k < 12; k++) PUT(0x00);
    PUT(0xc2); PUT(0xc2); PUT(0xc2); PUT(0xfc);   /* index address mark */
    for (k = 0; k < 50; k++) PUT(0x4e);           /* gap 1 */

    for (i = 0; i < nsec; i++) {
        const sector_t *sc = &s[i];
        int size = 128 << (sc->n & 3);
        uint8_t hdr[8] = { 0xa1, 0xa1, 0xa1, 0xfe, sc->c, sc->h, sc->r, sc->n };
        uint16_t crc = fd_crc16(hdr, 8, 0xffff);
        if ((sc->st1 & 0x20) && !(sc->st2 & 0x20)) crc ^= 0x5555;   /* ID CRC error */

        for (k = 0; k < 12; k++) PUT(0x00);
        for (k = 0; k < 8; k++) PUT(hdr[k]);
        PUT(crc >> 8); PUT(crc);
        for (k = 0; k < 22; k++) PUT(0x4e);       /* gap 2 */

        {
            uint8_t am = (sc->st2 & 0x40) ? 0xf8 : 0xfb;  /* deleted / normal data */
            uint8_t pre[4] = { 0xa1, 0xa1, 0xa1, am };
            for (k = 0; k < 12; k++) PUT(0x00);
            for (k = 0; k < 4; k++) PUT(pre[k]);
            crc = fd_crc16(pre, 4, 0xffff);
            crc = fd_crc16(sc->data, size, crc);
            if (sc->st2 & 0x20) crc ^= 0x5555;    /* data CRC error */
            for (k = 0; k < size; k++) PUT(sc->data[k]);
            PUT(crc >> 8); PUT(crc);
        }
        for (k = 0; k < gap3; k++) PUT(0x4e);     /* gap 3 */
    }
#undef PUT
}

static uint8_t tb(const fd_track_t *t, int i) { return t->data[((i % FD_TRACK_LEN) + FD_TRACK_LEN) % FD_TRACK_LEN]; }

static int is_sync3(const fd_track_t *t, int i)
{
    return tb(t, i) == 0xa1 && tb(t, i + 1) == 0xa1 && tb(t, i + 2) == 0xa1;
}

/* Recover the sectors on a track (physical order from the index). */
static int parse_track(const fd_track_t *t, sector_t *out, int max)
{
    int i, n = 0;
    if (!t->formatted) return 0;
    for (i = 0; i < FD_TRACK_LEN && n < max; i++) {
        uint8_t id[8];
        int k, j, size;
        if (!(is_sync3(t, i) && tb(t, i + 3) == 0xfe)) continue;
        for (k = 0; k < 8; k++) id[k] = tb(t, i + k);
        {
            uint16_t crc = fd_crc16(id, 8, 0xffff);
            uint16_t got = (uint16_t)(tb(t, i + 8) << 8 | tb(t, i + 9));
            if (crc != got) continue;                  /* unreadable ID: skip */
        }
        memset(&out[n], 0, sizeof out[n]);
        out[n].c = id[4]; out[n].h = id[5]; out[n].r = id[6]; out[n].n = id[7];
        size = 128 << (id[7] & 3);
        out[n].len = size;

        /* data field within the next ~60 bytes */
        for (j = i + 10; j < i + 10 + 60; j++) {
            uint8_t am = tb(t, j + 3);
            if (is_sync3(t, j) && (am == 0xfb || am == 0xf8)) {
                uint8_t pre[4] = { 0xa1, 0xa1, 0xa1, am };
                uint16_t crc, got;
                for (k = 0; k < size; k++) out[n].data[k] = tb(t, j + 4 + k);
                crc = fd_crc16(pre, 4, 0xffff);
                crc = fd_crc16(out[n].data, size, crc);
                got = (uint16_t)(tb(t, j + 4 + size) << 8 | tb(t, j + 5 + size));
                if (am == 0xf8) out[n].st2 |= 0x40;
                if (crc != got) { out[n].st1 |= 0x20; out[n].st2 |= 0x20; }
                i = j + 4 + size + 1;
                break;
            }
        }
        if (j == i + 10 + 60) { out[n].st1 |= 0x01; out[n].st2 |= 0x01; } /* no data mark */
        n++;
    }
    return n;
}

int floppy_read_sector(int track, int id, uint8_t *out512)
{
    static sector_t s[MAX_SECTORS];
    int n, i;
    if (track < 0 || track >= FD_TRACKS) return -1;
    n = parse_track(&fd.trk[track], s, MAX_SECTORS);
    for (i = 0; i < n; i++)
        if (s[i].r == id && !(s[i].st2 & 0x20)) { memcpy(out512, s[i].data, 512); return 0; }
    return -1;
}

/* -------------------------------------------------------- image files --- */

static int ends_with(const char *s, const char *suf)
{
    size_t a = strlen(s), b = strlen(suf);
    size_t i;
    if (a < b) return 0;
    for (i = 0; i < b; i++) {
        char x = s[a - b + i], y = suf[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (x != y) return 0;
    }
    return 1;
}

static uint8_t *read_all(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *len = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)*len + 1);
    if (buf && fread(buf, 1, (size_t)*len, f) != (size_t)*len) { free(buf); buf = NULL; }
    fclose(f);
    return buf;
}

static void clear_tracks(void)
{
    int t;
    for (t = 0; t < FD_TRACKS; t++) {
        memset(fd.trk[t].data, 0, FD_TRACK_LEN);
        fd.trk[t].formatted = 0;
        fd.trk[t].dirty = 0;
    }
}

static int load_dsk(const uint8_t *d, long len)
{
    static sector_t s[MAX_SECTORS];
    int ext = !memcmp(d, "EXTENDED CPC DSK File", 21);
    int tracks = d[0x30], sides = d[0x31], idx;
    long off = 0x100;
    long std_size = d[0x32] | d[0x33] << 8;

    if (sides < 1) sides = 1;
    for (idx = 0; idx < tracks * sides; idx++) {
        long size = ext ? (long)d[0x34 + idx] * 256 : std_size;
        int t = idx / sides, side = idx % sides, nsec, i;
        long p;
        const uint8_t *b;
        if (size == 0) continue;
        if (off + 0x100 > len) break;
        b = d + off;
        if (memcmp(b, "Track-Info", 10) != 0) { off += size; continue; }
        nsec = b[0x15];
        if (nsec > MAX_SECTORS) nsec = MAX_SECTORS;
        p = off + 0x100;
        for (i = 0; i < nsec; i++) {
            const uint8_t *si = b + 0x18 + 8 * i;
            int n = si[3] & 3;
            int slen = ext ? (si[6] | si[7] << 8) : (128 << (b[0x14] & 3));
            int size_n = 128 << n;
            memset(&s[i], 0, sizeof s[i]);
            s[i].c = si[0]; s[i].h = si[1]; s[i].r = si[2]; s[i].n = si[3];
            s[i].st1 = si[4]; s[i].st2 = si[5];
            s[i].len = size_n;
            if (p + slen <= len) memcpy(s[i].data, d + p, (size_t)(slen < size_n ? slen : size_n));
            p += slen;
        }
        if (side == 0 && t < FD_TRACKS) build_track(&fd.trk[t], s, nsec);
        off += size;
    }
    return 0;
}

static int load_img(const uint8_t *d)
{
    static sector_t s[10];
    int t, i;
    for (t = 0; t < 80; t++) {
        for (i = 0; i < 10; i++) {
            memset(&s[i], 0, sizeof s[i]);
            s[i].c = (uint8_t)t; s[i].h = 0; s[i].n = 2; s[i].len = 512;
            s[i].r = (uint8_t)(t == 0 ? 1 : i);   /* track 0: ten idblock copies */
            memcpy(s[i].data, d + ((long)t * 10 + i) * 512, 512);
        }
        build_track(&fd.trk[t], s, 10);
    }
    return 0;
}

int floppy_insert(const char *path, int write_protect)
{
    long len;
    uint8_t *d = read_all(path, &len);
    int rc;
    if (!d) { fprintf(stderr, "disk: can't read %s\n", path); return -1; }

    clear_tracks();
    if (len >= 0x100 && (!memcmp(d, "EXTENDED CPC DSK File", 21) || !memcmp(d, "MV - CPC", 8))) {
        rc = load_dsk(d, len);
    } else if (len == 409600) {
        rc = load_img(d);
    } else {
        fprintf(stderr, "disk: %s is not an eDSK/DSK or 409600-byte .img\n", path);
        free(d);
        return -1;
    }
    free(d);
    if (rc) return rc;

    snprintf(fd.path, sizeof fd.path, "%s", path);
    fd.inserted = 1;
    fd.dirty = 0;
    fd.write_protect = write_protect;
    {
        FILE *f = fopen(path, "r+b");          /* read-only file => protected */
        if (!f) fd.write_protect = 1; else fclose(f);
    }
    {
        int t, n = 0;
        for (t = 0; t < FD_TRACKS; t++) n += fd.trk[t].formatted;
        printf("disk: %s (%d formatted tracks%s)\n", path, n, fd.write_protect ? ", write-protected" : "");
    }
    return 0;
}

static void put16le(uint8_t *p, int v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static int save_edsk(const char *path)
{
    static sector_t s[MAX_SECTORS];
    static uint8_t buf[0x100 + FD_TRACKS * (0x100 + MAX_SECTORS * 1024)];
    long off = 0x100;
    int t, ntracks = 0;
    FILE *f;

    for (t = 0; t < FD_TRACKS; t++) if (fd.trk[t].formatted) ntracks = t + 1;
    if (ntracks < 80) ntracks = 80;

    memset(buf, 0, 0x100);
    memcpy(buf, "EXTENDED CPC DSK File\r\nDisk-Info\r\n", 34);
    memcpy(buf + 0x22, "catemu", 6);
    buf[0x30] = (uint8_t)ntracks;
    buf[0x31] = 1;

    for (t = 0; t < ntracks; t++) {
        int n = parse_track(&fd.trk[t], s, MAX_SECTORS), i;
        long size, p;
        uint8_t *b = buf + off;
        if (n == 0) { buf[0x34 + t] = 0; continue; }
        size = 0x100;
        for (i = 0; i < n; i++) size += s[i].len;
        size = (size + 255) & ~255L;
        memset(b, 0, (size_t)size);
        memcpy(b, "Track-Info\r\n", 12);
        b[0x10] = (uint8_t)t;
        b[0x11] = 0;
        b[0x14] = s[0].n;
        b[0x15] = (uint8_t)n;
        b[0x16] = 0x24;          /* gap 3 */
        b[0x17] = 0xe5;          /* filler */
        p = 0x100;
        for (i = 0; i < n; i++) {
            uint8_t *si = b + 0x18 + 8 * i;
            si[0] = s[i].c; si[1] = s[i].h; si[2] = s[i].r; si[3] = s[i].n;
            si[4] = s[i].st1; si[5] = s[i].st2;
            put16le(si + 6, s[i].len);
            memcpy(b + p, s[i].data, (size_t)s[i].len);
            p += s[i].len;
        }
        buf[0x34 + t] = (uint8_t)(size / 256);
        off += size;
    }

    f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(buf, 1, (size_t)off, f);
    fclose(f);
    return 0;
}

static int save_img(const char *path)
{
    static sector_t s[MAX_SECTORS];
    static uint8_t img[409600];
    int t, i;
    FILE *f;
    memset(img, 0xe5, sizeof img);
    for (t = 0; t < 80; t++) {
        int n = parse_track(&fd.trk[t], s, MAX_SECTORS);
        if (n == 0) continue;
        if (n != 10) return 1;
        for (i = 0; i < 10; i++) {
            int slot = (t == 0) ? i : s[i].r;
            if (s[i].len != 512 || slot > 9) return 1;
            memcpy(img + ((long)t * 10 + slot) * 512, s[i].data, 512);
        }
    }
    f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(img, 1, sizeof img, f);
    fclose(f);
    return 0;
}

int floppy_flush(void)
{
    int rc;
    if (!fd.inserted || !fd.dirty || fd.write_protect) return 0;
    if (ends_with(fd.path, ".img")) {
        rc = save_img(fd.path);
        if (rc == 1) {
            /* layout doesn't fit a plain image: keep the data in an eDSK alongside */
            char alt[1100];
            snprintf(alt, sizeof alt, "%s.edsk", fd.path);
            fprintf(stderr, "disk: non-standard layout, saving %s instead\n", alt);
            rc = save_edsk(alt);
        }
    } else {
        rc = save_edsk(fd.path);
    }
    if (rc == 0) { fd.dirty = 0; if (fd.log) fprintf(stderr, "[fdc] saved %s\n", fd.path); }
    else fprintf(stderr, "disk: failed to save %s\n", fd.path);
    return rc;
}

int floppy_create_blank(const char *path)
{
    uint8_t hdr[0x100];
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, "EXTENDED CPC DSK File\r\nDisk-Info\r\n", 34);
    memcpy(hdr + 0x22, "catemu", 6);
    hdr[0x30] = 80;
    hdr[0x31] = 1;
    fwrite(hdr, 1, sizeof hdr, f);
    fclose(f);
    printf("disk: created blank (unformatted) %s - format it from the Cat\n", path);
    return 0;
}

void floppy_eject(void)
{
    floppy_flush();
    fd.inserted = 0;
    fd.writing = 0;
    printf("disk: ejected\n");
}

/* --------------------------------------------------------- registers --- */

static int spinning(void)
{
    return fd.inserted && (fd.ctrl & CTRL_MOTOR) && (fd.ctrl & CTRL_DRIVE0) && !(fd.ctrl & CTRL_SIDE1);
}

static uint8_t byte_at(uint64_t slot)
{
    const fd_track_t *t;
    if (fd.head >= FD_TRACKS || !fd.trk[fd.head].formatted) {
        /* unformatted media: noise */
        uint32_t x = (uint32_t)slot * 2654435761u;
        return (uint8_t)(x >> 24);
    }
    t = &fd.trk[fd.head];
    return t->data[pos_of(slot)];
}

static void write_catch_up(uint64_t now)
{
    uint64_t end = slot_of(now);
    fd_track_t *t;
    int count = 0;
    if (!fd.writing || fd.head >= FD_TRACKS) return;
    t = &fd.trk[fd.head];
    if (!t->formatted) {                 /* first write to blank media */
        memset(t->data, 0x4e, FD_TRACK_LEN);
        t->formatted = 1;
    }
    while (fd.wr_slot < end && count < FD_TRACK_LEN) {
        t->data[pos_of(fd.wr_slot)] = fd.wr_hold;
        fd.wr_slot++;
        count++;
    }
    if (fd.wr_slot < end) fd.wr_slot = end;   /* gate left on > 1 revolution */
    if (count) { t->dirty = 1; fd.dirty = 1; }
}

static void end_write(uint64_t now)
{
    if (!fd.writing) return;
    write_catch_up(now);
    fd.writing = 0;
}

void floppy_ctrl_write(uint8_t v, uint64_t now)
{
    uint8_t old = fd.ctrl;
    uint8_t rise = (uint8_t)(v & ~old), fall = (uint8_t)(old & ~v);

    if (fd.writing && ((fall & (CTRL_WG | CTRL_MOTOR | CTRL_DRIVE0)) || (rise & CTRL_STEP)))
        end_write(now);

    if (rise & CTRL_MOTOR) fd.motor_on_at = now;

    if ((rise & CTRL_STEP) && (v & CTRL_DRIVE0)) {
        if (v & CTRL_DIRIN) { if (fd.head < FD_TRACKS - 1) fd.head++; }
        else                { if (fd.head > 0) fd.head--; }
    }

    if (rise & CTRL_FREEZE) fd.held = byte_at(slot_of(now));

    fd.ctrl = v;

    if ((rise & CTRL_WG) && spinning() && !fd.write_protect) {
        fd.writing = 1;
        fd.wr_slot = slot_of(now);
        fd.wr_hold = 0x00;
    }

    if (fd.log && (v ^ old)) {
        fprintf(stderr, "[fdc] %9.2fms ctrl %02X->%02X%s%s%s%s%s%s%s%s  head %d\n",
                ms(now), old, v,
                (v & CTRL_DRIVE0) ? " drv0" : " drv1",
                (v & CTRL_MOTOR) ? " MOTOR" : "",
                (v & CTRL_STEP) ? " STEP" : "",
                (v & CTRL_DIRIN) ? " in" : " out",
                (v & CTRL_SIDE1) ? " side1" : "",
                (v & CTRL_WG) ? " WG" : "",
                (v & CTRL_B2) ? " b2" : "",
                (v & CTRL_FREEZE) ? " b0" : "",
                fd.head);
    }

    if (fall & CTRL_MOTOR) {
        if (fd.log)
            fprintf(stderr, "[fdc] motor off: %lu status reads, %lu data reads, %lu data writes\n",
                    fd.n_status_reads, fd.n_data_reads, fd.n_data_writes);
        fd.n_status_reads = fd.n_data_reads = fd.n_data_writes = 0;
        floppy_flush();
    }
}

uint8_t floppy_ctrl_read(void)
{
    return fd.ctrl;
}

uint8_t floppy_status_read(uint64_t now)
{
    uint8_t st = 0;
    uint64_t slot = slot_of(now);
    fd.n_status_reads++;

    if (!(fd.ctrl & CTRL_DRIVE0))          /* drive 1: not fitted */
        return 0x30;

    st |= 0x40;
    if (spinning() && now - fd.motor_on_at >= FD_SPINUP_CYCLES) st |= 0x04;  /* READY */
    if (fd.inserted && !fd.write_protect) st |= 0x08;                        /* writable */
    if (fd.head != 0) st |= 0x10;                                            /* /TRACK0 */
    if (!(spinning() && pos_of(slot) < INDEX_BYTES)) st |= 0x20;             /* /INDEX */
    if (spinning() && slot != fd.last_slot) st |= 0x80;                      /* byte ready */
    return st;
}

uint8_t floppy_data_read(uint64_t now)
{
    uint64_t slot = slot_of(now);
    fd.n_data_reads++;
    if (fd.ctrl & CTRL_FREEZE) return fd.held;
    if (!spinning() || fd.writing) return 0x00;
    fd.last_slot = slot;
    return byte_at(slot);
}

void floppy_data_write(uint8_t v, uint64_t now)
{
    fd.n_data_writes++;
    if (fd.writing) write_catch_up(now);
    fd.wr_hold = v;
    fd.last_slot = slot_of(now);
}
