| Floppy test ROM for catemu - NOT Canon firmware.
| Reads physical track 2, sector ID 5 through Gate Array 3 the way a
| low-level driver would: motor on, wait READY, recalibrate to track 0,
| step in twice, hunt for A1 A1 A1 FE with R=5, then A1 A1 A1 FB and
| copy 512 bytes to 0x410000 by polling the byte-ready bit.
| Result code in SVRAM 0x40000: 1 = done.

        .equ FD_CONT, 0x800000
        .equ FD_DATA, 0x800006
        .equ FD_STAT, 0x800008
        .equ SVRAM,   0x040000
        .equ BUF,     0x410000

        .text
        .org 0
        .long 0x00480000
        .long start
        .org 0x400
start:
        move.w  #0x2700,%sr
        clr.l   SVRAM
        lea     FD_STAT,%a2
        lea     FD_DATA,%a3
        lea     FD_CONT,%a4

        move.b  #0xc0,(%a4)           | drive 0, motor on, direction out
1:      btst    #2,(%a2)              | wait /READY low (= ready)
        bne.s   1b

recal:  btst    #4,(%a2)              | /TRACK0 low = at track 0
        beq.s   at0
        move.b  #0xe0,(%a4)           | STEP (out)
        move.b  #0xc0,(%a4)
        bra.s   recal
at0:
        moveq   #1,%d1                | step in twice
2:      move.b  #0xc8,(%a4)
        move.b  #0xe8,(%a4)
        move.b  #0xc8,(%a4)
        dbra    %d1,2b

| ---- find the ID field for sector 5 ----
findid: bsr     sync3
        cmp.b   #0xfe,%d0
        bne.s   findid
        bsr     rd                    | C
        bsr     rd                    | H
        bsr     rd                    | R
        move.b  %d0,%d3
        bsr     rd                    | N
        cmp.b   #5,%d3
        bne.s   findid

| ---- data field ----
finddm: bsr     sync3
        cmp.b   #0xfb,%d0
        bne.s   finddm
        lea     BUF,%a0
        move.w  #511,%d1
3:      btst    #7,(%a2)
        beq.s   3b
        move.b  (%a3),(%a0)+
        dbra    %d1,3b

        move.b  #0x80,(%a4)           | motor off
        move.l  #1,SVRAM
done:   bra.s   done

| wait for three consecutive A1 bytes, return the following byte in d0
sync3:  moveq   #0,%d2
4:      bsr.s   rd
        cmp.b   #0xa1,%d0
        bne.s   5f
        addq.w  #1,%d2
        bra.s   4b
5:      cmp.w   #3,%d2
        blt.s   sync3
        rts

| read the next byte from the disk into d0
rd:     btst    #7,(%a2)
        beq.s   rd
        move.b  (%a3),%d0
        rts
