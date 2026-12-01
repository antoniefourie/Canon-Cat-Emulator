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
#define FD_TRACK_LEN    6250        /* bytes per revolution at 250 kbit/s, 300 rpm */
#define FD_CYCLES_PER_BYTE_X1000 159744   /* 32 us at 4.992 MHz, x1000 */
#define FD_SPINUP_CYCLES 1248000    /* 250 ms */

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
    uint64_t motor_on_at;           /* cycle the motor was switched on */
    uint64_t last_slot;             /* last byte slot handed to the CPU */
    uint8_t  held;                  /* data register value while frozen */

    /* write state */
    int      writing;
    uint64_t wr_slot;               /* next slot the write shifter will fill */
    uint8_t  wr_hold;               /* byte waiting in the write register */
    uint8_t  wr_mark;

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
