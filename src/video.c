/*
 * Gate Array 1 video timing registers: decoding, derived timing, beam
 * position, and --log-video. See video.h and docs/video-spec.md.
 */
#include <stdio.h>
#include <string.h>
#include "video.h"
#include "cat.h"

ga1_t ga1;

static uint64_t programmed_at;      /* CPU cycle of the write that completed the timing */
static int last_enable = -1, last_invert = -1;

#define GA1_TIMING_REGS ((1u << GA1_VSE) | (1u << GA1_VST) | (1u << GA1_VSS) | (1u << GA1_VDE) | \
                         (1u << GA1_HSE) | (1u << GA1_HST) | (1u << GA1_HSS) | (1u << GA1_VOC))

static const char *const names[16] = {
    "VSE", "VST", "VSS", "VDE", "reg4", "reg5", "reg6", "reg7",
    "HSE", "HST", "HSS", "VOC", "reg12", "reg13", "reg14", "reg15"
};

const char *ga1_reg_name(int reg) { return names[reg & 15]; }

void ga1_reset(void)
{
    int log = ga1.log;
    memset(&ga1, 0, sizeof ga1);
    ga1.log = log;
    programmed_at = 0;
    last_enable = last_invert = -1;
}

void video_timing(video_timing_t *t)
{
    memset(t, 0, sizeof *t);
    t->valid = (ga1.written & GA1_TIMING_REGS) == GA1_TIMING_REGS;

    /* Horizontal, in characters. The counter runs 0..HSE. The display lags
     * the counter by one character (GA2 loads a word, then shifts it out), so
     * the CRT sees: display, front porch, sync from HSS to HST, back porch.
     * This model reproduces the Workshop Manual's 84 / 2 / 10 / 8 exactly. */
    t->h_total   = ga1.reg[GA1_HSE] + 1;
    t->h_display = VIDEO_H_DISPLAY;
    t->h_front   = ga1.reg[GA1_HSS] - 1 - VIDEO_H_DISPLAY;
    t->h_sync    = ga1.reg[GA1_HST] - ga1.reg[GA1_HSS];
    t->h_back    = t->h_total - t->h_display - t->h_front - t->h_sync;

    /* Vertical, in lines: 9-bit values with bit 8 implied. Lines 0..VSE-1. */
    t->v_total   = ga1.reg[GA1_VSE] + 256;
    t->v_display = ga1.reg[GA1_VDE] + 256;
    t->v_front   = ga1.reg[GA1_VSS] - ga1.reg[GA1_VDE];
    t->v_sync    = ga1.reg[GA1_VST] - ga1.reg[GA1_VSS];
    t->v_back    = t->v_total - t->v_display - t->v_front - t->v_sync;

    t->voc = ga1.reg[GA1_VOC];
    t->dot_hz = CAT_XTAL;
    if (t->h_total > 0 && t->v_total > 0) {
        t->h_hz = t->dot_hz / (t->h_total * VIDEO_DOTS_PER_CHAR);
        t->v_hz = t->h_hz / t->v_total;
        t->cpu_per_line = (long)t->h_total * VIDEO_CPU_PER_CHAR;
        t->cpu_per_frame = t->cpu_per_line * t->v_total;
    }
}

int video_beam(uint64_t now, uint64_t *frame, int *line, int *chr)
{
    video_timing_t t;
    uint64_t e, in;
    video_timing(&t);
    if (!t.valid || t.cpu_per_frame <= 0 || now < programmed_at) return 0;
    e = now - programmed_at;
    in = e % (uint64_t)t.cpu_per_frame;
    if (frame) *frame = e / (uint64_t)t.cpu_per_frame;
    if (line) *line = (int)(in / (uint64_t)t.cpu_per_line);
    if (chr) *chr = (int)(in % (uint64_t)t.cpu_per_line) / VIDEO_CPU_PER_CHAR;
    return 1;
}

static void print_beam(uint64_t now)
{
    uint64_t f;
    int l, c;
    if (video_beam(now, &f, &l, &c))
        fprintf(stderr, " (frame %llu line %d char %d)", (unsigned long long)f, l, c);
}

void video_print_timing(const video_timing_t *t)
{
    if (!t->valid) {
        fprintf(stderr, "[video] GA1 timing not fully programmed (registers written: %04X)\n",
                ga1.written);
        return;
    }
    fprintf(stderr,
        "[video] GA1 timing: %d x %d dots, dot clock %.3f MHz\n"
        "[video]   horizontal: %d chars = %d display + %d front porch + %d sync + %d back porch;"
        " %.3f kHz, %.2f us\n"
        "[video]   vertical:   %d lines = %d display + %d front porch + %d sync + %d back porch;"
        " %.3f Hz, %.3f ms\n"
        "[video]   VOC 0x%02X; %ld CPU cycles per line, %ld per frame\n",
        t->h_display * VIDEO_DOTS_PER_CHAR, t->v_display, t->dot_hz / 1e6,
        t->h_total, t->h_display, t->h_front, t->h_sync, t->h_back,
        t->h_hz / 1e3, 1e6 / t->h_hz,
        t->v_total, t->v_display, t->v_front, t->v_sync, t->v_back,
        t->v_hz, 1e3 / t->v_hz,
        t->voc, t->cpu_per_line, t->cpu_per_frame);
    if (t->h_display * VIDEO_DOTS_PER_CHAR != CAT_SCREEN_W || t->v_display != CAT_SCREEN_H)
        fprintf(stderr, "[video]   note: catemu always shows %dx%d from 400000\n",
                CAT_SCREEN_W, CAT_SCREEN_H);
}

void ga1_write(uint32_t addr, uint64_t now)
{
    int reg = (int)(addr >> 15) & 15;
    uint8_t val = (uint8_t)(addr >> 1);
    int was_valid = (ga1.written & GA1_TIMING_REGS) == GA1_TIMING_REGS;
    int changed = !(ga1.written & (1u << reg)) || ga1.reg[reg] != val;

    ga1.reg[reg] = val;
    ga1.written |= (uint16_t)(1u << reg);

    if (ga1.log) {
        fprintf(stderr, "[video] %10.6fs GA1 write %06X: %s = 0x%02X (%d%s)",
                now / CAT_CPU_HZ, addr & 0xffffff, ga1_reg_name(reg), val,
                reg < 4 ? val + 256 : val, reg < 4 ? ", +256" : "");
        if (addr & 0x7e00) fprintf(stderr, " [A14-A9 = %02X, meaning unknown]", (addr >> 9) & 0x3f);
        fprintf(stderr, "\n");
    }
    if ((ga1.written & GA1_TIMING_REGS) == GA1_TIMING_REGS && (changed || !was_valid)
        && ((1u << reg) & GA1_TIMING_REGS)) {
        video_timing_t t;
        programmed_at = now;            /* the beam model restarts here */
        video_timing(&t);
        if (ga1.log) video_print_timing(&t);
    }
}

void video_opr_changed(int enable, int invert, uint64_t now)
{
    if (enable == last_enable && invert == last_invert) return;
    if (ga1.log) {
        fprintf(stderr, "[video] %10.6fs GA2: video %s, invert %d", now / CAT_CPU_HZ,
                enable ? "on" : "off", invert);
        print_beam(now);
        fprintf(stderr, "\n");
    }
    last_enable = enable;
    last_invert = invert;
}
