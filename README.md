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

`make test` also needs 68000 cross binutils to assemble its test ROMs:
`sudo apt install binutils-m68k-linux-gnu` on Linux, or
`brew install m68k-elf-binutils` on macOS. The Makefile finds either one.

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

The window always opens with the shape of the Cat's own screen: the CRT
shows its 672 × 344 dots as a 170 × 115 mm picture (Workshop Manual 4-14
and 4-16), about 1.48:1, so the dots are taller than they are wide. catemu
stretches the picture vertically to match, with smooth scaling. `--wide`
shows the dots square instead, which makes the picture wider (1.95:1) and
pixel-sharp. Screenshots (F12, `--screenshot`, script `shot`) are always
the raw 672 × 344 dots.

```sh
./catemu                 # uses ./roms and saves SVRAM to ./cat.nv
./catemu --wide          # square dots: a wide 1.95:1 picture
./catemu -s 1            # half-size window
./catemu --diag          # boot with the diagnostic switch set
./catemu --ram 256       # 256 KB like a Cat as sold (384 with the option; 512 default)
./catemu -d work.edsk    # with a disk in the drive
```

## Disks

The `disks/` folder has real Cat disks to try, all from
[catbox](https://github.com/classilla/catbox) (BSD licence). They are all
**bootable disks and need the v1.74 ROM** (see below):

| Image | What it does |
|---|---|
| `disks/raskin.edsk` | shows a picture of Jef Raskin, then (after a key) his Wikipedia article as a read-only Cat document |
| `disks/catterm.edsk` | catterm, a simple serial terminal (see "Serial port" below) |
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

## Serial port

The Cat's rear RS-232 port (DUART channel A) can be connected to your
computer in three ways:

```sh
./catemu --serial pty          # a pseudo-terminal; catemu prints its path,
                               #   e.g. /dev/ttys005
./catemu --serial tcp:2323     # listen on 127.0.0.1:2323 (nc localhost 2323)
./catemu --serial stdin        # this terminal, or a file piped in
```

With `pty`, use the printed path like a real serial port, for example
`screen /dev/ttys005 9600`, or catbox's
`sendfile /dev/ttys005 9600 file.txt 1,10`. Without `--serial`, what the Cat
sends is printed and nothing comes in.

**Set the Cat up first.** Out of the box the Cat treats its serial port as
an "Alternate Printer" and ignores incoming text. In SETUP (USE FRONT + `[`;
the screens stay up while USE FRONT is held), go to the Serial Port
Connection screen and set Connected to = SEND Command, Communications mode =
Full-duplex, Line terminator = CR/LF. Or let a script do it once for your
settings file:

```sh
./catemu --script scripts/serial-setup.script --headless 2400
./catemu --romset 174 -n cat174.nv --script scripts/serial-setup.script --headless 2400
```

Then text sent to the Cat goes into the document at the cursor, and
catterm (`disks/catterm.edsk`, v1.74) works as a terminal in both directions.

### Sending a file with catbox's `sendfile` (macOS and Linux)

You need two terminal windows: one runs catemu, the other sends the file.

1. **Build `sendfile`** once. It's a small C program in the catbox repo
   (on macOS, `xcode-select --install` first if you've never installed the
   command-line tools):
   ```sh
   git clone https://github.com/classilla/catbox.git
   cd catbox
   cc -O2 -o sendfile sendfile.c      # add -std=gnu17 if the compiler complains
   ```
2. **Set the Cat's serial port up** once per settings file (see above):
   `./catemu --script scripts/serial-setup.script --headless 2400`.
3. **Use CR/LF line endings.** Mac and Linux text files end lines with LF
   only, and the Cat runs such lines together. Convert first:
   ```sh
   perl -pe 's/\r?\n/\r\n/' myfile.txt > myfile-crlf.txt
   ```
4. **Terminal 1:** `./catemu --serial pty`. Note the path it prints, e.g.
   `serial: the Cat's RS-232 port is /dev/ttys007`. It changes every run.
   Wait for the editor, and put the cursor where the text should go.
5. **Terminal 2:**
   ```sh
   ./sendfile /dev/ttys007 9600 myfile-crlf.txt 1,10
   ```
   `9600` matches the Cat's default speed; `1,10` pauses 10 ms after every
   character, as catbox recommends for a real Cat. It ends with
   `N bytes transmitted at termination`. The text arrives at about 90
   characters a second; press DISK (Ctrl+L) afterwards to save it.

For catterm, start catemu with
`--romset 174 -n cat174.nv --serial pty -d disks/catterm.edsk` (after
running the setup script on `cat174.nv`); what you send appears on catterm's
screen. For a quick test without sendfile, run `./catemu --serial tcp:2323`
and `nc localhost 2323` in the second terminal: what you type there goes to
the Cat.

How it is emulated:
- **Real line timing.** Each byte takes the character time at the baud rate,
  data bits, parity and stop bits the Cat set in the DUART. The Cat's "9600"
  is really about 9455 baud, because its DUART clock is 3.6305 MHz instead of
  the standard 3.6864 MHz. The DUART has its real 3-byte receive FIFO plus
  shift register, with an overrun flag, and a paced transmitter.
- **The cable.** An attached host asserts CTS and DSR. The Cat turns on the
  DUART's hardware CTS flow control and won't send without CTS, so with
  `tcp:` and no client connected it holds its output.
- **Flow control.** XOFF/XON from the Cat pause and resume sending
  (`--no-xonxoff` turns this off).
- **Options.** `--serial-delay MS` adds a pause after every byte, like
  sendfile's `1,10`. `--serial-wait S` holds input until the Cat has run S
  seconds, because the ROM ignores what arrives while it boots (useful for
  piping a file in).

catbox says a real Cat drops characters unless sendfile pauses 10 ms after
each one. In catemu, 6 KB sent with no pause arrived intact, so this
difference is still unexplained.

The signals, what the ROM does, and notes for the MiSTer core are in
[`docs/serial-spec.md`](docs/serial-spec.md).

## Printer

The Cat's parallel (Centronics) port can drive an emulated printer that
writes everything it receives to a file:

```sh
./catemu --printer out.prn                   # capture the print job
./catemu --printer out.prn --printer-cps 120 # as slow as a period dot-matrix printer
./catemu --printer - --log-printer           # bytes to stdout, with a timed log on stderr
```

To print: highlight the text (LEAP to its start, then tap both LEAP keys
together) and press **USE FRONT + J** (PRINT). With only the cursor
highlighted the Cat prints nothing. **F8** puts the printer offline and back
online; the Cat waits while it is offline and carries on afterwards.

The Cat formats the page itself, so what lands in the file depends on the
printer type in SETUP (**USE FRONT + [**, three times to reach *Main Printer
Setup*, SPACE to *Printer type*, LEAP to change it, all with USE FRONT held):

- **Cat180** (the default with a fresh SVRAM): Canon printer codes.
- **Common Printer**: Epson ESC/P, the easiest to read back.
  `python3 scripts/escp2txt.py out.prn` turns it into plain text.

With *Connected to: Serial port* the job goes to the RS-232 port instead,
which goes to the `--serial` connection (or your terminal).

How it works: a write to 800004 latches the byte and strobes it. The printer
raises BUSY (DUART IP4, inverted), and when it's done pulses /ACK, which
toggles a flip-flop on DUART IP1. That interrupt makes the ROM send the next
byte. Details and the ROM evidence are in
[`docs/printer-spec.md`](docs/printer-spec.md).

## Watchdog

Gate Array 2 has a watchdog: a counter of 6.564 ms keyboard ticks that the
firmware clears by writing 840000 with bit 3 set. While interrupts are
running, the ROM's interrupt handler does this every third tick. If the Cat
stops servicing interrupts (a crash, a halted CPU, interrupts masked too
long), the counter reaches its limit and fires the 68000's NMI. The ROM's
NMI handler saves the registers and restarts the editor, keeping the
document.

```sh
./catemu --log-wdt              # report every watchdog NMI on stderr
./catemu --wdt-ticks 0          # turn the watchdog off
./catemu --wdt-ticks 200        # fire after 200 ticks instead of 128
```

The trip point isn't documented anywhere. catemu fires at 128 ticks
(840 ms), when the top bit of the 8-bit counter sets. It can't be lower than
85, because the ROM's own diagnostic power-on goes 84 ticks without a kick.
The evidence, the ROM's NMI handler and notes for the MiSTer core are in
[`docs/watchdog-spec.md`](docs/watchdog-spec.md). To try it, the `--script`
action `hang` simulates a crash (`scripts/watchdog-recovery.script`).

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
| *emulator:* printer offline / online | F8 |
| *emulator:* eject / insert next disk | F9 |
| *emulator:* reset / screenshot | F11 / F12 |

**Getting into Forth** (from the MAME notes):
1. Type `Enable Forth Language`.
2. Hold Left Alt and type `Ena`, then release.
3. Tap both Alt keys together to select the line.
4. Press Ctrl+Backspace. The Cat beeps.
5. Press Ctrl+Shift+Space, then Return. You get the `ok` prompt.

`re` returns to the editor. Anything Forth sends to the serial port
(`semit`) goes to the `--serial` connection, or is printed to your terminal.

## Layout

```
src/cat.c        memory map, gate arrays, keyboard, video, scheduler
src/duart.c      MC68681 DUART: IRQs, IP2 keyboard tick, timer/beeper, serial
src/floppy.c     drive mechanics, GA3 floppy registers, MFM tracks, eDSK/.img
src/serial.c     host side of the RS-232 port: pty, TCP, stdin; line pacing
src/printer.c    Centronics port (BUSY, /ACK flip-flop) and a printer that writes to a file
src/video.c      video gate array (GA1) timing registers, decoded timing, beam position
src/main.c       SDL front end: window, keyboard map, audio, CLI
src/m68kconf_cat.h  Musashi configuration (68000 only, trace hook)
third_party/musashi  Karl Stenerud's 68000 core (MIT licence)
tests/testrom.s  synthetic test ROM (not Canon code) + tests/selftest.c
tests/fdtest.s   68000 floppy read test ROM + tests/fdtest.c (floppy tests)
tests/prtest.c   printer port tests (BUSY/ACK handshake, DUART IP1/IP4)
tests/videotest.c  video timing register tests (decoding, timing, beam position)
tests/wdtest.s   watchdog test ROM + tests/wdtest.c (watchdog/NMI tests)
tests/disks/     catterm.edsk, a real Cat disk from catbox (BSD licence)
disks/           Cat disks to try: catterm, raskin, the slideshow pair (catbox)
docs/floppy-spec.md  floppy spec: Workshop Manual + ROM disassembly
docs/watchdog-spec.md  watchdog/NMI spec: trip-point evidence, ROM NMI handler
scripts/         --script files used by make romtest
tests/editor-save-load.sh  editor save-and-load test (make romtest)
tests/serialtest.c         DUART serial and line-pacing tests (make test)
tests/serial-romtest.sh    serial port test with the real ROMs (make romtest)
tests/watchdog-romtest.sh  watchdog crash-recovery test with the real ROMs (make romtest)
roms/            the three MAME ROM sets
```

How a frame runs: a catemu frame is one Cat video frame, 1/60 s or 83200
CPU cycles (400 lines of 104 eight-dot characters at 19.968 MHz; see
[`docs/video-spec.md`](docs/video-spec.md)). `--headless N` counts these
frames. `main.c` runs the CPU one audio sample at a time
(~113 cycles) so the beeper can be sampled. `cat_run()` advances the DUART
timer and fires the gate-array "KTOBF" tick every 32768 CPU cycles
(6.564 ms). Each tick toggles DUART IP2, and the resulting level-1
interrupt is what makes the firmware scan the keyboard.

## Testing

`make test` needs 68000 cross binutils (`binutils-m68k-linux-gnu` on Linux,
`m68k-elf-binutils` on macOS). It assembles three tiny test ROMs.

The machine tests check:
- boot from the reset vectors
- video
- serial output
- the keyboard matrix
- the interrupt rate (~152/s)
- the empty spelling-ROM sockets (read 00) and `--ram` (rows that aren't
  fitted read open bus)
- the beeper frequency (~1 kHz)
- a scripted run (`--script`)

The serial tests check:
- the baud rate and character time (8N1 at the Cat's "9600" = 1.06 ms)
- the receive FIFO, shift register and overrun flag
- transmitter timing (TxRDY, TxEMT) and CTS flow control
- the host-side pacing, `--serial-delay` and XON/XOFF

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

The watchdog tests check:
- no NMI while the program kicks the watchdog
- an NMI 128 ticks into a hang, even with interrupts masked
- what the NMI handler reads at 850000 (PFAIL and the counter)
- one NMI per hang, `--wdt-ticks`, `--wdt-ticks 0` and reset

`make romtest` uses the real ROMs:
- **Diagnostics (v2.40):** boots with the diagnostic switch set and runs the
  ROM's own Format Disk and FDD Check (read-only, then write-before-read).
  Check the screenshots for `Pass:` counts and no `Error:` lines.
- **Editor save and load (v2.40 and v1.74), checked automatically:** on a
  fresh Cat with a blank disk, type a sentence and press DISK (the Cat
  formats the disk and saves). Then start another fresh Cat with that
  disk: the document loads at power-on, a second sentence is added and
  DISK saves over the document. The test passes when both sentences are
  on the disk, in a row. It runs again on v2.40 with `--ram 256`, a stock Cat.
- **Printer, checked automatically (v2.40):** a highlighted line printed with
  the default Cat180 type (the printer goes offline for 1.5 s halfway), then
  again with Common Printer chosen in SETUP. Both captures must hold the text.
- **Serial port, checked automatically:** on v2.40, set the port up in
  SETUP, send a sentence over RS-232 and save; the sentence must be on the
  disk. On v1.74, catterm must send what's typed on the Cat out of the
  serial port.
- **Watchdog, checked automatically (v2.40 and v1.74):** type a sentence,
  crash the CPU (script `hang`), and expect exactly one NMI. The ROM
  restarts the editor; more text is typed and saved, and both must be on
  the disk. Every romtest run uses `--log-wdt`, so an unexpected NMI shows
  up in the logs.

Screenshots and the `--log-fdc` traces go to `tests/build/`.

The printer tests check the BUSY and /ACK handshake through the 800004
register: the IP1 toggle and its DUART interrupt, lost strobes,
offline/online, and the output file. `make romtest` also prints from the real
ROM (Cat180, and Common Printer chosen in SETUP) and checks the captured text.

Debugging aids:
- `--trace N` disassembles the first N instructions.
- `--script FILE` replays timed key presses, screenshots, eject/insert
  (see [`scripts/README.md`](scripts/README.md)).
- `--log-io` reports I/O the emulator doesn't handle yet.
- `--log-wdt` reports each watchdog NMI with the tick count and PC; the
  script action `hang` crashes the CPU on purpose.
- `--log-video` logs the video gate array programming, the timing it gives
  (24.000 kHz, 60.000 Hz) and video on/off with the beam position, for
  comparing with the MiSTer core.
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
- RS-232 port in both directions (pty, TCP or stdin), with real line
  timing and CTS/XON-XOFF flow control; catbox's `sendfile` and catterm work
- floppy drive with eDSK/.img images, passing the ROM's own format and
  FDD Check diagnostics
- catbox's bootable disks on the v1.74 ROM: the two-disk slideshow and the
  Raskin picture disk
- saving and loading documents in the editor (USE FRONT + L), on v2.40 and
  v1.74
- `--script` for scripted runs; `make romtest`
- parallel printer: captures print jobs to a file, with the real BUSY/ACK
  handshake (all three ROM sets)
- video timing: the gate array registers are decoded and match the Workshop
  Manual's timing chart; catemu runs at the Cat's real 60 Hz
- watchdog/NMI: a crash fires the NMI after 840 ms and the ROM recovers the
  editor with the document intact (v2.40 and v1.74)
- self-diagnosis passes every ROM checksum: the empty spelling-ROM sockets
  (SV ROM1, SV ROM2) read 00
- `--ram 256|384|512`: the RAM a Cat was sold with (256 KB), with the 128 KB
  option, or the 512 KB maximum (the default); self-diagnosis shows the rows
  that are missing

CPU timing: catemu uses zero memory wait states with Musashi's per-instruction
timing, on purpose. The ROM's cycle-counted floppy loops show the real Cat has
no wait states, and the MiSTer core will get bus-cycle timing from fx68k. See
the decision in [`memory.md`](memory.md) and
[`docs/floppy-spec.md`](docs/floppy-spec.md) §10.

Next, in order of usefulness:

1. **Modem and DTMF** (AMI S35213 at 820000; S2579 tones on DUART OP4-7).
