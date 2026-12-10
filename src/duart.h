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
    uint8_t rx_shift;       /* 4th byte, waiting in the receive shift register */
    int     rx_shift_full;
    int     overrun;        /* SR bit 4, cleared by the "reset error status" command */
    int     tx_level;       /* characters in the transmitter: 0, 1 or 2 (shift + THR) */
    uint8_t tx_hold[2];     /* [0] = next to shift out (or shifting), [1] = in THR */
    int     tx_shifting;    /* tx_hold[0] is on the line */
    double  tx_left;        /* CPU cycles until the shifting character is out */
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

/* Feed a received byte into a channel (0 = A / RS-232, 1 = B / modem), at the
 * moment its stop bit ends. FIFO full + shift register full = overrun. */
void    duart_receive(duart_t *d, int channel, uint8_t byte);

/* 1 if the channel's receiver is enabled */
int     duart_rx_enabled(const duart_t *d, int channel);

/* CPU cycles one character takes on the line (start + data + parity + stop
 * bits at the baud rate in CSR/ACR), for the receiver (rx = 1) or
 * transmitter (rx = 0). 0 if the baud source isn't modelled. */
double  duart_char_cycles(const duart_t *d, int channel, int rx);

/* Current baud rate of a channel (0 if not modelled), for messages. */
double  duart_baud(const duart_t *d, int channel, int rx);

/* 1 if the IRQ output is asserted */
int     duart_irq(const duart_t *d);

/* Level of output pin OPn as seen on the board (0/1). */
int     duart_op_pin(const duart_t *d, int pin);

#endif
