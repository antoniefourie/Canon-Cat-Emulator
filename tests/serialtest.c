/*
 * Serial port tests: the MC68681 DUART's receive/transmit timing and
 * buffering, CTS flow control, and the host-side line pacing (serial.c).
 */
#include <stdio.h>
#include <string.h>
#include "duart.h"
#include "serial.h"

#define CPU_HZ   4992000.0
#define DUART_HZ (19968000.0 * 2 / 11)

static int fails;
#define CHECK(c, ...) do { if (c) { printf("ok   "); } else { printf("FAIL "); fails++; } \
                           printf(__VA_ARGS__); printf("\n"); } while (0)

static uint8_t sent[64];
static int n_sent;
static void on_tx(int ch, uint8_t b) { if (ch == 0 && n_sent < 64) sent[n_sent++] = b; }

/* Program channel A the way the Cat's ROM does: 8N1, 9600 baud, CTS on. */
static void setup_like_the_cat(duart_t *d)
{
    duart_write(d, 2, 0x10);        /* CRA: reset MR pointer */
    duart_write(d, 0, 0x13);        /* MR1A: 8 bits, no parity */
    duart_write(d, 0, 0x17);        /* MR2A: CTS enables Tx, 1 stop bit */
    duart_write(d, 4, 0xE6);        /* ACR: baud set 2 (bit 7) */
    duart_write(d, 1, 0xBB);        /* CSRA: 9600 rx and tx */
    duart_write(d, 2, 0x05);        /* CRA: enable rx and tx */
}

int main(void)
{
    duart_t d;
    double cc;
    int i, k;

    duart_init(&d, DUART_HZ, CPU_HZ, on_tx);
    setup_like_the_cat(&d);
    duart_set_ip(&d, 0, 0);         /* CTS asserted (IP0 low) */

    /* ---------- baud rate and character time ---------- */
    CHECK(duart_baud(&d, 0, 1) > 9440 && duart_baud(&d, 0, 1) < 9470,
          "\"9600\" is %.0f baud with the Cat's 3.6305 MHz DUART clock", duart_baud(&d, 0, 1));
    cc = duart_char_cycles(&d, 0, 1);
    CHECK(cc > 5270 && cc < 5290, "8N1 character = 10 bits = %.0f CPU cycles (1.06 ms)", cc);
    duart_write(&d, 2, 0x10); duart_write(&d, 0, 0x1B); duart_write(&d, 0, 0x1F);   /* 8 bits + parity, 2 stop */
    CHECK(duart_char_cycles(&d, 0, 0) > 6300, "8E2 transmit character = 12 bits");
    duart_write(&d, 2, 0x10); duart_write(&d, 0, 0x13); duart_write(&d, 0, 0x17);

    /* ---------- receive FIFO, shift register, overrun ---------- */
    for (i = 0; i < 4; i++) duart_receive(&d, 0, (uint8_t)('a' + i));
    CHECK((duart_read(&d, 1) & 0x13) == 0x03, "4 bytes: RxRDY and FFULL set, no overrun");
    duart_receive(&d, 0, 'e');
    CHECK(duart_read(&d, 1) & 0x10, "5th byte with the FIFO full sets overrun (SR bit 4)");
    {
        char got[6] = {0};
        for (i = 0; i < 4; i++) got[i] = (char)duart_read(&d, 3);
        CHECK(!strcmp(got, "abce"), "FIFO then shift register read out in order; 'd' lost (%s)", got);
    }
    CHECK(!(duart_read(&d, 1) & 0x01), "FIFO empty afterwards");
    duart_write(&d, 2, 0x40);
    CHECK(!(duart_read(&d, 1) & 0x10), "\"reset error status\" clears overrun");

    /* ---------- transmit timing ---------- */
    n_sent = 0;
    CHECK((duart_read(&d, 1) & 0x0c) == 0x0c, "idle transmitter: TxRDY and TxEMT");
    duart_write(&d, 3, 'X');
    CHECK(n_sent == 1 && sent[0] == 'X', "first byte goes onto the line at once");
    CHECK((duart_read(&d, 1) & 0x0c) == 0x04, "while it shifts: TxRDY (THR free) but not TxEMT");
    duart_write(&d, 3, 'Y');
    CHECK(!(duart_read(&d, 1) & 0x04) && n_sent == 1, "second byte waits in THR: TxRDY clear");
    duart_advance(&d, (int)(cc + 10));
    CHECK(n_sent == 2 && sent[1] == 'Y' && (duart_read(&d, 1) & 0x04),
          "after one character time the second byte starts, TxRDY again");
    duart_advance(&d, (int)(cc + 10));
    CHECK((duart_read(&d, 1) & 0x0c) == 0x0c, "after another: transmitter empty");

    /* ---------- CTS flow control (MR2 bit 4) ---------- */
    n_sent = 0;
    duart_set_ip(&d, 0, 1);         /* CTS dropped */
    duart_write(&d, 3, 'Z');
    duart_advance(&d, (int)(cc * 5));
    CHECK(n_sent == 0 && !(duart_read(&d, 1) & 0x08), "CTS off: the byte waits in the transmitter");
    duart_set_ip(&d, 0, 0);
    duart_advance(&d, 100);
    CHECK(n_sent == 1 && sent[0] == 'Z', "CTS back on: the byte goes out");

    /* ---------- host side: paced delivery onto the line ---------- */
    {
        uint64_t now = 0;
        int first = -1, last = -1;
        duart_t r;
        duart_init(&r, DUART_HZ, CPU_HZ, on_tx);
        setup_like_the_cat(&r);
        serial_queue((const uint8_t *)"hello", 5);
        for (k = 0; k < 40000; k += 100) {
            now = (uint64_t)k;
            serial_tick(&r, now);
            while (duart_read(&r, 1) & 0x01) {
                duart_read(&r, 3);
                if (first < 0) first = k;
                last = k;
            }
        }
        CHECK(first >= (int)cc - 100 && first <= (int)cc + 200,
              "first host byte arrives one character time after it starts (%d cycles)", first);
        CHECK(last - first >= 4 * (int)cc - 200 && last - first <= 4 * (int)cc + 500,
              "5 bytes arrive at the line rate: %.1f ms apart in total", (last - first) / 4992.0);
        CHECK(serial_pending() == 0, "queue drained");

        serial_set_delay_ms(10);
        serial_queue((const uint8_t *)"ab", 2);
        first = last = -1;
        for (k = 40000; k < 200000; k += 100) {
            serial_tick(&r, (uint64_t)k);
            while (duart_read(&r, 1) & 0x01) { duart_read(&r, 3); if (first < 0) first = k; last = k; }
        }
        CHECK(last - first >= 49920, "--serial-delay 10 adds 10 ms between bytes (%.1f ms)",
              (last - first) / 4992.0);
        serial_set_delay_ms(0);

        /* XOFF from the Cat pauses the host, XON resumes */
        serial_tx(0x13);
        serial_queue((const uint8_t *)"x", 1);
        for (k = 200000; k < 260000; k += 100) serial_tick(&r, (uint64_t)k);
        CHECK(!(duart_read(&r, 1) & 0x01), "after XOFF from the Cat nothing is sent");
        serial_tx(0x11);
        for (k = 260000; k < 280000; k += 100) serial_tick(&r, (uint64_t)k);
        CHECK(duart_read(&r, 1) & 0x01, "after XON sending resumes");
    }

    printf(fails ? "%d serial test(s) FAILED\n" : "all serial tests passed\n", fails);
    return fails != 0;
}
