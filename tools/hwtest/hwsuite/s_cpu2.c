// CPU por classe de instrucao, em dois tamanhos (s_cpu2_tests.inc, gerado por
// gen_cpu2.py), e o custo da falta no cache de dados por padrao de acesso.
// Tempos em ticks do COUNT (2 ciclos da CPU), interrupcoes desligadas.
#include <string.h>

#include "common.h"

static float fa = 1.25f, fb = 0.75f;
static double da = 1.25, db = 0.75;
static uint32_t c2mem[8] __attribute__((aligned(32)));
static uint32_t c2ubuf[64] __attribute__((aligned(64)));
static void *c2umem, *c2dmem;

// O corpo roda duas vezes seguidas e vale a segunda: os caches ficam quentes
// sem nenhuma chamada no meio (uma chamada pode tirar linhas do corpo do
// cache de instrucoes e a medida passa a depender do arranjo do programa).
#define BODY2(name, n, setup, body)                                                             \
    static uint32_t __attribute__((noinline)) name(void) {                                      \
        uint32_t c0, c1;                                                                        \
        asm volatile(".set push\n.set noreorder\n.set mips3\n" setup                            \
                     "li $t9, 2\n9:\nmfc0 %0, $9\n"                                             \
                     ".rept " #n "\n" body "\n.endr\n"                                          \
                     "mfc0 %1, $9\naddiu $t9, $t9, -1\nbnez $t9, 9b\nnop\n.set pop\n"            \
                     : "=&r"(c0), "=&r"(c1)                                                      \
                     : "r"(c2mem), "f"(fa), "f"(fb), "f"(da), "f"(db), "r"(c2umem), "r"(c2dmem)  \
                     : "t0", "t1", "t2", "t3", "t9", "ra", "lo", "hi", "$f0", "$f2", "$f4", "memory"); \
        return c1 - c0;                                                                         \
    }

typedef struct {
    const char *name;
    uint32_t (*fn)(void);
    int n, instrs;
} c2test_t;

#include "s_cpu2_tests.inc"

void suite_cpu2(void) {
    c2umem = UNCACHED(c2ubuf);
    c2dmem = (void *)0xA4000000;
    out_begin("cpu2");
    out_printf("test,n,instrs,ticks_min,ticks_max\n");
    for (unsigned t = 0; t < sizeof c2tests / sizeof c2tests[0]; ++t) {
        if (!(t & 31)) status("cpu2 %u de %u", t, (unsigned)(sizeof c2tests / sizeof c2tests[0]));
        uint32_t lo = ~0u, hi = 0;
        for (int r = 0; r < 3; ++r) {
            memset(c2mem, 0, sizeof c2mem);
            c2mem[2] = (uint32_t)c2mem;
            disable_interrupts();
            const uint32_t c = c2tests[t].fn();
            enable_interrupts();
            if (c < lo) lo = c;
            if (c > hi) hi = c;
        }
        out_printf("%s,%d,%d,%lu,%lu\n", c2tests[t].name, c2tests[t].n, c2tests[t].instrs, (unsigned long)lo, (unsigned long)hi);
        if ((t & 63) == 63) out_flush();
    }
    out_end();
}

// ---------------------------------------------------------------- dmiss2

// n acessos de 4 instrucoes cada (a carga ou escrita nao e usada em seguida).
static uint32_t __attribute__((noinline)) dm_pass(void *p, uint32_t n, uint32_t stride, int wr) {
    uint32_t c0, c1;
    if (wr)
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nsw $zero, 0(%2)\naddiu %3, %3, -1\nbnez %3, 1b\naddu %2, %2, %4\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(p), "+r"(n)
                     : "r"(stride)
                     : "memory");
    else
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nlw $t0, 0(%2)\naddiu %3, %3, -1\nbnez %3, 1b\naddu %2, %2, %4\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(p), "+r"(n)
                     : "r"(stride)
                     : "t0", "memory");
    return c1 - c0;
}

// Enche o cache de dados (512 linhas) com outra regiao, limpa ou suja.
static uint8_t dm_other[8192] __attribute__((aligned(4096)));
static uint8_t dm_buf[8192] __attribute__((aligned(4096)));
static void dm_prep(int dirty) {
    volatile uint32_t *e = (volatile uint32_t *)dm_other;
    data_cache_hit_writeback_invalidate(dm_buf, sizeof dm_buf);
    for (uint32_t i = 0; i < sizeof dm_other / 4; i += 4) {
        if (dirty) e[i] = i;
        else (void)e[i];
    }
}

void suite_dmiss2(void) {
    static const uint32_t strides[] = {16, 32, 64, 128, 256};
    out_begin("dmiss2");
    out_printf("region,prep,op,stride,n,rep,cold,warm\n");
    for (int bank = 0; bank < 2; ++bank) {
        // Banco baixo: buffer do programa. Banco alto: 8 KB livres no ultimo
        // megabyte (longe da pilha, que desce do topo, e do heap).
        void *base = bank ? (void *)0x80380000 : (void *)dm_buf;
        for (int dirty = 0; dirty < 2; ++dirty)
            for (int wr = 0; wr < 2; ++wr)
                for (unsigned s = 0; s < sizeof strides / sizeof strides[0]; ++s) {
                    const uint32_t n = 8192 / strides[s] > 256 ? 256 : 8192 / strides[s];
                    for (int r = 0; r < 3; ++r) {
                        disable_interrupts();
                        if (bank) data_cache_hit_writeback_invalidate(base, 8192);
                        dm_prep(dirty);
                        const uint32_t cold = dm_pass(base, n, strides[s], wr);
                        const uint32_t warm = dm_pass(base, n, strides[s], wr);
                        enable_interrupts();
                        out_printf("%s,%s,%s,%lu,%lu,%d,%lu,%lu\n", bank ? "bank3" : "prog", dirty ? "dirty" : "clean", wr ? "wr" : "rd",
                                   (unsigned long)strides[s], (unsigned long)n, r, (unsigned long)cold, (unsigned long)warm);
                    }
                }
        out_flush();
    }
    out_end();
}
