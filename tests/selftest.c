/* Headless checks against the synthetic test ROM (tests/testrom.s). */
#include <stdio.h>
#include <string.h>
#include "cat.h"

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

    /* interrupt rate: KTOBF toggles every 6.5536 ms -> ~152.6 IRQs per second */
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

    if (!fails) puts("ok   keyboard matrix\nall tests passed");
    return fails ? 1 : 0;
}
