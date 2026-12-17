# Canon Cat parallel printer port: implementation spec

How catemu (and later the MiSTer core) implements the Cat's Centronics printer port. Based on MAME
`src/mame/canon/cat.cpp` and the v2.40 system ROM's print code, and checked by printing from the
real ROMs in catemu.

Sources are tagged like `docs/floppy-spec.md`:

- **[MAME]**: MAME driver notes.
- **[ROM a]**: the v2.40 system ROM (disassembly address `a`), confirmed by running it in catemu.
- **[Model]**: an assumption in catemu that nothing public confirms yet.

---

## 1. Signals

| Signal | Where the Cat sees it | Notes |
|---|---|---|
| D0–D7 | write to **800004** (`pr.data`), high byte | Gate Array 3 latches the byte [MAME] |
| /STROBE | pulsed by every write to 800004 | Pulse width unknown; catemu treats the write as the strobe [MAME] |
| BUSY | **DUART IP4, inverted** (IP4 = 1: ready) | No change detection on IP4 (the 68681 only has it on IP0–3) [MAME, ROM 0x24FC] |
| /ACK | **DUART IP1** through a 74LS74 that **toggles on each rising edge** of /ACK | Every acknowledged byte is an IP1 change, so with ACR bit 1 set it is a DUART interrupt [MAME] |
| PE, SLCT/ERR | maybe bits 8 and 9 of 80000E (`pr.cont`) on read | Unverified [MAME]. The print code doesn't read them; catemu returns 0 |
| `pr.cont` write (80000E) | bits 8/9: CC and LEDE line enables; 0x0A00/0x0800 = LOCK key LED | Not printer data. catemu stores it for the keyboard/country-code read [MAME] |

There's no printer DMA and no printer interrupt of its own: everything goes through the DUART, which is
the Cat's only interrupt source.

## 2. What the ROM does

Seen in the v2.40 ROM and confirmed by tracing it in catemu:

- **Setup at reset.** ACR = 0xE6, later 0x66. Both enable IP1 and IP2 change interrupts. IMR = 0xA2:
  input port change, RxRDYA and RxRDYB [ROM 0x39FA, 0x283E].
- **Printing runs in the DUART interrupt handler** (entry 0x2224, shared with the keyboard tick and
  serial receive). If printing is active (bit 11 of its status word), it takes the next byte from the
  print buffer, then:
  - parallel: **only if IP4 = 1 (not busy)** writes the byte to 800004 (`btst #4` on the DUART IP
    register, then `move.b d1,0x800004`) [ROM 0x24FC–0x2506]
  - serial ("Alternate Printer"): waits for TxRDY on channel A and writes the byte to THRA, with
    optional XON/XOFF and DSR handshakes [ROM 0x250E–0x254C]
- One byte per interrupt. An /ACK edge raises an interrupt, so a printer that acknowledges promptly
  gets its next byte straight away. **Without /ACK the keyboard tick (every 6.5536 ms) still drives the
  loop**, so the Cat also prints, slowly, to a printer that never acknowledges.
- **Offline or busy printer**: the Cat simply waits. There's no timeout and no message; printing
  resumes when BUSY drops. (catemu: offline for 1.5 s halfway through a job, nothing lost.)
- **What starts a print**: USE FRONT + J (PRINT) prints the **highlighted text**. With only the
  cursor highlighted, nothing is sent.
- **Printer type** comes from SETUP → Main Printer Setup: Cat180 (the default on a fresh SVRAM),
  VP3103II, New AP Series, AP400 Series, AP300 Series, BubbleJet Printer, Common Printer, No Printer.
  "Connected to" chooses the parallel port or the serial port. The driver formats the page itself, so
  the bytes depend on the type: Cat180 sends Canon escape codes; **Common Printer sends Epson ESC/P**
  (`ESC @`, `ESC P`, `ESC C n`, then the text and a form feed).

v1.74 and the recompiled v2.40 send the same bytes for the same document.

## 3. The emulated printer (catemu)

`src/printer.c` models the cable and a printer that writes every byte it receives to a file:

```
strobe (write 800004)   BUSY high; the byte goes to the file
+ byte time             /ACK low        (default 250 cycles ≈ 50 µs; --printer-cps N sets it)
+ 25 cycles (5 µs)      /ACK high: the IP1 flip-flop toggles, BUSY low
```

- A strobe while BUSY is high is **lost** (counted and logged), as on a real printer. The ROM never
  does this, because it checks IP4 first.
- **Offline** (F8, or `printer off` in a script) holds BUSY high, like the printer's SELECT button.
- **No printer** (no `--printer`): BUSY reads as ready and the bytes go nowhere, which is what catemu
  did before. Whether the real Cat's BUSY input floats high or low with nothing attached is not known
  [Model].
- The flip-flop and BUSY state belong to the printer, not the Cat, so they survive a Cat reset.
- Line changes are scheduled events in `cat_run()`, exact to the instruction boundary, the same
  way as the keyboard tick.

Timing is a fast buffered printer by default, which is also the most convenient. `--printer-cps 120`
behaves like a period dot-matrix printer: the Cat then spends most of the job waiting on BUSY.

## 4. Verification

- `make test`: `tests/prtest.c` drives 800004 through the real bus code and checks BUSY, the /ACK
  pulse, the IP1 toggle and DUART interrupt, lost strobes, offline/online and the output file.
- `make romtest` (real ROMs): `scripts/print-test.script` prints a highlighted line with the default
  Cat180 type at 100 characters per second, with the printer going offline halfway through for 1.5 s; `scripts/print-common.script` selects
  Common Printer in SETUP and prints again. Both captures must contain the text.

## 5. Notes for the MiSTer core

- GA3 side: an 8-bit output latch at 800004 and a one-shot /STROBE on the write. A pulse of 1–5 µs
  (5–25 CPU clocks) is safe for any Centronics printer.
- Board side: the 74LS74 toggle on /ACK into IP1 and an inverter from BUSY into IP4. Both are outside
  GA3, so they belong in the top-level board module, not the GA3 module.
- For a real printer, wire the MiSTer user port or an I/O board to D0–D7, /STROBE, BUSY and /ACK. For an
  emulated one, stream the bytes to the HPS (like catemu's file) and generate BUSY/ACK in the FPGA
  with the timing in §3.
- To compare with catemu, trace writes to 800004 with their CPU cycle times (catemu `--log-printer`).

## 6. Open questions

- Which `pr.cont` read bits (if any) carry PE and SLCT/ERR, and the IPP line (MAME's guess: bit 11 of
  the `pr.cont` write).
- The real /STROBE width and how BUSY floats with no printer attached.
