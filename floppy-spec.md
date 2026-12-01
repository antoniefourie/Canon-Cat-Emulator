# Canon Cat floppy subsystem: implementation spec

How catemu (and later the MiSTer core) should implement the Cat's floppy drive and the
Gate Array #3 floppy controller. Based on the **Canon Cat Workshop Manual** (Canon service
manual, Raskin archive scan "RaskinDoc062", 185 pages), cross-checked against MAME
`src/mame/canon/cat.cpp` and the current `src/floppy.c`.

Each fact is tagged with its source:

- **[WM p]**: Workshop Manual, printed page number (e.g. [WM 3-42]).
- **[MAME]**: MAME driver notes (verified there against the Cat firmware).
- **[catbox]**: real disk images imaged with Greaseweazle.
- **[Model]**: an assumption in catemu that nothing public confirms yet.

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
account for all six pins. So **`fd.cont` b0 and b2 are internal GA3 controls** (for example read
sync or counter enable, or a data-register latch). They never reach the drive. In the same way,
`fd.status` has four drive inputs (b2 READY, b3 /WRP, b4 /TRK00, b5 /INDEX). **b6 and b7 are internal GA3 state**.
b7 is most likely the byte-ready flag from GA3's "FDD controller + counter" block [WM 2-8], which
supports catemu's model of b7.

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

Emulate at the **byte level**. At 250 kbit/s, one MFM byte passes the head every 32 µs
(159.744 CPU cycles at 4.992 MHz). GA3 is clocked from the CPU clock, so a per-cycle byte clock
derived from `cat_now()` matches the hardware's own time base exactly. Flux-level emulation is not
needed for catemu. It is an option for MiSTer if a real drive is ever attached (see §9).

---

## 3. GA3 registers (CPU view)

All registers are 8 bits wide in the **high byte** of the word. The low byte is not driven, so
return open bus or `0x80` as `cat.c` does now. Byte writes land in the high byte because the 68000
copies the byte onto both halves of the bus.

| Offset | Name | R/W | Bits |
|---|---|---|---|
| +0x00 | `fd.cont` | R/W | b7 DS0 (1 = drive selected) · b6 MON · b5 STEP · b4 SIDE1 · b3 DIR (1 = in) · b2 *internal, unknown* · b1 WGATE · b0 *internal, unknown* [MAME, pin count from WM 3-42] |
| +0x02 | keyboard strobe | W | not floppy |
| +0x04 | Centronics data | W | not floppy |
| +0x06 | `fd.drd` / `fd.dwr` | R/W | data byte [MAME] |
| +0x08 | `fd.status` | R | b7 *internal* (byte ready [Model]) · b6 *internal* · b5 /INDEX · b4 /TRK00 · b3 /WRP (1 = writable) · b2 READY [MAME, WM 3-42] |
| +0x0A | keyboard / DIP read | R | not floppy |
| +0x0E | printer / LED control, LOW BATT | R/W | not floppy |

GA3 pin directions [WM 3-42]: SIDE1 O (63), READY I (62), WRP I (61), RDATA I (60),
WGATE O (59), TRK00 I (58), STEP O (57), WDATA O (56), MON O (55), DIR O (54), DS0 O (53),
INDEX I (52).

There is only **one** drive select pin (DS0). The Cat has no second-drive select, so with b7 = 0
the drive is simply deselected. Status reads should then show the drive inputs inactive
(READY = 0, /TRK00 = 1, /INDEX = 1). That is what `floppy_status_read` returns now (0x30).

---

## 4. Drive mechanics and timing

These timings come from the drive check waveforms [WM 3-9 to 3-13]. The **Action** column says what catemu
should do. Most of them are best enforced as `--log-fdc` warnings rather than as failures: the
firmware should already honour them, and a violation is a sign that the emulated timing is off.

| Parameter | Manual | catemu now | Action |
|---|---|---|---|
| Rotation | 300 rpm, index every 200 ± 3 ms | 6250 bytes × 32 µs = 200 ms | Keep |
| Index pulse width | 1–5 ms | 62 bytes ≈ 2 ms | Keep |
| Spin-up, MOTOR ON → READY | ≈ 0.5 s | 250 ms (`FD_SPINUP_CYCLES`) | **Change to 500 ms (2 496 000 cycles)** |
| SELECT → READY valid | ≤ 500 ns | immediate | Keep (immediate) |
| READY when deselected | inactive (follows SELECT) | 0 when b7 = 0 | Keep |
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
```

Ejecting the disk drops READY at once. Re-inserting a disk while the motor runs should restart the
0.5 s count, because the drive has to see the disk up to speed. **[Model]**: the manual only shows
power-on and motor-on cases.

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
  rather than hang, so an empty drive must keep READY = 0, not leave it undefined.

---

## 7. Data path model

The manual confirms the structure (GA3 separates clock and data, the CPU polls, the counter block
exists) but does not document register-level byte timing. The current catemu model stays, with
the manual's evidence noted:

**Read** [Model, consistent with WM]

1. The disk spins continuously. Byte slot = `cat_now() / 159.744`. Position within the track =
   slot mod 6250.
2. `fd.drd` returns the byte under the head, already byte-aligned (sync found on the A1 marks).
3. `fd.status` b7 = a new byte has arrived since the last data-register access. This fits GA3's
   "+COUNTER" block, a bit counter that flags each completed byte.
4. While WGATE is on, reads return invalid data (the hardware gives no valid data for
   ≤ 100 µs after WGATE drops).

**Write** [Model]

1. On the rising edge of WGATE, writing starts at the current slot.
2. Each write to `fd.dwr` loads the write register. Every 32 µs slot takes the register's current
   value, so if the CPU is late the previous byte repeats. Real hardware does the same, since the
   shift register reloads from a holding register.
3. Writing ends on the falling edge of WGATE, MOTOR or DS0, or on a STEP pulse.
4. Missing-clock sync marks (A1/C2): how the firmware asks GA3 to write them is undocumented.
   **Hypothesis**: `fd.cont` b0 or b2 selects "write a mark" or "sync mode". Now that the pinout
   rules them out as drive lines, they are the only candidates. Log every b0/b2 change together
   with the data byte being written to settle this on the first real-ROM run.

**`fd.cont` b0 and b2** [Model]: these are internal GA3 controls. Candidate meanings, to check
against the real ROM's access pattern:

- b0: freeze or latch the data register (MAME's note), or "search for sync" (reset the bit counter
  and wait for A1).
- b2: write-mark mode, or read/write mode select for the separator.

Keep b0 = freeze for now. Log b2.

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
| 4 | No headers found | Sync or A1 marks not seen; status b7 or byte-ready timing |
| 5 | Header CRC error | MFM track build or CRC; byte alignment |
| 6 | No data field found | Gap 2 length; data mark not reached in time |
| 7 | Data CRC error | Data bytes or CRC; write-register timing (repeated or dropped bytes) |
| 8 | Disk verify error | Written data doesn't read back the same |
| 9 | Wrong header found | Wrong sector ID or track; skew handling |

Add these as a scripted test once the real ROMs are available, for example
`--headless` with scripted keys, or a `--script` option, plus a screenshot or a check of the
screen text.

---

## 9. Changes to make in catemu

In order:

1. **Spin-up = 500 ms.** `FD_SPINUP_CYCLES` 1 248 000 → **2 496 000**. Restart the count when a
   disk is inserted with the motor already on.
2. **Comments and docs.** Update the header of `floppy.c` and the README: b0/b2 and status b6/b7
   are *internal* GA3 functions (proved by the pin count), GA3 is clocked from CPUCK, and transfers
   are polled with interrupts masked.
3. **Timing checks in `--log-fdc`.** Warn on:
   - DIR changed < 10 µs before STEP
   - WGATE on < 21 ms after the last STEP
   - STEP or deselect < 1 ms after WGATE off
   - data reads < 21 ms after a STEP (head settling)
4. **Better b0/b2 logging.** Log every change with the slot position, the byte under the head and
   the last byte written. This is what will reveal how sync marks are written.
5. **Optional realism.** Return noise from `fd.drd` for 21 ms after a STEP. Turn it on only after the
   firmware is known to wait, so it doesn't hide other problems.
6. **Diagnostic acceptance test** (§8) once the real ROMs boot.

Nothing in the manual contradicts the image formats, the 6250-byte track, the 32 µs byte slot,
the register addresses or the status polarities catemu uses now.

---

## 10. Notes for the MiSTer core

- GA3's floppy block works naturally as a synchronous module on the CPU clock enable (CPUCK). The
  byte slot counter is a modulo-159.744 fractional counter on the 4.992 MHz enable, or an exact
  MFM bit-cell counter at 2 µs (9.984 CPU clocks) if bit-level timing is ever needed.
- Keep track data in SDRAM per track (6250 bytes plus a mark bitmap), loaded from the image by the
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

---

## 11. Other findings in the manual (not floppy, worth checking)

- **SV-RAM is 8 KB** [WM 1-6, 4-10]. The self-diagnosis SV-RAM size check expects to show
  `00002000`. catemu models 16 KB at 040000. If the firmware sizes SV-RAM by checking for a mirror,
  catemu should mirror an 8 KB array within the 16 KB window, or the diagnostic will report
  `00004000`. Check this against MAME before changing it.
- **System RAM is 256 KB as standard, plus an optional 128 KB** [WM 1-6, 4-10]. Self-diagnosis
  lists RAM banks 00–03 and 10–13 as standard, 20–23 as the option and 30–33 as not fitted. catemu
  maps 512 KB, so the diagnostic will show all 16 banks as present. This is harmless, but for
  accuracy, add a `--ram 256|384|512` option.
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
