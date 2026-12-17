/*
 * Canon Cat video: Gate Array 1 timing registers, the timing they give, and
 * the beam position for traces. See docs/video-spec.md.
 *
 * GA1 (NH4-5001, IC30) is write-only and ignores the data bus: a write to
 * 600000-67FFFF selects the register with A18-A15 and carries the value in
 * A8-A1 [MAME]. The ROM writes eight registers once at reset, from a table at
 * 0x38EC [ROM 0x39E4], with byte writes:
 *
 *   reg  name  address  value  meaning (decoded)
 *    0   VSE   600120   0x90   frame ends after line 0x90 + 256 = 400 (0-399)
 *    1   VST   6080F4   0x7A   VSYNC ends at line 378
 *    2   VSS   6100D4   0x6A   VSYNC starts at line 362
 *    3   VDE   6180B0   0x58   344 displayed lines
 *    8   HSE   6400CE   0x67   last character of a line: 103 (104 per line)
 *    9   HST   6480C2   0x61   HSYNC ends at character 97
 *   10   HSS   6500AE   0x57   HSYNC starts at character 87
 *   11   VOC   6581C0   0xE0   video control: "normal syncs"
 *
 * Vertical values are 9-bit line numbers with the top bit implied (+256);
 * horizontal values count characters of 8 dots. The dot clock is the 19.968
 * MHz crystal, so a character is 2 CPU cycles, a line 208 and a frame 83200:
 * 24.000 kHz and 60.000 Hz (the Workshop Manual's 24.038 kHz / 60.096 Hz
 * assume a round 20 MHz).
 */
#ifndef VIDEO_H
#define VIDEO_H

#include <stdint.h>

enum { GA1_VSE = 0, GA1_VST = 1, GA1_VSS = 2, GA1_VDE = 3,
       GA1_HSE = 8, GA1_HST = 9, GA1_HSS = 10, GA1_VOC = 11 };

#define VIDEO_DOTS_PER_CHAR  8
#define VIDEO_CPU_PER_CHAR   2      /* 19.968 MHz dots / 4.992 MHz CPU = 4 dots per CPU cycle */
#define VIDEO_H_DISPLAY      84     /* displayed characters (672 dots): fixed, no register [Manual 2-14] */

typedef struct {
    uint8_t  reg[16];       /* last value written to each register */
    uint16_t written;       /* bit n: register n has been written since reset */
    int      log;           /* --log-video */
} ga1_t;

extern ga1_t ga1;

/* Timing decoded from the GA1 registers, in the units the CRT sees:
 * characters (8 dots) horizontally, lines vertically. */
typedef struct {
    int valid;              /* all eight registers written */
    int h_total, h_display, h_front, h_sync, h_back;
    int v_total, v_display, v_front, v_sync, v_back;
    int voc;
    double dot_hz, h_hz, v_hz;
    long cpu_per_line, cpu_per_frame;
} video_timing_t;

void ga1_reset(void);

/* A CPU write anywhere in 600000-7FFFFF (the data bus is ignored). */
void ga1_write(uint32_t addr, uint64_t now);

/* Decode the registers (t->valid = 0 until all eight are written). */
void video_timing(video_timing_t *t);

/* Beam position at CPU cycle 'now' with the current timing, counting from
 * the moment the timing registers were last programmed [Model: the real
 * counters' phase at that moment is unknown]. Returns 0 if not programmed. */
int  video_beam(uint64_t now, uint64_t *frame, int *line, int *chr);

/* GA2 output port written: video enable and catemu's invert flag (logged on change). */
void video_opr_changed(int enable, int invert, uint64_t now);

/* Print the decoded timing (--log-video, and on request). */
void video_print_timing(const video_timing_t *t);

const char *ga1_reg_name(int reg);

#endif
