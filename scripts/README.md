# catemu scripts

`--script FILE` replays timed actions, so the emulator can be driven without a
person at the keyboard (for example through the ROM's diagnostic menus).

One action per line: `<seconds> <command> [argument]`. Times count from power-on.
Lines starting with `#` are comments.

| Command | Argument | Effect |
|---|---|---|
| `down` / `up` | key | press / release a key |
| `tap` | key | press, then release 80 ms later |
| `type` | text | tap each character (US layout, 160 ms apart; capitals use Shift) |
| `shot` | file | write a PPM screenshot |
| `send` | text | send text to the Cat's RS-232 port (escapes: `\r` `\n` `\t` `\\`) |
| `sendfile` | file | send a file's bytes to the RS-232 port |
| `eject` | | remove the disk |
| `insert` | [file] | insert a file, or the next `-d` disk |
| `printer` | `on` / `off` | put the `--printer` printer online / offline |
| `hang` | | simulate a crash: mask interrupts and stop the CPU, so only the watchdog NMI can recover it |
| `quit` | | stop (the disk and SVRAM are saved) |

Keys are SDL key names (`Space`, `Return`, `Left Alt`, `6`, `F1`, ...) or the
Cat names `LEAP-LEFT`, `LEAP-RIGHT`, `USE-FRONT`, `UNDO`, `ERASE`, `PAGE`.

## Scripts

These run with `make romtest` (they need the real ROMs in `roms/`).

- `diag-fdd-check.script`: the floppy acceptance test from
  `docs/floppy-spec.md` section 8: self diagnosis, Format Disk, then FDD
  Check (read-only and write-before-read). Timed for the v2.40 ROM.
- `editor-save.script` and `editor-load.script`: the editor save-and-load
  test, driven by `tests/editor-save-load.sh` on v2.40 and v1.74. The first
  types a sentence on a fresh Cat with a blank disk and presses DISK
  (USE FRONT + L). The second starts a fresh Cat with that disk (the
  document loads at power-on), adds a sentence and presses DISK again. The
  shell script then checks the disk image for the text.
- `serial-setup.script`: sets the Cat's serial port up in SETUP (SEND
  Command, Full-duplex, CR/LF) and saves it in the settings file. Also useful
  on its own: `./catemu --script scripts/serial-setup.script --headless 2400`
  configures your `cat.nv` once.
- `serial-receive.script` and `catterm-serial.script`: the serial port test,
  driven by `tests/serial-romtest.sh`. On v2.40, text sent over RS-232 must
  land in the document (checked on disk after DISK). On v1.74, catterm must
  send typed text out of the serial port.
- `print-test.script`: prints a highlighted line to the parallel printer
  (default Cat180 type) at 100 characters per second, with the printer offline
  for 1.5 s halfway through. Run with `--printer FILE --printer-cps 100` and a
  fresh SVRAM; `make romtest` checks the capture.
- `print-common.script`: selects *Common Printer* (Epson ESC/P) in SETUP,
  then types and prints the line. Also part of `make romtest`.
- `escp2txt.py`: turns a Common Printer capture into plain text
  (`python3 scripts/escp2txt.py out.prn`).

`type` sends Shift a frame before each capital letter: the Cat ignores a
Shift that arrives in the same keyboard scan as the key. Leading spaces in
`type` text are dropped; use `tap Space`.
