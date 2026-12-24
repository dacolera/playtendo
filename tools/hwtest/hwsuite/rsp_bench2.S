# Microbenchmarks do RSP em laco de N voltas (PARAM), os mesmos corpos
# repetidos em dois tamanhos e DMA de tamanho LEN (suite em s_rsp2.c). A CPU poe
# o SP_PC em 8*i; o teste i grava em DMEM[4*i] os ciclos do DPC_CLOCK e para.
#include <rsp.inc>

    .set noreorder
    .set at

    .data
    .align 4
RESULTS: .ds.b 0x100
DRAM_ADDR: .long 0
PARAM: .long 0
LEN: .long 0
    .align 4
VDATA: .ds.b 0x40

    .text

    .globl _start
_start:
    j tst_0; nop
    j tst_1; nop
    j tst_2; nop
    j tst_3; nop
    j tst_4; nop
    j tst_5; nop
    j tst_6; nop
    j tst_7; nop
    j tst_8; nop
    j tst_9; nop
    j tst_10; nop
    j tst_11; nop
    j tst_12; nop
    j tst_13; nop
    j tst_14; nop
    j tst_15; nop
    j tst_16; nop
    j tst_17; nop
    j tst_18; nop
    j tst_19; nop
    j tst_20; nop
    j tst_21; nop
    j tst_22; nop
    j tst_23; nop
    j tst_24; nop
    j tst_25; nop
    j tst_26; nop
    j tst_27; nop
    j tst_28; nop
    j tst_29; nop
    j tst_30; nop
    j tst_31; nop
    j tst_32; nop
    j tst_33; nop
    j tst_34; nop
    j tst_35; nop
    j tst_36; nop
    j tst_37; nop
    j tst_38; nop
    j tst_39; nop
    j tst_40; nop
    j tst_41; nop
    j tst_42; nop
    j tst_43; nop
    j tst_44; nop
    j tst_45; nop
    j tst_46; nop
    j tst_47; nop
    j tst_48; nop

.macro BEGIN
    mfc0 s7, COP0_DP_CLOCK
.endm
.macro END idx
    mfc0 s6, COP0_DP_CLOCK
    sub s6, s6, s7
    sw s6, %lo(RESULTS) + 4 * \idx (zero)
    break
    nop
.endm

tst_0:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  nop
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 0

tst_1:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  addu t0, t0, t1
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 1

tst_2:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  lw t2, %lo(VDATA)(zero)
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 2

tst_3:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  lw t2, %lo(VDATA)(zero)
    addu t3, t2, t2
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 3

tst_4:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  lw t2, %lo(VDATA)(zero)
    nop
    addu t3, t2, t2
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 4

tst_5:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  sw t0, %lo(VDATA)(zero)
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 5

tst_6:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  sw t0, %lo(VDATA)(zero)
    lw t2, %lo(VDATA)(zero)
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 6

tst_7:
    lw s1, %lo(PARAM)(zero)
    li s0, %lo(VDATA)
    BEGIN
1:  lqv $v01, 0, 0, s0
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 7

tst_8:
    lw s1, %lo(PARAM)(zero)
    li s0, %lo(VDATA)
    BEGIN
1:  lqv $v01, 0, 0, s0
    vaddc $v02, $v01, $v01
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 8

tst_9:
    lw s1, %lo(PARAM)(zero)
    li s0, %lo(VDATA)
    BEGIN
1:  lqv $v01, 0, 0, s0
    nop
    vaddc $v02, $v01, $v01
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 9

tst_10:
    lw s1, %lo(PARAM)(zero)
    li s0, %lo(VDATA)
    BEGIN
1:  sqv $v01, 0, 0, s0
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 10

tst_11:
    lw s1, %lo(PARAM)(zero)
    li s0, %lo(VDATA)
    BEGIN
1:  sqv $v01, 0, 0, s0
    lqv $v02, 0, 0, s0
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 11

tst_12:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vaddc $v01, $v01, $v02
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 12

tst_13:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vaddc $v01, $v01, $v02
    vaddc $v01, $v01, $v02
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 13

tst_14:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vaddc $v01, $v09, $v10
    vaddc $v02, $v09, $v10
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 14

tst_15:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vaddc $v01, $v09, $v10
    vaddc $v02, $v01, $v10
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 15

tst_16:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vaddc $v01, $v09, $v10
    nop
    vaddc $v02, $v01, $v10
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 16

tst_17:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vaddc $v01, $v09, $v10
    vaddc $v03, $v09, $v10
    vaddc $v02, $v01, $v10
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 17

tst_18:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vmudh $v01, $v01, $v02
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 18

tst_19:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vmacf $v01, $v01, $v02
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 19

tst_20:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vmacf $v01, $v09, $v10
    vmacf $v02, $v09, $v10
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 20

tst_21:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vand $v01, $v01, $v02
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 21

tst_22:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vrcp $v01.e0, $v01.e0
    vaddc $v02, $v01, $v01
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 22

tst_23:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  vmudh $v01, $v09, $v10
    vsar $v02, COP2_ACC_MD
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 23

tst_24:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  mfc2 t2, $v01.e0
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 24

tst_25:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  mfc2 t2, $v01.e0
    addu t3, t2, t2
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 25

tst_26:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  mtc2 t0, $v01.e0
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 26

tst_27:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  mtc2 t0, $v01.e0
    vaddc $v02, $v01, $v01
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 27

tst_28:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  cfc2 t2, COP2_CTRL_VCO
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 28

tst_29:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  ctc2 t0, COP2_CTRL_VCO
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 29

tst_30:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  addu t2, t0, t1
    vaddc $v02, $v09, $v10
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 30

tst_31:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  addu t0, t0, t1
    vaddc $v01, $v01, $v02
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 31

tst_32:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  beq zero, zero, 2f
    nop
2:
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 32

tst_33:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  bne zero, zero, 2f
    nop
2:
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 33

tst_34:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  jal 2f
    nop
2:
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 34

tst_35:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  mfc0 t2, COP0_SP_STATUS
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 35

tst_36:
    lw s1, %lo(PARAM)(zero)
    nop
    BEGIN
1:  mfc0 t2, COP0_DP_CLOCK
    addiu s1, s1, -1
    bnez s1, 1b
    nop
    END 36

tst_37:
    li s0, %lo(VDATA)
    BEGIN
    .rept 8
    nop
    .endr
    END 37

tst_38:
    li s0, %lo(VDATA)
    BEGIN
    .rept 32
    nop
    .endr
    END 38

tst_39:
    li s0, %lo(VDATA)
    BEGIN
    .rept 8
    vaddc $v01, $v01, $v02
    .endr
    END 39

tst_40:
    li s0, %lo(VDATA)
    BEGIN
    .rept 32
    vaddc $v01, $v01, $v02
    .endr
    END 40

tst_41:
    li s0, %lo(VDATA)
    BEGIN
    .rept 8
    vmacf $v01, $v01, $v02
    .endr
    END 41

tst_42:
    li s0, %lo(VDATA)
    BEGIN
    .rept 32
    vmacf $v01, $v01, $v02
    .endr
    END 42

tst_43:
    li s0, %lo(VDATA)
    BEGIN
    .rept 4
    lqv $v01, 0, 0, s0
    vaddc $v02, $v01, $v01
    .endr
    END 43

tst_44:
    li s0, %lo(VDATA)
    BEGIN
    .rept 16
    lqv $v01, 0, 0, s0
    vaddc $v02, $v01, $v01
    .endr
    END 44

tst_45:
    li s0, %lo(VDATA)
    BEGIN
    .rept 4
    lw t2, %lo(VDATA)(zero)
    addu t3, t2, t2
    .endr
    END 45

tst_46:
    li s0, %lo(VDATA)
    BEGIN
    .rept 16
    lw t2, %lo(VDATA)(zero)
    addu t3, t2, t2
    .endr
    END 46

tst_47:
    lw t0, %lo(DRAM_ADDR)(zero)
    lw t2, %lo(LEN)(zero)
    li t1, 0x400
    BEGIN
    mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    mtc0 t2, COP0_DMA_READ
1:  mfc0 t3, COP0_DMA_BUSY
    bnez t3, 1b
    nop
    END 47

tst_48:
    lw t0, %lo(DRAM_ADDR)(zero)
    lw t2, %lo(LEN)(zero)
    li t1, 0x400
    BEGIN
    mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    mtc0 t2, COP0_DMA_WRITE
1:  mfc0 t3, COP0_DMA_BUSY
    bnez t3, 1b
    nop
    END 48
