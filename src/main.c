/*
 * catemu - Canon Cat emulator, SDL2 front end.
 *
 *   catemu [options]
 *     -r, --roms DIR        folder with the Cat ROMs (default: roms)
 *         --romset ID       which MAME ROM set: 240 (default if present),
 *                           240r (recompiled) or 174 (v1.74, needed by the
 *                           catbox bootable demo disks)
 *     -n, --nvram FILE      battery-backed SVRAM file (default: cat.nv)
 *     -s, --scale N         window scale (default 2)
 *         --wide            show the 672x344 dots square, a wide 1.95:1
 *                           picture. Without it the window has the Cat's own
 *                           CRT picture shape, 170 x 115 mm (1.48:1)
 *         --crt             the CRT picture shape (the default; kept so older
 *                           commands still work)
 *         --ram KB          fitted DRAM: 256 (as sold), 384 (with the 128 KB
 *                           option) or 512 (the maximum; default)
 *         --diag            boot with the diagnostic-mode switch set
 *         --trace N         disassemble the first N instructions to stderr
 *         --log-io          log unhandled I/O accesses to stderr
 *         --wdt-ticks N     fire the watchdog NMI after N ticks of 6.564 ms
 *                           with no kick (default 128 = 840 ms; 0 = never)
 *         --log-wdt         report every watchdog NMI on stderr
 *     -d, --disk FILE       insert a disk image (.edsk/.dsk or 409600-byte .img).
 *                           Give -d up to 8 times for a multi-disk set: the
 *                           first is inserted, F9 ejects, the next F9 inserts
 *                           the following disk.
 *         --new-disk FILE   create a blank (unformatted) eDSK if missing, insert it
 *         --wp              write-protect the disk
 *         --log-fdc         log floppy controller activity and drive timing
 *                           violations to stderr
 *         --fdc-settle      return noise from the data register for 21 ms
 *                           after a head step, like the real drive
 *         --serial MODE     connect the rear RS-232 port (DUART channel A):
 *                             pty       a pseudo-terminal (path printed), for
 *                                       screen, minicom or catbox sendfile
 *                             tcp:PORT  listen on 127.0.0.1:PORT (nc, telnet)
 *                             stdin     this terminal, or a file piped in
 *                           Without it, what the Cat sends is printed.
 *         --serial-delay MS pause after every byte sent to the Cat
 *                           (sendfile's 1,10 is --serial-delay 10)
 *         --serial-wait S   hold serial input until the Cat has run S seconds
 *                           (for piping a file in: the ROM ignores what
 *                           arrives while it boots)
 *         --no-xonxoff      don't pause sending when the Cat sends XOFF
 *         --printer FILE    attach a parallel printer that writes every byte
 *                           it receives to FILE ("-" = stdout)
 *         --printer-cps N   printer speed in characters per second
 *                           (default: a fast buffered printer, ~20000)
 *         --log-printer     log the bytes sent to the printer to stderr
 *         --log-video       log the video gate array writes, the timing they
 *                           give, and video on/off with the beam position
 *         --script FILE     timed key presses/actions, e.g. to drive the ROM's
 *                           diagnostic menus (see scripts/README.md)
 *         --headless N      run N frames with no window, then exit
 *         --screenshot FILE write the final frame as a PPM (headless mode)
 *
 *   Keys:  Left Alt / Option = LEAP left    Right Alt / Option = LEAP right
 *          Ctrl or Cmd       = USE FRONT    Backspace = ERASE   \ = UNDO
 *          Page Up/Down      = DOCUMENT/PAGE  Caps Lock = SHIFT LOCK
 *          F1 / F2 = international left/right shift keys
 *          F8 = printer online/offline
 *          F9 = eject / insert the next -d disk   F11 = reset   F12 = screenshot
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include <signal.h>
#include "cat.h"
#include "floppy.h"
#include "serial.h"

/* Ctrl+C in a headless run: stop cleanly so the disk and SVRAM are saved */
static volatile sig_atomic_t quit_requested;
static void on_sigint(int sig) { (void)sig; quit_requested = 1; }
#include "printer.h"
#include "video.h"

#define AUDIO_RATE   44100
#define SAMPLES_PER_FRAME (AUDIO_RATE / CAT_FPS)

/* ------------------------------------------------------------ keyboard --- */

typedef struct { SDL_Scancode sc; int row, bit; } keymap_t;

/* Matrix positions from MAME's cat.cpp input ports (rows Y0-Y7). */
static const keymap_t keymap[] = {
    { SDL_SCANCODE_N, 0, 0 }, { SDL_SCANCODE_M, 0, 1 }, { SDL_SCANCODE_K, 0, 2 },
    { SDL_SCANCODE_J, 0, 3 }, { SDL_SCANCODE_Y, 0, 4 }, { SDL_SCANCODE_T, 0, 5 },
    { SDL_SCANCODE_6, 0, 6 }, { SDL_SCANCODE_5, 0, 7 },

    { SDL_SCANCODE_B, 1, 0 }, { SDL_SCANCODE_COMMA, 1, 1 }, { SDL_SCANCODE_L, 1, 2 },
    { SDL_SCANCODE_H, 1, 3 }, { SDL_SCANCODE_U, 1, 4 }, { SDL_SCANCODE_R, 1, 5 },
    { SDL_SCANCODE_7, 1, 6 }, { SDL_SCANCODE_4, 1, 7 },

    { SDL_SCANCODE_V, 2, 0 }, { SDL_SCANCODE_PERIOD, 2, 1 }, { SDL_SCANCODE_SEMICOLON, 2, 2 },
    { SDL_SCANCODE_G, 2, 3 }, { SDL_SCANCODE_I, 2, 4 },
    { SDL_SCANCODE_8, 2, 6 }, { SDL_SCANCODE_3, 2, 7 },

    { SDL_SCANCODE_C, 3, 0 }, { SDL_SCANCODE_LCTRL, 3, 1 }, { SDL_SCANCODE_LGUI, 3, 1 },
    { SDL_SCANCODE_APOSTROPHE, 3, 2 }, { SDL_SCANCODE_F, 3, 3 }, { SDL_SCANCODE_O, 3, 4 },
    { SDL_SCANCODE_E, 3, 5 }, { SDL_SCANCODE_9, 3, 6 },

    { SDL_SCANCODE_X, 4, 0 }, { SDL_SCANCODE_RCTRL, 4, 1 }, { SDL_SCANCODE_RGUI, 4, 1 },
    { SDL_SCANCODE_F2, 4, 2 }, { SDL_SCANCODE_D, 4, 3 }, { SDL_SCANCODE_P, 4, 4 },
    { SDL_SCANCODE_W, 4, 5 }, { SDL_SCANCODE_0, 4, 6 }, { SDL_SCANCODE_2, 4, 7 },

    { SDL_SCANCODE_Z, 5, 0 }, { SDL_SCANCODE_SPACE, 5, 1 }, { SDL_SCANCODE_RETURN, 5, 2 },
    { SDL_SCANCODE_S, 5, 3 }, { SDL_SCANCODE_LEFTBRACKET, 5, 4 }, { SDL_SCANCODE_Q, 5, 5 },
    { SDL_SCANCODE_MINUS, 5, 6 }, { SDL_SCANCODE_1, 5, 7 },

    { SDL_SCANCODE_F1, 6, 0 }, { SDL_SCANCODE_LALT, 6, 1 }, { SDL_SCANCODE_SLASH, 6, 2 },
    { SDL_SCANCODE_A, 6, 3 }, { SDL_SCANCODE_RIGHTBRACKET, 6, 4 }, { SDL_SCANCODE_TAB, 6, 5 },
    { SDL_SCANCODE_EQUALS, 6, 6 },

    { SDL_SCANCODE_LSHIFT, 7, 0 }, { SDL_SCANCODE_RSHIFT, 7, 0 }, { SDL_SCANCODE_RALT, 7, 1 },
    { SDL_SCANCODE_PAGEUP, 7, 2 }, { SDL_SCANCODE_PAGEDOWN, 7, 2 }, { SDL_SCANCODE_CAPSLOCK, 7, 3 },
    { SDL_SCANCODE_BACKSPACE, 7, 4 }, { SDL_SCANCODE_BACKSLASH, 7, 6 }, { SDL_SCANCODE_GRAVE, 7, 7 },
};

/* several host keys can share one matrix position (both shifts, etc.) */
static int held[8][8];

static void handle_key(SDL_Scancode sc, int down)
{
    size_t i;
    for (i = 0; i < sizeof keymap / sizeof keymap[0]; i++) {
        if (keymap[i].sc != sc) continue;
        {
            int *h = &held[keymap[i].row][keymap[i].bit];
            *h += down ? 1 : -1;
            if (*h < 0) *h = 0;
            cat_key(keymap[i].row, keymap[i].bit, *h > 0);
        }
    }
}

/* -------------------------------------------------------------- script --- */
/*
 * --script FILE: one action per line, "<seconds> <command> [argument]".
 *   down KEY / up KEY / tap KEY   KEY = an SDL key name ("Space", "Return",
 *                                 "Left Alt", "6") or a Cat name: LEAP-LEFT,
 *                                 LEAP-RIGHT, USE-FRONT, UNDO, ERASE, PAGE
 *   type TEXT                     tap each character of TEXT (rest of line)
 *   send TEXT                     send TEXT to the Cat's RS-232 port; \r, \n,
 *                                 \t and \\ are escapes
 *   sendfile FILE                 send a file's bytes to the RS-232 port
 *   shot FILE                     write a PPM screenshot
 *   eject                         remove the disk
 *   insert [FILE]                 insert FILE (default: the next -d disk)
 *   printer on|off                put the printer online / offline
 *   quit                          stop (flushes the disk and SVRAM)
 * Lines starting with # are comments. Times are from power-on.
 */
enum { EV_DOWN, EV_UP, EV_SHOT, EV_EJECT, EV_INSERT, EV_QUIT, EV_SEND, EV_SENDFILE, EV_PRINTER, EV_HANG };
typedef struct { long frame; int kind; SDL_Scancode sc; char arg[256]; } script_ev_t;

static script_ev_t *script;
static int script_n, script_cap, script_pos;

static void script_add(long frame, int kind, SDL_Scancode sc, const char *arg)
{
    script_ev_t *e;
    if (script_n == script_cap) {
        script_cap = script_cap ? script_cap * 2 : 64;
        script = realloc(script, (size_t)script_cap * sizeof *script);
        if (!script) { fprintf(stderr, "script: out of memory\n"); exit(1); }
    }
    e = &script[script_n++];
    e->frame = frame; e->kind = kind; e->sc = sc;
    snprintf(e->arg, sizeof e->arg, "%s", arg ? arg : "");
}

static SDL_Scancode key_by_name(const char *name)
{
    static const struct { const char *cat; SDL_Scancode sc; } alias[] = {
        { "LEAP-LEFT", SDL_SCANCODE_LALT }, { "LEAP-RIGHT", SDL_SCANCODE_RALT },
        { "USE-FRONT", SDL_SCANCODE_LCTRL }, { "UNDO", SDL_SCANCODE_BACKSLASH },
        { "ERASE", SDL_SCANCODE_BACKSPACE }, { "PAGE", SDL_SCANCODE_PAGEDOWN },
    };
    size_t i;
    for (i = 0; i < sizeof alias / sizeof alias[0]; i++)
        if (!strcmp(name, alias[i].cat)) return alias[i].sc;
    return SDL_GetScancodeFromName(name);
}

/* Character -> scancode (+ shift) for "type". US layout. */
static SDL_Scancode key_for_char(char c, int *shift)
{
    static const char *const plain = " ,.;'/-=[]\\`";
    static const SDL_Scancode plain_sc[] = {
        SDL_SCANCODE_SPACE, SDL_SCANCODE_COMMA, SDL_SCANCODE_PERIOD, SDL_SCANCODE_SEMICOLON,
        SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_SLASH, SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS,
        SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET, SDL_SCANCODE_BACKSLASH, SDL_SCANCODE_GRAVE,
    };
    const char *p;
    *shift = 0;
    if (c >= 'a' && c <= 'z') return (SDL_Scancode)(SDL_SCANCODE_A + (c - 'a'));
    if (c >= 'A' && c <= 'Z') { *shift = 1; return (SDL_Scancode)(SDL_SCANCODE_A + (c - 'A')); }
    if (c >= '1' && c <= '9') return (SDL_Scancode)(SDL_SCANCODE_1 + (c - '1'));
    if (c == '0') return SDL_SCANCODE_0;
    p = strchr(plain, c);
    if (c && p) return plain_sc[p - plain];
    return SDL_SCANCODE_UNKNOWN;
}

#define TAP_HOLD_FRAMES 4      /* 80 ms: several 6.5 ms keyboard scans */
#define TYPE_GAP_FRAMES 8      /* 160 ms between typed characters */

static int load_script(const char *path)
{
    char line[512];
    int lineno = 0;
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "script: can't open %s\n", path); return -1; }
    while (fgets(line, sizeof line, f)) {
        double t;
        char cmd[32], arg[400] = "";
        long fr;
        int n;
        lineno++;
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || sscanf(line, "%lf %31s %n", &t, cmd, &n) < 2) continue;
        snprintf(arg, sizeof arg, "%s", line + n);
        fr = (long)(t * CAT_FPS + 0.5);
        if (!strcmp(cmd, "down") || !strcmp(cmd, "up") || !strcmp(cmd, "tap")) {
            SDL_Scancode sc = key_by_name(arg);
            if (sc == SDL_SCANCODE_UNKNOWN) {
                fprintf(stderr, "script %s:%d: unknown key '%s'\n", path, lineno, arg);
                fclose(f); return -1;
            }
            if (cmd[0] != 'u') script_add(fr, EV_DOWN, sc, NULL);
            if (cmd[0] != 'd') script_add(cmd[0] == 't' ? fr + TAP_HOLD_FRAMES : fr, EV_UP, sc, NULL);
        } else if (!strcmp(cmd, "type")) {
            const char *c;
            for (c = arg; *c; c++, fr += TYPE_GAP_FRAMES) {
                int shift;
                SDL_Scancode sc = key_for_char(*c, &shift);
                if (sc == SDL_SCANCODE_UNKNOWN) {
                    fprintf(stderr, "script %s:%d: can't type '%c'\n", path, lineno, *c);
                    fclose(f); return -1;
                }
                /* Shift goes down a frame before the key and up a frame after it:
                 * the Cat ignores a shift that arrives in the same scan as the key */
                if (shift) script_add(fr, EV_DOWN, SDL_SCANCODE_LSHIFT, NULL);
                script_add(fr + 1, EV_DOWN, sc, NULL);
                script_add(fr + 1 + TAP_HOLD_FRAMES, EV_UP, sc, NULL);
                if (shift) script_add(fr + 2 + TAP_HOLD_FRAMES, EV_UP, SDL_SCANCODE_LSHIFT, NULL);
            }
        } else if (!strcmp(cmd, "send"))   script_add(fr, EV_SEND, SDL_SCANCODE_UNKNOWN, arg);
        else if (!strcmp(cmd, "sendfile")) script_add(fr, EV_SENDFILE, SDL_SCANCODE_UNKNOWN, arg);
        else if (!strcmp(cmd, "shot"))     script_add(fr, EV_SHOT, SDL_SCANCODE_UNKNOWN, arg);
        else if (!strcmp(cmd, "eject"))    script_add(fr, EV_EJECT, SDL_SCANCODE_UNKNOWN, NULL);
        else if (!strcmp(cmd, "insert"))   script_add(fr, EV_INSERT, SDL_SCANCODE_UNKNOWN, arg);
        else if (!strcmp(cmd, "printer") && (!strcmp(arg, "on") || !strcmp(arg, "off")))
            script_add(fr, EV_PRINTER, SDL_SCANCODE_UNKNOWN, arg);
        else if (!strcmp(cmd, "quit"))     script_add(fr, EV_QUIT, SDL_SCANCODE_UNKNOWN, NULL);
        else if (!strcmp(cmd, "hang"))     script_add(fr, EV_HANG, SDL_SCANCODE_UNKNOWN, NULL);
        else {
            fprintf(stderr, "script %s:%d: unknown command '%s'\n", path, lineno, cmd);
            fclose(f); return -1;
        }
    }
    fclose(f);
    {   /* stable sort by frame (insertion sort: scripts are small) */
        int i, j;
        for (i = 1; i < script_n; i++) {
            script_ev_t e = script[i];
            for (j = i - 1; j >= 0 && script[j].frame > e.frame; j--) script[j + 1] = script[j];
            script[j + 1] = e;
        }
    }
    printf("script: %d events from %s\n", script_n, path);
    return 0;
}

static int write_ppm(const char *path, const uint32_t *px);

/* Run the script events due at this frame. Returns 1 on "quit". */
/* -d disks: the first is inserted at power-on; F9/insert cycle through them */
#define MAX_DISKS 8
static const char *disks[MAX_DISKS];
static int n_disks, cur_disk;

static void insert_next_disk(int wp)
{
    if (!n_disks) return;
    cur_disk = (cur_disk + 1) % n_disks;
    floppy_insert(disks[cur_disk], wp);
}

static int script_step(long frame, int wp, uint32_t *pixels)
{
    while (script_pos < script_n && script[script_pos].frame <= frame) {
        const script_ev_t *e = &script[script_pos++];
        switch (e->kind) {
        case EV_DOWN: handle_key(e->sc, 1); break;
        case EV_UP:   handle_key(e->sc, 0); break;
        case EV_SHOT:
            cat_render(pixels);
            if (write_ppm(e->arg, pixels) == 0) printf("script: %6.2fs wrote %s\n", frame / (double)CAT_FPS, e->arg);
            break;
        case EV_EJECT:  if (fd.inserted) floppy_eject(); break;
        case EV_INSERT: {
            if (fd.inserted) floppy_eject();
            if (e->arg[0]) floppy_insert(e->arg, wp);
            else insert_next_disk(wp);
            break;
        }
        case EV_PRINTER: printer_set_online(!strcmp(e->arg, "on")); break;
        case EV_QUIT:   return 1;
        case EV_HANG:
            cat_hang();
            printf("script: %6.2fs CPU hung (IRQs masked, stopped)\n", frame / (double)CAT_FPS);
            break;
        case EV_SEND: {
            uint8_t buf[256];
            size_t n = 0;
            const char *c;
            for (c = e->arg; *c && n < sizeof buf; c++) {
                if (*c == '\\' && c[1]) {
                    c++;
                    buf[n++] = (uint8_t)(*c == 'r' ? '\r' : *c == 'n' ? '\n' : *c == 't' ? '\t' : *c);
                } else buf[n++] = (uint8_t)*c;
            }
            serial_queue(buf, n);
            break;
        }
        case EV_SENDFILE: {
            FILE *f = fopen(e->arg, "rb");
            uint8_t buf[4096];
            size_t n;
            if (!f) { fprintf(stderr, "script: can't open %s\n", e->arg); break; }
            while ((n = fread(buf, 1, sizeof buf, f)) > 0) serial_queue(buf, n);
            fclose(f);
            break;
        }
        }
    }
    return 0;
}

/* ---------------------------------------------------------- utilities --- */

static int write_ppm(const char *path, const uint32_t *px)
{
    FILE *f = fopen(path, "wb");
    int i;
    if (!f) return -1;
    fprintf(f, "P6\n%d %d\n255\n", CAT_SCREEN_W, CAT_SCREEN_H);
    for (i = 0; i < CAT_SCREEN_W * CAT_SCREEN_H; i++) {
        uint8_t rgb[3] = { (uint8_t)(px[i] >> 16), (uint8_t)(px[i] >> 8), (uint8_t)px[i] };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    return 0;
}

/* Run one video frame (1/60 s), sampling the beeper once per audio sample. */
static void run_frame(int16_t *audio)
{
    static double cyc_frac = 0;
    static float hp_x = 0, hp_y = 0;     /* DC-blocking filter state */
    const double cyc_per_sample = CAT_CPU_HZ / AUDIO_RATE;
    int i;
    for (i = 0; i < SAMPLES_PER_FRAME; i++) {
        int n;
        float x, y;
        cyc_frac += cyc_per_sample;
        n = (int)cyc_frac;
        cyc_frac -= n;
        cat_run(n);
        x = cat_speaker() ? 6000.0f : -6000.0f;
        y = x - hp_x + 0.995f * hp_y;
        hp_x = x; hp_y = y;
        if (audio) audio[i] = (int16_t)y;
    }
}

static void usage(void)
{
    fprintf(stderr,
        "usage: catemu [-r romdir] [--romset 240|240r|174] [-n nvram] [-s scale] [--wide] [--diag]\n"
        "              [--ram 256|384|512]\n"
        "              [-d disk.edsk] [--new-disk disk.edsk] [--wp] [--log-fdc]\n"
        "              [--fdc-settle] [--serial pty|tcp:PORT|stdin] [--serial-delay MS]\n"
        "              [--serial-wait S] [--no-xonxoff] [--printer file] [--printer-cps N]\n"
        "              [--log-printer] [--log-video] [--script file] [--trace N] [--log-io]\n"
        "              [--wdt-ticks N] [--log-wdt]\n"
        "              [--headless N] [--screenshot file.ppm]\n");
}

static void printer_report(void)
{
    if (!prn.out) return;
    fprintf(stderr, "printer: %llu bytes received", (unsigned long long)prn.bytes);
    if (prn.lost) fprintf(stderr, ", %llu lost (strobed while busy)", (unsigned long long)prn.lost);
    fprintf(stderr, "\n");
    printer_close();
}

static void wdt_report(void)
{
    if (cat.wdt_fired)
        fprintf(stderr, "watchdog: fired %u time%s (NMI)\n", cat.wdt_fired,
                cat.wdt_fired == 1 ? "" : "s");
}

/* --------------------------------------------------------------- main --- */

int main(int argc, char **argv)
{
    const char *romdir = "roms", *nvram = "cat.nv", *shot = NULL, *scriptfile = NULL;
    const char *serialspec = NULL;
    const char *printfile = NULL;
    int printer_cps = 0;
    long frame = 0;
    int scale = 2, wide = 0, headless = 0, diag = 0, wp = 0, i;
    static uint32_t pixels[CAT_SCREEN_W * CAT_SCREEN_H];
    static int16_t audio[SAMPLES_PER_FRAME];

    cat_init();

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if ((!strcmp(a, "-r") || !strcmp(a, "--roms")) && more) romdir = argv[++i];
        else if (!strcmp(a, "--romset") && more) { if (cat_select_romset(argv[++i])) return 1; }
        else if ((!strcmp(a, "-n") || !strcmp(a, "--nvram")) && more) nvram = argv[++i];
        else if ((!strcmp(a, "-s") || !strcmp(a, "--scale")) && more) scale = atoi(argv[++i]);
        else if (!strcmp(a, "--wide")) wide = 1;
        else if (!strcmp(a, "--crt")) wide = 0;
        else if (!strcmp(a, "--diag")) diag = 1;
        else if (!strcmp(a, "--ram") && more) {
            int kb = atoi(argv[++i]);
            if (kb != 256 && kb != 384 && kb != 512) {
                fprintf(stderr, "--ram: 256, 384 or 512 (KB)\n");
                return 1;
            }
            cat.ram_size = (uint32_t)kb * 1024;
        }
        else if (!strcmp(a, "--trace") && more) cat.trace = atoi(argv[++i]);
        else if (!strcmp(a, "--log-io")) cat.log_io = 1;
        else if (!strcmp(a, "--wdt-ticks") && more) {
            int n = atoi(argv[++i]);
            if (n < 0 || n > 255) { fprintf(stderr, "--wdt-ticks: 0 (off) to 255\n"); return 1; }
            cat.wdt_limit = (uint16_t)n;
        }
        else if (!strcmp(a, "--log-wdt")) cat.log_wdt = 1;
        else if ((!strcmp(a, "-d") || !strcmp(a, "--disk") || !strcmp(a, "--new-disk")) && more) {
            if (n_disks == MAX_DISKS) { fprintf(stderr, "at most %d disks\n", MAX_DISKS); return 1; }
            disks[n_disks++] = argv[++i];
            if (!strcmp(a, "--new-disk")) {             /* create it if it doesn't exist */
                FILE *f = fopen(argv[i], "rb");
                if (f) fclose(f);
                else if (floppy_create_blank(argv[i]) != 0) return 1;
            }
        }
        else if (!strcmp(a, "--wp")) wp = 1;
        else if (!strcmp(a, "--log-fdc")) fd.log = 1;
        else if (!strcmp(a, "--fdc-settle")) fd.settle_noise = 1;
        else if (!strcmp(a, "--serial") && more) serialspec = argv[++i];
        else if (!strcmp(a, "--serial-delay") && more) serial_set_delay_ms(atof(argv[++i]));
        else if (!strcmp(a, "--serial-wait") && more) serial_set_wait_s(atof(argv[++i]));
        else if (!strcmp(a, "--no-xonxoff")) serial_set_xonxoff(0);
        else if (!strcmp(a, "--printer") && more) printfile = argv[++i];
        else if (!strcmp(a, "--printer-cps") && more) printer_cps = atoi(argv[++i]);
        else if (!strcmp(a, "--log-printer")) prn.log = 1;
        else if (!strcmp(a, "--log-video")) ga1.log = 1;
        else if (!strcmp(a, "--script") && more) scriptfile = argv[++i];
        else if (!strcmp(a, "--headless") && more) headless = atoi(argv[++i]);
        else if (!strcmp(a, "--screenshot") && more) shot = argv[++i];
        else { usage(); return 1; }
    }
    if (scale < 1) scale = 1;

    if (cat_load_roms(romdir) != 0) {
        fprintf(stderr, "Put the Cat ROM files (e.g. MAME's cat.zip, unzipped) in '%s',\n"
                        "or a single 256 KB interleaved image named cat.bin.\n", romdir);
        return 1;
    }
    if (cat_load_svram(nvram) == 0) printf("SVRAM: restored from %s\n", nvram);
    if (diag) cat.dipsw &= 0x7fff;
    if (scriptfile && load_script(scriptfile) != 0) return 1;
    if (serialspec && serial_open(serialspec) != 0) return 1;
    fflush(stdout);
    if (n_disks) {
        if (floppy_insert(disks[0], wp) != 0) return 1;
    }
    if (printfile) {
        if (printer_open(printfile, printer_cps) != 0) return 1;
        fprintf(stderr, "printer: parallel port -> %s\n", printfile);
    }
    cat_reset();

    /* ---- headless: for testing and debugging ---- */
    if (headless > 0) {
        int f;
        signal(SIGINT, on_sigint);
        signal(SIGTERM, on_sigint);
        for (f = 0; f < headless && !quit_requested; f++) {
            if (script_step(frame, wp, pixels)) break;
            serial_poll();
            run_frame(NULL);
            frame++;
        }
        cat_render(pixels);
        if (shot && write_ppm(shot, pixels) == 0) printf("wrote %s\n", shot);
        floppy_flush();
        cat_save_svram(nvram);
        serial_close();
        printer_report();
        wdt_report();
        return 0;
    }

    /* ---- interactive ---- */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    {
        /* The Cat's CRT shows the 672x344 dots as a 170 x 115 mm picture
         * [Workshop Manual 4-14, 4-16], so its dots are taller than wide.
         * --wide shows them square instead. */
        int logical_h = wide ? CAT_SCREEN_H
                             : (CAT_SCREEN_W * CAT_CRT_H_MM + CAT_CRT_W_MM / 2) / CAT_CRT_W_MM;
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, wide ? "nearest" : "linear");
        SDL_Window *win = SDL_CreateWindow("Canon Cat",
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            CAT_SCREEN_W * scale, logical_h * scale, SDL_WINDOW_RESIZABLE);
        SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED);
        SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888,
            SDL_TEXTUREACCESS_STREAMING, CAT_SCREEN_W, CAT_SCREEN_H);
        SDL_AudioSpec want, have;
        SDL_AudioDeviceID dev;
        Uint64 freq = SDL_GetPerformanceFrequency();
        Uint64 next = SDL_GetPerformanceCounter();
        int running = 1;

        SDL_RenderSetLogicalSize(ren, CAT_SCREEN_W, logical_h);

        SDL_zero(want);
        want.freq = AUDIO_RATE;
        want.format = AUDIO_S16SYS;
        want.channels = 1;
        want.samples = 1024;
        dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
        if (dev) SDL_PauseAudioDevice(dev, 0);

        while (running) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_QUIT) running = 0;
                else if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
                    int down = e.type == SDL_KEYDOWN;
                    if (e.key.repeat) continue;   /* the Cat does its own repeat */
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F11) { cat_reset(); continue; }
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F8) {
                        if (prn.out) {
                            printer_set_online(!prn.online);
                            printf("printer: %s\n", prn.online ? "online" : "offline");
                        }
                        continue;
                    }
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F9) {
                        if (fd.inserted) floppy_eject();
                        else insert_next_disk(wp);
                        continue;
                    }
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F12) {
                        cat_render(pixels);
                        if (write_ppm("catemu.ppm", pixels) == 0) printf("wrote catemu.ppm\n");
                        continue;
                    }
                    handle_key(e.key.keysym.scancode, down);
                }
            }

            if (script_step(frame, wp, pixels)) running = 0;
            serial_poll();
            run_frame(audio);
            frame++;
            if (dev && SDL_GetQueuedAudioSize(dev) < sizeof audio * 6)
                SDL_QueueAudio(dev, audio, sizeof audio);

            cat_render(pixels);
            SDL_UpdateTexture(tex, NULL, pixels, CAT_SCREEN_W * 4);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            SDL_RenderPresent(ren);

            /* pace to the Cat's 60 Hz */
            next += freq / CAT_FPS;
            {
                Uint64 now = SDL_GetPerformanceCounter();
                if (now < next) SDL_Delay((Uint32)((next - now) * 1000 / freq));
                else if (now - next > freq / 4) next = now;   /* fell behind: resync */
            }
        }

        floppy_flush();
        cat_save_svram(nvram);
        serial_close();
        printer_report();
        wdt_report();
        if (dev) SDL_CloseAudioDevice(dev);
        SDL_DestroyTexture(tex);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
    }
    return 0;
}
