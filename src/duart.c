/*
 * MC68681 DUART - simplified model for the Canon Cat.
 *
 * Simplifications:
 *   - transmit is instantaneous (TxRDY/TxEMT are always set while enabled)
 *   - baud rates are ignored; received bytes appear in the FIFO immediately
 *   - only X1-derived counter/timer sources are modelled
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
    if (d->ch[0].tx_enabled) isr |= ISR_TXRDYA;
    if (d->ch[0].rx_count)   isr |= ISR_RXRDYA;
    if (d->ch[1].tx_enabled) isr |= ISR_TXRDYB;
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

static void ct_start(duart_t *d)
{
    d->count = d->ctur_ctlr;
    d->ct_running = 1;
    d->ct_frac = 0;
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
        if (ch->rx_count) sr |= 0x01;
        if (ch->rx_count == 3) sr |= 0x02;
        if (ch->tx_enabled) sr |= 0x0c;
        return sr;
    }
    case 3: { /* RHR */
        uint8_t v = 0;
        if (ch->rx_count) {
            v = ch->rx_fifo[0];
            memmove(ch->rx_fifo, ch->rx_fifo + 1, 2);
            ch->rx_count--;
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
        case 2: ch->rx_enabled = 0; ch->rx_count = 0; break;
        case 3: ch->tx_enabled = 0; break;
        default: break;
        }
        if ((val & 3) == 1) ch->rx_enabled = 1;
        if ((val & 3) == 2) ch->rx_enabled = 0;
        if (((val >> 2) & 3) == 1) ch->tx_enabled = 1;
        if (((val >> 2) & 3) == 2) ch->tx_enabled = 0;
        update_isr(d);
        break;
    case 3: /* THR */
        if (ch->tx_enabled && d->tx_cb) d->tx_cb(c, val);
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

void duart_advance(duart_t *d, int cpu_cycles)
{
    int div = ct_divider(d);
    long ticks;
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
