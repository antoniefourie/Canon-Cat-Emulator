# Canon Cat video: implementation spec

How catemu (and later the MiSTer core) implements the Cat's display: Gate Array 1's timing registers,
the timing they produce, and the frame buffer. Based on the **Canon Cat Workshop Manual** (Raskin
archive "RaskinDoc062"), MAME `src/mame/canon/cat.cpp` and the v2.40 system ROM, and checked by
running the real ROMs in catemu.

Sources are tagged like `docs/floppy-spec.md`:

- **[WM p]**: Workshop Manual, printed page number.
- **[MAME]**: MAME driver notes.
- **[ROM a]**: the v2.40 system ROM (disassembly address `a`).
- **[Trace]**: seen in a catemu run with the real ROMs (`--log-video`).
- **[Model]**: an assumption in catemu that nothing public confirms yet.

---

## 0. Summary

| Question | Answer | Source |
|---|---|---|
| Picture | 672 × 344 dots, 1 bit per dot, on a 9" CRT | [WM 1-1, 2-14] |
| Picture size | **170 × 115 mm** (± 5 mm in the CRT checks, ± 2 mm adjusted), so **1.48:1** with dots about 1.32 times taller than wide | [WM 3-19 to 3-21, 4-14, 4-16] |
| Dot clock | the 19.968 MHz crystal (the manual rounds to 20 MHz) | [WM 2-6, 2-14] |
| Character | 8 dots; character clock 2.5 MHz (really 2.496 MHz) = CPU clock / 2 | [WM 2-14] |
| Line | 104 characters: 84 displayed, front porch 2, sync 10, back porch 8 | [WM 2-14], matches the registers |
| Frame | 400 lines: 344 displayed, then porches and a 16-line sync | [WM 2-14], matches the registers |
| Rates | **24.000 kHz, 60.000 Hz** with the real crystal (manual: 24.038 kHz, 60.096 Hz at 20 MHz) | [WM 2-14] + arithmetic |
| In CPU cycles | 2 a character, **208 a line, 83 200 a frame** | arithmetic |
| Who does what | GA1 makes the sync, the DRAM timing and refresh, and /LDPS; GA2 shifts the dots out and applies enable/invert | [WM 1-6, 2-6], [MAME] |
| Registers | GA1 has write-only registers, programmed **once at reset** from an 8-entry table | [ROM 0x38EC, 0x39E4], [Trace] |

MAME runs the screen at 50 Hz, and catemu did too until now. The real Cat runs at 60 Hz.

---

## 1. Hardware

```
 68000 ── writes 600000-67FFFF (address only) ──► Gate Array 1 (NH4-5001, IC30)
                                                   ├─ H/V counters → HSYNC, VSYNC
                                                   ├─ DRAM address, RAS/CAS/WE, refresh
                                                   ├─ CS V/C: high = video cycle, low = CPU cycle
                                                   └─ /LDPS: load the next video word
 DRAM (400000-) ── 16-bit word ──► Gate Array 2 ── dots at 19.968 MHz ──► CRT board
                                   (enable, invert from the output port at 840000)
```

- GA1 divides the ~20 MHz clock by four for the CPU, generates HSYNC (~24 kHz) and VSYNC (~60 Hz),
  drives the memory control signals and controls the system and video RAM. It outputs **CS V/C** to
  GA2, high during video read/write cycles and low during CPU cycles, and **/LDPS**, which loads video
  data into the parallel-to-serial converter. A 20 MHz output is the video shift clock [WM 1-6, 2-6].
- GA2 outputs ((dot XNOR invert) AND enable) to the CRT circuit [MAME].
- Two CRT boards exist, Matsushita and Gold Star. The timing chart is on the Gold Star pages
  [WM 2-14]; the Matsushita board just locks to the same sync (vertical free-run about 56 Hz,
  horizontal about 24 kHz with AFC) [WM 2-9, 2-10].

**Memory bandwidth.** A 16-dot word lasts 2 characters = 4 CPU cycles, exactly one 68000 bus cycle.
So during the displayed part of a line, video needs one DRAM access in every bus cycle. Yet the CPU
runs with no wait states (`docs/floppy-spec.md` §10). GA1 must therefore fit a video access and a CPU
access into each 4-clock bus cycle; CS V/C marks the video half.

---

## 2. GA1 registers

### Address decoding

GA1 is write-only and **ignores the data bus**: the register number and the value are both in the
address [MAME]. The ROM writes 0x00.

| Address bits | Meaning |
|---|---|
| A23–A21 = 011 | GA1 (600000–7FFFFF; A19 and A20 ignored, so 600000–67FFFF is mirrored [MAME]) |
| **A18–A15** | register number 0–15 |
| A14–A9 | always 0 in the ROM's writes; meaning unknown |
| **A8–A1** | 8-bit value |

Reads return open bus (0x2E80) [MAME].

### What the ROM writes

All three ROM sets write the same eight registers, once, 26–145 µs after reset, with `move.b`. The
values come from a table of longwords (value << 24 | address) at **0x38EC**, copied by the loop at
**0x39E4** [ROM, Trace]. Nothing else in the ROM writes GA1: not the editor, not the diagnostics, not
the screen-blank timeout [Trace].

| Reg | Name | Write to | Value | Decoded | Cat source comment [MAME] |
|---|---|---|---|---|---|
| 10 | HSS (HSYNC start) | 6500AE | 0x57 | character 87 | "HSync Start 89" |
| 9 | HST (HSYNC end) | 6480C2 | 0x61 | character 97 | "End HSync 96" |
| 8 | HSE (end of line) | 6400CE | 0x67 | last character 103 → 104 per line | "End H Line 104" |
| 3 | VDE (displayed lines) | 6180B0 | 0x58 | 0x58 + 256 = **344** | "Active Lines 344" |
| 2 | VSS (VSYNC start) | 6100D4 | 0x6A | + 256 = **362** | "VSync Start 362" |
| 1 | VST (VSYNC end) | 6080F4 | 0x7A | + 256 = **378** | "End of VSync 378" |
| 0 | VSE (end of frame) | 600120 | 0x90 | + 256 = **400** | "End of Frame 400" |
| 11 | VOC (video control) | 6581C0 | 0xE0 | unknown bits | "Video Control Normal Syncs" |

Registers 4–7 and 12–15 are never written [ROM, Trace]. MAME's table labels them unknown.

### Decoding model

The **vertical** values are 9-bit line numbers with bit 8 implied: value + 256. This reproduces every
number in the Cat source comments exactly, and the manual's 344 displayed of 400 total.

The **horizontal** values count characters, but the source comments are off by 1–2. catemu uses the
model that reproduces the **manual's timing chart exactly** [Model]:

- The counter runs 0…HSE, so a line is HSE + 1 = 104 characters.
- The picture lags the counter by one character: GA2 loads a word on /LDPS, then shifts it out during
  the next character. Characters 1…84 of the counter are displayed.
- HSYNC is active from HSS to HST − 1: 10 characters.

| Horizontal (characters) | Display | Front porch | Sync | Back porch | Total |
|---|---|---|---|---|---|
| Workshop Manual 2-14 | 84 | 2 | 10 | 8 | 104 |
| Registers, catemu's model | 84 | 87 − 1 − 84 = **2** | 97 − 87 = **10** | **8** | 103 + 1 = **104** |
| MAME's reading of the comments | | | 7 | | 104 |

| Vertical (lines) | Display | Front porch | Sync | Back porch | Total |
|---|---|---|---|---|---|
| Workshop Manual 2-14 | 344 | 14 | 16 | 26 | 400 |
| Registers, catemu's model | 344 | 362 − 344 = **18** | 378 − 362 = **16** | **22** | **400** |

The vertical sync is the same width in both, but the registers place it **4 lines later** than the
manual's chart. One of them is wrong, or the vertical counter also has an offset; see §6. The 4 lines
(166 µs) don't matter to an image, only to exactly when VSYNC fires.

The two axes end differently in this model: HSE is the *last* character (+1 for the total), VSE the
*first line not displayed again* (no +1). Both choices are fitted to the manual's totals.

### Timing in time

| | Manual (20 MHz) | Real (19.968 MHz) |
|---|---|---|
| Character | 0.4 µs | 0.4006 µs = 2 CPU cycles |
| Line | 41.6 µs, 24.038 kHz | 41.67 µs = 208 CPU cycles, **24.000 kHz** |
| Displayed part of a line | 33.6 µs | 168 CPU cycles |
| HSYNC | 4.0 µs | 20 CPU cycles |
| Frame | 16.640 ms, 60.096 Hz | 16.667 ms = 83 200 CPU cycles, **60.000 Hz** |
| VSYNC | 0.6656 ms | 16 lines = 3328 CPU cycles |

---

## 3. Frame buffer and output port

- The picture comes from DRAM at **400000**: 344 lines of **84 bytes** (42 words), no gaps, most
  significant bit = leftmost dot [MAME]. There is no start-address register among the eight the ROM
  programs. Registers 4–7 or 12–15 might hold one, but the ROM never writes them.
- **840000** (GA2 output port, write): bit 2 = video enable, bit 4 = invert (MAME: 1 = black on
  white), bit 3 = watchdog reset; other bits drive the phone relays [MAME].
- The screen-blank timeout ("Time before display goes dark" in SETUP) works through bit 2. With a disk
  in the drive, the Cat saves the document, then turns the video off; a key turns it back on [WM 2-4,
  Trace: off at 321.19 s, on again at 321.45 s after a key].

---

## 4. catemu

- **`src/video.c`** decodes every GA1 write (word or byte, any mirror) into the 16 registers and
  computes the timing in §2 from them. catemu used to drop these writes.
- **Frames are now real video frames**: `CAT_FPS` is 60, so one emulator frame is 83 200 CPU cycles,
  exactly one Cat frame. Scripts are timed in seconds and are unaffected; `--headless N` counts 60ths
  of a second, so the counts in `Makefile` and `tests/*.sh` were raised by 6/5 to cover the same time.
  `tests/videotest.c` checks that `CAT_FPS` matches the decoded frame.
- **`--log-video`** logs each GA1 write (address, register, value, decoded value), the decoded timing
  once all eight registers are set, and every change of video enable/invert at 840000 with the beam
  position:

  ```
  [video]   0.000144s GA1 write 6581C0: VOC = 0xE0 (224)
  [video] GA1 timing: 672 x 344 dots, dot clock 19.968 MHz
  [video]   horizontal: 104 chars = 84 display + 2 front porch + 10 sync + 8 back porch; 24.000 kHz, 41.67 us
  [video]   vertical:   400 lines = 344 display + 18 front porch + 16 sync + 22 back porch; 60.000 Hz, 16.667 ms
  [video]   VOC 0xE0; 208 CPU cycles per line, 83200 per frame
  [video] 321.187774s GA2: video off, invert 0 (frame 19271 line 103 char 13)
  ```

- **Beam position** (`video_beam()`): frame, line and character from the CPU cycle count, counting
  from the write that completed the timing (the VOC write, 145 µs after reset). Where the real
  counters are at that moment is unknown [Model], so compare *differences* in beam position between
  catemu and the core, or align the two on the first VSYNC.
- **Window shape**: the window opens at the CRT's 170 × 115 mm shape (672 × 455 logical, smooth
  scaling). `--wide` shows square dots instead (672 × 344, 1.95:1, sharp). Screenshots are always the
  raw 672 × 344 dots.
- **Not modelled**: the picture is still drawn whole from DRAM once per frame (no raster timing, so a
  mid-frame change of the frame buffer shows at the next frame); the registers don't change what is
  displayed (always 672 × 344 from 400000, a note is logged if they disagree); DRAM refresh and
  CS V/C interleaving cost the CPU nothing, which matches the zero-wait-state finding.

## 5. Verification

- `make test`: `tests/videotest.c` writes the ROM's table through the real bus code and checks the
  decoded registers, the timing (104 = 84 + 2 + 10 + 8; 400 lines, 344 displayed, 16-line sync;
  24.000 kHz / 60.000 Hz; 208 and 83 200 cycles), that `CAT_FPS` is one video frame, the beam
  position, word writes, and the A19/A20 mirrors.
- With the real ROMs: all three sets write the same table at reset, and only then. The whole
  `make romtest` suite (diagnostics, editor, serial, printer) passes at 60 Hz.

## 6. Notes for the MiSTer core

- **Clocks**: run the video at the 19.968 MHz dot clock (or a multiple with a clock enable). Derive
  the character enable (÷8) and the CPU enable (÷4) from the same counter, so dots, characters and
  CPU cycles keep the fixed 4 : 1 and 8 : 1 phases of the real board.
- **Implement the registers**, not fixed numbers: decode A18–A15 and A8–A1 on writes to 600000–67FFFF,
  and reset them to the ROM's values so the picture is stable before the ROM programs them. Use the
  model in §2 (H total = HSE + 1, display lags one character, V values + 256); if a real Cat ever
  shows a different alignment, only the decoder changes.
- **Sync polarity**: unknown. MAME reads VOC = 0xE0 as "both syncs enabled, positive". For the MiSTer
  scaler and HDMI the polarity is your choice; it only matters for analog output to a real monitor.
- **Aspect ratio**: set the framework's `VIDEO_ARX`/`VIDEO_ARY` to 170:115 by default, so the scaler
  shows the picture with the Cat's screen shape, with an OSD option for square dots (672:344).
- **Output**: 672 × 344 at 60 Hz, 24 kHz horizontal. Feed MiSTer's video pipeline with the real sync
  and blanking. 24 kHz suits few analog monitors directly, so analog output will usually go through
  the scandoubler or scaler.
- **DRAM**: give video one word per 4 CPU cycles during the displayed part of each line without
  stalling the CPU (§1). With block RAM or a fast enough SDRAM this is a second port or an
  interleaved slot.
- **Comparing with catemu**: run both with the same ROM and compare the cycle times of GA1 and GA2
  writes (`--log-video`), aligned on the first frame. Check the frame length is 83 200 CPU cycles.

## 7. Open questions

- The vertical sync position: registers say lines 362–377, the manual's chart says 358–373 (front
  porch 18 vs 14). Measure on a real Cat, or find a clearer copy of WM 2-14.
- The exact horizontal semantics (when the comparators fire relative to the counter, and the
  one-character display lag); the model fits the manual but isn't confirmed.
- VOC's bits, and what A14–A9 and registers 4–7 and 12–15 do (a display start address? test modes?).
- Whether a reset clears GA1. The ROM reprograms it straight away, so it only matters for the first
  145 µs.
