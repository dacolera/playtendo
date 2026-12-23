// Memoria e disputa: tempos da CPU (leitura/escrita sem cache, falta de
// cache de dados e de instrucoes, writeback), do DMA do RSP e do DMA do PI,
// com o RDP parado e com o RDP desenhando no banco 2 (fill ou Z). Tambem o
// contrario: quanto o RDP perde com a CPU lendo sem cache o tempo todo.
// Tempos em ticks do COUNT (2 ciclos da CPU); o menor de 3.
#include <string.h>

#include "common.h"

#define W 320
#define H 240

static uint8_t cpu_buf[16384] __attribute__((aligned(16)));  // banco 0
#define SAME_BANK_BUF 0x2C0000                                  // banco 2, longe da cor e do Z

void nop_block(void);
asm(".section .text\n.align 5\n.globl nop_block\nnop_block:\n.set noreorder\n.rept 1023\nnop\n.endr\njr $ra\nnop\n.set reorder\n");

static uint64_t u(uint64_t v, int sh) { return v << sh; }

// Carga do RDP: fill 16 bits de tela cheia x8 ou retangulo com Z x3.
static void rdp_load(int kind) {
    put(u(0x2D, 56) | u(W * 4, 12) | (H * 4));
    put(u(0x3F, 56) | u(2, 51) | u(W - 1, 32) | addr_c);
    put(u(0x3E, 56) | addr_zs);
    if (kind == 1) {
        put(u(0x2F, 56) | u(3, 52) | u(3, 38) | u(3, 36));
        put(u(0x37, 56) | 0x12345678);
        for (int i = 0; i < 8; ++i) put(u(0x36, 56) | u((W - 1) * 4, 44) | u((H - 1) * 4, 32));
    } else {
        put(u(0x3C, 56) | u(15, 52) | u(31, 47) | u(7, 44) | u(7, 41) | u(15, 37) | u(31, 32) | u(15, 28) | u(15, 24) |
            u(7, 21) | u(7, 18) | u(3, 15) | u(7, 12) | u(3, 9) | u(3, 6) | u(7, 3) | 3);
        put(u(0x3A, 56) | 0xFFFFFFFF);
        put(u(0x2F, 56) | u(0, 52) | u(3, 38) | u(3, 36) | 0x34);  // z cmp + upd, z prim
        for (int i = 0; i < 3; ++i) {
            put(u(0x2E, 56) | u(0x7FFF - i * 0x1000, 16));
            put(u(0x36, 56) | u(W * 4, 44) | u(H * 4, 32));
        }
    }
}

static void zclear(void) {
    put(u(0x2D, 56) | u(W * 4, 12) | (H * 4));
    put(u(0x2F, 56) | u(3, 52));
    put(u(0x3F, 56) | u(2, 51) | u(W - 1, 32) | addr_zs);
    put(u(0x37, 56) | 0xFFFCFFFC);
    put(u(0x36, 56) | u((W - 1) * 4, 44) | u((H - 1) * 4, 32));
    rdp_run();
}

static uint32_t sink;

static uint32_t t_ucread(uint32_t base) {
    volatile uint32_t *p = UNCACHED(base);
    uint32_t s = 0;
    const uint32_t c0 = C0_COUNT();
    for (int i = 0; i < 1024; ++i) s += p[i];
    const uint32_t c = C0_COUNT() - c0;
    sink += s;
    return c;
}
static uint32_t t_ucwrite(uint32_t base) {
    volatile uint32_t *p = UNCACHED(base);
    const uint32_t c0 = C0_COUNT();
    for (int i = 0; i < 1024; ++i) p[i] = (uint32_t)i;
    return C0_COUNT() - c0;
}
static uint32_t t_dmiss(uint32_t base) {
    volatile uint32_t *p = (volatile uint32_t *)(0x80000000u | base);
    data_cache_hit_writeback_invalidate((void *)(0x80000000u | base), 8192);
    uint32_t s = 0;
    const uint32_t c0 = C0_COUNT();
    for (int i = 0; i < 8192 / 4; i += 4) s += p[i];
    const uint32_t c = C0_COUNT() - c0;
    sink += s;
    return c;
}
static uint32_t t_dwb(uint32_t base) {
    volatile uint32_t *p = (volatile uint32_t *)(0x80000000u | base);
    data_cache_hit_writeback_invalidate((void *)(0x80000000u | base), 8192);
    for (int i = 0; i < 8192 / 4; ++i) p[i] = (uint32_t)i;
    const uint32_t c0 = C0_COUNT();
    data_cache_hit_writeback((void *)(0x80000000u | base), 8192);
    return C0_COUNT() - c0;
}
static uint32_t t_imiss(uint32_t unused) {
    (void)unused;
    inst_cache_hit_invalidate(nop_block, 4096);
    const uint32_t c0 = C0_COUNT();
    nop_block();
    return C0_COUNT() - c0;
}
static uint32_t t_ihit(uint32_t unused) {
    (void)unused;
    nop_block();
    const uint32_t c0 = C0_COUNT();
    nop_block();
    return C0_COUNT() - c0;
}
static uint32_t sp_dma(uint32_t base, int write, uint32_t len) {
    while (HW_SP_STATUS & 0x1C) {}
    HW_SP_MEM = 0;
    HW_SP_DRAM = base;
    const uint32_t c0 = C0_COUNT();
    if (write) HW_SP_WR = len - 1;
    else HW_SP_RD = len - 1;
    while (HW_SP_STATUS & 0x0C) {}
    return C0_COUNT() - c0;
}
static uint32_t t_sprd(uint32_t base) { return sp_dma(base, 0, 4096); }
static uint32_t t_spwr(uint32_t base) { return sp_dma(base, 1, 4096); }
static uint32_t t_pi(uint32_t base) {
    while (PI_REG(4) & 3) {}
    PI_REG(0) = base;
    PI_REG(1) = 0x10100000;
    const uint32_t c0 = C0_COUNT();
    PI_REG(3) = 65536 - 1;
    while (PI_REG(4) & 3) {}
    const uint32_t c = C0_COUNT() - c0;
    PI_REG(4) = 2;
    return c;
}

typedef struct {
    const char *name;
    uint32_t (*fn)(uint32_t);
    int bank2;
} mtest_t;

static const mtest_t mtests[] = {
    {"ucread 1024w", t_ucread, 0},  {"ucread 1024w b2", t_ucread, 1}, {"ucwrite 1024w", t_ucwrite, 0},
    {"ucwrite 1024w b2", t_ucwrite, 1}, {"dmiss 512l", t_dmiss, 0},  {"dmiss 512l b2", t_dmiss, 1},
    {"dwb 8K", t_dwb, 0},           {"dwb 8K b2", t_dwb, 1},         {"imiss 128l", t_imiss, 0},
    {"ihit 1024i", t_ihit, 0},      {"sprd 4K", t_sprd, 0},          {"sprd 4K b2", t_sprd, 1},
    {"spwr 4K", t_spwr, 0},         {"spwr 4K b2", t_spwr, 1},       {"pi 64K", t_pi, 0},
    {"pi 64K b2", t_pi, 1},
};

void suite_mem(void) {
    out_begin("mem");
    out_printf("test,load,ticks_min,ticks_max,rdp_still_busy\n");
    static const char *loads[3] = {"idle", "fill16", "zrect"};
    for (unsigned t = 0; t < sizeof mtests / sizeof mtests[0]; ++t) {
        const mtest_t *T = &mtests[t];
        const uint32_t base = T->bank2 ? SAME_BANK_BUF : PhysicalAddr(cpu_buf);
        for (int l = 0; l < 3; ++l) {
            uint32_t lo = ~0u, hi = 0;
            int busy = 1;
            for (int r = 0; r < 3; ++r) {
                if (l == 2) zclear();
                if (l) {
                    rdp_load(l);
                    rdp_start();  // desliga as interrupcoes
                    // Espera o RDP entrar em regime.
                    const uint32_t w0 = C0_COUNT();
                    while (C0_COUNT() - w0 < 2000) {}
                } else {
                    disable_interrupts();
                }
                const uint32_t c = T->fn(base);
                if (l) {
                    busy &= (DPC[3] & 0x20) != 0;
                    rdp_wait();  // religa as interrupcoes
                } else {
                    enable_interrupts();
                }
                if (c < lo) lo = c;
                if (c > hi) hi = c;
            }
            out_printf("%s,%s,%lu,%lu,%d\n", T->name, loads[l], (unsigned long)lo, (unsigned long)hi, l ? busy : 0);
        }
    }
    // O RDP com a CPU disputando: a carga de Z sozinha e com a CPU lendo sem
    // cache no banco 2 (e no banco 0) ate o RDP acabar.
    out_printf("# rdp sob disputa: pipe (ciclos do RCP)\n");
    // Modos 4 a 11: a CPU escrevendo sem cache (banco 2 e 0) e lendo (banco
    // 0 e 2), e quantas vezes ela acessou (ultima coluna).
    static const struct { const char *name; int load, cpu; } modes[12] = {
        {"rdp zrect alone", 2, 0},           {"rdp zrect + cpu ucread b2", 2, 1},
        {"rdp fill16 alone", 1, 0},          {"rdp fill16 + cpu ucread b2", 1, 1},
        {"rdp fill16 + cpu ucwrite b2", 1, 2}, {"rdp zrect + cpu ucwrite b2", 2, 2},
        {"rdp fill16 + cpu ucwrite b0", 1, 3}, {"rdp zrect + cpu ucwrite b0", 2, 3},
        {"rdp fill16 + cpu ucread b0", 1, 4},  {"rdp zrect + cpu ucread b0", 2, 4},
        {"rdp fill16 + cpu ucread b2 n", 1, 5}, {"rdp zrect + cpu ucread b2 n", 2, 5},
    };
    for (int mode = 0; mode < 12; ++mode) {
        uint32_t lo = ~0u, nlo = 0;
        for (int r = 0; r < 3; ++r) {
            zclear();
            rdp_load(modes[mode].load);
            rdp_start();
            uint32_t n = 0;
            const int c = modes[mode].cpu;
            if (c == 1) {  // o laco das primeiras rodadas, sem contar
                volatile uint32_t *p = UNCACHED(SAME_BANK_BUF);
                uint32_t s = 0;
                while (!(HW_MI_INTR & 0x20)) s += p[s & 1023];
                sink += s;
            } else if (c == 4 || c == 5) {
                volatile uint32_t *p = UNCACHED(c == 5 ? SAME_BANK_BUF : PhysicalAddr(cpu_buf));
                uint32_t s = 0;
                while (!(HW_MI_INTR & 0x20)) {
                    s += p[n & 1023];
                    ++n;
                }
                sink += s;
            } else if (c == 2 || c == 3) {
                volatile uint32_t *p = UNCACHED(c == 2 ? SAME_BANK_BUF : PhysicalAddr(cpu_buf));
                while (!(HW_MI_INTR & 0x20)) {
                    p[n & 1023] = n;
                    ++n;
                }
            }
            const meas_t m = rdp_wait();
            if (m.pipe < lo) {
                lo = m.pipe;
                nlo = n;
            }
        }
        out_printf("%s,pipe,%lu,%lu,%lu\n", modes[mode].name, (unsigned long)lo, (unsigned long)lo, (unsigned long)nlo);
    }
    out_end();
}
