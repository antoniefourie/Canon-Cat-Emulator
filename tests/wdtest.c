/* Watchdog / NMI checks against the watchdog test ROM (tests/wdtest.s).
 * Usage: wdtest [romdir]   (default tests/build/wdrom) */
#include <stdio.h>
#include "cat.h"

static int fails;
#define CHECK(c, msg) do { if (c) printf("ok   %s\n", msg); \
                           else { printf("FAIL %s\n", msg); fails++; } } while (0)

static unsigned w(unsigned a) { return (unsigned)cat.dram[a] << 8 | cat.dram[a + 1]; }
static unsigned l(unsigned a) { return w(a) << 16 | w(a + 2); }
static void set_mode(unsigned v) { cat.dram[0x100] = (uint8_t)(v >> 8); cat.dram[0x101] = (uint8_t)v; }
#define MODE  w(0x100)
#define NMIS  w(0x102)
#define WDVAL w(0x104)
#define KICKS l(0x108)

static void ticks(int n) { while (n-- > 0) cat_run(CAT_KTOBF_CYCLES); }

/* hang, then return how many ticks it took for an NMI to arrive (-1: none) */
static int hang_until_nmi(int max)
{
    unsigned before = NMIS;
    int t;
    set_mode(1);
    for (t = 1; t <= max; t++) {
        ticks(1);
        if (NMIS != before) return t;
    }
    return -1;
}

int main(int argc, char **argv)
{
    const char *romdir = argc > 1 ? argv[1] : "tests/build/wdrom";
    int t;
    unsigned k;

    cat_init();
    if (cat_load_roms(romdir) != 0) return 1;
    cat_reset();

    CHECK(cat.wdt_limit == CAT_WDT_TICKS, "default limit is CAT_WDT_TICKS (128)");

    /* 1. a program that keeps kicking never sees the NMI */
    ticks(763);                                         /* 5 s */
    CHECK(KICKS > 1000, "test ROM is running and kicking");
    CHECK(NMIS == 0 && cat.wdt_fired == 0, "no NMI in 5 s while the watchdog is kicked");
    CHECK(cat.wdt_counter <= 1, "kicks keep the counter at 0");

    /* 2. hang with interrupts masked: the NMI still gets in */
    t = hang_until_nmi(400);
    printf("     NMI after %d ticks\n", t);
    CHECK(t >= CAT_WDT_TICKS - 1 && t <= CAT_WDT_TICKS + 1,
          "hung with SR=2700: NMI after ~128 ticks (840 ms)");
    CHECK(cat.wdt_fired == 1, "one NMI counted");
    CHECK((WDVAL >> 8) == 0x01, "850000 high byte: PFAIL = 1 (power good)");
    CHECK((WDVAL & 0xff) == CAT_WDT_TICKS, "850001 in the handler reads the counter at the limit");
    CHECK(MODE == 0, "handler ran and resumed the main loop");

    /* 3. the handler's kick releases /NMI and normal running continues */
    k = KICKS;
    ticks(458);                                         /* 3 s */
    CHECK(!cat.wdt_nmi, "/NMI released after the kick");
    CHECK(KICKS > k && NMIS == 1, "kicking again, no further NMI");

    /* 4. every hang gets its own NMI (level 7 is edge-triggered) */
    t = hang_until_nmi(400);
    CHECK(t >= CAT_WDT_TICKS - 1 && t <= CAT_WDT_TICKS + 1 && NMIS == 2,
          "a second hang fires a second NMI");

    /* 5. --wdt-ticks sets the limit */
    cat.wdt_limit = 20;
    ticks(10);
    t = hang_until_nmi(400);
    CHECK(t >= 19 && t <= 21, "--wdt-ticks 20: NMI after ~20 ticks");

    /* 6. --wdt-ticks 0 turns it off */
    cat.wdt_limit = 0;
    ticks(10);
    t = hang_until_nmi(763);
    CHECK(t == -1 && !cat.wdt_nmi, "--wdt-ticks 0: no NMI in 5 s of hanging");

    /* 7. reset releases /NMI and clears the counter */
    cat.wdt_limit = CAT_WDT_TICKS;
    cat.wdt_counter = 200;                              /* hung long enough */
    ticks(1);
    CHECK(cat.wdt_nmi, "/NMI held low while hung");
    cat_reset();
    CHECK(!cat.wdt_nmi && cat.wdt_counter == 0, "reset releases /NMI and clears the counter");

    printf(fails ? "watchdog tests: %d FAILED\n" : "watchdog tests OK\n", fails);
    return fails != 0;
}
