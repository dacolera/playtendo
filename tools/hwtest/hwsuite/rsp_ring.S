# Entrega de uma lista do RDP por um anel na DMEM (XBUS), como o microcodigo
# do Fox Sports College Hoops '99. Entrada 0: anel. Entradas 1 e 2: so
# consulta DPC_STATUS ou DPC_CURRENT sem parar (carga para a lista da RDRAM).
# Parametros na DMEM: 0xFC0 endereco do primeiro registro na RDRAM (8 bytes
# com o tamanho em bytes e depois o comando), 0xFC4 numero de comandos, 0xFC8
# modo, 0xFCC base do anel, 0xFD0 topo. Modo: bit 0 adiantado (na volta do
# anel espera so START/END pendentes e segue escrevendo com o RDP ocupado,
# cuidando para nao passar do DPC_CURRENT; sem ele espera o RDP parar), bit 1
# consulta rara (200 voltas entre consultas), bit 2 DPC_END so no fim de cada
# passada (sem o bit 0). Saida: 0xFE0 esperas na volta, 0xFE4 esperas de
# espaco. O registro e lido por DMA para a DMEM 0x000.
#include <rsp.inc>

    .set noreorder
    .set at

    .data
    .align 4
DUMMY: .long 0

    .text
    .globl _start
_start:
    j ring;     nop
    j pollst;   nop
    j pollcur;  nop

pollst:
1:  mfc0 t0, COP0_DP_STATUS
    j 1b
    addiu t1, t1, 1
pollcur:
1:  mfc0 t0, COP0_DP_CURRENT
    j 1b
    addiu t1, t1, 1

ring:
    lw s0, 0xFC0(zero)
    lw s1, 0xFC4(zero)
    lw s2, 0xFC8(zero)
    lw s3, 0xFCC(zero)
    lw s4, 0xFD0(zero)
    move s5, s3
    li s6, 0
    li s7, 0
    andi t0, s2, 1
    li k1, 0x760
    beqz t0, 1f
    nop
    li k1, 0x600
1:  mtc0 s3, COP0_DP_START
loop:
    beqz s1, done
    nop
    mtc0 zero, COP0_DMA_SPADDR
    mtc0 s0, COP0_DMA_RAMADDR
    li t0, 191
    mtc0 t0, COP0_DMA_READ
1:  mfc0 t0, COP0_DMA_BUSY
    bnez t0, 1b
    nop
    lw t1, 0(zero)              # tamanho do comando em bytes
    addiu s0, s0, 8
    addu s0, s0, t1
    addu t2, s5, t1
    sltu t3, s4, t2             # passa do topo: volta ao comeco
    beqz t3, room
    nop
    andi t4, s2, 4
    beqz t4, wrapwait
    nop
    mtc0 s5, COP0_DP_END        # fim da passada
wrapwait:
    mfc0 t0, COP0_DP_STATUS
    and t0, t0, k1
    beqz t0, 3f
    nop
    jal delay
    addiu s6, s6, 1
    j wrapwait
    nop
3:  mtc0 s3, COP0_DP_START
    move s5, s3
room:
    andi t4, s2, 1
    beqz t4, write
    nop
roomwait:
    mfc0 t0, COP0_DP_CURRENT
    andi t0, t0, 0xFFF
    sltu t3, s5, t0             # o RDP ainda le adiante na passada anterior
    beqz t3, write
    nop
    addu t2, s5, t1
    addiu t2, t2, 176
    sltu t3, t2, t0
    bnez t3, write
    nop
    jal delay
    addiu s7, s7, 1
    j roomwait
    nop
write:
    li t5, 8
    move t6, s5
    addu t7, s5, t1
4:  lw t0, 0(t5)
    lw t2, 4(t5)
    sw t0, 0(t6)
    sw t2, 4(t6)
    addiu t6, t6, 8
    bne t6, t7, 4b
    addiu t5, t5, 8
    move s5, t7
    andi t4, s2, 4
    bnez t4, 5f
    nop
    mtc0 s5, COP0_DP_END
5:  j loop
    addiu s1, s1, -1
done:
    andi t4, s2, 4
    beqz t4, 6f
    nop
    mtc0 s5, COP0_DP_END
6:  sw s6, 0xFE0(zero)
    sw s7, 0xFE4(zero)
    break
    nop
delay:
    andi t4, s2, 2
    beqz t4, 9f
    li t4, 200
8:  bnez t4, 8b
    addiu t4, t4, -1
9:  jr ra
    nop
