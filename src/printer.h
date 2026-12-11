/*
 * Canon Cat Centronics (parallel) printer port, plus an emulated printer on
 * the other end of the cable that writes what it receives to a file.
 *
 * The Cat side (Gate Array 3 + DUART, per MAME's cat.cpp and the v2.40 ROM):
 *   800004 pr.data   write: latch the byte and pulse /STROBE
 *   DUART IP4        BUSY, inverted (1 = printer ready)
 *   DUART IP1        a 74LS74 flip-flop that toggles on each rising edge of
 *                    /ACK, so every acknowledged byte is an IP1 change and,
 *                    with ACR bit 1 set, a DUART interrupt
 *
 * How the ROM prints (v2.40, interrupt handler at 0x2224): with printing
 * active it takes the next byte from its print buffer, checks IP4, and
 * writes pr.data only if the printer isn't busy (ROM 0x24FC-0x2506). The
 * handler runs on every DUART interrupt, so the /ACK edge sends the next
 * byte straight away. Without /ACK the 6.5 ms keyboard tick still sends one
 * byte per interrupt, just slowly.
 *
 * The emulated printer, per byte:
 *   strobe            BUSY goes high, the byte is written to the file
 *   + byte time       /ACK goes low
 *   + 5 us            /ACK goes high (IP1 flip-flop toggles), BUSY goes low
 * Offline (the printer's SELECT button) holds BUSY high; the Cat waits.
 */
#ifndef PRINTER_H
#define PRINTER_H

#include <stdint.h>
#include <stdio.h>

#define PRN_ACK_CYCLES      25              /* /ACK low ~5 us */
#define PRN_DEFAULT_CYCLES  250             /* strobe -> /ACK ~50 us (fast, buffered printer) */
#define PRN_NO_EVENT        UINT64_MAX

typedef struct {
    FILE    *out;               /* NULL = no printer on the cable */
    int      online;            /* 0 = offline: BUSY held high */
    uint32_t byte_cycles;       /* strobe -> /ACK low */

    int      in_progress;       /* a byte is being "printed" */
    int      ack;               /* /ACK line level (1 = idle) */
    uint8_t  ack_ff;            /* the 74LS74 feeding DUART IP1 */
    uint64_t t_ack_low;         /* pending events (PRN_NO_EVENT = none) */
    uint64_t t_ack_high;

    uint64_t bytes;             /* bytes received */
    uint64_t lost;              /* strobes while busy (data lost on a real printer) */
    int      log;
    void   (*notify)(void);     /* called whenever BUSY or the IP1 flip-flop changes */
} printer_t;

extern printer_t prn;

/* Attach a printer writing to path ("-" = stdout). cps = 0: fast default. */
int      printer_open(const char *path, int cps);
void     printer_close(void);

/* /STROBE with the byte on the data lines (a write to pr.data). */
void     printer_strobe(uint8_t byte, uint64_t now);

/* Advance the printer to time now (CPU cycles). */
void     printer_update(uint64_t now);

/* Time of the next line change, or PRN_NO_EVENT. */
uint64_t printer_next_event(void);

void     printer_set_online(int online);

/* Line levels as the DUART sees them. */
int      printer_ip4(void);     /* NOT BUSY */
int      printer_ip1(void);     /* /ACK flip-flop */

#endif
