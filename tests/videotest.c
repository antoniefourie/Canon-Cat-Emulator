/*
 * Video gate array tests (no ROM needed): GA1 register decoding through the
 * real bus code, the timing it gives, and the beam position.
 */
#include <stdio.h>
#include "cat.h"
#include "video.h"
#include "m68k.h"

static int fails;

#define CHECK(cond, ...) do { \
    if (cond) { printf("ok   "); printf(__VA_ARGS__); printf("\n"); } \
    else { printf("FAIL "); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

/* The ROM's table at 0x38EC, written with move.b as the ROM does [ROM 0x39FA]. */
static const uint32_t rom_table[] = {
    0x6500AE, 0x6480C2, 0x6400CE, 0x6180B0, 0x6100D4, 0x6080F4, 0x600120, 0x6581C0
};

int main(void)
{
    video_timing_t t;
    uint64_t f;
    int line, chr, i;

    cat_init();
    cat_reset();

    video_timing(&t);
    CHECK(!t.valid, "after reset: timing not programmed");
    CHECK(!video_beam(1000, &f, &line, &chr), "after reset: no beam position");

    for (i = 0; i < 8; i++) {
        cat.cycles = 100 + (uint64_t)i * 85;
        m68k_write_memory_8(rom_table[i], 0x00);
    }
    video_timing(&t);
    CHECK(t.valid, "ROM table: all eight registers written");
    CHECK(ga1.reg[GA1_HSS] == 87 && ga1.reg[GA1_HST] == 97 && ga1.reg[GA1_HSE] == 103,
          "horizontal registers decode from A8-A1: HSS 87, HST 97, HSE 103");
    CHECK(ga1.reg[GA1_VDE] == 0x58 && ga1.reg[GA1_VSE] == 0x90, "vertical registers: VDE 0x58, VSE 0x90");
    CHECK(t.h_total == 104 && t.h_display == 84 && t.h_front == 2 && t.h_sync == 10 && t.h_back == 8,
          "horizontal 104 = 84 + 2 + 10 + 8 characters (Workshop Manual 2-14)");
    CHECK(t.v_total == 400 && t.v_display == 344 && t.v_sync == 16,
          "vertical 400 lines, 344 displayed, 16-line sync (Workshop Manual 2-14)");
    CHECK(t.v_front == 18 && t.v_back == 22, "vertical porches from the registers: 18 + 22 (manual: 14 + 26)");
    CHECK(t.cpu_per_line == 208 && t.cpu_per_frame == 83200, "208 CPU cycles a line, 83200 a frame");
    CHECK(t.h_hz > 23999.9 && t.h_hz < 24000.1 && t.v_hz > 59.999 && t.v_hz < 60.001,
          "24.000 kHz, 60.000 Hz (%.3f kHz, %.3f Hz)", t.h_hz / 1e3, t.v_hz);
    CHECK((long)(CAT_CPU_HZ / CAT_FPS) == t.cpu_per_frame, "catemu's frame (CAT_FPS) is one video frame");

    /* the beam model starts when the last register is written */
    {
        uint64_t t0 = 100 + 7 * 85;
        CHECK(video_beam(t0, &f, &line, &chr) && f == 0 && line == 0 && chr == 0, "beam at 0,0 when programmed");
        video_beam(t0 + 208 * 10 + 2 * 5, &f, &line, &chr);
        CHECK(f == 0 && line == 10 && chr == 5, "beam: line 10, char 5");
        video_beam(t0 + 83200 * 3 + 208 * 399 + 2 * 103, &f, &line, &chr);
        CHECK(f == 3 && line == 399 && chr == 103, "beam: frame 3, last line, last char");
    }

    /* word writes, and the mirrors (A19 and A20 ignored [MAME]), decode the same way */
    m68k_write_memory_16(0x6500B0, 0x1234);
    CHECK(ga1.reg[GA1_HSS] == 88, "word write: data bus ignored, value from the address");
    m68k_write_memory_8(0x7D00AE, 0);
    CHECK(ga1.reg[GA1_HSS] == 87, "mirror: 7D00AE (A19 and A20 set) reaches HSS");

    if (fails) { printf("VIDEO TEST FAILED (%d)\n", fails); return 1; }
    printf("VIDEO TEST OK\n");
    return 0;
}
