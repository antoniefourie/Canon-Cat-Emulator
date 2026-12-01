/*
 * Canon Cat floppy drive + Gate Array 3 floppy interface.
 *
 * Disk format: 3.5" single-sided, MFM at 250 kbit/s, 300 rpm, 80 tracks,
 * 10 x 512-byte sectors per track with IDs 0-9 (tracks 1-79). Track 0 holds
 * ten identical copies of the "idblock".
 *
 * Images: Extended CPC DSK ("eDSK", as made by Greaseweazle and the catbox
 * tools), plain CPC DSK (read only) and raw 409600-byte .img files.
 */
#ifndef FLOPPY_H
#define FLOPPY_H

#include <stdint.h>

#define FD_TRACKS       84          /* 80 + a little overshoot room */
/* GA3 is clocked from the CPU clock: one MFM bit cell = 20 CPUCKs, so a byte
 * takes exactly 160 CPU cycles (32.05 us, 249.6 kbit/s). The ROM's write loops
 * are cycle-counted to exactly 160 cycles per byte (ROM 0x6C4, 0x6F0). */
#define FD_CYCLES_PER_BYTE 160
#define FD_TRACK_LEN    6240        /* bytes per 200 ms revolution (998400 / 160) */
#define FD_SPINUP_CYCLES 2496000    /* 500 ms, MOTOR ON -> READY from standstill [Workshop Manual 3-9] */
#define FD_COAST_CYCLES  4992000    /* 1 s for the spindle to run down after MOTOR OFF [Model] */

/* Drive timing limits from the Workshop Manual check waveforms (3-10 .. 3-13),
 * in CPU cycles at 4.992 MHz. Checked (and reported) only with --log-fdc. */
#define FD_DIR_SETUP_CYCLES   50        /* DIR stable >= 10 us before STEP */
#define FD_SETTLE_CYCLES      104832    /* 21 ms head settle after the last STEP */
#define FD_ERASE_CYCLES       4992      /* 1 ms tunnel erase after WRITE GATE off */

typedef struct {
    uint8_t data[FD_TRACK_LEN];     /* decoded bytes as they pass the head */
    uint8_t mark[FD_TRACK_LEN];     /* 1 = sync byte with a missing clock (A1/C2) */
    int     formatted;              /* track holds any MFM data */
    int     dirty;                  /* written since load */
} fd_track_t;

typedef struct {
    /* drive */
    int      inserted;
    int      write_protect;
    int      head;                  /* physical track under the head */
    fd_track_t trk[FD_TRACKS];

    /* GA3 */
    uint8_t  ctrl;                  /* fd.cont */
    /* spindle speed, in "spin-up cycles done" (0 = stopped, FD_SPINUP_CYCLES =
     * full speed), as of cycle spin_t; it rises while the motor runs and
     * falls (more slowly) while it coasts */
    uint64_t spin_level;
    uint64_t spin_t;
    int      spin_up;
    uint64_t last_slot;             /* last byte slot handed to the CPU */
    uint8_t  held;                  /* data register value while frozen */
    int      sync_found;            /* status b6: sync mark seen since the search was armed */
    uint64_t sync_next;             /* next slot to check for a sync mark */
    int      sync_armed;

    /* write state */
    int      writing;
    uint64_t wr_origin;             /* cycle WRITE GATE went on: the write byte clock starts here */
    uint64_t wr_base;               /* track slot under the head at that moment */
    uint64_t wr_slot;               /* next track slot the write shifter will fill */
    uint8_t  wr_hold;               /* byte waiting in the write register */
    uint8_t  wr_mark;               /* byte in the write register is a sync mark */
    uint64_t wr_loaded_slot;        /* first slot that took the current write-register byte */

    /* timing bookkeeping for the --log-fdc checks and --fdc-settle */
    int      stepped;               /* a STEP has happened since reset */
    uint64_t step_at;               /* cycle of the last STEP pulse */
    uint64_t dir_at;                /* cycle DIR last changed */
    uint64_t wg_off_at;             /* cycle WRITE GATE last went off */
    int      wg_was_on;
    int      settle_read_warned;    /* one warning per step */
    int      settle_noise;          /* --fdc-settle: noise while the head settles */
    unsigned long warn_count[4];    /* dir setup, wg settle, erase, read settle */

    /* image file */
    char     path[1024];
    int      dirty;
    int      log;

    /* stats for --log-fdc */
    unsigned long n_data_reads, n_data_writes, n_status_reads;
} floppy_t;

extern floppy_t fd;

/* image handling (return 0 on success) */
int  floppy_insert(const char *path, int write_protect);
int  floppy_create_blank(const char *path);   /* unformatted 80-track eDSK */
int  floppy_flush(void);                      /* write changes back to the image */
void floppy_eject(void);

/* Clock used for events that don't come from a register access (disk
 * insertion). cat.c points this at cat_now(); without it, time 0 is used. */
void floppy_set_clock(uint64_t (*now_fn)(void));

/* GA3 registers; 'now' is the current CPU cycle count */
void    floppy_ctrl_write(uint8_t v, uint64_t now);
uint8_t floppy_ctrl_read(void);
uint8_t floppy_status_read(uint64_t now);
uint8_t floppy_data_read(uint64_t now);
void    floppy_data_write(uint8_t v, uint64_t now);

/* helpers shared with the tests */
uint16_t fd_crc16(const uint8_t *p, int n, uint16_t crc);
int  floppy_read_sector(int track, int id, uint8_t *out512); /* from the track bytes; 0 = ok */

#endif
