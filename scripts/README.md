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
| `eject` / `insert` | | remove / re-insert the `-d` disk |
| `quit` | | stop (the disk and SVRAM are saved) |

Keys are SDL key names (`Space`, `Return`, `Left Alt`, `6`, `F1`, ...) or the
Cat names `LEAP-LEFT`, `LEAP-RIGHT`, `USE-FRONT`, `UNDO`, `ERASE`, `PAGE`.

## Scripts

All three run with `make romtest` (they need the real ROMs in `roms/`).

- `diag-fdd-check.script`: the floppy acceptance test from
  `docs/floppy-spec.md` section 8: self diagnosis, Format Disk, then FDD
  Check (read-only and write-before-read). Timed for the v2.40 ROM.
- `editor-save.script` and `editor-load.script`: the editor save-and-load
  test, driven by `tests/editor-save-load.sh` on v2.40 and v1.74. The first
  types a sentence on a fresh Cat with a blank disk and presses DISK
  (USE FRONT + L). The second starts a fresh Cat with that disk (the
  document loads at power-on), adds a sentence and presses DISK again. The
  shell script then checks the disk image for the text.

`type` sends Shift a frame before each capital letter: the Cat ignores a
Shift that arrives in the same keyboard scan as the key. Leading spaces in
`type` text are dropped; use `tap Space`.
