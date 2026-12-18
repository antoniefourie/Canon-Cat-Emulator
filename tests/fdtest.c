/*
 * Floppy tests.
 *   fdtest <disk.edsk> <fdtest-rom-dir>
 * Uses a real Cat disk image (e.g. catbox's examples/raskin/catterm.edsk).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cat.h"
#include "floppy.h"

static int fails;
#define CHECK(cond, ...) do { if (cond) { printf("ok   "); } else { printf("FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

/* ---- register-level driver running on simulated time ---- */
static uint64_t now;
static void tick(int c) { now += (uint64_t)c; }
static uint64_t sim_clock(void) { return now; }

static int rdbyte(void)
{
    int guard = 0;
    while (!(floppy_status_read(now) & 0x80)) { tick(24); if (++guard > 100000) return -1; }
    tick(30);
    return floppy_data_read(now);
}

static void seek(int track)
{
    while (floppy_status_read(now) & 0x10) {           /* recal */
        floppy_ctrl_write(0xe0, now); tick(40);
        floppy_ctrl_write(0xc0, now); tick(15000);
    }
    while (track-- > 0) {
        floppy_ctrl_write(0xc8, now); tick(60);           /* DIR setup >= 10 us */
        floppy_ctrl_write(0xe8, now); tick(40);
        floppy_ctrl_write(0xc8, now); tick(15000);
    }
}

static int find_id(int r)
{
    int n = 0, tries = 0;
    while (tries < 20000) {
        int b = rdbyte();
        tries++;
        if (b == 0xa1) { n++; continue; }
        if (n >= 3 && b == 0xfe) {
            int c = rdbyte(), h = rdbyte(), rr = rdbyte(), nn = rdbyte();
            (void)c; (void)h; (void)nn;
            rdbyte(); rdbyte();                          /* CRC */
            if (rr == r) return 0;
        }
        n = 0;
    }
    return -1;
}

static int read_sector_regs(int r, uint8_t *out)
{
    int n = 0, i;
    if (find_id(r)) return -1;
    for (i = 0; i < 80; i++) {
        int b = rdbyte();
        if (b == 0xa1) { n++; continue; }
        if (n >= 3 && b == 0xfb) {
            for (i = 0; i < 512; i++) out[i] = (uint8_t)rdbyte();
            return 0;
        }
        n = 0;
    }
    return -1;
}

/* write: pace the CPU like firmware would, one byte per ready flag */
static void wrbyte(uint8_t v)
{
    while (!(floppy_status_read(now) & 0x80)) tick(24);
    tick(20);
    floppy_data_write(v, now);
}

/* like the ROM: read fd.drd right after a sync byte to make it a mark */
static void wrmark(uint8_t v) { wrbyte(v); tick(20); floppy_data_read(now); }

/* Arm the sync search (fd.cont write with b0 = 0); cycles until status b6 sets, or -1. */
static long wait_sync(long limit)
{
    uint64_t start = now;
    floppy_ctrl_write(fd.ctrl & 0xfe, now);
    if (floppy_status_read(now) & 0x40) return -2;           /* must clear on arming */
    while (!(floppy_status_read(now) & 0x40)) { tick(30); if ((long)(now - start) > limit) return -1; }
    return (long)(now - start);
}

static void write_sector_regs(int r, const uint8_t *data)
{
    uint8_t pre[4] = { 0xa1, 0xa1, 0xa1, 0xfb };
    uint16_t crc;
    int i;
    find_id(r);
    for (i = 0; i < 22; i++) rdbyte();                  /* gap 2 */
    floppy_ctrl_write(0xca, now);                        /* + WRITE GATE */
    for (i = 0; i < 12; i++) wrbyte(0x00);
    for (i = 0; i < 3; i++) wrmark(pre[i]);
    wrbyte(pre[3]);
    for (i = 0; i < 512; i++) wrbyte(data[i]);
    crc = fd_crc16(pre, 4, 0xffff);
    crc = fd_crc16(data, 512, crc);
    wrbyte((uint8_t)(crc >> 8));
    wrbyte((uint8_t)crc);
    wrbyte(0x4e);
    wrbyte(0x4e);
    floppy_ctrl_write(0xc8, now);
}

static void format_track_regs(int track)
{
    int i, s, k;
    /* wait for the index pulse to start */
    while (!(floppy_status_read(now) & 0x20)) tick(50);
    while (floppy_status_read(now) & 0x20) tick(50);
    floppy_ctrl_write(0xca, now);
    for (k = 0; k < 80; k++) wrbyte(0x4e);
    for (k = 0; k < 12; k++) wrbyte(0x00);
    wrmark(0xc2); wrmark(0xc2); wrmark(0xc2); wrbyte(0xfc);
    for (k = 0; k < 50; k++) wrbyte(0x4e);
    for (s = 0; s < 10; s++) {
        uint8_t id[8] = { 0xa1, 0xa1, 0xa1, 0xfe, (uint8_t)track, 0, (uint8_t)s, 2 };
        uint8_t pre[4] = { 0xa1, 0xa1, 0xa1, 0xfb };
        uint8_t data[512];
        uint16_t crc = fd_crc16(id, 8, 0xffff);
        for (k = 0; k < 12; k++) wrbyte(0x00);
        for (k = 0; k < 3; k++) wrmark(id[k]);
        for (k = 3; k < 8; k++) wrbyte(id[k]);
        wrbyte((uint8_t)(crc >> 8)); wrbyte((uint8_t)crc);
        for (k = 0; k < 22; k++) wrbyte(0x4e);
        for (k = 0; k < 12; k++) wrbyte(0x00);
        for (k = 0; k < 3; k++) wrmark(pre[k]);
        wrbyte(pre[3]);
        for (k = 0; k < 512; k++) data[k] = (uint8_t)(track * 16 + s + k);
        crc = fd_crc16(pre, 4, 0xffff);
        crc = fd_crc16(data, 512, crc);
        for (k = 0; k < 512; k++) wrbyte(data[k]);
        wrbyte((uint8_t)(crc >> 8)); wrbyte((uint8_t)crc);
        for (k = 0; k < 26; k++) wrbyte(0x4e);          /* gap 3 */
    }
    for (i = 0; i < 80; i++) wrbyte(0x4e);             /* gap 4b: 6226 of 6240 bytes */
    floppy_ctrl_write(0xc8, now);
}

int main(int argc, char **argv)
{
    static uint8_t a[512], b[512], pat[512], t2s5[512];
    const char *disk = argc > 1 ? argv[1] : "tests/build/catterm.edsk";
    const char *romdir = argc > 2 ? argv[2] : "tests/build/fdrom";
    int i, ok;

    /* ---------- image + drive mechanics ---------- */
    floppy_set_clock(sim_clock);
    if (floppy_insert(disk, 0)) return 1;

    floppy_ctrl_write(0xc0, now);                       /* drive 0, motor on */
    CHECK(floppy_status_read(now) & 0x04, "not READY before spin-up (/READY = 1)");
    tick(FD_SPINUP_CYCLES - 4992);                      /* 499 ms */
    CHECK(floppy_status_read(now) & 0x04, "not READY at 499 ms");
    tick(4992 + 10);
    CHECK(!(floppy_status_read(now) & 0x04), "READY after 500 ms (Workshop Manual 3-9; /READY = 0)");
    floppy_ctrl_write(0x40, now);                       /* deselect, motor stays on */
    CHECK(floppy_status_read(now) == 0x3c, "deselected: all drive lines inactive, no sync/byte flags");
    floppy_ctrl_write(0xc0, now);
    floppy_eject();
    floppy_insert(disk, 0);                             /* new disk, motor already on */
    CHECK(floppy_status_read(now) & 0x04, "inserting a disk restarts spin-up");
    tick(FD_SPINUP_CYCLES + 10);
    CHECK(!(floppy_status_read(now) & 0x04), "READY 500 ms after insertion");
    /* the catbox slideshow's swap loop: motor off, straight back on, check
     * READY 180 ms later. The spindle is still at speed, so READY must hold. */
    floppy_ctrl_write(0x80, now); tick(500);              /* motor off ~0.1 ms */
    floppy_ctrl_write(0xc0, now); tick(898560);           /* on, 180 ms */
    CHECK(!(floppy_status_read(now) & 0x04), "READY holds when the motor is switched off and straight back on");
    floppy_ctrl_write(0x80, now); tick(2 * 4992000);      /* off for 2 s: stopped */
    floppy_ctrl_write(0xc0, now); tick(898560);
    CHECK(floppy_status_read(now) & 0x04, "not READY 180 ms after restarting a stopped spindle");
    tick(FD_SPINUP_CYCLES);
    CHECK(!(floppy_status_read(now) & 0x04), "READY again once back up to speed");
    CHECK(floppy_status_read(now) & 0x08, "disk writable");
    {
        int edges = 0, last = 1;
        uint64_t end = now + 4992000;                   /* 1 s */
        while (now < end) {
            int idx = (floppy_status_read(now) >> 5) & 1;
            if (!idx && last) edges++;
            last = idx;
            tick(200);
        }
        CHECK(edges == 5, "index pulses: %d per second (300 rpm)", edges);
    }
    /* ---------- drive timing checks (--log-fdc) ---------- */
    {
        unsigned long w[4];
        int k, differ = 0;
        fd.log = 1;
        memset(fd.warn_count, 0, sizeof fd.warn_count);
        fprintf(stderr, "(the TIMING lines below are provoked on purpose)\n");
        floppy_ctrl_write(0xe8, now); tick(40);              /* DIR + STEP together */
        floppy_ctrl_write(0xc8, now); tick(100);
        floppy_ctrl_write(0xca, now); tick(100);             /* write gate 4 us after a step */
        floppy_ctrl_write(0xc8, now); tick(100);             /* gate off ... */
        floppy_ctrl_write(0xe0, now); tick(40);              /* ... and step 20 us later */
        floppy_ctrl_write(0xc0, now); tick(100);
        floppy_data_read(now);                               /* read while settling */
        floppy_data_read(now + 200);                         /* only one warning per step */
        memcpy(w, fd.warn_count, sizeof w);
        CHECK(w[0] >= 1, "warns: DIR changed < 10 us before STEP");
        CHECK(w[1] == 1, "warns: WRITE GATE on < 21 ms after STEP");
        CHECK(w[2] == 1, "warns: STEP < 1 ms after WRITE GATE off");
        CHECK(w[3] == 1, "warns: data read during head settling (once per step)");
        tick(FD_SETTLE_CYCLES + 10);
        floppy_data_read(now);
        CHECK(fd.warn_count[3] == 1, "no settling warning once 21 ms have passed");

        /* --fdc-settle: noise for 21 ms after a step, real data afterwards */
        floppy_ctrl_write(0xc8, now); tick(60);
        floppy_ctrl_write(0xe8, now); tick(40);
        floppy_ctrl_write(0xc8, now); tick(1000);
        for (k = 0; k < 64; k++) {
            uint8_t real, noisy;
            fd.settle_noise = 0; real = floppy_data_read(now);
            fd.settle_noise = 1; noisy = floppy_data_read(now);
            if (real != noisy) differ++;
            tick(160);
        }
        CHECK(differ > 48, "--fdc-settle returns noise while the head settles (%d/64 differ)", differ);
        tick(FD_SETTLE_CYCLES);
        {
            uint8_t real, noisy;
            fd.settle_noise = 0; real = floppy_data_read(now);
            fd.settle_noise = 1; noisy = floppy_data_read(now);
            CHECK(real == noisy, "--fdc-settle returns real data after 21 ms");
        }
        fd.settle_noise = 0;
        fd.log = 0;
        floppy_ctrl_write(0xc0, now);
    }

    seek(0);
    CHECK(!(floppy_status_read(now) & 0x10), "recalibrated to track 0");
    tick(FD_SETTLE_CYCLES);
    seek(2);
    CHECK(fd.head == 2 && (floppy_status_read(now) & 0x10), "stepped to track 2");

    /* ---------- sync detection (status b6) ---------- */
    {
        long c = wait_sync(998400);
        int n = 0, k;
        CHECK(c >= 0, "sync found (b6) within a revolution after arming (%ld cycles)", c);
        /* after sync the ROM expects FE (or FB) within 5 bytes */
        for (k = 0; k < 5; k++) { int b = rdbyte(); if (b == 0xfe || b == 0xfb) { n = 1; break; } }
        CHECK(n, "address mark follows the sync within 5 bytes, as the ROM requires");
        floppy_ctrl_write(fd.ctrl | 0x01, now);
        tick(998400);
        CHECK(!(floppy_status_read(now) & 0x40), "b0 = 1 holds the sync search off");
        floppy_ctrl_write(fd.ctrl & 0xfe, now);
    }

    /* ---------- read through the registers ---------- */
    ok = read_sector_regs(5, a) == 0 && floppy_read_sector(2, 5, b) == 0 && !memcmp(a, b, 512);
    CHECK(ok, "register-level read of T2 S5 matches the image");
    memcpy(t2s5, a, 512);

    /* ---------- write through the registers ---------- */
    seek(3);
    for (i = 0; i < 512; i++) pat[i] = (uint8_t)(i * 7 + 3);
    {
        uint8_t before[10][512];
        int s, others = 1;
        for (s = 0; s < 10; s++) floppy_read_sector(3, s, before[s]);
        write_sector_regs(4, pat);
        CHECK(floppy_read_sector(3, 4, b) == 0 && !memcmp(b, pat, 512), "register-level write of T3 S4");
        for (s = 0; s < 10; s++) {
            if (s == 4) continue;
            if (floppy_read_sector(3, s, b) || memcmp(b, before[s], 512)) others = 0;
        }
        CHECK(others, "neighbouring sectors untouched");
        ok = read_sector_regs(4, a) == 0 && !memcmp(a, pat, 512);
        CHECK(ok, "written sector reads back through the registers");
    }

    /* ---------- persistence ---------- */
    floppy_ctrl_write(0x80, now);                       /* motor off -> flush */
    floppy_eject();
    floppy_insert(disk, 0);
    CHECK(floppy_read_sector(3, 4, b) == 0 && !memcmp(b, pat, 512), "write survived save + reload");
    CHECK(floppy_read_sector(2, 5, b) == 0 && !memcmp(b, t2s5, 512), "other data intact after reload");

    /* ---------- format a blank disk ---------- */
    floppy_eject();
    remove("tests/build/blank.edsk");
    floppy_create_blank("tests/build/blank.edsk");
    floppy_insert("tests/build/blank.edsk", 0);
    floppy_ctrl_write(0xc0, now); tick(FD_SPINUP_CYCLES);
    seek(0);
    CHECK(floppy_read_sector(1, 0, b) != 0, "blank disk has no sectors");
    seek(1);
    CHECK(wait_sync(998400) == -1, "no sync on an unformatted track");
    seek(1);
    format_track_regs(1);
    {
        int s, good = 1;
        for (s = 0; s < 10; s++) {
            if (floppy_read_sector(1, s, b)) { good = 0; break; }
            for (i = 0; i < 512; i++) if (b[i] != (uint8_t)(16 + s + i)) good = 0;
        }
        CHECK(good, "formatted track 1 with 10 sectors through the registers");
        {
            int marks = 0, p;
            for (p = 0; p < FD_TRACK_LEN; p++) marks += fd.trk[1].mark[p];
            CHECK(marks == 3 + 10 * 6, "reads after A1/C2 wrote %d sync marks (expect 63)", marks);
        }
        tick(FD_SETTLE_CYCLES);
        CHECK(wait_sync(998400) >= 0, "sync found on the freshly formatted track");
    }
    floppy_ctrl_write(0x80, now);
    floppy_eject();
    floppy_insert("tests/build/blank.edsk", 0);
    CHECK(floppy_read_sector(1, 9, b) == 0 && b[0] == (uint8_t)(16 + 9), "formatted track survives save + reload");
    floppy_eject();

    /* ---------- the real CPU path: 68000 test ROM reads T2 S5 ---------- */
    {
        uint32_t flag;
        cat_init();
        cat.wdt_limit = 0;      /* fdtest.s never kicks the watchdog (real firmware does) */
        if (cat_load_roms(romdir)) return 1;
        floppy_insert(disk, 1);
        cat_reset();
        for (i = 0; i < 2 * CAT_FPS; i++) cat_run((int)(CAT_CPU_HZ / CAT_FPS));   /* 2 s */
        flag = (uint32_t)cat.svram[0] << 24 | cat.svram[1] << 16 | cat.svram[2] << 8 | cat.svram[3];
        floppy_read_sector(2, 5, b);
        CHECK(flag == 1 && !memcmp(cat.dram + 0x10000, b, 512),
              "68000 polling loop read T2 S5 through GA3 at full speed");
    }

    printf(fails ? "%d floppy test(s) FAILED\n" : "all floppy tests passed\n", fails);
    return fails ? 1 : 0;
}
