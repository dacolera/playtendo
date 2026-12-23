# Ritmo do RSP enquanto o RDP desenha. A CPU poe o SP_PC em 8*i e solta o
# RSP; cada modo conta voltas em DMEM[0xFF0] ate a CPU parar o RSP. Usa so
# a DMEM de 0x800 em diante (os comandos do XBUS ficam de 0x000 a 0x7FF).
# DMEM[0xFF8]: endereco na RDRAM para as DMAs.
#include <rsp.inc>

    .set noreorder
    .set at

    .data
    .align 4
DUMMY: .long 0

    .text
    .globl _start
_start:
    j r_alu;    nop
    j r_lqv;    nop
    j r_dmard;  nop
    j r_dmawr;  nop

r_alu:                      # so registradores e uma escrita da contagem
    li t3, 0
1:  addiu t3, t3, 1
    addiu t4, t4, 3
    addiu t5, t5, 5
    j 1b
    sw t3, 0xFF0(zero)

r_lqv:                      # leituras de vetor da DMEM
    li t3, 0
    li t2, 0x800
1:  lqv $v01, 0, 0, t2
    lqv $v02, 0, 16, t2
    addiu t3, t3, 1
    sw t3, 0xFF0(zero)
    addiu t2, t2, 32
    andi t2, t2, 0x3FF
    j 1b
    ori t2, t2, 0x800

r_dmard:                    # DMA de 1 KB da RDRAM para a DMEM, uma por vez
    li t3, 0
    lw t0, 0xFF8(zero)
    li t1, 0x800
    li t2, 1024 - 1
1:  mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    mtc0 t2, COP0_DMA_READ
2:  mfc0 t4, COP0_DMA_BUSY
    bnez t4, 2b
    nop
    addiu t3, t3, 1
    j 1b
    sw t3, 0xFF0(zero)

r_dmawr:                    # DMA de 1 KB da DMEM para a RDRAM, uma por vez
    li t3, 0
    lw t0, 0xFF8(zero)
    li t1, 0x800
    li t2, 1024 - 1
1:  mtc0 t1, COP0_DMA_SPADDR
    mtc0 t0, COP0_DMA_RAMADDR
    mtc0 t2, COP0_DMA_WRITE
2:  mfc0 t4, COP0_DMA_BUSY
    bnez t4, 2b
    nop
    addiu t3, t3, 1
    j 1b
    sw t3, 0xFF0(zero)
