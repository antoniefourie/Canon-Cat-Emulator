# catemu: a Canon Cat emulator

A small, readable emulator for the Canon Cat (1987, Jef Raskin), written in C
with SDL2. It's built as a starting point you can extend. The hardware model
follows MAME's `src/mame/canon/cat.cpp` driver by Miodrag Milanovic and
Jonathan Gevaryahu, which is the best public documentation of the machine.

## Build

```sh
# Debian/Ubuntu: sudo apt install build-essential libsdl2-dev
# macOS:         brew install sdl2
make
```

## ROMs

ROMs are not included. Put the Cat ROM files in a `roms/` folder. Either:

- unzip MAME's `cat.zip` there. Any of the three firmware sets is detected
  (v2.40, v2.40 recompiled, v1.74). The spelling ROM is optional.
- or provide one pre-interleaved 256 KB image named `cat.bin`.

```sh
./catemu                 # uses ./roms and saves SVRAM to ./cat.nv
./catemu --crt -s 2      # 4:3 picture like the original CRT
./catemu --diag          # boot with the diagnostic switch set
./catemu -d work.edsk    # with a disk in the drive
```

## Disks

```sh
./catemu -d mydisk.edsk          # insert an existing Cat disk image
./catemu --new-disk work.edsk    # create a blank, unformatted disk (format it on the Cat)
./catemu -d mydisk.edsk --wp     # write-protected
./catemu -d mydisk.edsk --log-fdc  # trace what the firmware does to the drive
```

Supported formats:

- **Extended CPC DSK (`.edsk`)**: the format Greaseweazle and the catbox
  tools use for real Cat disks. Read and write. Sector IDs, physical order
  and CRC-error flags are all kept.
- **Plain CPC DSK**: read only.
- **Raw `.img`** (409600 bytes = 80 tracks × 10 × 512): read and write.

Changes are written back to the image when the Cat switches the drive
motor off, on eject (**F9**, which also re-inserts) and on exit.

You can get real Cat disks from
[catbox](https://github.com/classilla/catbox) (`examples/*/*.edsk`) or by
imaging your own with a Greaseweazle.

### How the drive is emulated (and what's still a guess)

The drive mechanics follow the register bits that MAME's notes verified
against the Cat source:
- drive select, motor, step and direction
- side, write gate
- READY, write protect, track 0 and index

The disk spins at 300 rpm. A decoded MFM byte passes the head every 32 µs
(6250 bytes per track), and timing is exact to the CPU cycle.

How the gate array's data register behaves is **not publicly documented**.
This emulation uses a permissive model:
- **Reads:** `fd.drd` returns the byte-aligned byte under the head. Status
  bit 7 is set when a new byte has arrived since the last data access, so
  firmware that polls that bit works, and so does firmware that just reads
  at the right pace.
- **Writes:** with the write gate on, each byte written to `fd.dwr` goes into
  the next 32 µs slot.
- **Not modelled yet:** control bits 0 and 2 are unknown. Bit 0 freezes the
  data register; bit 2 is only logged.

The tests show the model works for a driver written the conventional way.
The first run with the real ROMs will show whether the Cat's own driver
agrees. If it doesn't load a disk, run with `--log-fdc` (and `--trace`) and
compare what it does with this model, in `src/floppy.c`.

## Keys

| Cat key | PC / Mac key |
|---|---|
| LEAP ◀ / LEAP ▶ | Left Alt (Option) / Right Alt (Option) |
| USE FRONT | Ctrl or Cmd |
| ERASE | Backspace |
| UNDO | `\` |
| DOCUMENT/PAGE | Page Up / Page Down |
| SHIFT LOCK | Caps Lock |
| international shift keys | F1 / F2 |
| *emulator:* reset / screenshot | F11 / F12 |

**Getting into Forth** (from the MAME notes):
1. Type `Enable Forth Language`.
2. Hold Left Alt and type `Ena`, then release.
3. Tap both Alt keys together to select the line.
4. Press Ctrl+Backspace. The Cat beeps.
5. Press Ctrl+Shift+Space, then Return. You get the `ok` prompt.

`re` returns to the editor. Anything Forth sends to the serial port
(`semit`) is printed to your terminal.

## Layout

```
src/cat.c        memory map, gate arrays, keyboard, video, scheduler
src/duart.c      MC68681 DUART: IRQs, IP2 keyboard tick, timer/beeper, serial
src/floppy.c     drive mechanics, GA3 floppy registers, MFM tracks, eDSK/.img
src/main.c       SDL front end: window, keyboard map, audio, CLI
src/m68kconf_cat.h  Musashi configuration (68000 only, trace hook)
third_party/musashi  Karl Stenerud's 68000 core (MIT licence)
tests/testrom.s  synthetic test ROM (not Canon code) + tests/selftest.c
tests/fdtest.s   68000 floppy read test ROM + tests/fdtest.c (floppy tests)
tests/disks/     catterm.edsk, a real Cat disk from catbox (BSD licence)
```

How a frame runs: `main.c` runs the CPU one audio sample at a time
(~113 cycles) so the beeper can be sampled. `cat_run()` advances the DUART
timer and fires the gate-array "KTOBF" tick every 32768 CPU cycles
(6.5536 ms). Each tick toggles DUART IP2, and the resulting level-1
interrupt is what makes the firmware scan the keyboard.

## Testing

`make test` needs `binutils-m68k-linux-gnu`. It assembles two tiny test ROMs.

The machine tests check:
- boot from the reset vectors
- video
- serial output
- the keyboard matrix
- the interrupt rate (~152/s)
- the beeper frequency (~1 kHz)

The floppy tests use a real Cat disk image and check:
- spin-up and READY
- index pulses (5 per second)
- seeking
- reading, writing and formatting through the registers
- save-and-reload round trips
- a 68000 polling loop reading a sector at full CPU speed

Debugging aids:
- `--trace N` disassembles the first N instructions.
- `--log-io` reports I/O the emulator doesn't handle yet.
- `--headless N --screenshot f.ppm` runs without a window.

## Status and next steps

Done:
- 68000
- memory map with mirrors
- SVRAM persistence
- video (with enable/invert)
- keyboard
- DUART interrupts
- beeper
- RS-232 output
- floppy drive with eDSK/.img images (see "Disks" for what's still a guess)

Next, in order of usefulness:

1. **Check the floppy against the real firmware.** Boot the ROMs with
   `-d disk.edsk --log-fdc` and adjust `src/floppy.c` if the driver's
   access pattern differs from the model.
2. **Watchdog / NMI.** The watchdog counter at 850000 is modelled, but it
   never fires.
3. **Printer.** Centronics data at 800004 and /ACK through DUART IP1. Could
   write to a file.
4. **Serial input.** Hook stdin or a TCP socket to `duart_receive()` for a
   two-way Forth console (catbox's `sendfile` and catterm expect this).
5. **Modem and DTMF** (AMI S35213 at 820000; S2579 tones on DUART OP4-7).
