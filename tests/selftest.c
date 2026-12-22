/* Headless checks against the synthetic test ROM (tests/testrom.s). */
#include <stdio.h>
#include <string.h>
#include "cat.h"
#include "m68k.h"

static uint32_t px[CAT_SCREEN_W * CAT_SCREEN_H];

static int box_filled(int row, int bit)
{
    /* centre of the box drawn by the test ROM */
    int y = 40 + row * 24 + 8;
    int x = (10 + bit * 3) * 8 + 8;
    return (px[y * CAT_SCREEN_W + x] & 0xffffff) != 0;
}

int main(void)
{
    int fails = 0, i, edges = 0, last;
    uint32_t irqs;

    cat_init();
    if (cat_load_roms("tests/build") != 0) return 1;
    cat_reset();

    for (i = 0; i < 10; i++) cat_run((int)(CAT_CPU_HZ / CAT_FPS));

    /* keyboard: hold 'E' (row Y3, bit 5) and LEAP left (Y6, bit 1) */
    cat_key(3, 5, 1);
    cat_key(6, 1, 1);
    for (i = 0; i < 5; i++) cat_run((int)(CAT_CPU_HZ / CAT_FPS));
    cat_render(px);
    if (!box_filled(3, 5) || !box_filled(6, 1)) { puts("FAIL keyboard: pressed keys not seen"); fails++; }
    if (box_filled(0, 0))                        { puts("FAIL keyboard: phantom key"); fails++; }
    cat_key(3, 5, 0);
    cat_key(6, 1, 0);
    for (i = 0; i < 5; i++) cat_run((int)(CAT_CPU_HZ / CAT_FPS));
    cat_render(px);
    if (box_filled(3, 5)) { puts("FAIL keyboard: key release not seen"); fails++; }

    /* interrupt rate: KTOBF toggles every 6.564 ms -> ~152.3 IRQs per second */
    {
        uint32_t before = (uint32_t)cat.svram[0] << 24 | cat.svram[1] << 16 | cat.svram[2] << 8 | cat.svram[3];
        for (i = 0; i < CAT_FPS; i++) cat_run((int)(CAT_CPU_HZ / CAT_FPS));
        irqs = ((uint32_t)cat.svram[0] << 24 | cat.svram[1] << 16 | cat.svram[2] << 8 | cat.svram[3]) - before;
        if (irqs < 150 || irqs > 155) { printf("FAIL irq rate: %u/s\n", irqs); fails++; }
        else printf("ok   irq rate %u/s\n", irqs);
    }

    /* beeper: C/T preload 113 at X1/16 -> ~1004 Hz square wave on OP3 */
    last = cat_speaker();
    for (i = 0; i < 44100; i++) {
        int s;
        cat_run((int)(CAT_CPU_HZ / 44100));
        s = cat_speaker();
        if (s && !last) edges++;
        last = s;
    }
    if (edges < 990 || edges > 1020) { printf("FAIL beeper: %d Hz\n", edges); fails++; }
    else printf("ok   beeper %d Hz\n", edges);

    /* spelling-ROM sockets (no svrom file in tests/build): svrom1 and svrom2
       are empty and must read 00, so self-diagnosis sums them to 00000000 */
    {
        unsigned w0 = m68k_read_memory_16(0x200000), w1 = m68k_read_memory_16(0x23fffe);
        unsigned w2 = m68k_read_memory_16(0x240000), w3 = m68k_read_memory_16(0x27fffe);
        unsigned wm = m68k_read_memory_16(0x2c0000);     /* mirror of 240000 */
        if (w0 || w1) { printf("FAIL svrom0/1 lanes read %04X %04X, want 0000\n", w0, w1); fails++; }
        else if ((w2 & 0xff) || (w3 & 0xff)) { printf("FAIL empty svrom2 reads %04X %04X\n", w2, w3); fails++; }
        else if ((w2 >> 8) != 0x2e || wm != w2) { printf("FAIL no-socket lane %04X / mirror %04X\n", w2, wm); fails++; }
        else printf("ok   empty spelling-ROM sockets read 00\n");
    }

    /* --ram: rows of 128 KB from 400000; rows not fitted read open bus */
    {
        static const unsigned kb[] = { 256, 384, 512 };
        int k;
        for (k = 0; k < 3; k++) {
            uint32_t top = 0x400000 + kb[k] * 1024, a;
            int bad = 0;
            cat.ram_size = kb[k] * 1024;
            m68k_write_memory_16(top - 2, 0x1234);         /* last fitted word */
            if (m68k_read_memory_16(top - 2) != 0x1234) bad = 1;
            if (m68k_read_memory_16(top - 2 + 0x180000) != 0x1234) bad = 2;   /* mirror */
            for (a = top; a < 0x480000; a += 0x20000) {
                m68k_write_memory_16(a, 0x5555);
                m68k_write_memory_8(a + 1, 0x66);
                if (m68k_read_memory_16(a) != 0x2e80) bad = 3;
            }
            if (bad) { printf("FAIL --ram %u: check %d\n", kb[k], bad); fails++; }
            else printf("ok   --ram %u: %u rows fitted, the rest read open bus\n", kb[k], kb[k] / 128);
        }
        cat.ram_size = CAT_DRAM_SIZE;
    }

    if (!fails) puts("ok   keyboard matrix\nall tests passed");
    return fails ? 1 : 0;
}
