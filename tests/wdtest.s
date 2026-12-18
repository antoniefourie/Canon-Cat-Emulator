| Watchdog test ROM for catemu - NOT Canon firmware.
| Runs with interrupts masked (SR = 0x2700): only the NMI can get in.
|   MODE = 0: loop kicking the watchdog (840000 bit 3), counting the kicks
|   MODE <> 0: hang without kicking; the watchdog should fire the NMI
| The NMI handler reads 850000 (PFAIL + watchdog counter), counts the NMI,
| sets MODE back to 0 and kicks, like the real ROM's handler (0x839A).
| tests/wdtest.c pokes MODE and checks the counters in DRAM.

        .equ OPR,     0x840000
        .equ WDT,     0x850000
        .equ MODE,    0x400100        | word, set by the test harness
        .equ NMIS,    0x400102        | word: NMIs taken
        .equ WDVAL,   0x400104        | word: 850000 as read in the NMI handler
        .equ KICKS,   0x400108        | long: kicks in the main loop

        .text
        .org 0
        .long 0x00480000              | initial SSP: top of DRAM
        .long start                   | initial PC
        .org 0x7c
        .long nmi                     | level 7 autovector (watchdog /NMI)

        .org 0x400
start:
        move.w  #0x2700,%sr           | mask IRQs 1-6
        clr.w   MODE
        clr.w   NMIS
        clr.w   WDVAL
        clr.l   KICKS
loop:
        tst.w   MODE
        bne.s   loop                  | hung: no kicks
        move.w  #0x001c,OPR           | video on, kick
        addq.l  #1,KICKS
        bra.s   loop

nmi:
        move.w  WDT,%d0
        move.w  %d0,WDVAL
        addq.w  #1,NMIS
        clr.w   MODE
        move.w  #0x001c,OPR           | kick: releases /NMI
        rte
