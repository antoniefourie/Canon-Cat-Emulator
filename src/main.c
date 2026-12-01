/*
 * catemu - Canon Cat emulator, SDL2 front end.
 *
 *   catemu [options]
 *     -r, --roms DIR        folder with the Cat ROMs (default: roms)
 *     -n, --nvram FILE      battery-backed SVRAM file (default: cat.nv)
 *     -s, --scale N         window scale (default 2)
 *         --crt             stretch to a 4:3 picture like the Cat's CRT
 *         --diag            boot with the diagnostic-mode switch set
 *         --trace N         disassemble the first N instructions to stderr
 *         --log-io          log unhandled I/O accesses to stderr
 *     -d, --disk FILE       insert a disk image (.edsk/.dsk or 409600-byte .img)
 *         --new-disk FILE   create a blank (unformatted) eDSK if missing, insert it
 *         --wp              write-protect the disk
 *         --log-fdc         log floppy controller activity to stderr
 *         --headless N      run N frames with no window, then exit
 *         --screenshot FILE write the final frame as a PPM (headless mode)
 *
 *   Keys:  Left Alt / Option = LEAP left    Right Alt / Option = LEAP right
 *          Ctrl or Cmd       = USE FRONT    Backspace = ERASE   \ = UNDO
 *          Page Up/Down      = DOCUMENT/PAGE  Caps Lock = SHIFT LOCK
 *          F1 / F2 = international left/right shift keys
 *          F9 = eject / re-insert disk   F11 = reset   F12 = screenshot (catemu.ppm)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "cat.h"
#include "floppy.h"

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

/* Run one 20 ms frame, sampling the beeper once per audio sample. */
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
        "usage: catemu [-r romdir] [-n nvram] [-s scale] [--crt] [--diag]\n"
        "              [-d disk.edsk] [--new-disk disk.edsk] [--wp] [--log-fdc]\n"
        "              [--trace N] [--log-io] [--headless N] [--screenshot file.ppm]\n");
}

/* --------------------------------------------------------------- main --- */

int main(int argc, char **argv)
{
    const char *romdir = "roms", *nvram = "cat.nv", *shot = NULL, *disk = NULL;
    int scale = 2, crt = 0, headless = 0, diag = 0, wp = 0, newdisk = 0, i;
    static uint32_t pixels[CAT_SCREEN_W * CAT_SCREEN_H];
    static int16_t audio[SAMPLES_PER_FRAME];

    cat_init();

    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        int more = i + 1 < argc;
        if ((!strcmp(a, "-r") || !strcmp(a, "--roms")) && more) romdir = argv[++i];
        else if ((!strcmp(a, "-n") || !strcmp(a, "--nvram")) && more) nvram = argv[++i];
        else if ((!strcmp(a, "-s") || !strcmp(a, "--scale")) && more) scale = atoi(argv[++i]);
        else if (!strcmp(a, "--crt")) crt = 1;
        else if (!strcmp(a, "--diag")) diag = 1;
        else if (!strcmp(a, "--trace") && more) cat.trace = atoi(argv[++i]);
        else if (!strcmp(a, "--log-io")) cat.log_io = 1;
        else if ((!strcmp(a, "-d") || !strcmp(a, "--disk")) && more) disk = argv[++i];
        else if (!strcmp(a, "--new-disk") && more) { disk = argv[++i]; newdisk = 1; }
        else if (!strcmp(a, "--wp")) wp = 1;
        else if (!strcmp(a, "--log-fdc")) fd.log = 1;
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
    if (disk) {
        FILE *f = fopen(disk, "rb");
        if (f) fclose(f);
        else if (newdisk && floppy_create_blank(disk) != 0) return 1;
        if (floppy_insert(disk, wp) != 0) return 1;
    }
    cat_reset();

    /* ---- headless: for testing and debugging ---- */
    if (headless > 0) {
        int f;
        for (f = 0; f < headless; f++) run_frame(NULL);
        cat_render(pixels);
        if (shot && write_ppm(shot, pixels) == 0) printf("wrote %s\n", shot);
        floppy_flush();
        cat_save_svram(nvram);
        return 0;
    }

    /* ---- interactive ---- */
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    {
        int logical_h = crt ? CAT_SCREEN_W * 3 / 4 : CAT_SCREEN_H;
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
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F9) {
                        if (fd.inserted) floppy_eject();
                        else if (disk) floppy_insert(disk, wp);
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

            run_frame(audio);
            if (dev && SDL_GetQueuedAudioSize(dev) < sizeof audio * 6)
                SDL_QueueAudio(dev, audio, sizeof audio);

            cat_render(pixels);
            SDL_UpdateTexture(tex, NULL, pixels, CAT_SCREEN_W * 4);
            SDL_RenderClear(ren);
            SDL_RenderCopy(ren, tex, NULL, NULL);
            SDL_RenderPresent(ren);

            /* pace to 50 Hz */
            next += freq / CAT_FPS;
            {
                Uint64 now = SDL_GetPerformanceCounter();
                if (now < next) SDL_Delay((Uint32)((next - now) * 1000 / freq));
                else if (now - next > freq / 4) next = now;   /* fell behind: resync */
            }
        }

        floppy_flush();
        cat_save_svram(nvram);
        if (dev) SDL_CloseAudioDevice(dev);
        SDL_DestroyTexture(tex);
        SDL_DestroyRenderer(ren);
        SDL_DestroyWindow(win);
        SDL_Quit();
    }
    return 0;
}
