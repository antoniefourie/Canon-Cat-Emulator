/*
 * Centronics printer port tests (no ROM needed): the BUSY / /ACK handshake
 * as the DUART sees it, through the real GA3 register write at 800004.
 *
 *   prtest OUTFILE
 */
#include <stdio.h>
#include <string.h>
#include "cat.h"
#include "printer.h"
#include "m68k.h"

static int fails;

#define CHECK(cond, ...) do { \
    if (cond) { printf("ok   "); printf(__VA_ARGS__); printf("\n"); } \
    else { printf("FAIL "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static int ip(int pin) { return (cat.duart.ip >> pin) & 1; }

/* Write pr.data the way the ROM does (moveb dN,0x800004). */
static void pr_data(uint8_t b) { m68k_write_memory_8(0x800004, b); }

/* Advance the printer to time t, as cat_run() does at its events. */
static void run_to(uint64_t t)
{
    cat.cycles = t;
    printer_update(t);
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : "tests/build/prtest.prn";
    uint64_t t;
    int ff, i;
    FILE *f;
    char buf[64];
    size_t n;

    cat_init();
    cat_reset();

    /* no printer on the cable: BUSY floats to "ready", strobes go nowhere */
    CHECK(ip(4) == 1, "no printer: IP4 (NOT BUSY) = 1");
    pr_data('x');
    CHECK(ip(4) == 1 && prn.bytes == 0, "no printer: strobe ignored");

    if (printer_open(out, 0) != 0) return 1;
    duart_write(&cat.duart, 4, 0x02);          /* ACR: IP1 change interrupts on */
    duart_write(&cat.duart, 5, 0x80);          /* IMR: input port change */
    duart_read(&cat.duart, 4);                 /* clear stale IPCR deltas */
    ff = ip(1);

    /* one byte: BUSY high on the strobe, /ACK after the byte time, BUSY low */
    t = cat.cycles = 1000;
    pr_data('A');
    CHECK(ip(4) == 0, "strobe: BUSY goes high (IP4 = 0)");
    CHECK(printer_next_event() == t + PRN_DEFAULT_CYCLES, "strobe: /ACK due after the byte time");
    run_to(t + PRN_DEFAULT_CYCLES);
    CHECK(prn.ack == 0 && ip(4) == 0 && ip(1) == ff, "/ACK low: still busy, flip-flop unchanged");
    run_to(t + PRN_DEFAULT_CYCLES + PRN_ACK_CYCLES);
    CHECK(ip(4) == 1, "/ACK rising edge: BUSY low (IP4 = 1)");
    CHECK(ip(1) != ff, "/ACK rising edge: IP1 flip-flop toggles");
    CHECK(duart_irq(&cat.duart), "/ACK rising edge: DUART input-change interrupt");
    CHECK((duart_read(&cat.duart, 4) & 0x20) != 0, "IPCR shows the IP1 change");
    CHECK(printer_next_event() == PRN_NO_EVENT, "no events left");

    /* a strobe while busy is lost, as on a real printer */
    t = cat.cycles = 10000;
    pr_data('B');
    pr_data('!');
    CHECK(prn.lost == 1 && prn.bytes == 2, "strobe while busy: byte lost");
    run_to(t + PRN_DEFAULT_CYCLES + PRN_ACK_CYCLES);

    /* offline holds BUSY; going online releases it */
    printer_set_online(0);
    CHECK(ip(4) == 0, "offline: BUSY high");
    printer_set_online(1);
    CHECK(ip(4) == 1, "online: BUSY low");

    /* a few more bytes, then the file has exactly what was accepted */
    t = cat.cycles = 20000;
    for (i = 0; i < 3; i++) {
        pr_data((uint8_t)("C\r\n")[i]);
        t += PRN_DEFAULT_CYCLES + PRN_ACK_CYCLES;
        run_to(t);
    }
    printer_close();
    CHECK(ip(4) == 1, "printer detached: IP4 floats to 1");

    f = fopen(out, "rb");
    n = f ? fread(buf, 1, sizeof buf, f) : 0;
    if (f) fclose(f);
    CHECK(n == 5 && !memcmp(buf, "ABC\r\n", 5), "output file holds \"ABC\\r\\n\"");

    /* --printer-cps sets the byte time */
    printer_open(out, 100);
    CHECK(prn.byte_cycles == (uint32_t)(CAT_CPU_HZ / 100), "--printer-cps 100: 10 ms per byte");
    printer_close();

    if (fails) { printf("PRINTER TEST FAILED (%d)\n", fails); return 1; }
    printf("PRINTER TEST OK\n");
    return 0;
}
