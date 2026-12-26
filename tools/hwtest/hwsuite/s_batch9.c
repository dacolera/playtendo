// Lote 9: tempo de cada volta com o COUNT gravado em memoria com cache
// (trace2), fila de escritas contra a rajada do VI (wq), instrucoes
// reservadas do RSP com a carga dos operandos a varias distancias (rsp3),
// codigo rodando sem cache (ucode) e, por ultimo, custo da FPU por classe de
// operando e acessos a registros do RCP, PIF e cartucho (cpu4,
// s_cpu4_tests.inc gerado por gen_cpu4.py). Tempos em ticks do COUNT (2
// ciclos da CPU), interrupcoes desligadas.
#include <cop1.h>
#include <string.h>

#include "common.h"

static const vicfg_t kModes9[] = {
    {"f3_320", 0x300, 320, 0x200, 0x400, 0, 0, 0},       {"f0_320", 0x000, 320, 0x200, 0x400, 0, 0, 0},
    {"f0_640", 0x000, 640, 0x400, 0x400, 0, 0, 0},       {"f1_640", 0x100, 640, 0x400, 0x400, 0, 0, 0},
    {"f0_640i", 0x040, 640, 0x400, 0x02000800, 0, 0, 0}, {"g_f2_400i", 0x244, 400, 0x280, 0x02000800, 0, 0, 0}};

static uint32_t c4ubuf[64] __attribute__((aligned(64)));
static void *c3umem, *c3dmem;

// Operandos da FPU (gen_cpu4.py): doubles, floats, inteiros de 32 e de 64 bits.
typedef struct {
    uint64_t d[16];
    uint32_t s[16];
    uint32_t w[8];
    uint64_t l[8];
} fptab_t;
static const fptab_t fptab __attribute__((aligned(16))) = {
    {0, 0x3FF0000000000000ull, 0x4000000000000000ull, 0x4008000000000000ull, 0x401C000000000000ull, 0x3FF8000000000000ull,
     0x3FF4000000000000ull, 0x400921FB54442D18ull, 0x4005BF0A8B145769ull, 0x8000000000000000ull, 0x3FE0000000000000ull,
     0x7E37E43C8800759Cull, 0x7FF0000000000000ull, 0x7FF7FFFFFFFFFFFFull, 0x0000000000000001ull, 0x3FD5555555555555ull},
    {0, 0x3F800000, 0x40000000, 0x40400000, 0x40E00000, 0x3FC00000, 0x3FA00000, 0x40490FDB, 0x402DF854, 0x80000000, 0x3F000000,
     0x7149F2CA, 0x7F800000, 0x7FBFFFFF, 0x00000001, 0x3EAAAAAB},
    {0, 1, 7, 0x12345678, 0xFFFFFFFF, 0, 0, 0},
    {0, 1, 7, 0x12345678, 0xFFFFFFFFFFFFFFFFull, 0, 0, 0}};
static const void *c4tab;

// O preparo roda uma vez; o corpo roda duas vezes seguidas e vale a segunda.
#define BODY4(name, n, pre, body)                                                                       \
    static uint32_t __attribute__((noinline)) name(void) {                                             \
        uint32_t c0, c1;                                                                               \
        asm volatile(".set push\n.set noreorder\n.set mips3\n.set hardfloat\n" pre "\n"                \
                     "li $t9, 2\n9:\nmfc0 %0, $9\n"                                                    \
                     ".rept " #n "\n" body "\n.endr\n"                                                 \
                     "mfc0 %1, $9\naddiu $t9, $t9, -1\nbnez $t9, 9b\nnop\n.set pop\n"                   \
                     : "=&r"(c0), "=&r"(c1)                                                             \
                     : "r"(c3umem), "r"(c3dmem), "r"(c4tab)                                             \
                     : "t0", "t4", "t5", "t6", "t7", "t9", "$f0", "$f12", "$f14", "memory");            \
        return c1 - c0;                                                                                \
    }
typedef struct {
    const char *name;
    uint32_t (*fn)(void);
    int n, instrs;
} c3test_t;

// Tempo de cada volta: o COUNT vai para memoria com cache (as linhas ja estao
// no cache e sujas: a escrita nao passa pelo barramento).
#define TR2_N 512
static uint32_t tr2buf[TR2_N] __attribute__((aligned(16)));
#define TR2(name, body)                                                                                              \
    static void __attribute__((noinline)) name(void) {                                                               \
        uint32_t n = TR2_N;                                                                                          \
        uint32_t *q = tr2buf;                                                                                        \
        asm volatile(".set push\n.set noreorder\nli $t4, 0xA4400010\nli $t5, 0xA4300008\nli $t6, 0xA4040010\n"        \
                     "li $t7, 0xB0000000\n1:\nmfc0 $t1, $9\nsw $t1, 0(%1)\n" body "\n"                               \
                     "addiu %0, %0, -1\nbnez %0, 1b\naddiu %1, %1, 4\n.set pop\n"                                    \
                     : "+r"(n), "+r"(q)                                                                              \
                     : "r"(c3umem), "r"(c3dmem)                                                                      \
                     : "t0", "t1", "t4", "t5", "t6", "t7", "memory");                                                \
    }
typedef struct {
    const char *name;
    void (*fn)(void);
} tr2test_t;

#include "s_cpu4_tests.inc"

static void setup9(void) {
    c3umem = UNCACHED(c4ubuf);
    c3dmem = (void *)0xA4000000;
    c4tab = &fptab;
    HW_SP_STATUS = 0x2;  // RSP parado: a DMEM e so da CPU
}

static void put_deltas(void) {
    char hex[257];
    for (int i = 1; i < TR2_N; i += 128) {
        int k = 0;
        for (int e = i; e < i + 128 && e < TR2_N; ++e) {
            uint32_t d = tr2buf[e] - tr2buf[e - 1];
            if (d > 255) d = 255;
            hex[k++] = "0123456789ABCDEF"[d >> 4];
            hex[k++] = "0123456789ABCDEF"[d & 15];
        }
        hex[k] = 0;
        out_printf("%s", hex);
    }
    out_printf("\n");
}

// ---------------------------------------------------------------- trace2

void suite_trace2(void) {
    setup9();
    out_begin("trace2");
    out_printf("work,rep,first,deltas_hex\n");
    for (unsigned t = 0; t < sizeof tr2tests / sizeof tr2tests[0]; ++t) {
        if (!(t & 7)) status("trace2 %u de %u", t, (unsigned)(sizeof tr2tests / sizeof tr2tests[0]));
        for (int r = 0; r < 2; ++r) {
            memset(tr2buf, 0xFF, sizeof tr2buf);
            disable_interrupts();
            vig_wait_vblank();
            tr2tests[t].fn();
            enable_interrupts();
            out_printf("%s,%d,%lu,", tr2tests[t].name, r, (unsigned long)tr2buf[0]);
            put_deltas();
        }
        if ((t & 15) == 15) out_flush();
    }
    out_end();
}

// ---------------------------------------------------------------- wq

static void wq_work(void *arg) { ((void (*)(void))arg)(); }

void suite_wq(void) {
    setup9();
    out_begin("wq");
    out_printf("cfg,work,phase,line0,line1,ctrl,err,first,deltas_hex\n");
    for (unsigned m = 0; m < sizeof kModes9 / sizeof kModes9[0]; ++m) {
        const vicfg_t *c = &kModes9[m];
        status("wq %s", c->name);
        for (unsigned t = 0; t < sizeof wqtests / sizeof wqtests[0]; ++t)
            for (int ph = 0; ph < 2; ++ph) {
                memset(tr2buf, 0xFF, sizeof tr2buf);
                uint32_t l0 = 0, l1 = 0, ctl = 0, org = 0;
                const char *err = vig_with(c, ph == 0 ? 0x60 : 0, wq_work, (void *)wqtests[t].fn, &l0, &l1, &ctl, &org);
                out_printf("%s,%s,%s,%lu,%lu,%08lX,%s,%lu,", c->name, wqtests[t].name, ph == 0 ? "visible" : "vblank", (unsigned long)l0,
                           (unsigned long)l1, (unsigned long)ctl, err ? err : "", (unsigned long)tr2buf[0]);
                put_deltas();
            }
        out_flush();
    }
    out_end();
}

// ---------------------------------------------------------------- rsp3

// Instrucoes reservadas do RSP. No console (lote 8, testes do PeterLemon) as
// do grupo 1C, 1E, 1F, 3C, 3D e 3E somaram no acumulador os valores que os
// registros tinham ANTES de duas cargas vindas logo antes. Aqui cada registro
// (VS antigo e novo, VT antigo e novo, acumulador, VD) tem um valor proprio e
// a carga vem 0 a 5 instrucoes antes, por LQV, MTC2 ou conta vetorial.
static uint32_t r3code[96];
static int r3n;
static void r3(uint32_t w) { r3code[r3n++] = w; }
static uint32_t r3_lqv(int vt, int off) { return 0xC8000000u | (uint32_t)vt << 16 | 4u << 11 | (uint32_t)(off >> 4); }
static uint32_t r3_sqv(int vt, int off) { return 0xE8000000u | (uint32_t)vt << 16 | 4u << 11 | (uint32_t)(off >> 4); }
static uint32_t r3_vop(int fn, int vd, int vs, int vt, int e) {
    return 0x4A000000u | (uint32_t)e << 21 | (uint32_t)vt << 16 | (uint32_t)vs << 11 | (uint32_t)vd << 6 | (uint32_t)fn;
}
// writer: 0 LQV, 1 MTC2 (so o elemento 0), 2 conta vetorial (VOR com zero).
static void r3_write(int writer, int is_s) {
    if (writer == 0) r3(r3_lqv(is_s ? 2 : 3, is_s ? 0x20 : 0x30));
    else if (writer == 1) r3(0x48800000u | (uint32_t)(is_s ? 9 : 10) << 16 | (uint32_t)(is_s ? 2 : 3) << 11);
    else r3(r3_vop(0x2A, is_s ? 2 : 3, is_s ? 6 : 7, 5, 0));
}

static int r3_run(int fn, int order_ts, int a, int b, int writer, int e, uint32_t *res) {
    static const uint16_t seed[8][8] = {
        {0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001},   // 0x00 VS antigo
        {0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100, 0x0100},   // 0x10 VT antigo
        {0x0010, 0x0011, 0x0012, 0x0013, 0x0014, 0x0015, 0x0016, 0x0017},   // 0x20 VS novo
        {0x1000, 0x1010, 0x1020, 0x1030, 0x1040, 0x1050, 0x1060, 0x1070},   // 0x30 VT novo
        {0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000, 0x4000},   // 0x40 acumulador baixo
        {0, 0, 0, 0, 0, 0, 0, 0},                                           // 0x50 zero
        {0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080, 0x0080},   // 0x60 VD
        {0, 0, 0, 0, 0, 0, 0, 0}};
    volatile uint32_t *dmem = (volatile uint32_t *)0xA4000000, *imem = (volatile uint32_t *)0xA4001000;
    HW_SP_STATUS = 0x2;
    for (int i = 0; i < 8; ++i)
        for (int k = 0; k < 4; ++k) dmem[i * 4 + k] = (uint32_t)seed[i][k * 2] << 16 | seed[i][k * 2 + 1];
    for (int i = 0x100 / 4; i < 0x150 / 4; ++i) dmem[i] = 0xEEEEEEEE;
    r3n = 0;
    r3(0x48C00000u);                         // ctc2 $0, vco
    r3(0x34090010);                          // ori $t1, $0, 0x0010 (VS novo, elemento 0)
    r3(0x340A1000);                          // ori $t2, $0, 0x1000 (VT novo, elemento 0)
    r3(r3_lqv(2, 0x00));
    r3(r3_lqv(3, 0x10));
    r3(r3_lqv(4, 0x40));
    r3(r3_lqv(5, 0x50));
    r3(r3_lqv(1, 0x60));
    r3(r3_lqv(6, 0x20));
    r3(r3_lqv(7, 0x30));
    for (int i = 0; i < 4; ++i) r3(0);
    r3(r3_vop(0x10, 10, 4, 5, 0));           // vadd v10, v4, v5: acumulador baixo = 0x4000
    for (int i = 0; i < 5; ++i) r3(0);
    r3_write(writer, !order_ts);
    for (int i = 0; i < a; ++i) r3(0);
    r3_write(writer, order_ts);
    for (int i = 0; i < b; ++i) r3(0);
    r3(r3_vop(fn, 1, 2, 3, e));
    for (int i = 0; i < 5; ++i) r3(0);
    r3(r3_sqv(1, 0x100));
    r3(r3_vop(0x1D, 20, 0, 0, 8));
    r3(r3_sqv(20, 0x110));
    r3(r3_vop(0x1D, 20, 0, 0, 9));
    r3(r3_sqv(20, 0x120));
    r3(r3_vop(0x1D, 20, 0, 0, 10));
    r3(r3_sqv(20, 0x130));
    r3(0x48404000);                          // cfc2 $t0, vco
    r3(0xA4080140);                          // sh $t0, 0x140($0)
    r3(0x48400800 | 8 << 16);                // cfc2 $t0, vcc
    r3(0xA4080142);
    r3(0x48401000 | 8 << 16);                // cfc2 $t0, vce
    r3(0xA4080144);
    r3(0x0000000D);                          // break
    r3(0);
    for (int i = 0; i < r3n; ++i) imem[i] = r3code[i];
    HW_SP_PC = 0;
    HW_SP_STATUS = 0x8D;                     // tira halt e broke, sem interrupcao no break
    int ok = 0;
    for (int i = 0; i < 200000; ++i)
        if (HW_SP_STATUS & 1) {
            ok = 1;
            break;
        }
    HW_SP_STATUS = 0x2;
    for (int i = 0; i < 0x50 / 4; ++i) res[i] = dmem[0x100 / 4 + i];
    return ok;
}

void suite_rsp3(void) {
    static const int ops[] = {0x10, 0x1B, 0x1C, 0x1E, 0x1F, 0x38, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x12};
    static const int bs[] = {0, 1, 2, 3, 5};
    uint32_t res[20];
    out_begin("rsp3");
    out_printf("fn,order,a,b,writer,e,halted,vd,acc_hi,acc_md,acc_lo,flags\n");
    for (unsigned o = 0; o < sizeof ops / sizeof ops[0]; ++o) {
        status("rsp3 fn %02X", ops[o]);
        for (int c = 0; c < 32; ++c) {
            int order = 0, a = 0, b = 0, writer = 0, e = 0;
            if (c < 20) {  // LQV: duas ordens, a 0 ou 2, b de 0 a 5
                order = c / 10;
                a = (c / 5 % 2) * 2;
                b = bs[c % 5];
            } else if (c < 28) {  // MTC2 e conta vetorial
                writer = 1 + (c - 20) / 4;
                b = (c - 20) % 4;
            } else {  // seletor de elemento, com as cargas longe
                static const int es[] = {8, 9, 10, 1};
                e = es[c - 28];
                a = 4;
                b = 4;
            }
            const int ok = r3_run(ops[o], order, a, b, writer, e, res);
            out_printf("%02X,%s,%d,%d,%s,%d,%d", ops[o], order ? "TS" : "ST", a, b, writer == 0 ? "lqv" : writer == 1 ? "mtc2" : "vop", e, ok);
            for (int i = 0; i < 4; ++i)
                out_printf(",%08lX%08lX%08lX%08lX", (unsigned long)res[i * 4], (unsigned long)res[i * 4 + 1], (unsigned long)res[i * 4 + 2],
                           (unsigned long)res[i * 4 + 3]);
            out_printf(",%08lX%08lX\n", (unsigned long)res[16], (unsigned long)res[17]);
        }
        out_flush();
    }
    out_end();
}

// ---------------------------------------------------------------- ucode

// O mesmo codigo chamado pelo endereco normal (com cache) e pelo espelho sem
// cache: cada busca de instrucao passa pelo barramento.
#define UC(name, n, body)                                                                                         \
    static uint32_t __attribute__((noinline, aligned(32))) name(void) {                                           \
        uint32_t c0, c1;                                                                                          \
        asm volatile(".set push\n.set noreorder\nmfc0 %0, $9\n.rept " #n "\n" body "\n.endr\nmfc0 %1, $9\n.set pop\n" \
                     : "=&r"(c0), "=&r"(c1)                                                                        \
                     :                                                                                            \
                     : "t0");                                                                                     \
        return c1 - c0;                                                                                           \
    }
UC(uc_nop_16, 16, "nop")
UC(uc_nop_80, 80, "nop")
UC(uc_nop_200, 200, "nop")
UC(uc_add_80, 80, "addiu $t0, $t0, 1")

void suite_ucode(void) {
    static const struct {
        const char *name;
        uint32_t (*fn)(void);
        int n;
    } t[] = {{"nop", uc_nop_16, 16}, {"nop", uc_nop_80, 80}, {"nop", uc_nop_200, 200}, {"addiu", uc_add_80, 80}};
    out_begin("ucode");
    out_printf("body,n,where,ticks_min,ticks_max\n");
    status("ucode");
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; ++i)
        for (int w = 0; w < 2; ++w) {
            uint32_t (*fn)(void) = w ? (uint32_t (*)(void))UNCACHED(t[i].fn) : t[i].fn;
            uint32_t lo = ~0u, hi = 0;
            for (int r = 0; r < 4; ++r) {
                disable_interrupts();
                vig_wait_vblank();
                const uint32_t c = fn();
                enable_interrupts();
                if (c < lo) lo = c;
                if (c > hi) hi = c;
            }
            out_printf("%s,%d,%s,%lu,%lu\n", t[i].name, t[i].n, w ? "uncached" : "cached", (unsigned long)lo, (unsigned long)hi);
        }
    out_end();
}

// ---------------------------------------------------------------- cop0

#define C0R(n) ({ uint32_t v_; asm volatile("mfc0 %0, $" #n : "=r"(v_)); v_; })
void suite_cop0(void) {
    out_begin("cop0");
    out_printf("reg,value\n");
    const uint32_t v[32] = {C0R(0),  C0R(1),  C0R(2),  C0R(3),  C0R(4),  C0R(5),  C0R(6),  C0R(7),  C0R(8),  C0R(9),  C0R(10),
                            C0R(11), C0R(12), C0R(13), C0R(14), C0R(15), C0R(16), C0R(17), C0R(18), C0R(19), C0R(20), C0R(21),
                            C0R(22), C0R(23), C0R(24), C0R(25), C0R(26), C0R(27), C0R(28), C0R(29), C0R(30), C0R(31)};
    for (int i = 0; i < 32; ++i) out_printf("%d,%08lX\n", i, (unsigned long)v[i]);
    out_printf("fcr31,%08lX\nfcr0,%08lX\n", (unsigned long)C1_FCR31(), (unsigned long)({ uint32_t v_; asm volatile("cfc1 %0, $0" : "=r"(v_)); v_; }));
    out_end();
}

// ---------------------------------------------------------------- cpu4

// Excecao da FPU (operacao nao implementada com NaN ou desnormalizado): conta
// e pula a instrucao, para a bateria seguir.
static volatile uint32_t fpe_traps;
static void fpe_handler(exception_t *e) {
    if (e->code == EXCEPTION_CODE_FLOATING_POINT) {
        ++fpe_traps;
        e->regs->epc += 4;
        e->regs->fc31 &= ~0x0003F000u;
        return;
    }
    exception_default_handler(e);
}

void suite_cpu4(void) {
    setup9();
    exception_handler_t old_handler = register_exception_handler(fpe_handler);
    const uint32_t fcr = C1_FCR31();
    C1_WRITE_FCR31(0);  // sem excecoes habilitadas, arredondamento para o mais proximo
    out_begin("cpu4");
    out_printf("test,n,instrs,ticks_min,ticks_max,traps\n");
    const unsigned total = sizeof c4tests / sizeof c4tests[0];
    for (unsigned t = 0; t < total; ++t) {
        if (!(t & 63)) status("cpu4 %u de %u", t, total);
        if (!(t & 31)) {  // diario no cartao: se parar, diz em que trecho
            out_flush();
            log_step("cpu4 %u %s", t, c4tests[t].name);
        }
        // Os de risco (infinito, NaN, desnormalizado, estouro, divisao por zero).
        if (t >= C4_SAFE) {
            out_flush();
            log_step("cpu4 risco %s %d", c4tests[t].name, c4tests[t].n);
            status("cpu4 risco %s %d", c4tests[t].name, c4tests[t].n);
        }
        uint32_t lo = ~0u, hi = 0;
        fpe_traps = 0;
        for (int r = 0; r < 3; ++r) {
            disable_interrupts();
            vig_wait_vblank();
            C1_WRITE_FCR31(0);
            const uint32_t c = c4tests[t].fn();
            enable_interrupts();
            if (c < lo) lo = c;
            if (c > hi) hi = c;
        }
        out_printf("%s,%d,%d,%lu,%lu,%lu\n", c4tests[t].name, c4tests[t].n, c4tests[t].instrs, (unsigned long)lo, (unsigned long)hi,
                   (unsigned long)fpe_traps);
    }
    C1_WRITE_FCR31(fcr);
    register_exception_handler(old_handler);
    out_end();
}
