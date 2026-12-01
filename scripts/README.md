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

- `diag-fdd-check.script`: the floppy acceptance test from
  `docs/floppy-spec.md` section 8: self diagnosis, Format Disk, FDD Check.
  Run it with `make romtest` (needs the real ROMs in `roms/`). The timings are
  estimates from the Workshop Manual and still need checking against the real
  ROMs.
