/*
 * Centronics printer port and an emulated printer that captures to a file.
 * See printer.h for the signals and the timing model.
 */
#include <string.h>
#include "printer.h"
#include "cat.h"

printer_t prn = {
    NULL, 1, PRN_DEFAULT_CYCLES, 0, 1, 1, PRN_NO_EVENT, PRN_NO_EVENT, 0, 0, 0, NULL
};

static void lines_changed(void)
{
    if (prn.notify) prn.notify();
}

int printer_open(const char *path, int cps)
{
    printer_close();
    if (!strcmp(path, "-")) prn.out = stdout;
    else prn.out = fopen(path, "wb");
    if (!prn.out) {
        fprintf(stderr, "printer: can't open %s\n", path);
        return -1;
    }
    prn.byte_cycles = cps > 0 ? (uint32_t)(CAT_CPU_HZ / cps) : PRN_DEFAULT_CYCLES;
    if (prn.byte_cycles < PRN_ACK_CYCLES) prn.byte_cycles = PRN_ACK_CYCLES;
    prn.online = 1;
    prn.in_progress = 0;
    prn.ack = 1;
    prn.t_ack_low = prn.t_ack_high = PRN_NO_EVENT;
    prn.bytes = prn.lost = 0;
    lines_changed();
    return 0;
}

void printer_close(void)
{
    if (prn.out && prn.out != stdout) fclose(prn.out);
    else if (prn.out) fflush(prn.out);
    prn.out = NULL;
    lines_changed();
}

void printer_set_online(int online)
{
    prn.online = online ? 1 : 0;
    if (prn.log) fprintf(stderr, "[printer] %s\n", prn.online ? "online" : "offline");
    lines_changed();
}

int printer_ip4(void)
{
    /* no printer: the line floats and the Cat sees "ready" (bytes go nowhere) */
    if (!prn.out) return 1;
    return !(prn.in_progress || !prn.online);
}

int printer_ip1(void)
{
    return prn.ack_ff;
}

void printer_strobe(uint8_t byte, uint64_t now)
{
    if (!prn.out) return;
    printer_update(now);
    if (!printer_ip4()) {
        /* a real printer ignores the strobe while BUSY */
        prn.lost++;
        if (prn.log) fprintf(stderr, "[printer] %10.6fs %02X lost: strobe while busy\n",
                             now / CAT_CPU_HZ, byte);
        return;
    }
    fputc(byte, prn.out);
    fflush(prn.out);
    prn.bytes++;
    if (prn.log) fprintf(stderr, "[printer] %10.6fs %02X %c\n", now / CAT_CPU_HZ, byte,
                         byte >= 0x20 && byte < 0x7f ? byte : ' ');
    prn.in_progress = 1;
    prn.t_ack_low = now + prn.byte_cycles;
    prn.t_ack_high = prn.t_ack_low + PRN_ACK_CYCLES;
    lines_changed();
}

void printer_update(uint64_t now)
{
    if (prn.t_ack_low != PRN_NO_EVENT && now >= prn.t_ack_low) {
        prn.ack = 0;
        prn.t_ack_low = PRN_NO_EVENT;
    }
    if (prn.t_ack_high != PRN_NO_EVENT && now >= prn.t_ack_high) {
        /* /ACK rising edge: BUSY drops and the flip-flop toggles */
        prn.ack = 1;
        prn.t_ack_high = PRN_NO_EVENT;
        prn.in_progress = 0;
        prn.ack_ff ^= 1;
        lines_changed();
    }
}

uint64_t printer_next_event(void)
{
    return prn.t_ack_low != PRN_NO_EVENT ? prn.t_ack_low : prn.t_ack_high;
}
