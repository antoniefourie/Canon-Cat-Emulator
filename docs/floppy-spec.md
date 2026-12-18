# Canon Cat floppy subsystem: implementation spec

How catemu (and later the MiSTer core) should implement the Cat's floppy drive and the
Gate Array #3 floppy controller. Based on the **Canon Cat Workshop Manual** (Canon service
manual, Raskin archive scan "RaskinDoc062", 185 pages), cross-checked against MAME
`src/mame/canon/cat.cpp` and the current `src/floppy.c`.

Each fact is tagged with its source:

- **[WM p]**: Workshop Manual, printed page number (e.g. [WM 3-42]).
- **[MAME]**: MAME driver notes (verified there against the Cat firmware).
- **[catbox]**: real disk images imaged with Greaseweazle.
- **[ROM a]**: read from the v2.40 system ROM's own floppy driver (disassembly address `a`), and
  confirmed by running the ROM's diagnostics in catemu.
- **[Model]**: an assumption in catemu that nothing public confirms yet.

---

## 0. Verified against the real ROM (2026-12-01)

With the v2.40 ROMs from `roms/`, catemu boots to the editor and passes the ROM's own floppy
diagnostics (`make romtest`):

- **Format Disk** formats a blank image: 80 tracks, no errors.
- **FDD Check, read only**: 4 passes over all 80 tracks × 10 sectors, no errors.
- **FDD Check, write before read**: 2 passes, no errors (over a million bytes written and read
  back).

Getting there needed five corrections that came from disassembling the ROM's driver
(`0x658`–`0x9A0`, sector loop `0x1588`). Earlier sections of this spec and MAME's notes had these
wrong or unknown:

| # | Fact | Evidence |
|---|---|---|
| 1 | `fd.status` **b2 is /READY, active low** (0 = ready). MAME's "b2 READY" is the name, not the polarity. Bits 2–5 are all the raw active-low drive lines. | Every seek, format and transfer aborts when b2 reads 1 [ROM 0xD5C, 0xE40, 0x1178, 0x12CC]; the Forth status words return true when the bit is 0 [ROM 0x1940–0x198E]; READY is active low on the drive [WM 3-12] |
| 2 | `fd.status` **b6 = sync found**. Writing `fd.cont` with **b0 = 0 arms the search** (b6 clears); b6 sets when the next sync mark passes the head. After b6, the address mark (`FE`/`FB`) arrives within 5 bytes. | `bclr #0` then wait for b6 with a timeout, then up to 5 bytes for `FE`/`FB` [ROM 0x86E–0x8A4, 0x8EE–0x924] |
| 3 | **One byte = exactly 160 CPU cycles** (bit cell = 20 CPUCKs), so **6240 bytes per revolution**, not 159.744 cycles and 6250 bytes. | The write loops are cycle-counted to exactly 160 cycles per byte [ROM 0x658, 0x6C4, 0x6F0, 0x7B4] |
| 4 | Writes are **timed by instruction counts, not polled**, and GA3's **write byte clock starts when WRITE GATE goes on**. The first write comes about 30 cycles after the gate, so the phase is fixed. b7 follows the write clock while writing. | `bset #1` (gate) then the first `move.b` to `fd.dwr` a fixed number of cycles later; no status polling in the write paths [ROM 0x6A8, 0x736] |
| 5 | **Sync marks are written by reading `fd.drd` right after writing the `A1`/`C2`**. The ROM does that after every `A1` and `C2` and after no other byte. | [ROM 0x6D2, 0x75C, 0x796, 0x7FE] |

b2 of `fd.cont` is set at reset and never changes; its purpose is still unknown. b0 = 1 is never
used by the diagnostic code; catemu keeps MAME's "freeze" meaning for it and holds the sync search
off while it is set.

---

## 1. Summary of what the manual settles

| Question | Answer | Source |
|---|---|---|
| Who does the work, CPU or controller? | The CPU. GA3 only drives the drive lines and separates read data into clock and data bits. "The CPU controls data transfer between the FDD and system RAM. At this time, the CPU inhibits all interruptions." | [WM 1-7] |
| DMA or interrupts from the floppy? | Neither. GA3 has no interrupt pin. Transfers are polled with interrupts masked. | [WM 1-7, 3-42] |
| What clocks GA3's data separator? | The CPU clock (GA3 pin 31 CPUCK, 4.992 MHz). There is no separate FDC crystal. | [WM 3-42] |
| Register width and decode | 8-bit on D8–D15 only, address lines A1–A4 only, so 16 word addresses at 800000–80001E, mirrored every 32 bytes across IOCS1. Matches `cat.c` (`a & 0x1e`, high byte). | [WM 2-8, 3-42] |
| Which drive lines exist? | Outputs: DS0, MON, STEP, DIR, SIDE1, WGATE, WDATA. Inputs: READY, WRP, TRK00, INDEX, RDATA. Nothing else. | [WM 3-42] |
| Recording format | 3.5" single-sided, double density (MFM), "double-track" (80 tracks). | [WM 1-1] |
| Geometry | Tracks 0–79, sectors 0–9 (the ROM's FDD Check accepts exactly these ranges). | [WM 4-7] |
| Rotation | Index period 200 ± 3 ms (300 rpm). Index pulse 1–5 ms wide. | [WM 3-10] |
| Spin-up | READY goes active about 0.5 s after MOTOR ON. | [WM 3-9] |

**Consequence for the open bits in MAME's notes.** GA3 has exactly six drive control outputs, and
`fd.cont` has eight bits. b7 (DS0), b6 (MON), b5 (STEP), b4 (SIDE1), b3 (DIR) and b1 (WGATE)
account for all six pins. So **`fd.cont` b0 and b2 are internal GA3 controls**. They never reach
the drive. In the same way, `fd.status` has four drive inputs (b2 /READY, b3 /WRP, b4 /TRK00,
b5 /INDEX). **b6 and b7 are internal GA3 state**: b6 is "sync found" and b7 is byte ready, from
GA3's "FDD controller + counter" block [WM 2-8] (see §0).

---

## 2. Architecture

```
 68000 ──(D8–D15, A1–A4, R/W, IOCS1, CPUCK)──► Gate Array #3
                                                 ├─ FDD controller + counter
                                                 │    DS0 MON STEP DIR SIDE1 WGATE WDATA ──► µFDD (J1)
                                                 │    READY WRP TRK00 INDEX RDATA ◄─────── µFDD (J1)
                                                 ├─ Centronics interface
                                                 └─ keyboard interface
```

- The µFDD unit is a Canon drive with its own MCU (IC1, with its own crystal) and a read/write
  amplifier IC (IC2). The drive MCU generates READY, INDEX shaping and the stepper phases (ØA–ØD)
  [WM 3-15].
- RDATA from the drive is a raw MFM pulse train. GA3 separates clock and data bits, assembles
  bytes and hands them to the CPU one register read at a time [WM 1-7, 2-4].
- WDATA is a pulse train that GA3 generates from bytes the CPU writes [WM 3-12].

### Emulation level

Emulate at the **byte level**. GA3 divides CPUCK by 20 per MFM bit cell, so one byte passes the
head every **160 CPU cycles** (32.05 µs, 249.6 kbit/s) [ROM, §0]. A byte clock derived from
`cat_now()` matches the hardware's own time base exactly. Flux-level emulation is not
needed for catemu. It is an option for MiSTer if a real drive is ever attached (see §9).

---

## 3. GA3 registers (CPU view)

All registers are 8 bits wide in the **high byte** of the word. The low byte is not driven, so
return open bus or `0x80` as `cat.c` does now. Byte writes land in the high byte because the 68000
copies the byte onto both halves of the bus.

| Offset | Name | R/W | Bits |
|---|---|---|---|
| +0x00 | `fd.cont` | R/W | b7 DS0 (1 = drive selected) · b6 MON · b5 STEP · b4 SIDE1 · b3 DIR (1 = in) · b2 *internal, unknown, set at reset* · b1 WGATE · b0 *internal: a write with b0 = 0 arms the sync search* [MAME, WM 3-42, ROM] |
| +0x02 | keyboard strobe | W | not floppy |
| +0x04 | Centronics data | W | not floppy |
| +0x06 | `fd.drd` / `fd.dwr` | R/W | data byte [MAME] |
| +0x08 | `fd.status` | R | b7 byte ready · b6 sync found · b5 /INDEX · b4 /TRK00 · b3 /WRP (1 = writable) · b2 **/READY (0 = ready)** [MAME, WM 3-42, ROM] |
| +0x0A | keyboard / DIP read | R | not floppy |
| +0x0E | printer / LED control, LOW BATT | R/W | not floppy |

GA3 pin directions [WM 3-42]: SIDE1 O (63), READY I (62), WRP I (61), RDATA I (60),
WGATE O (59), TRK00 I (58), STEP O (57), WDATA O (56), MON O (55), DIR O (54), DS0 O (53),
INDEX I (52).

There is only **one** drive select pin (DS0). The Cat has no second-drive select, so with b7 = 0
the drive is simply deselected. Status reads then show every drive line inactive (high):
/READY = 1, /WRP = 1, /TRK00 = 1, /INDEX = 1, so `floppy_status_read` returns 0x3C.

---

## 4. Drive mechanics and timing

These timings come from the drive check waveforms [WM 3-9 to 3-13]. The **Action** column says what catemu
should do. They are reported as `--log-fdc` warnings, never enforced. A warning is a hint when a
disk operation fails, not an error in itself: the ROM's diagnostic driver keeps to every limit,
but the editor's Forth disk code routinely breaks some of them (DIR and STEP in the same write,
STEP 0.1 ms after WGATE off, reads 6–9 ms after a step) and still saves and loads correctly
(§8, editor test).

| Parameter | Manual | catemu now | Action |
|---|---|---|---|
| Rotation | 300 rpm, index every 200 ± 3 ms | 6240 bytes × 160 cycles = 200 ms | Done |
| Index pulse width | 1–5 ms | 62 bytes ≈ 2 ms | Keep |
| Spin-up, MOTOR ON → READY | ≈ 0.5 s | 500 ms (`FD_SPINUP_CYCLES`) | Done |
| SELECT → READY valid | ≤ 500 ns | immediate | Keep (immediate) |
| READY when deselected | inactive (follows SELECT) | /READY = 1 when b7 = 0 | Done |
| DIR setup before STEP | ≥ 10 µs | not checked | Log a warning if violated |
| STEP pulse width | ≥ 1 µs | step on the rising edge of b5 | Keep |
| TRK00 after the step onto track 0 | ≤ 4 ms | immediate | Keep |
| Head settle, last STEP → read data valid | ≤ 21 ms | immediate | Optional: return noise for 21 ms after a step; log reads during settling |
| Last STEP → WGATE on | ≥ 21 ms | not checked | Log a warning if violated |
| WGATE on → first WDATA | ≤ 8 µs | first slot gets the byte waiting in the write register | Keep |
| WGATE off → STEP or deselect | ≥ 1000 µs (tunnel erase) | not checked | Log a warning if violated |
| WGATE off → read data valid | ≤ 100 µs | immediate | Keep |
| Write protect | WRP input. The ROM refuses to write and FDD Check reports error 3 | b3 from `--wp` | Keep |
| Stepper | 4-phase (ØA–ØD), driven by the drive MCU | head ± 1 per step | Keep. The phases are internal to the drive |

### READY rules

READY is generated by the drive MCU. Model it as:

```
READY = selected (DS0) AND disk inserted AND motor on AND (now - motor_on_at >= 0.5 s)
status b2 = NOT READY   (the line is active low)
```

Ejecting the disk drops READY at once. Re-inserting a disk while the motor runs restarts the
0.5 s count, because the drive has to see the disk up to speed.

**Spindle model [Model]:** READY means the disk is at full speed, not "500 ms since MOTOR ON". The
spindle speeds up over 0.5 s while the motor runs and runs down over about 1 s when it is switched
off. So switching the motor off and straight back on keeps READY. catbox's slideshow relies on
this: its disk-swap loop turns the motor off and on again every cycle and checks READY only 180 ms
later. With a plain 500 ms timer it saw a false "disk removed" and read pictures from the boot
disk. The manual only shows the from-standstill case; the 1 s run-down time is an estimate.

---

## 5. Media format

- **Physical layout** [WM 1-1, 4-7] [catbox]: single-sided, MFM, 250 kbit/s, 80 tracks
  (0–79), 10 sectors (IDs 0–9) of 512 bytes. Raw capacity 409 600 bytes.
- **Usable capacity** [WM 1-1]: "240K (text: 180K, about 80 pages)". The difference from the raw
  400 KB is taken up by the idblock copies on track 0 and by the SV-RAM and system areas the
  firmware stores with the text (see §6). This is not a different geometry.
- **Track start** [WM 3-5]: on the alignment disk, the first data burst starts 400 ± 400 µs after
  the index edge. So the track's first bytes (gap 4a) start between 0 and 800 µs after the index,
  which is what catemu's track builder does.
- **Track 0** [catbox, MAME]: ten copies of the idblock, format ID `$3326` (earlier `$3325`).
- **Diagnostic format** [WM 4-3]: the ROM's *Format Disk* item lays down the same format as the Cat
  but **without** the Cat's ID number. Disks formatted that way are test disks, not Cat work disks.
- **Sector numbering**: Cat sector IDs are 0-based (0–9), unlike the 1-based IDs most MFM formats
  use. Generic floppy emulators often reject that, so keep the IDs exactly as stored in the image.

Image formats (no change): eDSK read/write, plain CPC DSK read-only, raw 409 600-byte `.img`
read/write.

---

## 6. Firmware behaviour to expect

- **Polled transfers with interrupts masked** [WM 1-7, 2-4]. During a sector transfer the CPU masks
  all interrupts. Do **not** queue floppy work behind interrupts. The KTOBF keyboard tick keeps
  running: the DUART latches the IP2 change and the interrupt fires once the CPU unmasks.
  catemu already does this.
- **What is saved** [WM 2-4]: a "Text save" writes system RAM data (including the text) and SV-RAM
  data to separate areas of the disk (a text area and an SV-RAM area). Loading reads the text and,
  if the setup screen asks for it, the SV-RAM settings and spelling data as well.
- **Auto-save on screen blank** [WM 2-4]: if the blank time isn't "Never", after the set idle
  time the CPU masks interrupts, writes the text to disk, then blanks the video. Expect unprompted
  disk writes after idle periods, and make sure the motor-off flush catches them.
- **No disk** [WM 4-6]: the ROM's FDD routines beep and refuse if READY never comes. They time out
  rather than hang, so an empty drive must keep /READY = 1, not leave it undefined.

---

## 7. Data path model

The manual confirms the structure (GA3 separates clock and data, the CPU polls, the counter block
exists). The ROM's driver settles the register behaviour (§0). The model catemu implements:

**Read**

1. The disk spins continuously. Byte slot = `cat_now() / 160`; position within the track =
   slot mod 6240.
2. `fd.drd` returns the byte under the head, already byte-aligned.
3. `fd.status` b7 = a new byte has arrived since the last data-register access.
4. Sync marks are stored per byte (`mark[]`). A write to `fd.cont` with b0 = 0 clears b6 and arms
   the search; b6 sets once a marked byte has passed the head. On an unformatted track b6 never
   sets, so the ROM times out with error 4.
5. While WGATE is on, reads return invalid data.

**Write**

1. On the rising edge of WGATE, GA3's write byte clock starts: write slot *k* covers
   `[gate_on + 160k, gate_on + 160(k+1))` and lands on the track slot that was under the head at
   gate-on, plus *k*.
2. Each write to `fd.dwr` loads the write register. Every write slot takes the register's current
   value, so if the CPU is late the previous byte repeats. The ROM's cycle-counted loops write one
   byte per slot at a fixed phase.
3. Reading `fd.drd` while writing marks the byte in the write register as a sync mark.
4. Writing ends on the falling edge of WGATE, MOTOR or DS0, or on a STEP pulse.
5. While writing, status b7 follows the write clock (the register is free for the next byte).

---

## 8. Verification with the ROM's own diagnostics

The Cat ROM contains a full floppy test suite [WM 4-1 to 4-11]. These are the acceptance
tests for the emulated drive, run with the real ROMs.

**Getting there**: boot with the self-diagnosis switch on (`--diag`). Self-diagnosis runs (country
code, ROM checksums, RAM, SV-RAM), then shows the **Manual Check Menu**:
`[1] Keyboard [2] CRT [3] FDD Adjustment [4] Head Cleaning [5] Format Disk [6] FDD Check`.

| Test | How | Expected | What it exercises |
|---|---|---|---|
| **[5] Format Disk** | Blank image from `--new-disk`, not write-protected, press 5 | Finishes in about 20 s with no beep | Write path, sync marks, track layout |
| **[6] FDD Check** (Step In, R) | Set Sequence = 1, Wr/Rd Mode = R, then SPACE | `Pass:` count goes up with no error line | Seeking, header search, CRC on reads |
| **[6] FDD Check** (Step In, W) | Wr/Rd Mode = W (write before read) | Same, with writes | Write and read-back across tracks 0–79 |
| **[6] FDD Check** (Step In/Out) | Sequence = 2 | Same | Long seeks between the outer and inner edges |
| **[6] FDD Check** (Fixed) | Sequence = 3, Track = n, Sector = m | Same | Single-sector loops, rotational timing |
| [6] with `--wp` | Write-protected image | No checks run (error 3 path) | WRP input |
| [6] with no disk | Eject (F9) | Error 1 | READY = 0 handling |
| [3] FDD Adjustment [4] Track 00 | Normal disk | Steps between tracks 0 and 6 continuously | Stepping, TRK00 |
| [3] [5]/[6] Modulation | Normal disk | Writes and reads `$55` on track 0 and track 79 | Write gate, full-stroke seek |
| [4] Head Cleaning | Any disk | Random seeks for 5 s, then back to the menu | Stepping |

**FDD Check error codes** [WM 4-11], printed as
`Pass: n Track: t Sector: s Error: e Type: Read|Write Error`:

| Code | Meaning | Likely emulator cause |
|---|---|---|
| 1 | No disk in drive | READY never asserted (spin-up, DS0, inserted flag) |
| 2 | Seek error | Head position or TRK00 wrong; header track number doesn't match |
| 3 | Disk write protected | WRP polarity |
| 4 | No headers found | Sync marks not seen (b6), or `FE` not within 5 bytes of the sync |
| 5 | Header CRC error | MFM track build or CRC; byte alignment |
| 6 | No data field found | Gap 2 length; data mark not reached in time |
| 7 | Data CRC error | Data bytes or CRC; write-register timing (repeated or dropped bytes) |
| 8 | Disk verify error | Written data doesn't read back the same |
| 9 | Wrong header found | Wrong sector ID or track; skew handling |

`make romtest` runs the diagnostics above from `scripts/diag-fdd-check.script`.

**Editor save and load** (2026-12-10). The editor saves and loads through its own Forth disk
code, not the diagnostic driver, so `make romtest` tests it separately on v2.40 and v1.74
(`tests/editor-save-load.sh`):

1. Fresh Cat, blank disk: type a sentence, press DISK (USE FRONT + L). The Cat formats the blank
   disk itself (about 140 KB written) and saves. Check: the sentence is in the image.
2. Fresh Cat (new SVRAM file) with that disk: the document loads at power-on. Add a sentence and
   press DISK, which saves over the document. Check: both sentences are in the image, in a row.

Both ROMs pass.

---

## 9. Changes made in catemu

All done (2026-12-01), covered by `make test` and `make romtest`:

1. **Spin-up = 500 ms.** `FD_SPINUP_CYCLES` is now 2 496 000. Inserting a disk while the motor
   runs restarts the count (`floppy_set_clock()` gives the drive the time of insertion).
2. **Comments and docs** updated for everything in this spec.
3. **Timing checks in `--log-fdc`.** Warnings for:
   - DIR changed < 10 µs before STEP
   - WGATE on < 21 ms after the last STEP
   - STEP or deselect < 1 ms after WGATE off
   - data reads < 21 ms after a STEP (once per step)

   The first five of each kind are printed; the totals are reported at motor off. The ROM's
   diagnostics produce none; the editor's disk code produces a few of each kind while working
   correctly, so the warnings are hints, not errors.
4. **b0/b2 logging.** Every change is logged with the track position, the byte under the head,
   the next byte and the last byte written.
5. **`--fdc-settle`.** Returns noise from `fd.drd` for 21 ms after a step. Off by default.
6. **Diagnostic acceptance test.** `--script FILE` replays timed key presses and screenshots;
   `scripts/diag-fdd-check.script` drives self diagnosis → Format Disk → FDD Check (read) →
   FDD Check (write before read), and `make romtest` runs it. All pass with the v2.40 ROM.
7. **From the ROM disassembly (§0):** /READY polarity, sync detection (b6 and b0), sync marks
   written by reading `fd.drd`, 160-cycle bytes and 6240-byte tracks, and a write byte clock
   that starts at WRITE GATE on.

---

## 10. Notes for the MiSTer core

- GA3's floppy block works naturally as a synchronous module on the CPU clock enable (CPUCK). The
  byte slot counter is a divide-by-160 counter on the 4.992 MHz enable (an MFM bit cell is 20
  CPU clocks, a half-cell 10). The write byte counter restarts on the WRITE GATE rising edge.
- Keep track data in SDRAM per track (6240 bytes plus a mark bitmap), loaded from the image by the
  HPS side, the same as catemu's `fd_track_t`.
- **To attach a real Cat drive** (20-pin flex J1 on the drive [WM 3-15]):

  | J1 pin | Signal | Dir (drive) |
  |---|---|---|
  | 1, 2 | +12 V | – |
  | 3, 4 | +5 V | – |
  | 5, 6, 7 | GND | – |
  | 8 / 9 | SELECT 1 / SELECT 0 (jumper JJ1 chooses which one the drive answers) | IN |
  | 10 | INDEX | OUT |
  | 11 | MOTOR ON | IN |
  | 12 | DIRECTION IN | IN |
  | 13 | STEP | IN |
  | 14 | WRITE DATA | IN |
  | 15 | WRITE GATE | IN |
  | 16 | TRACK 00 | OUT |
  | 17 | WRITE PROTECT (by elimination from the schematic) | OUT |
  | 18 | READ DATA | OUT |
  | 19 | SIDE SELECT | IN |
  | 20 | READY | OUT |

  A standard PC drive can stand in only if it gives **true READY on pin 34** instead of
  DISKCHG. Community reports from the Canon Cat group say the same.

### CPU timing and wait states (decision, 2026-12-10)

The ROM's cycle-counted write loops (§0, item 4) are also evidence about the CPU bus: they hit
exactly 160 cycles per byte only if every access is a standard 4-cycle 68000 bus cycle. Those loops
read from DRAM, use a CRC table and write to GA3, so the real Cat must run the CPU **without wait
states** on DRAM, ROM and GA3. Video fetches must use the bus cycles the 68000 leaves idle.

- **catemu:** zero wait states (matches the hardware) and Musashi's per-instruction timing (an
  access may land up to ~20 cycles early or late within an instruction; nothing on the Cat is that
  sensitive). No bus-cycle-accurate core is planned.
- **MiSTer:** fx68k is exact to the bus cycle by design. Give it zero-wait-state DRAM, ROM and GA3
  accesses and keep video DMA in the idle bus slots. Compare against catemu at instruction level,
  not cycle level.
- **Revisit** only if real-hardware behaviour or an fx68k trace shows a timing divergence nothing
  else explains.

---

## 11. Other findings in the manual (not floppy, worth checking)

- **SV-RAM is 8 KB** [WM 1-6, 4-10]. With the real ROM, catemu's self-diagnosis already reports
  `00002000`, so no change is needed.
- **SV ROM1 and SV ROM2 failed the checksum** in self-diagnosis ("True 00000000", read `005C0000`
  and `01000000`). Those reads are `0x2E × 0x20000` and `0x80 × 0x20000`: catemu filled the empty
  sockets with the open-bus pattern 2E80. The ROM's expected value for an empty socket is
  00000000, the same as MAME's zero-filled (ERASE00) region, so catemu now reads 00 there and both
  pass (fixed 2026-12-18). The even bytes of 240000–27FFFF have no socket and still read 0x2E.
- **System RAM is 256 KB as standard, plus an optional 128 KB** [WM 1-6, 4-10]. Self-diagnosis
  lists RAM banks 00–03 and 10–13 as standard, 20–23 as the option and 30–33 as not fitted.
  `--ram 256|384|512` (default 512) fits 2, 3 or 4 rows of 128 KB. Rows that aren't fitted read
  open bus and ignore writes, and self-diagnosis marks them (inverse video) (added 2026-12-18).
- The keyboard is scanned every 6.5 ms through KTOBF → DUART → IRQ [WM 2-4], which confirms what
  catemu already does.
- The self-diagnosis country code reads `80` when the test switch (D7) is high [WM 4-9]. That's
  a quick check for `--diag`.

---

## Page index (Workshop Manual)

| Topic | Printed page | PDF page |
|---|---|---|
| Specifications | 1-1 | 5 |
| Block diagram description (GA3 functions) | 1-6, 1-7 | 10, 11 |
| Memory map | 2-1 | 15 |
| Operation outline (text save/load, auto-save) | 2-4 | 18 |
| GA3 block diagram | 2-8 | 22 |
| µFDD adjustments (index burst, track, track 00) | 3-5 to 3-8 | 34–37 |
| µFDD check waveforms (rotation, index, seek, TRK00, write, read) | 3-9 to 3-13 | 38–42 |
| µFDD circuit diagram (J1 pinout) | 3-15 | 43 |
| GA3 pinout | 3-42 | 66 |
| Check programs and FDD error codes | 4-1 to 4-11 | 84–94 |
