# Carga do RSP na DMEM enquanto o RDP le comandos dela (XBUS). A CPU poe o
# SP_PC em 8*i e solta o RSP; cada modo roda ate a CPU parar o RSP. Usa so a
# DMEM de 0x800 a 0xFFF (os comandos ficam de 0x000 a 0x7FF).
#include <rsp.inc>

    .set noreorder
    .set at

    .data
    .align 4
DUMMY: .long 0

    .text
    .globl _start
_start:
    j m_spin;  nop
    j m_lw;    nop
    j m_sw;    nop
    j m_lqv;   nop

m_spin:                     # so registradores
1:  addiu t0, t0, 1
    j 1b
    addiu t1, t1, 1

m_lw:                       # le palavras da DMEM sem parar
    li t2, 0x800
1:  lw t0, 0(t2)
    lw t1, 4(t2)
    addiu t2, t2, 8
    andi t2, t2, 0x7FF
    j 1b
    ori t2, t2, 0x800

m_sw:                       # escreve palavras na DMEM sem parar
    li t2, 0x800
1:  sw t0, 0(t2)
    sw t1, 4(t2)
    addiu t2, t2, 8
    andi t2, t2, 0x7FF
    j 1b
    ori t2, t2, 0x800

m_lqv:                      # le vetores de 16 bytes da DMEM sem parar
    li t2, 0x800
1:  lqv $v01, 0, 0, t2
    lqv $v02, 0, 16, t2
    addiu t2, t2, 32
    andi t2, t2, 0x7FF
    j 1b
    ori t2, t2, 0x800
