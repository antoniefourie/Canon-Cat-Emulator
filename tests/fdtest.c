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
        floppy_ctrl_write(0xc8, now); tick(40);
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

static void write_sector_regs(int r, const uint8_t *data)
{
    uint8_t pre[4] = { 0xa1, 0xa1, 0xa1, 0xfb };
    uint16_t crc;
    int i;
    find_id(r);
    for (i = 0; i < 22; i++) rdbyte();                  /* gap 2 */
    floppy_ctrl_write(0xca, now);                        /* + WRITE GATE */
    for (i = 0; i < 12; i++) wrbyte(0x00);
    for (i = 0; i < 4; i++) wrbyte(pre[i]);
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
    wrbyte(0xc2); wrbyte(0xc2); wrbyte(0xc2); wrbyte(0xfc);
    for (k = 0; k < 50; k++) wrbyte(0x4e);
    for (s = 0; s < 10; s++) {
        uint8_t id[8] = { 0xa1, 0xa1, 0xa1, 0xfe, (uint8_t)track, 0, (uint8_t)s, 2 };
        uint8_t pre[4] = { 0xa1, 0xa1, 0xa1, 0xfb };
        uint8_t data[512];
        uint16_t crc = fd_crc16(id, 8, 0xffff);
        for (k = 0; k < 12; k++) wrbyte(0x00);
        for (k = 0; k < 8; k++) wrbyte(id[k]);
        wrbyte((uint8_t)(crc >> 8)); wrbyte((uint8_t)crc);
        for (k = 0; k < 22; k++) wrbyte(0x4e);
        for (k = 0; k < 12; k++) wrbyte(0x00);
        for (k = 0; k < 4; k++) wrbyte(pre[k]);
        for (k = 0; k < 512; k++) data[k] = (uint8_t)(track * 16 + s + k);
        crc = fd_crc16(pre, 4, 0xffff);
        crc = fd_crc16(data, 512, crc);
        for (k = 0; k < 512; k++) wrbyte(data[k]);
        wrbyte((uint8_t)(crc >> 8)); wrbyte((uint8_t)crc);
        for (k = 0; k < 36; k++) wrbyte(0x4e);
    }
    for (i = 0; i < 100; i++) wrbyte(0x4e);            /* gap 4b, stop before index */
    floppy_ctrl_write(0xc8, now);
}

int main(int argc, char **argv)
{
    static uint8_t a[512], b[512], pat[512], t2s5[512];
    const char *disk = argc > 1 ? argv[1] : "tests/build/catterm.edsk";
    const char *romdir = argc > 2 ? argv[2] : "tests/build/fdrom";
    int i, ok;

    /* ---------- image + drive mechanics ---------- */
    if (floppy_insert(disk, 0)) return 1;

    floppy_ctrl_write(0xc0, now);                       /* drive 0, motor on */
    CHECK(!(floppy_status_read(now) & 0x04), "not READY before spin-up");
    tick(FD_SPINUP_CYCLES + 10);
    CHECK(floppy_status_read(now) & 0x04, "READY after 250 ms");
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
    seek(0);
    CHECK(!(floppy_status_read(now) & 0x10), "recalibrated to track 0");
    seek(2);
    CHECK(fd.head == 2 && (floppy_status_read(now) & 0x10), "stepped to track 2");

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
    format_track_regs(1);
    {
        int s, good = 1;
        for (s = 0; s < 10; s++) {
            if (floppy_read_sector(1, s, b)) { good = 0; break; }
            for (i = 0; i < 512; i++) if (b[i] != (uint8_t)(16 + s + i)) good = 0;
        }
        CHECK(good, "formatted track 1 with 10 sectors through the registers");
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
        if (cat_load_roms(romdir)) return 1;
        floppy_insert(disk, 1);
        cat_reset();
        for (i = 0; i < 100; i++) cat_run((int)(CAT_CPU_HZ / CAT_FPS));   /* 2 s */
        flag = (uint32_t)cat.svram[0] << 24 | cat.svram[1] << 16 | cat.svram[2] << 8 | cat.svram[3];
        floppy_read_sector(2, 5, b);
        CHECK(flag == 1 && !memcmp(cat.dram + 0x10000, b, 512),
              "68000 polling loop read T2 S5 through GA3 at full speed");
    }

    printf(fails ? "%d floppy test(s) FAILED\n" : "all floppy tests passed\n", fails);
    return fails ? 1 : 0;
}
