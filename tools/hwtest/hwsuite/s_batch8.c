// Lote 8: a CPU contra a busca do VI em mais modos de video (cpuvi2), o
// tempo acesso a acesso dentro de uma linha (cpuvit), pares de acessos sem
// cache com intervalo variavel (cpu3, s_cpu3_tests.inc gerado por
// gen_cpu3.py) e a CPU com o RDP ocupado (cpuvirdp). Tempos em ticks do COUNT
// (2 ciclos da CPU), interrupcoes desligadas.
#include <string.h>

#include "common.h"

// Filtros 0 a 3 em 320 e 640 pixels com linha inteira, 640 entrelacado com
// meia linha, e modos lidos de jogos (os bits de VI_CTRL sao os que o
// vig_with troca: filtro, serrate, divot, gamma e dither).
static const vicfg_t kModes[] = {
    {"f3_320", 0x300, 320, 0x200, 0x400, 0, 0, 0},       {"f0_320", 0x000, 320, 0x200, 0x400, 0, 0, 0},
    {"f1_320", 0x100, 320, 0x200, 0x400, 0, 0, 0},       {"f2_320", 0x200, 320, 0x200, 0x400, 0, 0, 0},
    {"f3_640", 0x300, 640, 0x400, 0x400, 0, 0, 0},       {"f0_640", 0x000, 640, 0x400, 0x400, 0, 0, 0},
    {"f1_640", 0x100, 640, 0x400, 0x400, 0, 0, 0},       {"f2_640", 0x200, 640, 0x400, 0x400, 0, 0, 0},
    {"f0_640i", 0x040, 640, 0x400, 0x02000800, 0, 0, 0}, {"f2_640i", 0x240, 640, 0x400, 0x02000800, 0, 0, 0},
    {"g_f2_400i", 0x244, 400, 0x280, 0x02000800, 0, 0, 0},
    {"g_f0_640i_divot", 0x10050, 640, 0x400, 0x02000800, 0, 0x002301FD, 0},
    {"g_f0_320i", 0x10044, 320, 0x200, 0x02000800, 0, 0, 0},
    {"g_f0_440", 0x10014, 440, 0x2C0, 0x580, 0, 0, 0}};
#define NMODES (sizeof kModes / sizeof kModes[0])

// ---------------------------------------------------------------- cpuvi2

// Faltas do cache de instrucoes: uma cadeia de saltos, um por linha de 32
// bytes, em 32 KB (o dobro do cache: a segunda metade tira a primeira).
#define IM_BASE 0x803A0000u
static void im_build(uint32_t lines) {
    uint32_t *c = (uint32_t *)IM_BASE;
    for (uint32_t i = 0; i < lines; ++i) {
        const uint32_t next = IM_BASE + (i + 1) * 32;
        c[i * 8] = i + 1 < lines ? 0x08000000u | ((next >> 2) & 0x03FFFFFFu) : 0x03E00008u;  // j proxima / jr ra
        for (int k = 1; k < 8; ++k) c[i * 8 + k] = 0;
    }
    data_cache_hit_writeback_invalidate(c, lines * 32);
    inst_cache_hit_invalidate(c, lines * 32);
}
typedef struct { uint32_t passes, ticks; } imjob_t;
static void __attribute__((noinline)) im_work(void *arg) {
    imjob_t *j = (imjob_t *)arg;
    void (*fn)(void) = (void (*)(void))IM_BASE;
    const uint32_t c0 = C0_COUNT();
    for (uint32_t k = j->passes; k; --k) fn();
    j->ticks = C0_COUNT() - c0;
}

void suite_cpuvi2(void) {
    static const char *kinds[] = {"alu", "urd", "uwr", "dmiss", "imiss"};
    static const uint32_t nlong[] = {600000, 50000, 100000, 49152, 49152}, nshort[] = {3000, 256, 512, 256, 256};
    out_begin("cpuvi2");
    out_printf("cfg,work,phase,rep,n,ticks,line0,line1,ctrl,err\n");
    for (unsigned k = 0; k < NMODES; ++k) {
        status("cpuvi2 %s (%u de %u)", kModes[k].name, k + 1, (unsigned)NMODES);
        for (int w = 0; w < 5; ++w)
            for (int ph = 0; ph < 3; ++ph)
                for (int r = 0; r < 2; ++r) {
                    const uint32_t n = ph == 0 ? nlong[w] : nshort[w];
                    uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0, ticks;
                    const char *err;
                    if (w < 4) {
                        // Faltas de dados: a regiao sai do cache antes (o laco curto repete as mesmas linhas).
                        if (w == 3) data_cache_hit_writeback_invalidate((void *)0x80380000, 0x10000);
                        cvjob_t j = {w, n, 0};
                        err = vig_with(&kModes[k], ph == 0 ? 0x30 : ph == 1 ? 0x80 : 0, cv_work, &j, &l0, &l1, &ctl, &org);
                        ticks = j.ticks;
                    } else {
                        // Longo: 1024 linhas em roda. Curto: 256 linhas fora do cache, uma passada.
                        im_build(ph == 0 ? 1024 : 256);
                        imjob_t j = {ph == 0 ? n / 1024 : 1, 0};
                        err = vig_with(&kModes[k], ph == 0 ? 0x30 : ph == 1 ? 0x80 : 0, im_work, &j, &l0, &l1, &ctl, &org);
                        ticks = j.ticks;
                    }
                    out_printf("%s,%s,%s,%d,%lu,%lu,%lu,%lu,%08lX,%s\n", kModes[k].name, kinds[w], ph == 0 ? "long" : ph == 1 ? "visible" : "vblank", r,
                               (unsigned long)n, (unsigned long)ticks, (unsigned long)l0, (unsigned long)l1, (unsigned long)ctl, err ? err : "");
                }
        out_flush();
    }
    out_end();
}

// ---------------------------------------------------------------- cpuvit

// 1024 acessos seguidos, cada um com o COUNT gravado antes na DMEM (escrita
// que nao passa pela RDRAM; o RSP fica parado). gap: nops entre o acesso e o
// fim da volta, para mudar o periodo do laco. %1 = registro (DMEM), %2 =
// endereco do acesso, %3 = passo do endereco.
#define TRACE_N 1024
#define TRACE(name, access, gap)                                                                                    \
    static void __attribute__((noinline)) name(void *p, uint32_t stride) {                                         \
        uint32_t n = TRACE_N;                                                                                      \
        volatile uint32_t *q = (volatile uint32_t *)0xA4000000;                                                    \
        asm volatile(".set push\n.set noreorder\n1:\nmfc0 $t0, $9\nsw $t0, 0(%1)\n" access "\n.rept " #gap "\nnop\n.endr\n" \
                     "addiu %0, %0, -1\naddiu %1, %1, 4\nbnez %0, 1b\naddu %2, %2, %3\n.set pop\n"                  \
                     : "+r"(n), "+r"(q), "+r"(p)                                                                   \
                     : "r"(stride)                                                                                 \
                     : "t0", "t1", "memory");                                                                      \
    }
#define TRACE6(kind, access) \
    TRACE(tr_##kind##_0, access, 0) TRACE(tr_##kind##_1, access, 1) TRACE(tr_##kind##_2, access, 2) TRACE(tr_##kind##_3, access, 3) \
    TRACE(tr_##kind##_5, access, 5) TRACE(tr_##kind##_8, access, 8)
TRACE6(none, "nop")
TRACE6(rd, "lw $t1, 0(%2)")
TRACE6(wr, "sw $zero, 0(%2)")
typedef void (*trfn_t)(void *, uint32_t);
static const int kGaps[6] = {0, 1, 2, 3, 5, 8};
static const trfn_t kTrNone[6] = {tr_none_0, tr_none_1, tr_none_2, tr_none_3, tr_none_5, tr_none_8};
static const trfn_t kTrRd[6] = {tr_rd_0, tr_rd_1, tr_rd_2, tr_rd_3, tr_rd_5, tr_rd_8};
static const trfn_t kTrWr[6] = {tr_wr_0, tr_wr_1, tr_wr_2, tr_wr_3, tr_wr_5, tr_wr_8};
typedef struct { trfn_t fn; void *p; uint32_t stride; } trjob_t;
static void tr_work(void *arg) {
    trjob_t *j = (trjob_t *)arg;
    j->fn(j->p, j->stride);
}

void suite_cpuvit(void) {
    // Sem filtro, o filtro que mais busca em 320 e em 640 entrelacado, e o
    // modo de jogo com so reamostragem em 400 pixels.
    static const int modes[] = {0, 1, 8, 10};
    static const char *kinds[] = {"none", "urd", "uwr", "dmiss"};
    static uint32_t tr[TRACE_N];
    HW_SP_STATUS = 0x2;  // RSP parado: a DMEM e so da CPU
    out_begin("cpuvit");
    out_printf("cfg,work,gap,phase,line0,line1,ctrl,err,first,deltas_hex\n");
    for (unsigned m = 0; m < sizeof modes / sizeof modes[0]; ++m) {
        const vicfg_t *c = &kModes[modes[m]];
        for (int w = 0; w < 4; ++w) {
            status("cpuvit %s %s", c->name, kinds[w]);
            for (int g = 0; g < 6; ++g)
                for (int ph = 0; ph < 2; ++ph) {
                    trjob_t j = {w == 0 ? kTrNone[g] : w == 2 ? kTrWr[g] : kTrRd[g], w == 3 ? (void *)0x80380000 : UNCACHED(0x80380000),
                                 w == 3 ? 16 : 0};
                    if (w == 3) data_cache_hit_writeback_invalidate((void *)0x80380000, TRACE_N * 16);
                    uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0;
                    const char *err = vig_with(c, ph == 0 ? 0x60 : 0, tr_work, &j, &l0, &l1, &ctl, &org);
                    const volatile uint32_t *q = (const volatile uint32_t *)0xA4000000;
                    for (int i = 0; i < TRACE_N; ++i) tr[i] = q[i];
                    out_printf("%s,%s,%d,%s,%lu,%lu,%08lX,%s,%lu,", c->name, kinds[w], kGaps[g], ph == 0 ? "visible" : "vblank", (unsigned long)l0,
                               (unsigned long)l1, (unsigned long)ctl, err ? err : "", (unsigned long)tr[0]);
                    // Diferencas entre voltas, dois digitos hexa cada (FF: 255 ou mais).
                    char hex[257];
                    for (int i = 1; i < TRACE_N; i += 128) {
                        int k = 0;
                        for (int e = i; e < i + 128 && e < TRACE_N; ++e) {
                            uint32_t d = tr[e] - tr[e - 1];
                            if (d > 255) d = 255;
                            hex[k++] = "0123456789ABCDEF"[d >> 4];
                            hex[k++] = "0123456789ABCDEF"[d & 15];
                        }
                        hex[k] = 0;
                        out_printf("%s", hex);
                    }
                    out_printf("\n");
                }
            out_flush();
        }
    }
    out_end();
}

// ---------------------------------------------------------------- cpu3

static uint32_t c3ubuf[64] __attribute__((aligned(64)));
static void *c3umem, *c3dmem;
// Como no cpu2: o corpo roda duas vezes seguidas e vale a segunda.
#define BODY3(name, n, body)                                                                    \
    static uint32_t __attribute__((noinline)) name(void) {                                      \
        uint32_t c0, c1;                                                                        \
        asm volatile(".set push\n.set noreorder\n.set mips3\n"                                  \
                     "li $t9, 2\n9:\nmfc0 %0, $9\n"                                             \
                     ".rept " #n "\n" body "\n.endr\n"                                          \
                     "mfc0 %1, $9\naddiu $t9, $t9, -1\nbnez $t9, 9b\nnop\n.set pop\n"            \
                     : "=&r"(c0), "=&r"(c1)                                                      \
                     : "r"(c3umem), "r"(c3dmem)                                                  \
                     : "t0", "t1", "t9", "memory");                                              \
        return c1 - c0;                                                                         \
    }
typedef struct {
    const char *name;
    uint32_t (*fn)(void);
    int n, instrs;
} c3test_t;

#include "s_cpu3_tests.inc"

void suite_cpu3(void) {
    c3umem = UNCACHED(c3ubuf);
    c3dmem = (void *)0xA4000000;
    HW_SP_STATUS = 0x2;
    out_begin("cpu3");
    out_printf("test,n,instrs,ticks_min,ticks_max\n");
#if __has_include("only_batch8d.h")
    const unsigned c3n = C3_SAFE;
#else
    const unsigned c3n = sizeof c3tests / sizeof c3tests[0];
#endif
    for (unsigned t = 0; t < c3n; ++t) {
        if (!(t & 63)) status("cpu3 %u de %u", t, (unsigned)(sizeof c3tests / sizeof c3tests[0]));
        if (!(t & 15)) {  // diario no cartao: se parar, diz em que trecho
            out_flush();
            log_step("cpu3 %u %s", t, c3tests[t].name);
        }
        // Os de 64 bits na DMEM: o diario no cartao diz qual comecou, se parar.
        if (t >= C3_SAFE) {
            out_flush();
            log_step("cpu3 %s %d", c3tests[t].name, c3tests[t].n);
            status("cpu3 %s %d", c3tests[t].name, c3tests[t].n);
        }
        uint32_t lo = ~0u, hi = 0;
        for (int r = 0; r < 3; ++r) {
            disable_interrupts();
            vig_wait_vblank();  // sempre no intervalo vertical: sem a busca do VI
            const uint32_t c = c3tests[t].fn();
            enable_interrupts();
            if (c < lo) lo = c;
            if (c > hi) hi = c;
        }
        out_printf("%s,%d,%d,%lu,%lu\n", c3tests[t].name, c3tests[t].n, c3tests[t].instrs, (unsigned long)lo, (unsigned long)hi);
        if ((t & 63) == 63) out_flush();
    }
    out_end();
}

// ---------------------------------------------------------------- wgap

// Falta no cache de dados com a linha que sai limpa ou suja, com 0 a 48 nops
// entre um acesso e o seguinte: se a devolucao da linha suja nao segura a
// CPU (como as escritas sem cache no cpuvit), o custo dela some quando o
// intervalo cresce. %2 = endereco, %3 = voltas.
#define WG(name, op, gap)                                                                                         \
    static uint32_t __attribute__((noinline)) name(void *p, uint32_t n) {                                         \
        uint32_t c0, c1;                                                                                          \
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\n" op " 0(%2)\n.rept " #gap "\nnop\n.endr\n"       \
                     "addiu %3, %3, -1\nbnez %3, 1b\naddiu %2, %2, 16\nmfc0 %1, $9\n.set pop\n"                    \
                     : "=&r"(c0), "=&r"(c1), "+r"(p), "+r"(n) : : "t0", "memory");                                \
        return c1 - c0;                                                                                           \
    }
#define WG9(kind, op) \
    WG(wg_##kind##_0, op, 0) WG(wg_##kind##_2, op, 2) WG(wg_##kind##_4, op, 4) WG(wg_##kind##_8, op, 8) WG(wg_##kind##_12, op, 12) \
    WG(wg_##kind##_16, op, 16) WG(wg_##kind##_24, op, 24) WG(wg_##kind##_32, op, 32) WG(wg_##kind##_48, op, 48)
WG9(rd, "lw $t0,")
WG9(wr, "sw $zero,")
typedef uint32_t (*wgfn_t)(void *, uint32_t);
static uint8_t wg_other[8192] __attribute__((aligned(4096)));
void suite_wgap(void) {
    static const int gaps[9] = {0, 2, 4, 8, 12, 16, 24, 32, 48};
    static const wgfn_t fn[2][9] = {{wg_rd_0, wg_rd_2, wg_rd_4, wg_rd_8, wg_rd_12, wg_rd_16, wg_rd_24, wg_rd_32, wg_rd_48},
                                    {wg_wr_0, wg_wr_2, wg_wr_4, wg_wr_8, wg_wr_12, wg_wr_16, wg_wr_24, wg_wr_32, wg_wr_48}};
    void *base = (void *)0x80380000;
    const uint32_t n = 128;
    out_begin("wgap");
    out_printf("prep,op,gap,n,rep,cold,warm\n");
    status("wgap");
    for (int dirty = 0; dirty < 2; ++dirty)
        for (int wr = 0; wr < 2; ++wr)
            for (int g = 0; g < 9; ++g)
                for (int r = 0; r < 3; ++r) {
                    disable_interrupts();
                    data_cache_hit_writeback_invalidate(base, 8192);
                    // Enche o cache (512 linhas) com outra regiao, limpa ou suja.
                    data_cache_hit_writeback_invalidate(wg_other, sizeof wg_other);
                    volatile uint32_t *e = (volatile uint32_t *)wg_other;
                    for (uint32_t i = 0; i < sizeof wg_other / 4; i += 4) {
                        if (dirty) e[i] = i;
                        else (void)e[i];
                    }
                    vig_wait_vblank();
                    const uint32_t cold = fn[wr][g](base, n);
                    const uint32_t warm = fn[wr][g](base, n);
                    enable_interrupts();
                    out_printf("%s,%s,%d,%lu,%d,%lu,%lu\n", dirty ? "dirty" : "clean", wr ? "wr" : "rd", gaps[g], (unsigned long)n, r, (unsigned long)cold,
                               (unsigned long)warm);
                }
    out_end();
}

// ---------------------------------------------------------------- cpuvirdp

// Um laco curto da CPU com o RDP parado ou enchendo retangulos de tela
// inteira na imagem de cor do banco 2, com o dado da CPU no mesmo megabyte
// ou em outro, no intervalo vertical e nas linhas visiveis.
static uint32_t __attribute__((noinline)) vr_loop(int kind, void *p, uint32_t n) {
    uint32_t c0, c1;
    if (kind == 1)
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nsw $zero, 0(%2)\naddiu %3, %3, -1\nbnez %3, 1b\nnop\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(p), "+r"(n) : : "memory");
    else if (kind == 0)
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nlw $t0, 0(%2)\naddiu %3, %3, -1\nbnez %3, 1b\nnop\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(p), "+r"(n) : : "t0", "memory");
    else
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n1:\nlw $t0, 0(%2)\naddiu %3, %3, -1\nbnez %3, 1b\naddiu %2, %2, 16\nmfc0 %1, $9\n.set pop\n"
                     : "=&r"(c0), "=&r"(c1), "+r"(p), "+r"(n) : : "t0", "memory");
    return c1 - c0;
}
typedef struct { int kind, busy; void *p; uint32_t n, ticks, st0, st1, rdp_clock; int rdp_ok; uint32_t line_end; } vrjob_t;
static void vr8_work(void *arg) {
    vrjob_t *j = (vrjob_t *)arg;
    if (j->busy) rdp_start();
    j->st0 = DPC[3];
    j->ticks = vr_loop(j->kind, j->p, j->n);
    j->st1 = DPC[3];
    j->line_end = VI_REG(4) & 0x3FF;
    if (j->busy) {
        const meas_t m = rdp_wait();
        j->rdp_clock = m.clock;
        j->rdp_ok = m.ok;
    }
}
void suite_cpuvirdp(void) {
    static const int modes[] = {0, 1, 8, 10};
    static const char *kinds[] = {"urd", "uwr", "dmiss"};
    static const struct { const char *name; uint32_t addr; } where[] = {{"same_mb", 0x802E0000}, {"other_mb", 0x80380000}};
    const uint32_t n = 400;
    out_begin("cpuvirdp");
    out_printf("cfg,work,where,rdp,phase,rep,n,ticks,line0,line_end,ctrl,dpc0,dpc1,rdp_clock,rdp_ok,err\n");
    for (unsigned m = 0; m < sizeof modes / sizeof modes[0]; ++m) {
        const vicfg_t *c = &kModes[modes[m]];
        for (int w = 0; w < 3; ++w) {
            status("cpuvirdp %s %s", c->name, kinds[w]);
            for (int a = 0; a < 2; ++a)
                for (int busy = 0; busy < 2; ++busy)
                    for (int ph = 0; ph < 2; ++ph)
                        for (int r = 0; r < 3; ++r) {
                            vrjob_t j = {w, busy, w == 2 ? (void *)where[a].addr : UNCACHED(where[a].addr), n, 0, 0, 0, 0, 1, 0};
                            if (w == 2) data_cache_hit_writeback_invalidate((void *)where[a].addr, n * 16);
                            if (busy) {
                                cn = 0;
                                put(0xFF10013F00000000ull | addr_c);  // SET_COLOR_IMAGE 16 bits, 320 de largura
                                put(0xED000000005003C0ull);           // SET_SCISSOR 320x240
                                put(0xEF30000000000000ull);           // SET_OTHER_MODES: fill
                                put(0xF700000000000000ull | (uint32_t)(0x08410841u * (uint32_t)(r + 1)));
                                for (int k = 0; k < 40; ++k) put(0xF64FC3BC00000000ull);  // FILL_RECTANGLE 0..319 x 0..239
                            }
                            uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0;
                            const char *err = vig_with(c, ph == 0 ? 0x80 : 0, vr8_work, &j, &l0, &l1, &ctl, &org);
                            out_printf("%s,%s,%s,%s,%s,%d,%lu,%lu,%lu,%lu,%08lX,%lX,%lX,%lu,%d,%s\n", c->name, kinds[w], where[a].name, busy ? "busy" : "idle",
                                       ph == 0 ? "visible" : "vblank", r, (unsigned long)n, (unsigned long)j.ticks, (unsigned long)l0, (unsigned long)j.line_end,
                                       (unsigned long)ctl, (unsigned long)j.st0, (unsigned long)j.st1, (unsigned long)j.rdp_clock, j.rdp_ok, err ? err : "");
                        }
            out_flush();
        }
    }
    out_end();
}
