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

The Makefile builds with `-fno-common`, which stops a harmless macOS arm64
linker warning about `__DATA,__common` alignment.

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

The `disks/` folder has real Cat disks to try, all from
[catbox](https://github.com/classilla/catbox) (BSD licence). They are all
**bootable disks and need the v1.74 ROM** (see below):

| Image | What it does |
|---|---|
| `disks/raskin.edsk` | shows a picture of Jef Raskin, then (after a key) his Wikipedia article as a read-only Cat document |
| `disks/catterm.edsk` | catterm, a simple serial terminal; it starts, but needs serial input, which catemu doesn't emulate yet |
| `disks/slideshow.edsk` + `disks/slideshow_2.edsk` | a picture slideshow: boots from the first disk, shows pictures from the second |

```sh
./catemu --romset 174 --wp -d disks/raskin.edsk
```

Use `--wp` with them so the Cat can't write to the originals.

```sh
./catemu -d mydisk.edsk          # insert an existing Cat disk image
./catemu --new-disk work.edsk    # create a blank, unformatted disk (format it on the Cat)
./catemu -d mydisk.edsk --wp     # write-protected
./catemu -d disk1.edsk -d disk2.edsk  # multi-disk set: F9 ejects, F9 again inserts the next
./catemu -d mydisk.edsk --log-fdc  # trace what the firmware does to the drive
./catemu -d mydisk.edsk --fdc-settle  # noise for 21 ms after each head step, like the real drive
```

### Bootable demo disks (catbox)

Disks made with catbox's `catcpic` tool, which includes all three in
`disks/`, carry a boot program that **only runs on the v1.74 ROM**. On v2.40
it doesn't run, and the Cat just shows the disk's document (for the
slideshow, its Forth source). Use `--romset 174`. The slideshow needs both
disks:

```sh
./catemu --romset 174 --wp -d disks/slideshow.edsk -d disks/slideshow_2.edsk
```

When the Mac with the blinking question mark appears, press **F9** to eject
the first disk, then **F9** again to insert the second. The demo waits as
long as you like for the swap. UNDO ends the slideshow. `--wp` keeps the
images from being modified.

Supported formats:

- **Extended CPC DSK (`.edsk`)**: the format Greaseweazle and the catbox
  tools use for real Cat disks. Read and write. Sector IDs, physical order
  and CRC-error flags are all kept.
- **Plain CPC DSK**: read only.
- **Raw `.img`** (409600 bytes = 80 tracks × 10 × 512): read and write.

Changes are written back to the image when the Cat switches the drive
motor off, on eject (**F9**; pressing it again inserts the next `-d` disk)
and on exit.

More disks are in catbox (`examples/*/*.edsk`), or you can image your own
with a Greaseweazle.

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
  about 0.5 s after the motor starts from standstill.

catemu models the spindle speed, not just a timer: the disk takes 0.5 s to
reach speed and about 1 s to run down after the motor stops (the run-down
time is an estimate). So switching the motor off and straight back on keeps
READY, which the slideshow's disk-swap loop depends on. A newly inserted
disk starts from standstill.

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
from the Workshop Manual (direction set less than 10 µs before a step, write
gate within 21 ms of a step, a step within 1 ms of the write gate turning off,
reads while the head settles). A TIMING line is a hint, not an error: it's
worth a look when a disk operation fails. The ROM's diagnostic driver never
triggers one, but the editor's own disk code (Forth) normally triggers a few
of each kind while saving and loading correctly, so the real firmware doesn't
keep to every datasheet minimum.

`make romtest` runs the ROM's own floppy diagnostics and an editor
save-and-load test with scripts; see [`scripts/README.md`](scripts/README.md).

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
disks/           Cat disks to try: catterm, raskin, the slideshow pair (catbox)
docs/floppy-spec.md  floppy spec: Workshop Manual + ROM disassembly
scripts/         --script files used by make romtest
tests/editor-save-load.sh  editor save-and-load test (make romtest)
roms/            the three MAME ROM sets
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
- spin-up and READY (500 ms from standstill, restarted by inserting a disk,
  dropped when deselected, kept through a quick motor off/on)
- sync detection (status bit 6) and sync marks written by reading the data
  register
- the timing-limit warnings and `--fdc-settle`
- index pulses (5 per second)
- seeking
- reading, writing and formatting through the registers
- save-and-reload round trips
- a 68000 polling loop reading a sector at full CPU speed

`make romtest` uses the real ROMs:
- **Diagnostics (v2.40):** boots with the diagnostic switch set and runs the
  ROM's own Format Disk and FDD Check (read-only, then write-before-read).
  Check the screenshots for `Pass:` counts and no `Error:` lines.
- **Editor save and load (v2.40 and v1.74), checked automatically:** on a
  fresh Cat with a blank disk, type a sentence and press DISK (the Cat
  formats the disk and saves). Then start another fresh Cat with that
  disk: the document loads at power-on, a second sentence is added and
  DISK saves over the document. The test passes when both sentences are
  on the disk, in a row.

Screenshots and the `--log-fdc` traces go to `tests/build/`.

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
- catbox's bootable disks on the v1.74 ROM: the two-disk slideshow and the
  Raskin picture disk
- saving and loading documents in the editor (USE FRONT + L), on v2.40 and
  v1.74
- `--script` for scripted runs; `make romtest`

Known issue: self-diagnosis flags SV ROM1 and SV ROM2 checksums because the
empty spelling-ROM sockets mirror ROM0 instead of reading as empty.

CPU timing: catemu uses zero memory wait states with Musashi's per-instruction
timing, on purpose. The ROM's cycle-counted floppy loops show the real Cat has
no wait states, and the MiSTer core will get bus-cycle timing from fx68k. See
the decision in [`memory.md`](memory.md) and
[`docs/floppy-spec.md`](docs/floppy-spec.md) §10.

Next, in order of usefulness:

1. **Serial input.** Hook stdin or a TCP socket to `duart_receive()` for a
   two-way Forth console. catbox's `sendfile` and `disks/catterm.edsk`
   need this.
2. **Watchdog / NMI.** The watchdog counter at 850000 is modelled, but it
   never fires.
3. **Printer.** Centronics data at 800004 and /ACK through DUART IP1. Could
   write to a file.
4. **Modem and DTMF** (AMI S35213 at 820000; S2579 tones on DUART OP4-7).
