// Lote 10: atraso de um acesso da CPU conforme a posicao na linha do video
// (vipos), triangulo sombreado com rampa de cor nos quatro modos de
// pontilhamento em 16 e 32 bits (shade) e sobras do modelo de barramento
// (cpu5, s_cpu5_tests.inc gerado por gen_cpu5.py). Tempos em ticks do COUNT
// (2 ciclos da CPU), interrupcoes desligadas.
#include <string.h>

#include "common.h"

// ---------------------------------------------------------------- vipos

// Modo de video: bits de VI_CTRL trocados (filtro, serrate, divot, dedither),
// tipo (2 = 16 bits, 3 = 32 bits), largura, escalas e, se nao zero, H_VIDEO.
typedef struct {
    const char *name;
    uint32_t ctrl, type, width, xs, ys, hv;
} vpmode_t;
// Os modos que ja rodaram no console vem primeiro; os de 32 bits por ultimo.
static const vpmode_t kModes10[] = {
    {"f3_320", 0x300, 2, 320, 0x200, 0x400, 0},
    {"f2_320", 0x200, 2, 320, 0x200, 0x400, 0},
    {"f1_320", 0x100, 2, 320, 0x200, 0x400, 0},
    {"f0_320", 0x000, 2, 320, 0x200, 0x400, 0},
    {"f3_640", 0x300, 2, 640, 0x400, 0x400, 0},
    {"f2_640", 0x200, 2, 640, 0x400, 0x400, 0},
    {"f1_640", 0x100, 2, 640, 0x400, 0x400, 0},
    {"f0_640", 0x000, 2, 640, 0x400, 0x400, 0},
    {"f3_640i", 0x340, 2, 640, 0x400, 0x02000800, 0},
    {"f2_640i", 0x240, 2, 640, 0x400, 0x02000800, 0},
    {"f1_640i", 0x140, 2, 640, 0x400, 0x02000800, 0},
    {"f0_640i", 0x040, 2, 640, 0x400, 0x02000800, 0},
    {"f2_400i", 0x240, 2, 400, 0x280, 0x02000800, 0},
    {"f0_320i", 0x040, 2, 320, 0x200, 0x02000800, 0},
    {"f0_320_divot", 0x010, 2, 320, 0x200, 0x400, 0},
    {"f0_320_dfilter", 0x10000, 2, 320, 0x200, 0x400, 0},
    {"f0_440", 0x000, 2, 440, 0x2C0, 0x580, 0},
    {"f0_320_xs100", 0x000, 2, 320, 0x100, 0x400, 0},
    {"f1_320_xs100", 0x100, 2, 320, 0x100, 0x400, 0},
    {"f0_640_hwin", 0x000, 2, 640, 0x400, 0x400, 0x006C01AC},
    {"f0_640_xs200", 0x000, 2, 640, 0x200, 0x400, 0},
    {"f0_640_xs300", 0x000, 2, 640, 0x300, 0x400, 0},
    {"f0_640_xs800", 0x000, 2, 640, 0x800, 0x400, 0},
    {"f3_320_32", 0x300, 3, 320, 0x200, 0x400, 0},
    {"f0_320_32", 0x000, 3, 320, 0x200, 0x400, 0},
    {"f1_640_32", 0x100, 3, 640, 0x400, 0x400, 0},
    {"f0_640_32", 0x000, 3, 640, 0x400, 0x400, 0}};

// 16 KB alinhados ao tamanho do cache de dados (8 KB, mapeamento direto): o
// primeiro KB guarda o COUNT de cada volta (linhas ja no cache e sujas); as
// regioes A (0x1000) e B (0x3000) caem nos mesmos indices do cache, longe dos
// do primeiro KB, e servem para forcar faltas com e sem devolucao.
#define VP_N 256
static uint8_t vp_mem[16384] __attribute__((aligned(8192)));
static uint32_t vp_ubuf[64] __attribute__((aligned(64)));
static void *vp_umem;
#define VP(name, body)                                                                                       \
    static void __attribute__((noinline)) name(void) {                                                       \
        uint32_t n = VP_N;                                                                                   \
        uint32_t *q = (uint32_t *)vp_mem;                                                                    \
        uint8_t *b = vp_mem + 0x3000;                                                                        \
        asm volatile(".set push\n.set noreorder\n1:\nmfc0 $t1, $9\nsw $t1, 0(%1)\n" body "\n"                \
                     "addiu %0, %0, -1\nbnez %0, 1b\naddiu %1, %1, 4\n.set pop\n"                            \
                     : "+r"(n), "+r"(q), "+r"(b)                                                             \
                     : "r"(vp_umem)                                                                          \
                     : "t0", "t1", "memory");                                                                \
    }
VP(vp_alu, "nop")
VP(vp_urd, "lw $t0, 0(%3)")
VP(vp_uwr, "sw $zero, 64(%3)")
VP(vp_uwr2, "sw $zero, 64(%3)\nsw $zero, 68(%3)")
VP(vp_dfill, "lw $t0, 0(%2)\naddiu %2, %2, 16")
VP(vp_dwb, "lw $t0, 0(%2)\naddiu %2, %2, 16")
VP(vp_dst, "sw $t1, 0(%2)\naddiu %2, %2, 16")
// Preparo: 0 nada; 1 regiao A lida (linhas limpas no cache: a falta em B so
// preenche); 2 regiao A escrita (linhas sujas: a falta em B devolve e preenche).
static const struct {
    const char *name;
    void (*fn)(void);
    int prep;
} kKinds10[] = {{"alu", vp_alu, 0},   {"urd", vp_urd, 0}, {"uwr", vp_uwr, 0}, {"uwr2", vp_uwr2, 0},
                {"dfill", vp_dfill, 1}, {"dwb", vp_dwb, 2}, {"dst", vp_dst, 1}};

static void vp_prep(int prep) {
    memset(vp_mem, 0xFF, 1024);
    volatile uint32_t *a = (volatile uint32_t *)(vp_mem + 0x1000);
    if (prep == 1)
        for (int i = 0; i < 1024; i += 4) (void)a[i];
    if (prep == 2)
        for (int i = 0; i < 1024; i += 4) a[i] = (uint32_t)i;
}

// Troca o modo no intervalo vertical, espera a linha pedida, depois a virada
// seguinte de V_CURRENT (borda), mais `delay` ticks, e roda o trabalho.
static const char *vp_with(const vpmode_t *c, uint32_t start_line, uint32_t delay, int prep, void (*work)(void), uint32_t *l0, uint32_t *l1,
                           uint32_t *ctl, uint32_t *edge) {
    volatile uint32_t *VI = (volatile uint32_t *)0xA4400000;
    disable_interrupts();
    const uint32_t vc = VI[0], vw = VI[2], vh = VI[9], vx = VI[12], vy = VI[13];
    int alive = vig_wait_vblank();
    *ctl = (vc & ~0x1035Fu) | c->ctrl | c->type;
    VI[2] = c->width;
    VI[12] = c->xs;
    VI[13] = c->ys;
    if (c->hv) VI[9] = c->hv;
    VI[0] = *ctl;
    const uint32_t w0 = C0_COUNT();
    while (C0_COUNT() - w0 < 1600000) {}
    vp_prep(prep);
    alive &= start_line ? vig_wait_line(start_line) : vig_wait_vblank();
    const uint32_t l = VI[4], e0 = C0_COUNT();
    while (VI[4] == l)
        if (C0_COUNT() - e0 > 200000) {
            alive = 0;
            break;
        }
    *edge = C0_COUNT();
    while (C0_COUNT() - *edge < delay) {}
    work();
    *l1 = VI[4] & 0x3FF;
    *l0 = l & 0x3FF;
    alive &= vig_wait_vblank();
    VI[2] = vw;
    VI[12] = vx;
    VI[13] = vy;
    VI[9] = vh;
    VI[0] = vc;
    enable_interrupts();
    return alive ? NULL : "VI nao andou";
}

static void vp_deltas(void) {
    const uint32_t *t = (const uint32_t *)vp_mem;
    char hex[129];
    for (int i = 1; i < VP_N; i += 64) {
        int k = 0;
        for (int e = i; e < i + 64 && e < VP_N; ++e) {
            uint32_t d = t[e] - t[e - 1];
            if (d > 255) d = 255;
            hex[k++] = "0123456789ABCDEF"[d >> 4];
            hex[k++] = "0123456789ABCDEF"[d & 15];
        }
        hex[k] = 0;
        out_printf("%s", hex);
    }
    out_printf("\n");
}

// Os 20 primeiros modos ja rodaram no console (vipos); as escalas novas e os
// modos de 32 bits ficam para o fim da ROM (vipos2).
#define VP_PROVEN 20
static void vipos_range(const char *suite, unsigned from, unsigned to) {
    vp_umem = UNCACHED(vp_ubuf);
    out_begin(suite);
    out_printf("cfg,work,phase,delay,line0,line1,ctrl,err,edge,first,deltas_hex\n");
    for (unsigned m = from; m < to; ++m) {
        const vpmode_t *c = &kModes10[m];
        status("vipos %s (%u de %u)", c->name, m, (unsigned)(sizeof kModes10 / sizeof kModes10[0]));
        log_step("vipos %s", c->name);
        for (unsigned k = 0; k < sizeof kKinds10 / sizeof kKinds10[0]; ++k)
            for (int ph = 0; ph < 4; ++ph) {
                uint32_t l0 = 0, l1 = 0, ctl = 0, edge = 0;
                const uint32_t delay = ph < 3 ? (uint32_t)ph * 1000 : 0;
                const char *err = vp_with(c, ph < 3 ? 0x60 : 0, delay, kKinds10[k].prep, kKinds10[k].fn, &l0, &l1, &ctl, &edge);
                out_printf("%s,%s,%s,%lu,%lu,%lu,%08lX,%s,%lu,%lu,", c->name, kKinds10[k].name, ph < 3 ? "visible" : "vblank", (unsigned long)delay,
                           (unsigned long)l0, (unsigned long)l1, (unsigned long)ctl, err ? err : "", (unsigned long)edge,
                           (unsigned long)*(const uint32_t *)vp_mem);
                vp_deltas();
            }
        out_flush();
    }
    out_end();
}
void suite_vipos(void) { vipos_range("vipos", 0, VP_PROVEN); }
void suite_vipos2(void) { vipos_range("vipos2", VP_PROVEN, sizeof kModes10 / sizeof kModes10[0]); }

// ---------------------------------------------------------------- shade

// Triangulo sombreado de 1 ciclo, sem textura e sem Z, com a aresta maior a
// esquerda: vermelho sobe e verde desce ao longo de x, azul sobe ao longo de
// y. Tres formas: coordenadas inteiras, com fracao (correcao de subpixel) e
// aresta maior inclinada.
typedef struct {
    const char *name;
    uint32_t yh, yl;         // s11.2
    int32_t xh, dxhdy, xm, dxmdy;  // s15.16
} shtri_t;
static const shtri_t kTris[] = {{"int", 8 * 4, 72 * 4, 20 << 16, 0, 296 << 16, -282624},
                                {"frac", 8 * 4 + 2, 72 * 4 + 1, (20 << 16) + 0x4000, 0, (296 << 16) + 0xC000, -282624},
                                {"slant", 8 * 4, 72 * 4, 20 << 16, 0x8000, 296 << 16, -249856}};

// Imagem propria (80 linhas de 32 bits): o banco de 0x200000 das outras
// baterias de RDP fica dentro do programa nesta ROM (CSV grande na RAM).
static uint8_t sh_img[320 * 80 * 4] __attribute__((aligned(64)));
#define SH_ADDR ((uint32_t)PhysicalAddr(sh_img))

static uint32_t sh_crc(uint32_t addr, uint32_t len) {
    uint32_t c = 0xFFFFFFFF;
    const volatile uint8_t *p = UNCACHED(addr);
    for (uint32_t i = 0; i < len; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

static meas_t sh_draw(const shtri_t *t, int size, int dither) {
    memset(UNCACHED(SH_ADDR), 0, 320 * 80 * 4);
    cn = 0;
    put(0x3Full << 56 | (uint64_t)size << 51 | 319ull << 32 | SH_ADDR);
    put(0x2Dull << 56 | (uint64_t)(320 * 4) << 12 | (240 * 4));
    data_cache_hit_writeback_invalidate(sh_img, sizeof sh_img);
    put(0x2Full << 56 | (uint64_t)dither << 38);
    put(0xFCFFFFFFFFFE793Cull);
    put(0x0Cull << 56 | 1ull << 55 | (uint64_t)t->yl << 32 | (uint64_t)t->yl << 16 | t->yh);
    put((uint64_t)(uint32_t)t->xh << 32);                                   // XL (nao usado: YM = YL)
    put((uint64_t)(uint32_t)t->xh << 32 | (uint32_t)t->dxhdy);              // XH
    put((uint64_t)(uint32_t)t->xm << 32 | (uint32_t)t->dxmdy);              // XM
    // R 0 +0,9238/px; G 255 -0,9238/px; B 16 +3/linha; A 255.
    put(0x000000FF001000FFull);          // R, G, B, A inteiros
    put(0x0000FFFF00000000ull);          // DrDx, DgDx, DbDx, DaDx inteiros
    put(0x0000000000000000ull);          // fracoes de R, G, B, A
    put(0xEC80138000000000ull);          // fracoes de DrDx, DgDx
    put(0x0000000000030000ull);          // DrDe, DgDe, DbDe, DaDe inteiros
    put(0x0000000000030000ull);          // DrDy, DgDy, DbDy, DaDy inteiros
    put(0x0000000000000000ull);          // fracoes de De
    put(0x0000000000000000ull);          // fracoes de Dy
    return rdp_run();
}

static void sh_rows(const char *tri, int size, int dither) {
    static const int rows16[] = {8, 9, 10, 11, 40}, rows32[] = {8, 9, 40};
    const int n = size == 2 ? 5 : 3;
    char hex[257];
    for (int r = 0; r < n; ++r) {
        const int y = size == 2 ? rows16[r] : rows32[r];
        out_printf("%s,%d,%d,row,%d,", tri, size == 2 ? 16 : 32, dither, y);
        for (int x = 20; x < 300; x += 28) {
            int k = 0;
            for (int i = x; i < x + 28; ++i) {
                if (size == 2) {
                    const uint32_t v = ((volatile uint16_t *)UNCACHED(SH_ADDR))[y * 320 + i];
                    for (int s = 12; s >= 0; s -= 4) hex[k++] = "0123456789ABCDEF"[(v >> s) & 15];
                } else {
                    const uint32_t v = ((volatile uint32_t *)UNCACHED(SH_ADDR))[y * 320 + i];
                    for (int s = 28; s >= 0; s -= 4) hex[k++] = "0123456789ABCDEF"[(v >> s) & 15];
                }
            }
            hex[k] = 0;
            out_printf("%s", hex);
        }
        out_printf("\n");
    }
}

void suite_shade(void) {
    out_begin("shade");
    out_printf("tri,bpp,dither,kind,a,b,c,d\n");
    for (unsigned t = 0; t < sizeof kTris / sizeof kTris[0]; ++t)
        for (int size = 2; size <= 3; ++size)
            for (int dither = 0; dither < 4; ++dither) {
                status("shade %s %d %d", kTris[t].name, size, dither);
                const uint32_t len = 320 * 80 * (size == 2 ? 2 : 4);
                for (int rep = 0; rep < 3; ++rep) {
                    const meas_t m = sh_draw(&kTris[t], size, dither);
                    out_printf("%s,%d,%d,crc,%d,%08lX,%lu,%d\n", kTris[t].name, size == 2 ? 16 : 32, dither, rep,
                               (unsigned long)sh_crc(SH_ADDR, len), (unsigned long)m.clock, m.ok);
                    if (rep == 0) sh_rows(kTris[t].name, size, dither);
                }
                out_flush();
            }
    out_end();
}

// ---------------------------------------------------------------- cpu5

static uint32_t c5ubuf[64] __attribute__((aligned(64)));
static void *c5umem, *c5dmem;
// O corpo roda duas vezes seguidas e vale a segunda.
#define BODY5(name, n, pre, body)                                                                       \
    static uint32_t __attribute__((noinline)) name(void) {                                             \
        uint32_t c0, c1;                                                                               \
        asm volatile(".set push\n.set noreorder\n.set mips3\n" pre "\n"                                \
                     "li $t9, 2\n9:\nmfc0 %0, $9\n"                                                    \
                     ".rept " #n "\n" body "\n.endr\n"                                                 \
                     "mfc0 %1, $9\naddiu $t9, $t9, -1\nbnez $t9, 9b\nnop\n.set pop\n"                   \
                     : "=&r"(c0), "=&r"(c1)                                                             \
                     : "r"(c5umem), "r"(c5dmem)                                                         \
                     : "t0", "t4", "t5", "t6", "t7", "t9", "memory");                                   \
        return c1 - c0;                                                                                \
    }
typedef struct {
    const char *name;
    uint32_t (*fn)(void);
    int n, instrs;
} c5test_t;

#include "s_cpu5_tests.inc"

void suite_cpu5(void) {
    c5umem = UNCACHED(c5ubuf);
    c5dmem = (void *)0xA4000000;
    HW_SP_STATUS = 0x2;  // RSP parado: a DMEM e so da CPU
    out_begin("cpu5");
    out_printf("test,n,instrs,ticks_min,ticks_max\n");
    const unsigned total = sizeof c5tests / sizeof c5tests[0];
    for (unsigned t = 0; t < total; ++t) {
        if (!(t & 63)) status("cpu5 %u de %u", t, total);
        if (!(t & 31)) {
            out_flush();
            log_step("cpu5 %u %s", t, c5tests[t].name);
        }
        uint32_t lo = ~0u, hi = 0;
        for (int r = 0; r < 3; ++r) {
            disable_interrupts();
            vig_wait_vblank();
            const uint32_t c = c5tests[t].fn();
            enable_interrupts();
            if (c < lo) lo = c;
            if (c > hi) hi = c;
        }
        out_printf("%s,%d,%d,%lu,%lu\n", c5tests[t].name, c5tests[t].n, c5tests[t].instrs, (unsigned long)lo, (unsigned long)hi);
    }
    out_end();
}
