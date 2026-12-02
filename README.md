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

Put the Cat ROM files in the `roms/` folder (this repo already has the
three MAME sets there). Either:

- unzip MAME's `cat.zip` there. Any of the three firmware sets is detected
  (v2.40, v2.40 recompiled, v1.74); v2.40 is used if present. Choose one
  with `--romset 240`, `--romset 240r` or `--romset 174`. The spelling ROM
  is optional.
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
./catemu -d disk1.edsk -d disk2.edsk  # multi-disk set: F9 ejects, F9 again inserts the next
./catemu -d mydisk.edsk --log-fdc  # trace what the firmware does to the drive
./catemu -d mydisk.edsk --fdc-settle  # noise for 21 ms after each head step, like the real drive
```

### Bootable demo disks (catbox)

The [catbox](https://github.com/classilla/catbox) example disks with a boot
payload (the slideshow, and any disk made with `catcpic`) **only work with the
v1.74 ROM**. On v2.40 the payload doesn't run and the Cat just shows the disk's
document (for the slideshow, its Forth source). Use `--romset 174`:

```sh
./catemu --romset 174 --wp -d slideshow.edsk -d slideshow_2.edsk
```

When the Mac with the blinking question mark appears, press **F9** to eject
the first disk, then **F9** again to insert the second. UNDO ends the slideshow.
`--wp` keeps the downloaded images from being modified.

Supported formats:

- **Extended CPC DSK (`.edsk`)**: the format Greaseweazle and the catbox
  tools use for real Cat disks. Read and write. Sector IDs, physical order
  and CRC-error flags are all kept.
- **Plain CPC DSK**: read only.
- **Raw `.img`** (409600 bytes = 80 tracks × 10 × 512): read and write.

Changes are written back to the image when the Cat switches the drive
motor off, on eject (**F9**; pressing it again inserts the next `-d` disk)
and on exit.

You can get real Cat disks from
[catbox](https://github.com/classilla/catbox) (`examples/*/*.edsk`) or by
imaging your own with a Greaseweazle.

### How the drive is emulated (and what's still a guess)

The full spec, with sources, is in [`docs/floppy-spec.md`](docs/floppy-spec.md).
It is based on the Canon Cat Workshop Manual and MAME's notes.

**Verified against the real firmware.** With the v2.40 ROM, the Cat's own
diagnostics format a blank disk and then pass FDD Check, both read-only and
write-before-read, over all 80 tracks with no errors (`make romtest`).

What the Workshop Manual confirms:
- Gate Array 3 runs off the CPU clock and only drives the drive lines and
  separates read data into clock and data bits. The CPU moves every byte
  itself, with interrupts masked. There's no DMA and no floppy interrupt.
- GA3 has six drive outputs (select, motor, step, direction, side, write
  gate) and four drive inputs (READY, write protect, track 0, index). So
  control bits 0 and 2 and status bits 6 and 7 are internal to GA3.
- The disk spins at 300 rpm (an index pulse every 200 ms) and READY comes
  about 0.5 s after the motor starts. Inserting a disk while the motor runs
  restarts that wait.

What the ROM's own floppy driver shows (disassembly addresses are in the spec):
- Status bits 2–5 are the raw **active-low** drive lines: b2 is **/READY**
  (0 = ready).
- Status b6 is **sync found**. Writing the control register with bit 0 = 0
  arms the search; b6 sets when the next sync mark passes the head.
- A byte takes exactly **160 CPU cycles** (6240 bytes per track). Writes
  aren't polled: the ROM times them by instruction counts, and GA3's write
  byte clock starts when the write gate goes on.
- The ROM writes a sync mark (A1/C2 with a missing clock) by reading the
  data register right after writing the byte.

Timing is exact to the CPU cycle. `fd.drd` returns the byte-aligned byte under
the head; status bit 7 is set when a new byte has arrived since the last data
access. Control bit 2 is set at reset and never changes; its purpose is still
unknown. With `--log-fdc`, every change of control bits 0 and 2 is logged with
the track position and the bytes around it.

`--log-fdc` also reports any access that breaks the drive's timing limits
(direction set less than 10 µs before a step, write gate within 21 ms of a
step, a step within 1 ms of the write gate turning off, reads while the
head settles). The real firmware respects these limits, so a TIMING line
means the emulated timing is off. The ROM's diagnostics produce none.

`make romtest` runs the ROM's own floppy diagnostics with a script; see
[`scripts/README.md`](scripts/README.md).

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
| *emulator:* eject / insert next disk | F9 |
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
- a scripted run (`--script`)

The floppy tests use a real Cat disk image and check:
- spin-up and READY (500 ms, restarted by inserting a disk, dropped when
  deselected)
- the timing-limit warnings and `--fdc-settle`
- index pulses (5 per second)
- seeking
- reading, writing and formatting through the registers
- save-and-reload round trips
- a 68000 polling loop reading a sector at full CPU speed

Debugging aids:
- `--trace N` disassembles the first N instructions.
- `--script FILE` replays timed key presses, screenshots, eject/insert
  (see [`scripts/README.md`](scripts/README.md)).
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
- floppy drive with eDSK/.img images, passing the ROM's own format and
  FDD Check diagnostics

Known issue: self-diagnosis flags SV ROM1 and SV ROM2 checksums because the
empty spelling-ROM sockets mirror ROM0 instead of reading as empty.

Next, in order of usefulness:

1. **Load and save real Cat documents.** The diagnostics pass; next, load
   a catbox disk (`-d catterm.edsk`) in the editor and save one back.
   The editor's disk code is Forth, not the diagnostic driver, so watch
   `--log-fdc` for TIMING lines.
2. **Watchdog / NMI.** The watchdog counter at 850000 is modelled, but it
   never fires.
3. **Printer.** Centronics data at 800004 and /ACK through DUART IP1. Could
   write to a file.
4. **Serial input.** Hook stdin or a TCP socket to `duart_receive()` for a
   two-way Forth console (catbox's `sendfile` and catterm expect this).
5. **Modem and DTMF** (AMI S35213 at 820000; S2579 tones on DUART OP4-7).
