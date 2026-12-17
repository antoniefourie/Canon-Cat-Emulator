/*
 * MC68681 DUART - simplified model for the Canon Cat.
 *
 * Serial channels:
 *   - baud rates come from CSR and ACR bit 7 (the MC68681 baud-rate tables,
 *     scaled to the Cat's 3.6305 MHz X1 instead of the standard 3.6864 MHz,
 *     so the Cat's "9600" is really ~9453 baud), or from the counter/timer
 *   - receive: 3-byte FIFO + shift register; a fifth byte sets the overrun
 *     flag (SR bit 4) and replaces the one in the shift register. The host
 *     side (serial.c) calls duart_receive() when a byte's stop bit ends
 *   - transmit: holding register + shift register, with real character
 *     timing for TxRDY/TxEMT. A byte goes to the host when it starts
 *     shifting out. With MR2 bit 4 set (the Cat sets it), the transmitter
 *     only starts a byte while /CTS (IP0) is low, as on the real chip
 *
 * Simplifications:
 *   - only X1-derived counter/timer sources are modelled
 *   - no break, parity or framing errors; MR1 RxRDY/FFULL select ignored
 */
#include "duart.h"
#include <string.h>

/* register indexes (A1..A4 of the DUART) */
enum {
    R_MRA = 0, R_SRA_CSRA, R_CRA, R_RHRA_THRA,
    R_IPCR_ACR, R_ISR_IMR, R_CTU_CTUR, R_CTL_CTLR,
    R_MRB, R_SRB_CSRB, R_CRB, R_RHRB_THRB,
    R_IVR, R_IP_OPCR, R_START_SOPBC, R_STOP_ROPBC
};

#define ISR_TXRDYA  0x01
#define ISR_RXRDYA  0x02
#define ISR_CTRDY   0x08
#define ISR_TXRDYB  0x10
#define ISR_RXRDYB  0x20
#define ISR_IPCHG   0x80

static void update_isr(duart_t *d)
{
    uint8_t keep = d->isr & ISR_CTRDY;  /* counter-ready is latched separately */
    uint8_t isr = keep;
    if (d->ch[0].tx_enabled && d->ch[0].tx_level < 2) isr |= ISR_TXRDYA;
    if (d->ch[0].rx_count)   isr |= ISR_RXRDYA;
    if (d->ch[1].tx_enabled && d->ch[1].tx_level < 2) isr |= ISR_TXRDYB;
    if (d->ch[1].rx_count)   isr |= ISR_RXRDYB;
    if (d->ipcr_delta & (d->acr & 0x0f)) isr |= ISR_IPCHG;
    d->isr = isr;
}

void duart_init(duart_t *d, double clock_hz, double cpu_hz, duart_tx_fn tx)
{
    memset(d, 0, sizeof(*d));
    d->clock_hz = clock_hz;
    d->cpu_hz = cpu_hz;
    d->tx_cb = tx;
    d->ip = 0x3f;            /* inputs float high */
    duart_reset(d);
}

void duart_reset(duart_t *d)
{
    int i;
    for (i = 0; i < 2; i++) {
        d->ch[i].mr_ptr = 0;
        d->ch[i].rx_enabled = d->ch[i].tx_enabled = 0;
        d->ch[i].rx_count = 0;
        d->ch[i].rx_shift_full = 0;
        d->ch[i].overrun = 0;
        d->ch[i].tx_level = 0;
        d->ch[i].tx_shifting = 0;
        d->ch[i].tx_left = 0;
    }
    d->isr = d->imr = 0;
    d->acr = 0;
    d->ivr = 0x0f;
    d->opcr = 0;
    d->opr = 0;
    d->ipcr_delta = 0;
    d->ct_running = 0;
    d->ct_output = 1;
    d->ct_frac = 0;
    update_isr(d);
}

static int ct_timer_mode(const duart_t *d) { return (d->acr >> 6) & 1; }

/* DUART clocks per counter tick, or 0 if the source is not modelled */
static int ct_divider(const duart_t *d)
{
    int src = (d->acr >> 4) & 3;
    if (ct_timer_mode(d)) {
        if (src == 2) return 1;    /* X1/CLK */
        if (src == 3) return 16;   /* X1/CLK / 16 */
        return 0;                  /* IP2-based sources: not modelled */
    }
    if (src == 3) return 16;       /* counter mode: X1/CLK / 16 */
    return 0;                      /* IP2, TxCA, TxCB: not modelled */
}

/* ------------------------------------------------------------ baud rates */

/* MC68681 receiver/transmitter clock select, X1 = 3.6864 MHz (data sheet
 * table 4). 0 = not a fixed rate (13 = timer, 14/15 = IP3-6 external). */
static const double baud_set1[16] = {
    50, 110, 134.5, 200, 300, 600, 1200, 1050, 2400, 4800, 7200, 9600, 38400, 0, 0, 0 };
static const double baud_set2[16] = {
    75, 110, 134.5, 150, 300, 600, 1200, 2000, 2400, 4800, 1800, 9600, 19200, 0, 0, 0 };

static double ct_rate_hz(const duart_t *d);

double duart_baud(const duart_t *d, int channel, int rx)
{
    const duart_channel *ch = &d->ch[channel & 1];
    int sel = rx ? (ch->csr >> 4) & 15 : ch->csr & 15;
    double b = ((d->acr & 0x80) ? baud_set2 : baud_set1)[sel];
    if (b > 0) return b * d->clock_hz / 3686400.0;
    if (sel == 13) return ct_rate_hz(d) / 16.0;     /* C/T output, 16x clock */
    return 0;
}

double duart_char_cycles(const duart_t *d, int channel, int rx)
{
    const duart_channel *ch = &d->ch[channel & 1];
    double baud = duart_baud(d, channel, rx);
    int bits = 1 + 5 + (ch->mr1 & 3);                /* start + data bits */
    if (((ch->mr1 >> 3) & 3) != 2) bits++;           /* parity (mode 10 = none) */
    bits++;                                          /* stop: the receiver needs one */
    if (!rx && (ch->mr2 & 0x0f) >= 8) bits++;        /* transmitter: 2 stop bits */
    if (baud <= 0) return 0;
    return bits * d->cpu_hz / baud;
}

int duart_rx_enabled(const duart_t *d, int channel)
{
    return d->ch[channel & 1].rx_enabled;
}

static void ct_start(duart_t *d)
{
    d->count = d->ctur_ctlr;
    d->ct_running = 1;
    d->ct_frac = 0;
}

/* Channel A's transmitter waits for /CTS (IP0 low) when MR2 bit 4 is set.
 * (Channel B's /CTS is IP1, the Cat's Centronics /ACK - never gated here.) */
static int tx_cts_ok(const duart_t *d, int c)
{
    if (c != 0 || !(d->ch[0].mr2 & 0x10)) return 1;
    return !(d->ip & 0x01);
}

/* Start shifting out the next byte if there is one and the line allows it. */
static void tx_start(duart_t *d, int c)
{
    duart_channel *ch = &d->ch[c];
    if (ch->tx_shifting || !ch->tx_level || !tx_cts_ok(d, c)) return;
    ch->tx_shifting = 1;
    ch->tx_left = duart_char_cycles(d, c, 0);
    if (d->tx_cb) d->tx_cb(c, ch->tx_hold[0]);
}

static uint8_t channel_read(duart_t *d, int c, int reg)
{
    duart_channel *ch = &d->ch[c];
    switch (reg) {
    case 0: { /* MR1/MR2 */
        uint8_t v = ch->mr_ptr ? ch->mr2 : ch->mr1;
        ch->mr_ptr = 1;
        return v;
    }
    case 1: { /* SR */
        uint8_t sr = 0;
        if (ch->rx_count) sr |= 0x01;                        /* RxRDY */
        if (ch->rx_count == 3) sr |= 0x02;                   /* FFULL */
        if (ch->tx_enabled && ch->tx_level < 2) sr |= 0x04;  /* TxRDY */
        if (ch->tx_enabled && ch->tx_level == 0) sr |= 0x08; /* TxEMT */
        if (ch->overrun) sr |= 0x10;                         /* OE */
        return sr;
    }
    case 3: { /* RHR */
        uint8_t v = 0;
        if (ch->rx_count) {
            v = ch->rx_fifo[0];
            memmove(ch->rx_fifo, ch->rx_fifo + 1, 2);
            ch->rx_count--;
            if (ch->rx_shift_full) {             /* shift register moves into the FIFO */
                ch->rx_fifo[ch->rx_count++] = ch->rx_shift;
                ch->rx_shift_full = 0;
            }
        }
        update_isr(d);
        return v;
    }
    default:
        return 0;
    }
}

static void channel_write(duart_t *d, int c, int reg, uint8_t val)
{
    duart_channel *ch = &d->ch[c];
    switch (reg) {
    case 0:
        if (ch->mr_ptr) ch->mr2 = val; else ch->mr1 = val;
        ch->mr_ptr = 1;
        break;
    case 1:
        ch->csr = val;
        break;
    case 2: /* CR */
        switch ((val >> 4) & 7) {
        case 1: ch->mr_ptr = 0; break;
        case 2: ch->rx_enabled = 0; ch->rx_count = 0; ch->rx_shift_full = 0; break;
        case 3: ch->tx_enabled = 0; ch->tx_level = 0; ch->tx_shifting = 0; ch->tx_left = 0; break;
        case 4: ch->overrun = 0; break;                     /* reset error status */
        default: break;
        }
        if ((val & 3) == 1) ch->rx_enabled = 1;
        if ((val & 3) == 2) ch->rx_enabled = 0;
        if (((val >> 2) & 3) == 1) ch->tx_enabled = 1;
        if (((val >> 2) & 3) == 2) ch->tx_enabled = 0;
        update_isr(d);
        break;
    case 3: /* THR */
        if (!ch->tx_enabled) break;
        if (ch->tx_level < 2) ch->tx_hold[ch->tx_level++] = val;
        else ch->tx_hold[1] = val;              /* THR overwritten: the old byte is lost */
        tx_start(d, c);
        update_isr(d);
        break;
    }
}

uint8_t duart_read(duart_t *d, int reg)
{
    reg &= 15;
    switch (reg) {
    case R_MRA: case R_SRA_CSRA: case R_CRA: case R_RHRA_THRA:
        return channel_read(d, 0, reg);
    case R_MRB: case R_SRB_CSRB: case R_CRB: case R_RHRB_THRB:
        return channel_read(d, 1, reg - 8);
    case R_IPCR_ACR: {
        uint8_t v = (uint8_t)((d->ipcr_delta << 4) | (d->ip & 0x0f));
        d->ipcr_delta = 0;
        update_isr(d);
        return v;
    }
    case R_ISR_IMR:   return d->isr;
    case R_CTU_CTUR:  return (uint8_t)(d->count >> 8);
    case R_CTL_CTLR:  return (uint8_t)(d->count & 0xff);
    case R_IVR:       return d->ivr;
    case R_IP_OPCR:   return (uint8_t)(0x80 | (d->ip & 0x7f));
    case R_START_SOPBC:            /* "start counter" command */
        ct_start(d);
        return 0xff;
    case R_STOP_ROPBC:             /* "stop counter" command */
        d->isr &= (uint8_t)~ISR_CTRDY;
        if (!ct_timer_mode(d)) d->ct_running = 0;
        update_isr(d);
        return 0xff;
    }
    return 0xff;
}

void duart_write(duart_t *d, int reg, uint8_t val)
{
    reg &= 15;
    switch (reg) {
    case R_MRA: case R_SRA_CSRA: case R_CRA: case R_RHRA_THRA:
        channel_write(d, 0, reg, val); break;
    case R_MRB: case R_SRB_CSRB: case R_CRB: case R_RHRB_THRB:
        channel_write(d, 1, reg - 8, val); break;
    case R_IPCR_ACR:
        d->acr = val;
        /* in timer mode the C/T free-runs once configured */
        if (ct_timer_mode(d) && !d->ct_running) ct_start(d);
        update_isr(d);
        break;
    case R_ISR_IMR:  d->imr = val; break;
    case R_CTU_CTUR: d->ctur_ctlr = (uint16_t)((d->ctur_ctlr & 0x00ff) | (val << 8)); break;
    case R_CTL_CTLR: d->ctur_ctlr = (uint16_t)((d->ctur_ctlr & 0xff00) | val); break;
    case R_IVR:      d->ivr = val; break;
    case R_IP_OPCR:  d->opcr = val; break;
    case R_START_SOPBC: d->opr |= val; break;
    case R_STOP_ROPBC:  d->opr &= (uint8_t)~val; break;
    }
}

void duart_set_ip(duart_t *d, int pin, int level)
{
    uint8_t mask = (uint8_t)(1u << pin);
    int old = (d->ip & mask) != 0;
    level = level ? 1 : 0;
    if (old == level) return;
    if (level) d->ip |= mask; else d->ip &= (uint8_t)~mask;
    if (pin < 4) d->ipcr_delta |= mask;
    update_isr(d);
}

/* counter/timer output frequency in Hz (square wave), 0 if not running */
static double ct_rate_hz(const duart_t *d)
{
    int div = ct_divider(d);
    if (!d->ct_running || div == 0 || !d->ctur_ctlr) return 0;
    return d->clock_hz / div / (2.0 * d->ctur_ctlr);
}

static void tx_advance(duart_t *d, int cpu_cycles)
{
    int c, changed = 0;
    for (c = 0; c < 2; c++) {
        duart_channel *ch = &d->ch[c];
        if (!ch->tx_level) continue;
        if (!ch->tx_shifting) { tx_start(d, c); if (ch->tx_shifting) changed = 1; continue; }
        ch->tx_left -= cpu_cycles;
        if (ch->tx_left <= 0) {                         /* a character has gone out */
            double over = -ch->tx_left;
            ch->tx_shifting = 0;
            ch->tx_hold[0] = ch->tx_hold[1];
            ch->tx_level--;
            changed = 1;
            tx_start(d, c);
            if (ch->tx_shifting) ch->tx_left -= over;
        }
    }
    if (changed) update_isr(d);
}

void duart_advance(duart_t *d, int cpu_cycles)
{
    int div = ct_divider(d);
    long ticks;
    tx_advance(d, cpu_cycles);
    if (!d->ct_running || div == 0) return;

    d->ct_frac += cpu_cycles * (d->clock_hz / d->cpu_hz) / div;
    ticks = (long)d->ct_frac;
    d->ct_frac -= ticks;

    while (ticks > 0) {
        if (ct_timer_mode(d)) {
            /* square wave: output toggles every 'preload' ticks */
            uint16_t period = d->ctur_ctlr ? d->ctur_ctlr : 1;
            if (d->count == 0 || d->count > period) d->count = period;
            if (ticks < d->count) { d->count = (uint16_t)(d->count - ticks); break; }
            ticks -= d->count;
            d->count = period;
            d->ct_output ^= 1;
            if (d->ct_output) d->isr |= ISR_CTRDY;  /* once per full cycle */
        } else {
            /* counter: count down, flag at terminal count, keep wrapping */
            if (ticks < d->count) { d->count = (uint16_t)(d->count - ticks); break; }
            ticks -= d->count + 1;
            d->count = 0xffff;
            d->isr |= ISR_CTRDY;
        }
    }
}

void duart_receive(duart_t *d, int channel, uint8_t byte)
{
    duart_channel *ch = &d->ch[channel & 1];
    if (!ch->rx_enabled) return;
    if (ch->rx_count < 3) ch->rx_fifo[ch->rx_count++] = byte;
    else if (!ch->rx_shift_full) { ch->rx_shift = byte; ch->rx_shift_full = 1; }
    else { ch->rx_shift = byte; ch->overrun = 1; }      /* the old 4th byte is lost */
    update_isr(d);
}

int duart_irq(const duart_t *d)
{
    return (d->isr & d->imr) != 0;
}

int duart_op_pin(const duart_t *d, int pin)
{
    /* OPCR can route special functions onto OP2-OP7 */
    if (pin == 3) {
        int sel = (d->opcr >> 2) & 3;
        if (sel == 1) return d->ct_output;   /* C/T output (the Cat beeper) */
    }
    /* otherwise the pin is the complement of the OPR bit */
    return (d->opr >> pin) & 1 ? 0 : 1;
}
