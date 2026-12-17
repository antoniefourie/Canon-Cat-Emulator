/*
 * Canon Cat floppy drive + Gate Array 3 floppy interface.
 * Spec and sources: docs/floppy-spec.md ([WM n-n] = Canon Cat Workshop Manual page).
 *
 * ---------------------------------------------------------------------------
 * Hardware facts
 *
 *   - GA3 is an 8-bit device on D8-D15 decoded by A1-A4 only [WM 3-42], so its
 *     registers are the high byte of the words at 800000-80001E.
 *   - GA3 is clocked from the CPU clock (pin CPUCK) [WM 3-42]. Its "FDD
 *     controller + counter" block separates the drive's raw read data into
 *     clock and data bits [WM 1-7, 2-8]. Byte timing therefore derives from
 *     the CPU cycle count exactly, which is what this file does.
 *   - No DMA and no floppy interrupt: GA3 has no IRQ pin, and the CPU moves
 *     every byte itself with all interrupts masked [WM 1-7, 3-42].
 *   - GA3 has exactly six drive control outputs (DS0, MON, STEP, DIR, SIDE1,
 *     WGATE) and four drive status inputs (READY, WRP, TRK00, INDEX)
 *     [WM 3-42]. So fd.cont b0/b2 and fd.status b6/b7 are INTERNAL GA3
 *     functions; they never reach the drive.
 *
 *   fd.cont  800000 (R/W, high byte; all bits read back) [MAME]
 *     b7 DS0 (1 = drive selected)     b6 MOTOR ON      b5 STEP
 *     b4 SIDE1                        b3 DIR (1 = in)  b1 WRITE GATE
 *     b2 internal, unknown (the ROM sets it at reset and never changes it)
 *     b0 internal: writing fd.cont with b0 = 0 arms the sync search
 *        (ROM 0x86E / 0x8EE do "bclr #0" before every header/data search)
 *
 *   fd.status 800008 (R, high byte). Bits 2-5 are the raw active-low drive
 *   lines; bits 6-7 are GA3 state. Polarities checked against the ROM:
 *     b7 byte ready (the ROM polls it with "bpl")
 *     b6 SYNC FOUND: a sync mark has passed since the search was armed
 *        (the ROM waits for it before looking for FE/FB, ROM 0x87E)
 *     b5 /INDEX (0 = index hole)        b4 /TRACK0 (0 = on track 0)
 *     b3 /WRITE PROTECT (0 = protected) b2 /READY (0 = ready; the ROM aborts
 *        every seek, format and transfer when it reads 1, ROM 0xD5C, 0xE40)
 *
 *   fd.drd / fd.dwr 800006 (R/W, high byte): the data byte
 *
 * Drive timing [WM 3-9 .. 3-13]: 300 rpm (index every 200 +/- 3 ms, pulse
 * 1-5 ms), READY ~0.5 s after MOTOR ON, DIR setup >= 10 us before STEP, 21 ms
 * head settle after STEP, 1 ms erase after WRITE GATE off. With --log-fdc,
 * violations of these limits are reported as hints for debugging. The ROM's
 * diagnostic driver never breaks them; the editor's Forth disk code breaks
 * some routinely while working fine, so a warning is not an error.
 *
 * ---------------------------------------------------------------------------
 * Model of the data register (NOT publicly documented; deliberately
 * permissive so the firmware can work whichever way it does it):
 *
 *   - The disk spins continuously; one decoded MFM byte passes the head every
 *     160 CPU cycles, 6240 bytes per 200 ms revolution.
 *   - Reading fd.drd returns the byte currently under the head, already
 *     byte-aligned (as if the gate array had found sync on the A1 marks).
 *   - Status b7 is "new byte since the last data access", which fits GA3's
 *     bit counter.
 *   - Sync marks (A1/C2 with a missing clock) are kept per byte in mark[].
 *     Writing fd.cont with b0 = 0 clears status b6 and starts a search; b6
 *     sets when the next marked byte passes the head.
 *   - With WRITE GATE on, each byte written to fd.dwr is laid down in the next
 *     160-cycle slot; if the CPU is late, the previous byte repeats. The ROM
 *     times its writes by instruction counts, exactly 160 cycles per byte.
 *   - Reading fd.drd while writing marks the byte in the write register as a
 *     sync mark: the ROM does that right after every A1/C2 it writes and
 *     after no other byte (ROM 0x6D2, 0x75C, 0x796).
 *   - fd.cont b0 = 1 also freezes the data register (per MAME's notes).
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

static uint64_t slot_of(uint64_t now) { return now / FD_CYCLES_PER_BYTE; }
static int pos_of(uint64_t slot) { return (int)(slot % FD_TRACK_LEN); }

static double ms(uint64_t cycles) { return cycles / 4992.0; }

static uint64_t (*clock_fn)(void);

/* ---- spindle: READY needs the disk at full speed. A motor that is switched
 * off and straight back on (the ROM and catbox's slideshow do this) keeps
 * spinning, so READY stays; from standstill it takes 500 ms. */
static uint64_t spin_level_at(uint64_t now)
{
    uint64_t dt = now > fd.spin_t ? now - fd.spin_t : 0;
    if (fd.spin_up) {
        uint64_t l = fd.spin_level + dt;
        return l > FD_SPINUP_CYCLES ? FD_SPINUP_CYCLES : l;
    } else {
        uint64_t drop = dt * FD_SPINUP_CYCLES / FD_COAST_CYCLES;
        return drop >= fd.spin_level ? 0 : fd.spin_level - drop;
    }
}

/* Re-anchor the spindle at 'now' and set whether it is being driven. */
static void spin_set(uint64_t now, int driven, int stopped)
{
    fd.spin_level = stopped ? 0 : spin_level_at(now);
    fd.spin_t = now;
    fd.spin_up = driven;
}
void floppy_set_clock(uint64_t (*now_fn)(void)) { clock_fn = now_fn; }

/* Timing-limit warnings (only with --log-fdc). The first few of each kind are
 * printed; the totals are reported when the motor goes off. */
enum { W_DIR_SETUP, W_WG_SETTLE, W_ERASE, W_READ_SETTLE };
static const char *const warn_name[4] = {
    "DIR changed < 10 us before STEP",
    "WRITE GATE on < 21 ms after STEP",
    "STEP/deselect < 1 ms after WRITE GATE off",
    "data read < 21 ms after STEP (head settling)",
};
#define WARN_PRINT_MAX 5

static void timing_warn(int kind, uint64_t now, uint64_t gap)
{
    if (!fd.log) return;
    if (++fd.warn_count[kind] <= WARN_PRINT_MAX)
        fprintf(stderr, "[fdc] %9.2fms TIMING: %s (gap %.3f ms)%s\n", ms(now), warn_name[kind],
                ms(gap), fd.warn_count[kind] == WARN_PRINT_MAX ? " - further ones counted only" : "");
}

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
#define PUTM(b) do { if (pos < FD_TRACK_LEN) { t->mark[pos] = 1; d[pos++] = (uint8_t)(b); } } while (0)

    memset(t->data, 0x4e, FD_TRACK_LEN);
    memset(t->mark, 0, FD_TRACK_LEN);
    t->formatted = nsec > 0;
    if (!nsec) { memset(t->data, 0, FD_TRACK_LEN); return; }

    for (i = 0; i < nsec; i++) need += 12 + 4 + 4 + 2 + 22 + 12 + 4 + (128 << (s[i].n & 3)) + 2;
    gap3 = (FD_TRACK_LEN - need) / nsec;
    if (gap3 > 84) gap3 = 84;
    if (gap3 < 4) gap3 = 4;

    for (k = 0; k < 80; k++) PUT(0x4e);           /* gap 4a */
    for (k = 0; k < 12; k++) PUT(0x00);
    PUTM(0xc2); PUTM(0xc2); PUTM(0xc2); PUT(0xfc);   /* index address mark */
    for (k = 0; k < 50; k++) PUT(0x4e);           /* gap 1 */

    for (i = 0; i < nsec; i++) {
        const sector_t *sc = &s[i];
        int size = 128 << (sc->n & 3);
        uint8_t hdr[8] = { 0xa1, 0xa1, 0xa1, 0xfe, sc->c, sc->h, sc->r, sc->n };
        uint16_t crc = fd_crc16(hdr, 8, 0xffff);
        if ((sc->st1 & 0x20) && !(sc->st2 & 0x20)) crc ^= 0x5555;   /* ID CRC error */

        for (k = 0; k < 12; k++) PUT(0x00);
        for (k = 0; k < 3; k++) PUTM(hdr[k]);
        for (k = 3; k < 8; k++) PUT(hdr[k]);
        PUT(crc >> 8); PUT(crc);
        for (k = 0; k < 22; k++) PUT(0x4e);       /* gap 2 */

        {
            uint8_t am = (sc->st2 & 0x40) ? 0xf8 : 0xfb;  /* deleted / normal data */
            uint8_t pre[4] = { 0xa1, 0xa1, 0xa1, am };
            for (k = 0; k < 12; k++) PUT(0x00);
            for (k = 0; k < 3; k++) PUTM(pre[k]);
            PUT(pre[3]);
            crc = fd_crc16(pre, 4, 0xffff);
            crc = fd_crc16(sc->data, size, crc);
            if (sc->st2 & 0x20) crc ^= 0x5555;    /* data CRC error */
            for (k = 0; k < size; k++) PUT(sc->data[k]);
            PUT(crc >> 8); PUT(crc);
        }
        for (k = 0; k < gap3; k++) PUT(0x4e);     /* gap 3 */
    }
#undef PUT
#undef PUTM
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
        memset(fd.trk[t].mark, 0, FD_TRACK_LEN);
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
    /* a newly inserted disk starts from standstill */
    spin_set(clock_fn ? clock_fn() : 0, (fd.ctrl & CTRL_MOTOR) != 0, 1);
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

/* GA3's write byte clock starts when WRITE GATE goes on, so the CPU's
 * cycle-timed writes keep a fixed phase to it (the ROM's first write comes
 * ~30 cycles after the gate, then one every 160 cycles). Track slot of the
 * write byte in progress at 'now': */
static uint64_t wr_slot_at(uint64_t now)
{
    return fd.wr_base + (now - fd.wr_origin) / FD_CYCLES_PER_BYTE;
}

/* The byte counter behind status b7: the write clock while writing, the
 * read clock otherwise. */
static uint64_t cur_slot(uint64_t now)
{
    return fd.writing ? wr_slot_at(now) : slot_of(now);
}

static void write_catch_up(uint64_t now)
{
    uint64_t end = wr_slot_at(now);
    fd_track_t *t;
    int count = 0;
    if (!fd.writing || fd.head >= FD_TRACKS) return;
    t = &fd.trk[fd.head];
    if (!t->formatted) {                 /* first write to blank media */
        memset(t->data, 0x4e, FD_TRACK_LEN);
        memset(t->mark, 0, FD_TRACK_LEN);
        t->formatted = 1;
    }
    while (fd.wr_slot < end && count < FD_TRACK_LEN) {
        t->data[pos_of(fd.wr_slot)] = fd.wr_hold;
        t->mark[pos_of(fd.wr_slot)] = fd.wr_mark;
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

/* Status b6: has a sync mark passed the head since the search was armed? */
static void update_sync(uint64_t now)
{
    uint64_t end = slot_of(now);
    const fd_track_t *t;
    int n = 0;
    if (!fd.sync_armed || fd.sync_found || !spinning() || fd.head >= FD_TRACKS) return;
    t = &fd.trk[fd.head];
    if (!t->formatted) { if (end > fd.sync_next) fd.sync_next = end; return; }
    if (fd.sync_next >= end) return;
    if (end - fd.sync_next > FD_TRACK_LEN) fd.sync_next = end - FD_TRACK_LEN;
    for (; fd.sync_next < end && n <= FD_TRACK_LEN; fd.sync_next++, n++) {
        if (t->mark[pos_of(fd.sync_next)]) { fd.sync_found = 1; fd.sync_next++; return; }
    }
}

void floppy_ctrl_write(uint8_t v, uint64_t now)
{
    uint8_t old = fd.ctrl;
    uint8_t rise = (uint8_t)(v & ~old), fall = (uint8_t)(old & ~v);

    if (fd.writing && ((fall & (CTRL_WG | CTRL_MOTOR | CTRL_DRIVE0)) || (rise & CTRL_STEP)))
        end_write(now);

    if ((rise | fall) & CTRL_MOTOR) spin_set(now, (v & CTRL_MOTOR) != 0, 0);

    /* --- timing checks against the drive's limits [WM 3-10 .. 3-12] --- */
    if ((v ^ old) & CTRL_DIRIN) fd.dir_at = now;
    if (fd.wg_was_on && ((rise & CTRL_STEP) || (fall & CTRL_DRIVE0)) && now - fd.wg_off_at < FD_ERASE_CYCLES)
        timing_warn(W_ERASE, now, now - fd.wg_off_at);
    if ((rise & CTRL_STEP) && (v & CTRL_DRIVE0)) {
        if (now - fd.dir_at < FD_DIR_SETUP_CYCLES)
            timing_warn(W_DIR_SETUP, now, now - fd.dir_at);
    }
    if ((rise & CTRL_WG) && fd.stepped && now - fd.step_at < FD_SETTLE_CYCLES)
        timing_warn(W_WG_SETTLE, now, now - fd.step_at);
    if (fall & CTRL_WG) { fd.wg_off_at = now; fd.wg_was_on = 1; }

    if ((rise & CTRL_STEP) && (v & CTRL_DRIVE0)) {
        if (v & CTRL_DIRIN) { if (fd.head < FD_TRACKS - 1) fd.head++; }
        else                { if (fd.head > 0) fd.head--; }
        fd.stepped = 1;
        fd.step_at = now;
        fd.settle_read_warned = 0;
    }

    if (rise & CTRL_FREEZE) fd.held = byte_at(slot_of(now));

    fd.ctrl = v;

    /* Every write with b0 = 0 (re)arms the sync search; b0 = 1 holds it off. */
    fd.sync_found = 0;
    fd.sync_armed = !(v & CTRL_FREEZE);
    fd.sync_next = slot_of(now) + 1;

    if ((rise & CTRL_WG) && spinning() && !fd.write_protect) {
        fd.writing = 1;
        fd.wr_origin = now;
        fd.wr_base = slot_of(now);
        fd.wr_slot = fd.wr_base;
        fd.wr_loaded_slot = fd.wr_slot;
        fd.wr_hold = 0x00;
        fd.wr_mark = 0;
    }

    if (fd.log && (v ^ old)) {
        fprintf(stderr, "[fdc] %9.2fms ctrl %02X->%02X%s%s%s%s%s%s%s%s  head %d\n",
                ms(now), old, v,
                (v & CTRL_DRIVE0) ? " drv0" : " desel",
                (v & CTRL_MOTOR) ? " MOTOR" : "",
                (v & CTRL_STEP) ? " STEP" : "",
                (v & CTRL_DIRIN) ? " in" : " out",
                (v & CTRL_SIDE1) ? " side1" : "",
                (v & CTRL_WG) ? " WG" : "",
                (v & CTRL_B2) ? " b2" : "",
                (v & CTRL_FREEZE) ? " b0" : "",
                fd.head);
        /* b0/b2 are internal GA3 controls [WM 3-42]; record exactly where in the
         * data stream they change, to work out what they do (sync search? mark
         * write?). */
        if ((v ^ old) & (CTRL_FREEZE | CTRL_B2)) {
            uint64_t slot = slot_of(now);
            fprintf(stderr, "[fdc]            b0/b2 %s%s: track pos %4d, byte under head %02X, "
                            "next %02X, last written %02X%s\n",
                    ((v ^ old) & CTRL_FREEZE) ? ((v & CTRL_FREEZE) ? "b0 ON " : "b0 off ") : "",
                    ((v ^ old) & CTRL_B2) ? ((v & CTRL_B2) ? "b2 ON" : "b2 off") : "",
                    pos_of(slot), byte_at(slot), byte_at(slot + 1), fd.wr_hold,
                    fd.writing ? " (writing)" : "");
        }
    }

    if (fall & CTRL_MOTOR) {
        if (fd.log) {
            int k;
            fprintf(stderr, "[fdc] motor off: %lu status reads, %lu data reads, %lu data writes\n",
                    fd.n_status_reads, fd.n_data_reads, fd.n_data_writes);
            for (k = 0; k < 4; k++)
                if (fd.warn_count[k])
                    fprintf(stderr, "[fdc]   TIMING: %lu x %s\n", fd.warn_count[k], warn_name[k]);
        }
        fd.n_status_reads = fd.n_data_reads = fd.n_data_writes = 0;
        memset(fd.warn_count, 0, sizeof fd.warn_count);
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
    int ready = 0;
    fd.n_status_reads++;

    if (!(fd.ctrl & CTRL_DRIVE0))          /* deselected: every drive line inactive (high) */
        return 0x3c;

    if (spinning()) {
        ready = spin_level_at(now) >= FD_SPINUP_CYCLES;
    }
    update_sync(now);
    if (!ready) st |= 0x04;                                                   /* /READY */
    if (!(fd.inserted && fd.write_protect)) st |= 0x08;                       /* /WP */
    if (fd.head != 0) st |= 0x10;                                             /* /TRACK0 */
    if (!(spinning() && pos_of(slot) < INDEX_BYTES)) st |= 0x20;              /* /INDEX */
    if (fd.sync_found) st |= 0x40;                                            /* sync found */
    if (spinning() && cur_slot(now) != fd.last_slot) st |= 0x80;              /* byte ready */
    return st;
}

uint8_t floppy_data_read(uint64_t now)
{
    uint64_t slot = slot_of(now);
    fd.n_data_reads++;
    if (fd.ctrl & CTRL_FREEZE) return fd.held;
    if (fd.writing) {
        /* the ROM reads fd.drd right after writing each A1/C2: make the byte in
         * the write register a sync mark, including the slots it already filled */
        fd_track_t *t = &fd.trk[fd.head];
        uint64_t sl;
        write_catch_up(now);
        fd.wr_mark = 1;
        for (sl = fd.wr_loaded_slot; sl < fd.wr_slot; sl++) t->mark[pos_of(sl)] = 1;
        fd.last_slot = cur_slot(now);
        return 0x00;
    }
    if (!spinning()) return 0x00;
    fd.last_slot = slot;
    if (fd.stepped && now - fd.step_at < FD_SETTLE_CYCLES) {
        /* head still settling [WM 3-13]: real data isn't valid yet */
        if (!fd.settle_read_warned) { fd.settle_read_warned = 1; timing_warn(W_READ_SETTLE, now, now - fd.step_at); }
        if (fd.settle_noise) {
            uint32_t x = (uint32_t)slot * 2246822519u + 0x9e3779b9u;
            return (uint8_t)(x >> 24);
        }
    }
    return byte_at(slot);
}

void floppy_data_write(uint8_t v, uint64_t now)
{
    fd.n_data_writes++;
    if (fd.writing) write_catch_up(now);
    fd.wr_hold = v;
    fd.wr_mark = 0;
    fd.wr_loaded_slot = fd.wr_slot;
    fd.last_slot = cur_slot(now);
}
