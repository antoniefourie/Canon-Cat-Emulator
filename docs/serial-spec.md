# Canon Cat RS-232 serial port: implementation spec

How catemu (and later the MiSTer core) implements the Cat's rear RS-232 port. Based on MAME
`src/mame/canon/cat.cpp`, the MC68681 data sheet and the v2.40 system ROM, and checked by running
the real ROMs in catemu. The companion to `docs/printer-spec.md`.

Sources are tagged like the other specs:

- **[MAME]**: MAME driver notes.
- **[ROM a]**: the v2.40 system ROM (disassembly address `a`).
- **[Trace]**: seen in a catemu run with the real ROMs.
- **[Model]**: an assumption in catemu that nothing public confirms yet.

---

## 1. Signals

The rear port is **DUART channel A**. The DUART is clocked from the main crystal: X1 = 19.968 MHz
× 2 / 11 ≈ **3.6305 MHz**, not the standard 3.6864 MHz [MAME].

| Signal | DUART pin | Notes |
|---|---|---|
| TxD | TxDA | Through an inverting RS-232 driver |
| RxD | RxDA | Through an inverting RS-232 receiver |
| CTS (in) | **IP0** | Low = CTS asserted (inverted by the receiver). Also the DUART's own hardware CTS input [MAME] |
| DSR (in) | **IP5** | Low = asserted [MAME] |
| RTS (out) | **OP0** | Pin = complement of OPR bit 0 [MAME] |
| DTR (out) | **OP1** | Pin = complement of OPR bit 1 [MAME] |
| Ring (in) | IP3 | MAME calls it RG; probably the modem's ring detect, not an RS-232 line |

Other DUART pins belong to other devices: IP1 printer /ACK flip-flop, IP2 keyboard tick, IP4 printer
BUSY, OP3 beeper, OP2/OP4–7 DTMF chip. Channel B is the internal modem.

Because of the odd X1, every standard rate is 1.5 % slow: the Cat's **"9600" is about 9455 baud**.
That's well inside UART tolerance, so a host at exactly 9600 works.

## 2. What the ROM does

- **Setup** [Trace]: MR1A = 0x13 (8 data bits, no parity), MR2A = 0x17 (1 stop bit, **MR2 bit 4 =
  CTS enables the transmitter**), ACR = 0xE6 (baud set 2, IP1/IP2 change interrupts), CSRA = 0xBB
  (9600 both ways), IMR = 0xA2 (RxRDYA, RxRDYB, input port change).
- **Receive** is interrupt driven, in the shared DUART handler [ROM 0x224A–0x22F0]: while SRA
  shows RxRDY it reads RHRA into a ring buffer. With XON/XOFF on, an incoming XOFF/XON (0x13/0x11)
  pauses/resumes the Cat's own output instead of being stored.
- **Receive flow control**: when fewer than 16 bytes are free in the buffer, the handler can throttle
  the host three ways, depending on flags the setup code chooses [ROM 0x22A6–0x22EC]:
  - queue an XOFF for the transmitter
  - drop RTS (write 1 to the reset-output-bits register: OP0 goes high)
  - drop DTR (same, bit 1: OP1 goes high)

  Where RTS and DTR are raised again hasn't been traced. DTR is raised at 0x2BE0 (set-output-bits,
  bit 1).
- **Transmit**: the DUART's hardware CTS gating (MR2 bit 4) does the handshake, so **the Cat sends
  nothing until CTS is asserted**. The "Alternate Printer" path also waits for TxRDY and can honour
  XON/XOFF and DSR (IP5) [ROM 0x250E–0x254C].
- **Boot**: the receiver is enabled about 160 ms after reset, but the ROM ignores what arrives while
  it boots [Trace].
- **SETUP decides what the port is for.** Out of the box, "Connected to" is *Alternate Printer* and
  incoming text is ignored. With *SEND Command*, Full-duplex and CR/LF line endings, received text
  goes into the document at the cursor [Trace]. The Cat needs CR/LF; LF-only text runs lines
  together.

## 3. catemu

**DUART (hardware model, `src/duart.c`)**: this part carries over to the core.

- Baud rates come from the MC68681 tables (CSR plus ACR bit 7), scaled to the Cat's X1, or from the
  counter/timer. A character takes start + data + parity + stop bits at that rate.
- Receive: the real 3-byte FIFO plus shift register. A fifth byte sets overrun (SR bit 4) and
  replaces the byte in the shift register.
- Transmit: holding register plus shift register with real character timing, so TxRDY and TxEMT
  behave as on the chip. With MR2 bit 4 set, a byte only starts while IP0 is low.
- Not modelled: break, parity and framing errors; the MR1 RxRDY/FFULL interrupt select.

**Host side (`src/serial.c`)**: a convenience with no hardware equivalent.

- `--serial pty|tcp:PORT|stdin` connects the line to the computer. Bytes from the host go onto the
  line one at a time at the character time; `--serial-delay`, `--serial-wait` and `--no-xonxoff` are
  pacing options.
- An attached host holds CTS and DSR asserted. With `tcp:` and no client, they're released and the
  Cat holds its output.
- The host honours XOFF/XON from the Cat. **It ignores RTS and DTR (OP0/OP1)** [Model], so if SETUP
  selects hardware flow control the emulated host keeps sending regardless.

## 4. Verification

- `make test`: `tests/serialtest.c` checks the baud rate from the Cat's clock, character times,
  the receive FIFO and overrun, transmitter timing (TxRDY/TxEMT), CTS gating, host pacing,
  `--serial-delay` and XON/XOFF.
- `make romtest` (`tests/serial-romtest.sh`, real ROMs): on v2.40, text sent over RS-232 lands in
  the document and is saved to disk; on v1.74, catterm sends what's typed out of the port.
- By hand: catbox's `sendfile` through `--serial pty`; one session that receives text over RS-232
  and then prints it on the parallel printer.

## 5. Notes for the MiSTer core

- **Use a complete MC68681 core**, not a port of catemu's DUART: the Cat's firmware may use parts
  catemu leaves out. Test it against §2 and `tests/serialtest.c`.
- **DUART clock**: derive X1 = 19.968 MHz × 2 / 11 as a clock enable (add 2 to a counter modulo 11
  on the 19.968 MHz clock; enable when it wraps). That reproduces the Cat's 9455-baud "9600" exactly.
  Don't substitute a 3.6864 MHz clock: the counter/timer drives the beeper too, so its pitch would
  shift.
- **Wiring to the framework**: the `emu` module's UART ports carry the line.

  | Cat | `emu` port | Notes |
  |---|---|---|
  | TxDA | `UART_TXD` | |
  | RxDA | `UART_RXD` | |
  | IP0 (CTS) | `UART_CTS` | Check the polarity; IP0 wants low = asserted |
  | IP5 (DSR) | `UART_DSR` | Same |
  | OP0 (RTS) | `UART_RTS` | |
  | OP1 (DTR) | `UART_DTR` | |

  The RS-232 inverters on the Cat board don't exist on MiSTer: the user port is 3.3 V logic. For a
  real RS-232 device, fit a level shifter (e.g. a MAX3232); that supplies the inversion.
- **CTS with nothing connected**: the Cat sends nothing without CTS. Add an OSD option that forces CTS
  (and DSR) asserted, as catemu's always-attached host does; otherwise a floating input may stop
  serial output.
- **Leave out the host side**: the pty/TCP connection, the byte pacing, `--serial-delay` and
  `--serial-wait` are emulator conveniences. On MiSTer the far end is a real device, or a bridge to
  Linux on the ARM side if the framework's UART connection options are used.
- **Channel B** goes to the modem (AMI S35213); keep it separate from the rear port.
- **Comparing with catemu**: trace DUART channel A register accesses (MR, CSR, CR, SR, THR, RHR,
  ACR, IMR, OPR set/reset) with CPU cycle times in both and compare at instruction level, as for the
  floppy.

## 6. Open questions

- catbox says a real Cat drops characters unless the sender pauses about 10 ms per byte. In catemu
  6 KB with no pause arrived intact. Either the real receive path is slower than the emulated CPU
  timing suggests, or the real Cat loses bytes elsewhere. Worth checking on the core and on real
  hardware.
- Which SETUP choices turn on RTS and DTR flow control, and where the ROM raises them again.
- What IP3 is wired to.
