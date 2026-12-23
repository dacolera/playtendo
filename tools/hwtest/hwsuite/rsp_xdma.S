# DMA do SP na DMEM enquanto o RDP le comandos dela (XBUS). A CPU poe o
# SP_PC em 8*i e solta o RSP. Cada volta: uma DMA de DMEM[0xFEC] + 1 bytes
# entre a RDRAM (DMEM[0xFF8]) e a DMEM 0x800, espera o fim, gira DMEM[0xFF4]
# voltas vazias e soma 1 em DMEM[0xFF0]. Os comandos ficam de 0x000 a 0x7FF.
#include <rsp.inc>

    .set noreorder
    .set at

    .data
    .align 4
DUMMY: .long 0

    .text
    .globl _start
_start:
    j x_rd;  nop
    j x_wr;  nop

x_rd:
    li t3, 0
    lw t0, 0xFF8(zero)
    lw t2, 0xFEC(zero)
    lw t5, 0xFF4(zero)
    li t1, 0x800
1:  mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    mtc0 t2, COP0_DMA_READ
2:  mfc0 t4, COP0_DMA_BUSY
    bnez t4, 2b
    move t6, t5
3:  bgtz t6, 3b
    addiu t6, t6, -1
    addiu t3, t3, 1
    j 1b
    sw t3, 0xFF0(zero)

x_wr:
    li t3, 0
    lw t0, 0xFF8(zero)
    lw t2, 0xFEC(zero)
    lw t5, 0xFF4(zero)
    li t1, 0x800
1:  mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    mtc0 t2, COP0_DMA_WRITE
2:  mfc0 t4, COP0_DMA_BUSY
    bnez t4, 2b
    move t6, t5
3:  bgtz t6, 3b
    addiu t6, t6, -1
    addiu t3, t3, 1
    j 1b
    sw t3, 0xFF0(zero)
