/*
 * Canon Cat (Model V777) machine emulation.
 * Hardware details follow MAME's src/mame/canon/cat.cpp
 * (Miodrag Milanovic & Jonathan Gevaryahu), which is the best
 * public reference for this machine.
 */
#ifndef CAT_H
#define CAT_H

#include <stdint.h>
#include "duart.h"

#define CAT_XTAL        19968000.0
#define CAT_CPU_HZ      (CAT_XTAL / 4)          /* 4.992 MHz 68000 */
#define CAT_DUART_HZ    (CAT_XTAL * 2 / 11)     /* ~3.63 MHz */
#define CAT_KTOBF_CYCLES 32768                  /* 6.564 ms in CPU cycles */
#define CAT_WDT_TICKS   128     /* watchdog NMI after this many KTOBF ticks with no
                                   kick (840 ms): the top bit of GA2's 8-bit counter.
                                   An inference, not documented; see memory.md */

#define CAT_SCREEN_W    672
#define CAT_SCREEN_H    344
#define CAT_CRT_W_MM    170     /* picture on the CRT [Workshop Manual 4-14, 4-16]: */
#define CAT_CRT_H_MM    115     /*   1.48:1, with dots taller than wide */
#define CAT_FPS         60      /* the CRT: 400 lines x 104 chars x 8 dots at 19.968 MHz
                                   = 83200 CPU cycles a frame (docs/video-spec.md) */

#define CAT_ROM_SIZE    0x40000   /* 256 KB system ROM (4x 27C512) */
#define CAT_SVRAM_SIZE  0x4000    /* 16 KB battery-backed SRAM */
#define CAT_SVROM_SIZE  0x80000   /* spelling ROM window */
#define CAT_DRAM_SIZE   0x80000   /* 512 KB: 4 rows of 128 KB (256 KB stock, 512 KB max) */
#define CAT_DRAM_ROW    0x20000

typedef struct {
    uint8_t rom[CAT_ROM_SIZE];
    uint8_t svram[CAT_SVRAM_SIZE];
    uint8_t svrom[CAT_SVROM_SIZE];
    uint8_t dram[CAT_DRAM_SIZE];

    duart_t duart;
    uint32_t ram_size;          /* fitted DRAM: 256, 384 or 512 KB (--ram) */

    /* gate array state */
    uint16_t counter_6ms;
    uint8_t  wdt_counter;       /* KTOBF ticks since the last kick (850001) */
    uint16_t wdt_limit;         /* NMI when the counter reaches this; 0 = never */
    uint8_t  wdt_nmi;           /* the watchdog is holding /NMI low */
    uint32_t wdt_fired;         /* NMIs since power-on */
    uint8_t  ktobf_ff;
    uint8_t  video_enable;
    uint8_t  video_invert;
    uint16_t pr_cont;
    uint8_t  keyboard_line;
    uint16_t dipsw;             /* country code + diag switch */

    uint8_t  kbd[8];            /* keyboard matrix rows, active low */

    uint64_t cycles;            /* total CPU cycles executed */
    uint64_t next_ktobf;
    int      cycle_debt;        /* cycles overshot by the last slice */

    int      trace;             /* instructions left to trace */
    int      log_io;            /* log unhandled I/O accesses */
    int      log_wdt;           /* report every watchdog NMI on stderr */
} cat_t;

extern cat_t cat;

int  cat_select_romset(const char *id);   /* "240", "240r" or "174"; call before cat_load_roms */
int  cat_load_roms(const char *dir);   /* returns 0 on success */
void cat_init(void);
void cat_reset(void);

/* Run the CPU and devices for (about) n CPU cycles. */
void cat_run(int cycles);

/* Simulate a crash (IRQs masked, CPU stopped) for testing the watchdog. */
void cat_hang(void);

/* Render the 1bpp framebuffer into 32-bit ARGB pixels (672x344). */
void cat_render(uint32_t *pixels);

/* Beeper level (0/1) */
int  cat_speaker(void);

/* Keyboard matrix: row 0-7, bit 0-7 */
void cat_key(int row, int bit, int pressed);

/* Exact CPU cycle count (valid inside memory callbacks too). */
uint64_t cat_now(void);

int  cat_load_svram(const char *path);
int  cat_save_svram(const char *path);

#endif
