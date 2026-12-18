# Canon Cat watchdog and NMI: implementation spec

How catemu (and later the MiSTer core) implements the Cat's watchdog timer, its NMI and the
power-fail flag. Based on MAME `src/mame/canon/cat.cpp`, the v2.40 and v1.74 system ROMs, and
measurements of the real ROMs running in catemu.

Sources are tagged like `docs/floppy-spec.md`:

- **[MAME]**: MAME driver notes.
- **[ROM a]**: the v2.40 system ROM (disassembly address `a`), confirmed by running it in catemu.
- **[Measured]**: counted in catemu while running the real ROMs.
- **[Model]**: an assumption in catemu that nothing public confirms yet.

---

## 1. Registers and signals

| Address | Access | Contents |
|---|---|---|
| **840000** (GA2 output port) | write | **bit 3 = 1 kicks the watchdog** (clears its counter). Bit 2 video enable, bit 4 invert, other bits the phone relays [MAME]. The ROM writes the low byte (840001); the 68000 puts a byte on both halves of the bus, so either byte works |
| **850000** high byte | read | bit 0 = **PFAIL**: 1 = Vcc is 5 V, 0 = power failing, don't write SVRAM (MB3771 comparator) [MAME, ROM 0x3C480] |
| **850001** low byte | read | the **watchdog counter** [MAME]. Nothing in either ROM reads it [ROM] |
| /NMI | to the 68000 IPL lines as level 7 | driven by the watchdog. Level 7 is edge-triggered and can't be masked, so it gets in with SR = 0x2700 |

The counter counts **KTOBF** ticks: GA2's 16-bit counter at 9.984 MHz rolls over every 65536 counts,
which is 32768 CPU cycles or **6.564 ms** (older catemu notes said 6.5536 ms, which would need a 5 MHz CPU). The same tick toggles DUART IP2 (the keyboard-scan interrupt)
and advances the 6 ms counter at 830000 [MAME]. MAME notes the counter is "<9 bits wide" and
reads it as 8 bits.

## 2. What the ROM does

**Kicks.**
- The DUART interrupt handler (level 1, v2.40 0x2224) scans the keyboard on every KTOBF tick. Every
  third tick it also does its timer housekeeping and kicks the watchdog (0x2632–0x2692). While
  interrupts are being serviced, the counter never gets past about 3 [ROM].
- Code that runs with interrupts masked kicks for itself. Examples are the ROM checksum loops at
  power-on (0x7EF4, 0x7F0E) and the shadowed output-port writes (0x27F6) [ROM].

**The NMI handler** (v2.40 0x839A, v1.74 0x32168; vector 31 at 0x7C) [ROM]:
1. It saves SR, A0–A7 and D0–D7 to 407600–40763F.
2. It kicks the watchdog straight away, rewriting the output port with bit 3 set.
3. It saves state for a post-mortem: 13 bytes of the I/O shadow, the format ID $3326, a ROM checksum
   and a marker of $FFFFFFFF at 407700.
4. It reads the keyboard with all rows selected. One key combination (column byte $DF) jumps to the
   **cold start** (0x8174). Another ($FD) sets a flag. Otherwise it **restarts the editor** (0x8366)
   with new stacks, keeping the document in DRAM.

So the watchdog catches a Cat whose interrupts have stopped. That covers IRQs masked too long, a
halted or stopped CPU, and runaway code. An endless loop with interrupts still enabled is **not**
caught, because the interrupt handler keeps kicking.

**PFAIL.** Before writing SVRAM, the ROM waits for 850000 bit 0 = 1 (0x3C480, 0x3C4D0, 0x3C5DC).

## 3. The trip point

Nothing public documents it. MAME's to-do list guesses "3, 7 or F", but the ROM rules those out:

| Code path | Longest gap between kicks [Measured] |
|---|---|
| Normal power-on (v2.40, v2.40r) / v1.74 | 24 / 21 ticks (158 ms) |
| Power-on with the diagnostic switch set | **84 ticks (551 ms)**: includes a 466 ms beep loop at 0x822A with interrupts masked and no kick |
| Editor typing, disk save/load (format included) | 45 ticks |
| Printing, serial, catbox boot disks | 24 ticks |
| Running in the editor | ≤ 3 ticks (the interrupt handler kicks) |

With any limit up to 84, the Cat's own self-diagnosis would set off the NMI at power-on. catemu
therefore fires at **128 ticks (840 ms)**, when bit 7 of the 8-bit counter sets [Model]. That's the
natural decode of an 8-bit counter and leaves a 50% margin over the worst case. `--wdt-ticks N`
changes the limit (1–255), and `--wdt-ticks 0` turns the watchdog off.

## 4. The model (catemu)

- On every KTOBF tick: `counter++` (8 bits, wraps).
- A write to 840000 with bit 3 set clears the counter.
- **/NMI = (counter ≥ limit)**. It stays low until the next kick, so one hang gives one NMI (level 7
  is edge-triggered). If nothing kicks, the counter wraps and the NMI fires again 256 ticks later.
- The CPU's interrupt level is `/NMI ? 7 : DUART IRQ ? 1 : 0`, all autovectored.
- Reset clears the counter and releases /NMI. PFAIL always reads 1 (power good).
- `--log-wdt` reports each NMI (tick count and PC). At exit, catemu prints how many times the
  watchdog fired, if it fired at all.
- The `--script` action `hang` simulates a crash: it masks interrupts and stops the CPU (as
  `STOP #$2700` would), so only the NMI can recover it.

## 5. Verification

- `make test` runs `tests/wdtest` with a synthetic ROM (`tests/wdtest.s`, not Canon code). It checks
  for no NMI while the ROM kicks, an NMI 128 ticks into a hang with SR = 0x2700, and the 850000/850001
  values seen by the handler. It also checks one NMI per hang, that `--wdt-ticks` works (including 0
  = off), and that reset releases /NMI.
- `make romtest` runs `tests/watchdog-romtest.sh` on v2.40 and v1.74 with
  `scripts/watchdog-recovery.script`. It types text, crashes the CPU and expects exactly one NMI. The
  ROM restarts the editor, more text is typed, and DISK saves both to a blank disk, which must hold
  "Watchdog survivor.Still typing.".
- All the other romtest runs use `--log-wdt`, and the watchdog never fires in any of them.

## 6. Notes for the MiSTer core

- GA2: an 8-bit counter clocked by the KTOBF terminal count (the same strobe that toggles IP2 and
  advances 830000). Clear it synchronously on a write to 840000 with D3 = 1. Drive /NMI from
  `counter[7]` (or a compare register, if the limit is ever found to differ).
- Feed /NMI into fx68k's IPL encoder as level 7 above the DUART's level 1, with VPA for the
  autovector.
- PFAIL: tie 850000 bit 8 high, or take it from a real supply monitor if the board has one.
- To compare with catemu, trace kicks (writes to 840000 with bit 3 set) and NMI entry with CPU cycle
  times. `--log-wdt` gives the NMI tick count and PC.

## 7. Open questions

- **The real trip point.** It's anything from 85 to 255 ticks. A scope on a real Cat's /NMI line
  (68000 pin 23–25 IPL decode) with interrupts masked would settle it.
- **Does the watchdog also pull /RESET?** MAME says "maybe". The ROM's NMI handler doesn't
  expect a reset to follow, since it restarts the editor itself, so catemu models NMI only.
- **What the NMI handler's two key checks mean** ($DF cold start, $FD flag at 410B78), and which
  physical keys they are.
