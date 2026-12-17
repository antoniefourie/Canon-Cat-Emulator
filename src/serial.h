/*
 * Host side of the Cat's rear RS-232 port (DUART channel A).
 *
 *   --serial pty       a pseudo-terminal; its path (e.g. /dev/ttys005) is
 *                      printed at start-up. Use it like a real serial port:
 *                      catbox sendfile, screen, minicom, picocom ...
 *   --serial tcp:PORT  listen on 127.0.0.1:PORT; one client at a time
 *                      (nc localhost PORT, telnet ...)
 *   --serial stdin     this terminal: keys go to the Cat, the Cat's output is
 *                      printed. A piped file is sent and the run continues.
 *   (none)             the Cat's output is printed, nothing comes in
 *
 * The cable: a host that is attached asserts CTS and DSR (DUART IP0 and IP5
 * go low through the Cat's inverting RS-232 receivers). The Cat waits for
 * CTS before it sends, so with --serial tcp and no client it holds its
 * output. Without --serial, or with stdin or pty, a host is always there.
 *
 * Bytes from the host wait in a queue and go onto the emulated line one at a
 * time, each taking the real character time at the baud rate the Cat set
 * (DUART CSR/ACR). Options:
 *   --serial-delay MS  extra pause after every byte (like sendfile's 1,10)
 *   --serial-wait S    hold host bytes until the Cat has run S seconds
 *                      (anything sent while it boots is ignored by the ROM)
 *   --no-xonxoff       ignore XOFF/XON from the Cat (default: honour them)
 */
#ifndef SERIAL_H
#define SERIAL_H

#include <stddef.h>
#include <stdint.h>
#include "duart.h"

int  serial_open(const char *spec);      /* 0 on success; prints how to connect */
void serial_set_delay_ms(double ms);
void serial_set_xonxoff(int on);
void serial_set_wait_s(double s);

/* Queue bytes as if the host had sent them (script "send"/"sendfile"). */
void serial_queue(const uint8_t *buf, size_t n);
void serial_close(void);

/* Read whatever the host has sent (non-blocking). Call once per frame. */
void serial_poll(void);

/* The Cat transmitted a byte on channel A. */
void serial_tx(uint8_t byte);

/* Move host bytes onto the emulated line, paced; call after every CPU slice. */
void serial_tick(duart_t *d, uint64_t now);

/* Bytes still queued from the host (for tests and messages). */
int  serial_pending(void);

#endif
