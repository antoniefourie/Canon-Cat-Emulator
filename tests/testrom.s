| Synthetic test ROM for catemu - NOT Canon firmware.
| Exercises the emulated hardware the same way the real ROM does:
|   reset vectors, GA2 video enable, DUART IP2 ("KTOBF") interrupt on
|   IRQ1 autovector, keyboard matrix scan, serial TX, C/T beeper on OP3.
|
| Screen: border, an 8x8 grid of boxes showing the keyboard matrix
| (a box fills while its key is held) and a bar that grows with the
| interrupt count. Serial port A prints "CAT TEST OK".
| The interrupt count is kept in SVRAM at 0x40000 (saved to the .nv file).

        .equ VRAM,    0x400000
        .equ BYTES_PER_LINE, 84
        .equ SVRAM,   0x040000
        .equ OPR,     0x840000
        .equ KB_ROW,  0x800002
        .equ KB_COL,  0x80000a
        .equ PR_CONT, 0x80000e
        .equ DUART,   0x810001        | register n at DUART + 2n

        .text
        .org 0
        .long 0x00480000              | initial SSP: top of DRAM
        .long start                   | initial PC
        .org 0x64
        .long irq1                    | level 1 autovector (DUART)

        .org 0x400
start:
        move.w  #0x2700,%sr
        lea     VRAM,%a0
        move.w  #(344*BYTES_PER_LINE/4)-1,%d0
1:      clr.l   (%a0)+
        dbra    %d0,1b
        clr.l   SVRAM

        move.w  #0x001c,OPR           | video on, watchdog reset, normal polarity
        move.w  #0x0800,PR_CONT       | keyboard read mode

        lea     DUART,%a1
        move.b  #0x74,8(%a1)          | ACR: timer mode, X1/16, IP2 change int enabled
        move.b  #0x00,12(%a1)         | CTUR
        move.b  #113,14(%a1)          | CTLR -> ~1 kHz square wave
        move.b  #0x04,26(%a1)         | OPCR: OP3 = C/T output (beeper)
        move.b  #0x05,4(%a1)          | CRA: enable rx + tx
        lea     msg,%a2
2:      move.b  (%a2)+,%d0
        beq.s   3f
        move.b  %d0,6(%a1)            | THRA
        bra.s   2b
3:      move.b  #0x80,10(%a1)         | IMR: input port change
        move.w  #0x2000,%sr           | enable interrupts

        | border: top and bottom lines
        lea     VRAM,%a0
        lea     VRAM+343*BYTES_PER_LINE,%a3
        moveq   #BYTES_PER_LINE-1,%d0
4:      move.b  #0xff,(%a0)+
        move.b  #0xff,(%a3)+
        dbra    %d0,4b

mainloop:
        move.w  #0x001c,OPR           | kick the watchdog
        | ---- keyboard matrix ----
        moveq   #0,%d1                | row
row:    move.w  #0x0100,%d2
        lsl.w   %d1,%d2               | (1 << row) << 8
        move.w  %d2,KB_ROW
        move.w  KB_COL,%d3
        lsr.w   #8,%d3                | active-low column bits
        | box top-left: y = 40 + row*24, x byte = 10 + bit*3
        move.w  %d1,%d4
        mulu    #24*BYTES_PER_LINE,%d4
        add.l   #VRAM+40*BYTES_PER_LINE+10,%d4
        moveq   #0,%d5                | bit
bit:    move.l  %d4,%a0
        move.w  %d5,%d6
        mulu    #3,%d6
        add.w   %d6,%a0
        moveq   #-1,%d6               | filled
        btst    %d5,%d3
        beq.s   5f
        move.w  #0x8001,%d6           | outline only
5:      moveq   #15,%d7
6:      move.b  %d6,1(%a0)
        lsr.w   #8,%d6
        move.b  %d6,(%a0)
        lsl.w   #8,%d6
        move.b  1(%a0),%d6
        | top & bottom rows of the box are always solid
        cmp.w   #15,%d7
        beq.s   7f
        tst.w   %d7
        bne.s   8f
7:      move.b  #0xff,(%a0)
        move.b  #0xff,1(%a0)
8:      add.w   #BYTES_PER_LINE,%a0
        dbra    %d7,6b
        addq.w  #1,%d5
        cmp.w   #8,%d5
        bne.s   bit
        addq.w  #1,%d1
        cmp.w   #8,%d1
        bne     row

        | ---- interrupt-count bar at y=300..309 ----
        move.l  SVRAM,%d0
        lsr.l   #3,%d0
        divu    #80,%d0
        swap    %d0                   | remainder: 0..79 bytes
        lea     VRAM+300*BYTES_PER_LINE+2,%a0
        moveq   #9,%d7
9:      move.l  %a0,%a3
        moveq   #0,%d1
10:     cmp.w   %d0,%d1
        scs     %d2                   | 0xff while d1 < d0
        move.b  %d2,(%a3)+
        addq.w  #1,%d1
        cmp.w   #80,%d1
        bne.s   10b
        add.w   #BYTES_PER_LINE,%a0
        dbra    %d7,9b
        bra     mainloop

irq1:
        move.l  %d0,-(%sp)
        move.b  DUART+8,%d0           | read IPCR: clears the change interrupt
        addq.l  #1,SVRAM
        move.l  (%sp)+,%d0
        rte

msg:    .asciz  "CAT TEST OK\r\n"
