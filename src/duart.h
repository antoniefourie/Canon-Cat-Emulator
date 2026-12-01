/*
 * MC68681 DUART - just enough of it for the Canon Cat.
 *
 * What the Cat uses it for (per MAME's cat.cpp):
 *   - IRQ: the DUART is the only thing wired to the 68000 IRQ (level 1, autovector)
 *   - IP2: toggled every 6.5536 ms by gate array 2 ("KTOBF"); the IP2 change
 *          interrupt is what makes the firmware scan the keyboard
 *   - IP1: Centronics /ACK flip-flop, IP4: Centronics BUSY (inverted)
 *   - OP3: the beeper, normally driven by the counter/timer square wave
 *   - Channel A: rear RS-232 port (Forth "semit" writes here)
 *   - Channel B: the modem chip
 */
#ifndef DUART_H
#define DUART_H

#include <stdint.h>

typedef void (*duart_tx_fn)(int channel, uint8_t byte);

typedef struct {
    uint8_t mr1, mr2;       /* mode registers */
    uint8_t mr_ptr;         /* 0 = next access hits MR1, 1 = MR2 */
    uint8_t csr;
    uint8_t rx_enabled, tx_enabled;
    uint8_t rx_fifo[3];
    int     rx_count;
} duart_channel;

typedef struct {
    duart_channel ch[2];

    uint8_t isr, imr;
    uint8_t acr;
    uint8_t ivr;
    uint8_t opcr;
    uint8_t opr;            /* output port register; pins are the complement */
    uint8_t ip;             /* current input pin levels (bits 0-5) */
    uint8_t ipcr_delta;     /* latched change bits for IP0-3 */

    /* counter/timer */
    uint16_t ctur_ctlr;     /* preload */
    uint16_t count;
    int      ct_running;
    int      ct_output;     /* square-wave output level */
    double   ct_frac;       /* fractional DUART clocks carried between calls */

    double   clock_hz;      /* DUART X1 clock */
    double   cpu_hz;

    duart_tx_fn tx_cb;
} duart_t;

void    duart_init(duart_t *d, double clock_hz, double cpu_hz, duart_tx_fn tx);
void    duart_reset(duart_t *d);
uint8_t duart_read(duart_t *d, int reg);
void    duart_write(duart_t *d, int reg, uint8_t val);

/* Set an input pin level (0/1). Edge changes on IP0-3 latch into IPCR. */
void    duart_set_ip(duart_t *d, int pin, int level);

/* Advance the counter/timer by a number of CPU cycles. */
void    duart_advance(duart_t *d, int cpu_cycles);

/* Feed a received byte into a channel (0 = A / RS-232, 1 = B / modem). */
void    duart_receive(duart_t *d, int channel, uint8_t byte);

/* 1 if the IRQ output is asserted */
int     duart_irq(const duart_t *d);

/* Level of output pin OPn as seen on the board (0/1). */
int     duart_op_pin(const duart_t *d, int pin);

#endif
