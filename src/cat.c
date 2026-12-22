/*
 * Canon Cat (Model V777) machine emulation: memory map, gate arrays, I/O.
 *
 * Memory map (24-bit, decoded mostly on A23-A21; see MAME cat.cpp for the
 * full bit-level table):
 *
 *   000000-03FFFF  system ROM (mirrored, A19/A20 ignored)
 *   040000-043FFF  SVRAM, 16 KB battery-backed (mirrored)
 *   200000-27FFFF  SVROM spelling dictionary: svrom0 = odd bytes of
 *                  200000-23FFFF; the empty svrom1 (even) and svrom2
 *                  (odd bytes of 240000-27FFFF) sockets read 00
 *   400000-47FFFF  DRAM, rows of 128 KB (--ram 256|384|512); the 672x344
 *                  framebuffer starts at 400000. Rows that aren't fitted read
 *                  open bus and ignore writes
 *   600000-67FFFF  gate array 1 video timing regs (write-only, address-encoded;
 *                  see video.h and docs/video-spec.md)
 *   800000-80001F  gate array 3: floppy, keyboard, printer, battery
 *                  (800004 pr.data: Centronics data + /STROBE, see printer.h)
 *   810000-81001F  MC68681 DUART (odd bytes)
 *   820000-82003F  AMI S35213 modem (bit 7 only)
 *   830000         6.5 ms counter (read)
 *   840000         GA2 output port: video enable/invert, watchdog kick, phone relays
 *   850000         power-fail status (high byte) / watchdog counter (low byte)
 *   860000         test control bits
 *
 * Interrupts: the DUART is IRQ level 1; the GA2 watchdog drives /NMI
 * (level 7). Both are autovectored.
 *
 * Watchdog: GA2 counts KTOBF ticks (6.564 ms). Writing 840000 with bit 3
 * set clears the count. If the firmware stops doing that for CAT_WDT_TICKS
 * ticks, /NMI goes low and the ROM's NMI handler (v2.40: 0x839A) saves the
 * registers, kicks the watchdog and restarts the editor. /NMI stays low until
 * the next kick, so it fires once per hang (68000 level 7 is edge-triggered).
 */
#include <stdio.h>
#include <string.h>
#include "cat.h"
#include "m68k.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-function"
#include "m68kcpu.h"   /* cat_hang() sets the STOP state */
#pragma GCC diagnostic pop
#include "floppy.h"
#include "serial.h"
#include "printer.h"
#include "video.h"

cat_t cat;

#define OPEN_BUS 0x2e80

/* ---------------------------------------------------------------- ROMs --- */

typedef struct {
    const char *name;
    const char *h0, *l0, *h1, *l1;  /* even/odd bytes of each 128 KB half */
    const char *id;                 /* for --romset */
} romset_t;

/* File names as used by MAME's "cat" set (unzip cat.zip into one folder). */
static const romset_t romsets[] = {
    /* name, then the short id used by --romset */
    { "v2.40 (Boulton/Bumgarner dump)",
      "boulth0.ic4", "boultl0.ic2", "boulth1.ic5", "boultl1.ic3", "240" },
    { "v2.40 (recompiled from recovered source)",
      "r240h0.ic4", "r240l0.ic2", "r240h1.ic5", "r240l1.ic3", "240r" },
    { "v1.74",
      "r74__0h__75a6.yellow.ic4", "r74__0l__c18c.blue.ic2",
      "r74__1h__3c37.white.ic5", "r74__1l__c8a3.green.ic3", "174" },
};

static const char *SVROM_NAME = "uv1__nh7-0684__hn62301apc11__7h1.ic6";

static long load_file(const char *dir, const char *name, uint8_t *buf, long max)
{
    char path[1024];
    FILE *f;
    long n;
    snprintf(path, sizeof path, "%s/%s", dir, name);
    f = fopen(path, "rb");
    if (!f) return -1;
    n = (long)fread(buf, 1, (size_t)max, f);
    fclose(f);
    return n;
}

/* Interleave one 64 KB EPROM into every other byte of dst. */
static void interleave(uint8_t *dst, const uint8_t *src, long n, int odd)
{
    long i;
    for (i = 0; i < n; i++) dst[i * 2 + odd] = src[i];
}

/* Which MAME set to use: NULL = the first one found. */
static const char *want_set;

int cat_select_romset(const char *id)
{
    size_t s;
    for (s = 0; s < sizeof romsets / sizeof romsets[0]; s++)
        if (!strcmp(id, romsets[s].id)) { want_set = romsets[s].id; return 0; }
    fprintf(stderr, "ROM: unknown --romset '%s' (use 240, 240r or 174)\n", id);
    return -1;
}

int cat_load_roms(const char *dir)
{
    static uint8_t tmp[0x20000];
    size_t s;
    int ok = 0;

    memset(cat.rom, 0xff, sizeof cat.rom);

    /* 1) a single pre-interleaved 256 KB image (unless a set was asked for) */
    if (!want_set && load_file(dir, "cat.bin", cat.rom, CAT_ROM_SIZE) == CAT_ROM_SIZE) {
        printf("ROM: loaded cat.bin\n");
        ok = 1;
    }

    /* 2) one of the MAME ROM sets (four 27C512s) */
    for (s = 0; !ok && s < sizeof romsets / sizeof romsets[0]; s++) {
        const romset_t *r = &romsets[s];
        if (want_set && strcmp(want_set, r->id)) continue;
        if (load_file(dir, r->h0, tmp, 0x10000) != 0x10000) continue;
        interleave(cat.rom + 0x00000, tmp, 0x10000, 0);
        if (load_file(dir, r->l0, tmp, 0x10000) != 0x10000) continue;
        interleave(cat.rom + 0x00000, tmp, 0x10000, 1);
        if (load_file(dir, r->h1, tmp, 0x10000) != 0x10000) continue;
        interleave(cat.rom + 0x20000, tmp, 0x10000, 0);
        if (load_file(dir, r->l1, tmp, 0x10000) != 0x10000) continue;
        interleave(cat.rom + 0x20000, tmp, 0x10000, 1);
        printf("ROM: loaded %s\n", r->name);
        ok = 1;
    }
    if (!ok) {
        if (want_set) fprintf(stderr, "ROM: ROM set %s not found in '%s'\n", want_set, dir);
        else fprintf(stderr, "ROM: no Canon Cat system ROMs found in '%s'\n", dir);
        return -1;
    }

    /* Spelling ROM (optional): svrom0 sits on the odd bytes of 200000-23FFFF.
       The empty svrom1 (even bytes there) and svrom2 (odd bytes of
       240000-27FFFF) sockets read 00: self-diagnosis expects a checksum of
       00000000 for them (its "True" column), as MAME's ERASE00 region gives.
       The even bytes of 240000-27FFFF have no socket at all and read 0x2E. */
    {
        long i;
        memset(cat.svrom, 0, sizeof cat.svrom);
        for (i = 0x40000; i < CAT_SVROM_SIZE; i += 2) cat.svrom[i] = 0x2e;
        if (load_file(dir, SVROM_NAME, tmp, 0x20000) == 0x20000) {
            interleave(cat.svrom, tmp, 0x20000, 1);
            printf("ROM: loaded spelling ROM\n");
        } else {
            printf("ROM: spelling ROM not found (spell check won't work)\n");
        }
    }
    return 0;
}

/* --------------------------------------------------------------- SVRAM --- */

int cat_load_svram(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fread(cat.svram, 1, sizeof cat.svram, f) != sizeof cat.svram) {
        fclose(f);
        return -1;
    }
    fclose(f);
    return 0;
}

int cat_save_svram(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    fwrite(cat.svram, 1, sizeof cat.svram, f);
    fclose(f);
    return 0;
}

/* --------------------------------------------------------------- clock --- */

static int in_execute;

/* Exact CPU cycle count, including the part of the current slice already run. */
uint64_t cat_now(void)
{
    return cat.cycles + (in_execute ? (uint64_t)m68k_cycles_run() : 0);
}

/* ----------------------------------------------------------------- IRQ --- */

static void sync_irq(void)
{
    m68k_set_irq(cat.wdt_nmi ? 7 : duart_irq(&cat.duart) ? 1 : 0);
}

/* /NMI follows the counter: low from the limit until the next kick. The
   counter is 8 bits, so if nothing kicks it wraps and fires again. */
static void wdt_update(void)
{
    int nmi = cat.wdt_limit && cat.wdt_counter >= cat.wdt_limit;
    if (nmi && !cat.wdt_nmi) {
        cat.wdt_fired++;
        if (cat.log_wdt)
            fprintf(stderr, "[watchdog] NMI %u: no kick for %u ticks (%.0f ms), pc %06X\n",
                    cat.wdt_fired, cat.wdt_counter,
                    cat.wdt_counter * CAT_KTOBF_CYCLES * 1000.0 / CAT_CPU_HZ,
                    m68k_get_reg(NULL, M68K_REG_PC));
    }
    cat.wdt_nmi = (uint8_t)nmi;
}

static void duart_tx(int channel, uint8_t byte)
{
    if (channel == 0) {
        /* rear RS-232 port: Forth's "semit" ends up here */
        serial_tx(byte);
    } else if (cat.log_io) {
        fprintf(stderr, "[modem tx] %02X\n", byte);
    }
}

/* ------------------------------------------------------------ printer --- */

/* Copy the printer's BUSY and /ACK flip-flop onto DUART IP4 and IP1. */
static void printer_sync(void)
{
    duart_set_ip(&cat.duart, 4, printer_ip4());
    duart_set_ip(&cat.duart, 1, printer_ip1());
    sync_irq();
}

/* ------------------------------------------------------- Gate array 3 --- */

static uint16_t keyboard_read(void)
{
    uint8_t hi = cat.pr_cont >> 8;
    int i;
    if (hi == 0x09) return cat.dipsw;                 /* country code */
    if (hi == 0x08 || hi == 0x0a) {
        for (i = 0; i < 8; i++)
            if (cat.keyboard_line == (1u << i))
                return (uint16_t)(cat.kbd[i] << 8);
        return 0xff00;
    }
    return 0;
}

static uint16_t ga3_read(uint32_t a)
{
    switch (a & 0x1e) {
    case 0x00: return (uint16_t)((floppy_ctrl_read() << 8) | 0x80);          /* fd.cont */
    case 0x06: return (uint16_t)((floppy_data_read(cat_now()) << 8) | 0x80);  /* fd.drd */
    case 0x08: return (uint16_t)((floppy_status_read(cat_now()) << 8) | 0x80);/* fd.status */
    case 0x0a: return keyboard_read();
    case 0x0e: return 0x0080;     /* battery OK (bit 15 = 0). Bits 8/9 may be
                                     paper out and SLCT/ERR [MAME, unverified];
                                     the ROM's print code doesn't read them */
    default:   return 0x0080;     /* write-only regs / open bus */
    }
}

static void ga3_write(uint32_t a, uint16_t v)
{
    switch (a & 0x1e) {
    case 0x00: floppy_ctrl_write((uint8_t)(v >> 8), cat_now()); break;
    case 0x02: cat.keyboard_line = (uint8_t)(v >> 8); break;
    case 0x04:      /* pr.data: latch the byte and pulse /STROBE */
        printer_strobe((uint8_t)(v >> 8), cat_now());   /* syncs IP1/IP4 */
        break;
    case 0x06: floppy_data_write((uint8_t)(v >> 8), cat_now()); break;   /* fd.dwr */
    case 0x0e: cat.pr_cont = v; break;   /* also LOCK key LED: 0x0A00 on, 0x0800 off */
    default:
        if (cat.log_io) fprintf(stderr, "[ga3] write %06X = %04X\n", a, v);
        break;
    }
}

/* ------------------------------------------------------------ Bus I/O --- */

static int is_duart(uint32_t a) { return (a & 0xe70000) == 0x810000; }

static uint16_t io_read16(uint32_t a)
{
    switch ((a >> 16) & 7) {
    case 0: return ga3_read(a);
    case 1: {
        uint16_t v = (uint16_t)(0xff00 | duart_read(&cat.duart, (a >> 1) & 15));
        sync_irq();
        return v;
    }
    case 2: return 0x0000;                        /* modem: TODO */
    case 3: return cat.counter_6ms;
    case 5: return (uint16_t)(0x0100 | cat.wdt_counter); /* PFAIL=1 (power ok) */
    case 6: return 0x0000;
    default: return OPEN_BUS;
    }
}

static void io_write16(uint32_t a, uint16_t v)
{
    switch ((a >> 16) & 7) {
    case 0: ga3_write(a, v); break;
    case 1:
        duart_write(&cat.duart, (a >> 1) & 15, (uint8_t)v);
        sync_irq();
        break;
    case 2: break;                                 /* modem: TODO */
    case 4:                                        /* GA2 output port */
        if (v & 0x08) {                            /* kick: releases /NMI */
            cat.wdt_counter = 0;
            wdt_update();
            sync_irq();
        }
        cat.video_enable = (v >> 2) & 1;
        cat.video_invert = (uint8_t)(1 - ((v >> 4) & 1));
        video_opr_changed(cat.video_enable, cat.video_invert, cat_now());
        break;
    default:
        if (cat.log_io) fprintf(stderr, "[io] write %06X = %04X\n", a, v);
        break;
    }
}

/* DRAM rows are fitted from 400000 up: anything at or above ram_size is an
   empty row */
static int dram_fitted(uint32_t a) { return (a & 0x7ffff) < cat.ram_size; }

static uint16_t rd16(uint32_t a)
{
    a &= 0xfffffe;
    switch (a >> 21) {
    case 0:
        if (!(a & 0x40000)) return (uint16_t)(cat.rom[a & 0x3ffff] << 8 | cat.rom[(a & 0x3ffff) + 1]);
        if (!(a & 0x30000)) return (uint16_t)(cat.svram[a & 0x3fff] << 8 | cat.svram[(a & 0x3fff) + 1]);
        return OPEN_BUS;
    case 1: return (uint16_t)(cat.svrom[a & 0x7ffff] << 8 | cat.svrom[(a & 0x7ffff) + 1]);
    case 2:
        if (!dram_fitted(a)) return OPEN_BUS;
        return (uint16_t)(cat.dram[a & 0x7ffff] << 8 | cat.dram[(a & 0x7ffff) + 1]);
    case 4: return io_read16(a);
    default: return OPEN_BUS;
    }
}

static void wr16(uint32_t a, uint16_t v)
{
    a &= 0xfffffe;
    switch (a >> 21) {
    case 0:
        if ((a & 0x70000) == 0x40000) {
            cat.svram[a & 0x3fff] = (uint8_t)(v >> 8);
            cat.svram[(a & 0x3fff) + 1] = (uint8_t)v;
        }
        break;
    case 2:
        if (!dram_fitted(a)) break;
        cat.dram[a & 0x7ffff] = (uint8_t)(v >> 8);
        cat.dram[(a & 0x7ffff) + 1] = (uint8_t)v;
        break;
    case 3: /* GA1 video timing: register + data are encoded in the address */
        ga1_write(a, cat_now());
        break;
    case 4: io_write16(a, v); break;
    default: break;
    }
}

static uint8_t rd8(uint32_t a)
{
    uint16_t w;
    a &= 0xffffff;
    if (is_duart(a)) {
        if (!(a & 1)) return 0xff;
        { uint8_t v = duart_read(&cat.duart, (a >> 1) & 15); sync_irq(); return v; }
    }
    w = rd16(a);
    return (a & 1) ? (uint8_t)w : (uint8_t)(w >> 8);
}

static void wr8(uint32_t a, uint8_t v)
{
    a &= 0xffffff;
    switch (a >> 21) {
    case 0:
        if ((a & 0x70000) == 0x40000) cat.svram[a & 0x3fff] = v;
        return;
    case 2:
        if (dram_fitted(a)) cat.dram[a & 0x7ffff] = v;
        return;
    case 3:         /* GA1: the ROM programs it with byte writes; data bus ignored */
        ga1_write(a & ~1u, cat_now());
        return;
    case 4:
        if (is_duart(a)) {
            if (a & 1) { duart_write(&cat.duart, (a >> 1) & 15, v); sync_irq(); }
            return;
        }
        /* the 68000 drives a byte on both halves of the data bus */
        io_write16(a & ~1u, (uint16_t)(v << 8 | v));
        return;
    default:
        return;
    }
}

/* Musashi memory callbacks */
unsigned int m68k_read_memory_8(unsigned int a)  { return rd8(a); }
unsigned int m68k_read_memory_16(unsigned int a) { return rd16(a); }
unsigned int m68k_read_memory_32(unsigned int a) { return (unsigned)rd16(a) << 16 | rd16(a + 2); }
void m68k_write_memory_8(unsigned int a, unsigned int v)  { wr8(a, (uint8_t)v); }
void m68k_write_memory_16(unsigned int a, unsigned int v) { wr16(a, (uint16_t)v); }
void m68k_write_memory_32(unsigned int a, unsigned int v) { wr16(a, (uint16_t)(v >> 16)); wr16(a + 2, (uint16_t)v); }

/* Side-effect-free reads for the disassembler */
static uint16_t peek16(uint32_t a)
{
    a &= 0xfffffe;
    return (a >> 21) == 4 ? 0 : rd16(a);
}
unsigned int m68k_read_disassembler_8(unsigned int a)  { uint16_t w = peek16(a); return (a & 1) ? (w & 0xff) : (w >> 8); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return peek16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return (unsigned)peek16(a) << 16 | peek16(a + 2); }

void cat_instruction_hook(unsigned int pc)
{
    if (cat.trace > 0) {
        char buf[128];
        m68k_disassemble(buf, pc, M68K_CPU_TYPE_68000);
        fprintf(stderr, "%06X  %s\n", pc, buf);
        cat.trace--;
    }
}

/* ------------------------------------------------------------ Machine --- */

void cat_init(void)
{
    memset(cat.dram, 0, sizeof cat.dram);
    memset(cat.svram, 0, sizeof cat.svram);
    memset(cat.kbd, 0xff, sizeof cat.kbd);
    cat.dipsw = 0xff00;          /* normal mode, US keyboard */
    cat.ktobf_ff = 0;
    duart_init(&cat.duart, CAT_DUART_HZ, CAT_CPU_HZ, duart_tx);
    m68k_init();
    m68k_set_cpu_type(M68K_CPU_TYPE_68000);
    floppy_set_clock(cat_now);   /* disk insertion restarts the drive's spin-up */
    prn.notify = printer_sync;   /* BUSY -> DUART IP4, /ACK flip-flop -> IP1 */
    cat.wdt_limit = CAT_WDT_TICKS;
    cat.ram_size = CAT_DRAM_SIZE;
}

void cat_reset(void)
{
    cat.counter_6ms = 0;
    cat.wdt_counter = 0;
    cat.wdt_nmi = 0;
    floppy_ctrl_write(0, cat.cycles);
    cat.video_enable = 1;
    cat.video_invert = 0;
    ga1_reset();                /* the ROM reprograms GA1 straight after reset */
    cat.pr_cont = 0;
    cat.keyboard_line = 0;
    duart_reset(&cat.duart);
    cat.next_ktobf = cat.cycles + CAT_KTOBF_CYCLES;
    printer_sync();             /* the printer keeps its state across a reset */
    m68k_pulse_reset();
    sync_irq();
}

static void ktobf_tick(void)
{
    /* GA2's 16-bit 10 MHz counter rolls over: flip the IP2 flip-flop so the
       DUART raises an input-change interrupt and the firmware scans the keyboard */
    cat.ktobf_ff ^= 1;
    duart_set_ip(&cat.duart, 2, cat.ktobf_ff);
    cat.wdt_counter++;
    wdt_update();
    cat.counter_6ms++;
    sync_irq();
}

void cat_run(int cycles)
{
    /* the CPU finishes its current instruction past the end of a slice;
       charge that overshoot to the next call so emulated time stays exact */
    cycles -= cat.cycle_debt;
    cat.cycle_debt = 0;
    while (cycles > 0) {
        int slice = cycles;
        int used;
        uint64_t to_event = cat.next_ktobf - cat.cycles;
        uint64_t prn_event = printer_next_event();
        if (prn_event != PRN_NO_EVENT) {
            uint64_t d = prn_event > cat.cycles ? prn_event - cat.cycles : 0;
            if (d < to_event) to_event = d;
        }
        if ((uint64_t)slice > to_event) slice = (int)to_event;
        if (slice < 1) slice = 1;

        in_execute = 1;
        used = m68k_execute(slice);
        in_execute = 0;
        if (used <= 0) used = slice;
        cat.cycles += (uint64_t)used;
        cycles -= used;

        duart_advance(&cat.duart, used);
        serial_tick(&cat.duart, cat.cycles);    /* host bytes onto the RS-232 line */
        if (prn_event != PRN_NO_EVENT && cat.cycles >= prn_event)
            printer_update(cat.cycles);

        while (cat.cycles >= cat.next_ktobf) {
            cat.next_ktobf += CAT_KTOBF_CYCLES;
            ktobf_tick();
        }
        sync_irq();
    }
    cat.cycle_debt = -cycles;
}

/* Simulate a crash: mask IRQs 1-6 and halt the CPU as a STOP #$2700 would.
   Only the watchdog's NMI can get it going again. */
void cat_hang(void)
{
    m68k_set_reg(M68K_REG_SR, 0x2700);
    m68ki_cpu.stopped |= STOP_LEVEL_STOP;
}

void cat_render(uint32_t *px)
{
    const uint32_t white = 0xffeeeeee, black = 0xff000000;
    uint32_t on = cat.video_invert ? black : white;
    uint32_t off = cat.video_invert ? white : black;
    int y, x, b;
    const uint8_t *p = cat.dram;

    if (!cat.video_enable) {
        for (x = 0; x < CAT_SCREEN_W * CAT_SCREEN_H; x++) px[x] = black;
        return;
    }
    for (y = 0; y < CAT_SCREEN_H; y++) {
        for (x = 0; x < CAT_SCREEN_W / 16; x++) {
            uint16_t w = (uint16_t)(p[0] << 8 | p[1]);
            p += 2;
            for (b = 15; b >= 0; b--) *px++ = (w >> b) & 1 ? on : off;
        }
    }
}

int cat_speaker(void)
{
    return duart_op_pin(&cat.duart, 3);
}

void cat_key(int row, int bit, int pressed)
{
    if (row < 0 || row > 7) return;
    if (pressed) cat.kbd[row] &= (uint8_t)~(1u << bit);
    else         cat.kbd[row] |= (uint8_t)(1u << bit);
}
