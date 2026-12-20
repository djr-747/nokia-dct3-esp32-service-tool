; Emulator-only AccIF mailbox. The host writes this to 0x0f00 and releases
; the DSP. One fixed-size request, one host decision, optional N-word reply.
; All transfers via HPI shared RAM. The DSP never computes the reply.
        .mmregs
        .text
start:
        ssbx    intm
        stm     #0x0b70,ar2
        st      #0xfcff,*ar2
        portw   *ar2,0x02
        st      #0x0300,*ar2
        portw   *ar2,0x01
        stm     #0x0b71,ar5
        stm     #0x0b72,ar6
again:
        stm     #0x0b80,ar3
        st      #0x0200,*ar2
        mvdk    *ar6,ar4
poll:
        portr   0x01,*ar5
        bitf    *ar5,#0x0200
        bc      0xf00+(poll-start),ntc
        portr   0x35,*ar3+
        portw   *ar2,0x01
        banz    0xf00+(poll-start),*ar4-
        st      #0xface,*ar2
        stm     #8,0x29
        stm     #0,0x29
reply:
        bitf    *ar2,#0x8000
        bc      0xf00+(reply-start),tc
        mvdk    *ar2,ar4
        ld      *ar2,a
        bc      0xf00+(again-start),aeq
        stm     #0x0b90,ar3
        st      #0x0100,*ar2
send:
        portw   *ar3+,0x34
txwait:
        portr   0x01,*ar5
        bitf    *ar5,#0x0100
        bc      0xf00+(txwait-start),ntc
        portw   *ar2,0x01
        banz    0xf00+(send-start),*ar4-
        b       0xf00+(again-start)
