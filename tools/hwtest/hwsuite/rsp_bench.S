# Microbenchmarks do RSP. A CPU poe o SP_PC em 8*i (tabela de saltos) e solta
# o RSP; o teste i le o DPC_CLOCK antes e depois do corpo, grava a diferenca
# em DMEM[4*i] e para (break). DMEM[0x100]: endereco na RDRAM para os DMAs.
#include <rsp.inc>

    .set noreorder
    .set at

    .data
    .align 4
RESULTS: .ds.b 0x100
DRAM_ADDR: .long 0
    .align 4
VDATA: .ds.b 0x40

    .text

#define NTESTS 20

    .globl _start
_start:
    j t_empty;  nop
    j t_nop;    nop
    j t_addu_dep; nop
    j t_addu_ind; nop
    j t_lw_use; nop
    j t_lw_free; nop
    j t_vadd_dep; nop
    j t_vadd_ind; nop
    j t_vmudh_dep; nop
    j t_vlq_use; nop
    j t_dual; nop
    j t_branch; nop
    j t_mfc2_use; nop
    j t_vrcp_dep; nop
    j t_dma_rd4k; nop
    j t_dma_wr4k; nop
    j t_dma_rd8; nop
    j t_sqv_lqv; nop
    j t_vmacf_dep; nop
    j t_vsar; nop
    j t_sync_read; nop
    j t_sync_write; nop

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

t_empty:
    BEGIN
    END 0

t_nop:
    BEGIN
    .rept 32
    nop
    .endr
    END 1

t_addu_dep:
    li t0, 1
    li t1, 3
    BEGIN
    .rept 32
    addu t0, t0, t1
    .endr
    END 2

t_addu_ind:
    li t0, 1
    li t1, 3
    BEGIN
    .rept 16
    addu t2, t0, t1
    addu t3, t0, t1
    .endr
    END 3

t_lw_use:
    BEGIN
    .rept 16
    lw t2, %lo(VDATA)(zero)
    addu t3, t2, t2
    .endr
    END 4

t_lw_free:
    BEGIN
    .rept 16
    lw t2, %lo(VDATA)(zero)
    addu t3, t0, t0
    .endr
    END 5

t_vadd_dep:
    BEGIN
    .rept 32
    vaddc $v01, $v01, $v02
    .endr
    END 6

t_vadd_ind:
    BEGIN
    .rept 8
    vaddc $v01, $v09, $v10
    vaddc $v02, $v09, $v10
    vaddc $v03, $v09, $v10
    vaddc $v04, $v09, $v10
    .endr
    END 7

t_vmudh_dep:
    BEGIN
    .rept 32
    vmudh $v01, $v01, $v02
    .endr
    END 8

t_vlq_use:
    li s0, %lo(VDATA)
    BEGIN
    .rept 16
    lqv $v01, 0, 0, s0
    vaddc $v02, $v01, $v01
    .endr
    END 9

t_dual:
    BEGIN
    .rept 16
    addu t2, t0, t1
    vaddc $v02, $v09, $v10
    .endr
    END 10

t_branch:
    BEGIN
    .rept 16
    beq zero, zero, 1f
    nop
1:
    .endr
    END 11

t_mfc2_use:
    BEGIN
    .rept 16
    mfc2 t2, $v01.e0
    addu t3, t2, t2
    .endr
    END 12

t_vrcp_dep:
    BEGIN
    .rept 16
    vrcp $v01.e0, $v01.e0
    vaddc $v02, $v01, $v01
    .endr
    END 13

t_dma_rd4k:
    lw t0, %lo(DRAM_ADDR)(zero)
    li t1, 0x400
    BEGIN
    mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    li t2, 4096 - 1
    mtc0 t2, COP0_DMA_READ
1:  mfc0 t3, COP0_DMA_BUSY
    bnez t3, 1b
    nop
    END 14

t_dma_wr4k:
    lw t0, %lo(DRAM_ADDR)(zero)
    li t1, 0x400
    BEGIN
    mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    li t2, 4096 - 1
    mtc0 t2, COP0_DMA_WRITE
1:  mfc0 t3, COP0_DMA_BUSY
    bnez t3, 1b
    nop
    END 15

t_dma_rd8:
    lw t0, %lo(DRAM_ADDR)(zero)
    li t1, 0x400
    BEGIN
    .rept 16
    mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    mtc0 zero, COP0_DMA_READ
    .endr
1:  mfc0 t3, COP0_DMA_BUSY
    bnez t3, 1b
    nop
    END 16

t_sqv_lqv:
    li s0, %lo(VDATA)
    BEGIN
    .rept 16
    sqv $v01, 0, 0, s0
    lqv $v02, 0, 0, s0
    .endr
    END 17

t_vmacf_dep:
    BEGIN
    .rept 32
    vmacf $v01, $v01, $v02
    .endr
    END 18

t_vsar:
    BEGIN
    .rept 16
    vmudh $v01, $v09, $v10
    vsar $v02, COP2_ACC_MD
    .endr
    END 19

# Sincronismo com a CPU (hwsuite s_sync.c). Resultados: DMEM 0x200 (valor) e
# 0x300 (DPC_CLOCK), 32 entradas.

# 20: le por DMA, 32 vezes, a palavra que a CPU reescreve com o COUNT.
t_sync_read:
    li s0, 0
    li s1, 0x180
    lw s2, %lo(DRAM_ADDR)(zero)
1:  mtc0 s1, COP0_DMA_SPADDR
    mtc0 s2, COP0_DMA_RAMADDR
    li t2, 7
    mtc0 t2, COP0_DMA_READ
2:  mfc0 t3, COP0_DMA_BUSY
    bnez t3, 2b
    nop
    mfc0 t4, COP0_DP_CLOCK
    lw t5, 0x180(zero)
    sw t5, 0x200(s0)
    sw t4, 0x300(s0)
    li t6, 100
3:  addiu t6, t6, -1
    bnez t6, 3b
    nop
    addiu s0, s0, 4
    li t7, 128
    bne s0, t7, 1b
    nop
    break
    nop

# 21: escreve por DMA, 32 vezes, um contador que a CPU fica lendo.
t_sync_write:
    li s0, 0
    li s1, 0x188
    lw s2, %lo(DRAM_ADDR)(zero)
1:  addiu t5, s0, 4
    sw t5, 0x188(zero)
    mfc0 t4, COP0_DP_CLOCK
    mtc0 s1, COP0_DMA_SPADDR
    mtc0 s2, COP0_DMA_RAMADDR
    li t2, 7
    mtc0 t2, COP0_DMA_WRITE
2:  mfc0 t3, COP0_DMA_BUSY
    bnez t3, 2b
    nop
    sw t4, 0x300(s0)
    sw t5, 0x200(s0)
    li t6, 300
3:  addiu t6, t6, -1
    bnez t6, 3b
    nop
    addiu s0, s0, 4
    li t7, 128
    bne s0, t7, 1b
    nop
    break
    nop
