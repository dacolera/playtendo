// rdptime: mede no console quanto tempo o RDP leva em cada tipo de trabalho,
// pelos contadores do proprio DPC (PIPEBUSY, BUFBUSY, TMEM, CLOCK). Cada
// teste e uma lista de comandos montada a mao, executada 3 vezes; a tela e o
// arquivo sd:/rdptime.csv mostram o minimo e o maximo de cada contador e
// quantos pixels o teste desenhou (confere a geometria).
//
// Compilar: ver Makefile (libdragon, branch preview).

#include <libdragon.h>
#include <stdio.h>
#include <string.h>

#define DPC ((volatile uint32_t *)0xA4100000)
#define MI_MODE_REG (*(volatile uint32_t *)0xA4300000)
#define MI_INTR_REG (*(volatile uint32_t *)0xA4300008)

#define W 320
#define H 240

// ---------------------------------------------------------------- lista

static uint64_t *cl;  // nao cacheada
static int cn;
static void put(uint64_t w) { cl[cn++] = w; }

typedef struct {
    uint32_t pipe, cmd, tmem, clock, cpu;
    int ok;
} meas_t;

static meas_t run_list(void) {
    put(0x29ull << 56);  // SYNC_FULL
    meas_t m = {0};
    disable_interrupts();
    MI_MODE_REG = 0x800;  // limpa a interrupcao do DP
    // Sem XBUS, sem freeze, sem flush; zera TMEM, PIPE, CMD e CLOCK.
    DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
    const uint32_t a = PhysicalAddr(cl);
    const uint32_t c0 = C0_COUNT();
    DPC[0] = a;
    DPC[1] = a + (uint32_t)cn * 8;
    uint32_t t = 0;
    while (!(MI_INTR_REG & 0x20))
        if (++t > 20000000) break;
    const uint32_t c1 = C0_COUNT();
    m.clock = DPC[4] & 0xFFFFFF;
    m.cmd = DPC[5] & 0xFFFFFF;
    m.pipe = DPC[6] & 0xFFFFFF;
    m.tmem = DPC[7] & 0xFFFFFF;
    m.cpu = c1 - c0;
    m.ok = t <= 20000000;
    MI_MODE_REG = 0x800;
    enable_interrupts();
    cn = 0;
    return m;
}

// ---------------------------------------------------------------- memoria

static uint32_t bank_base;          // inicio de um banco de 1 MB livre
static uint32_t addr_c, addr_zs, addr_zo, addr_tex;
static uint32_t addr_z;             // Z em uso

// ---------------------------------------------------------------- comandos

static uint64_t u(uint64_t v, int sh) { return v << sh; }

static void set_scissor(void) { put(u(0x2D, 56) | u(0, 44) | u(0, 32) | u(W * 4, 12) | (H * 4)); }
static void set_color_image(int size, uint32_t addr) { put(u(0x3F, 56) | u(0, 53) | u(size, 51) | u(W - 1, 32) | addr); }
static void set_z_image(uint32_t addr) { put(u(0x3E, 56) | addr); }
static void set_prim_color(uint32_t c) { put(u(0x3A, 56) | c); }
static void set_prim_depth(uint32_t z) { put(u(0x2E, 56) | u(z, 16)); }
static void set_fill_color(uint32_t c) { put(u(0x37, 56) | c); }
// Combinador: cor e alfa = PRIM nos dois ciclos.
static void set_combine_prim(void) {
    put(u(0x3C, 56) | u(15, 52) | u(31, 47) | u(7, 44) | u(7, 41) | u(15, 37) | u(31, 32) | u(15, 28) | u(15, 24) |
        u(7, 21) | u(7, 18) | u(3, 15) | u(7, 12) | u(3, 9) | u(3, 6) | u(7, 3) | 3);
}

enum { CYC1 = 0, CYC2 = 1, COPY = 2, FILL = 3 };
enum { ZCMP = 0x10, ZUPD = 0x20, ZPRIM = 0x04, IMRD = 0x40, ONEPRIM = 1 << 25 };

static void set_other_modes(int cycle, uint64_t flags) {
    uint64_t w = u(0x2F, 56) | u((uint64_t)cycle, 52) | u(3, 38) | u(3, 36);
    if (flags & ONEPRIM) w |= u(1, 55), flags &= ~(uint64_t)ONEPRIM;
    put(w | flags);
}

static void rect(int x, int y, int w, int h) {  // 1 e 2 ciclos: borda direita e de baixo exclusivas
    put(u(0x36, 56) | u((uint64_t)(x + w) * 4, 44) | u((uint64_t)(y + h) * 4, 32) | u((uint64_t)x * 4, 12) | (uint64_t)y * 4);
}
static void fill_rect_incl(int x0, int y0, int x1, int y1) {
    put(u(0x36, 56) | u((uint64_t)x1 * 4, 44) | u((uint64_t)y1 * 4, 32) | u((uint64_t)x0 * 4, 12) | (uint64_t)y0 * 4);
}

// Triangulo em forma de retangulo w x h: arestas verticais, a maior (H) a
// esquerda. h = 0 da um triangulo sem linhas (so o custo de preparo).
static void tri(int flags, int x, int y, int w, int h) {
    const uint64_t yh = (uint64_t)y * 4, yl = (uint64_t)(y + h) * 4;
    put(u(0x08 | flags, 56) | u(1, 55) | u(yl & 0x3FFF, 32) | u(yh & 0x3FFF, 16) | (yh & 0x3FFF));
    const uint64_t xr = (uint32_t)((x + w) << 16), xl = (uint32_t)(x << 16);
    put(xr << 32);  // XL, DxLDy
    put(xl << 32);  // XH, DxHDy
    put(xr << 32);  // XM, DxMDy
    if (flags & 4) for (int i = 0; i < 8; ++i) put(0);
    if (flags & 2) for (int i = 0; i < 8; ++i) put(0);
    if (flags & 1) { put(0); put(0); }
}

static void set_texture_image(int size, int width, uint32_t addr) { put(u(0x3D, 56) | u(0, 53) | u(size, 51) | u(width - 1, 32) | addr); }
static void set_tile(int tile, int size, int line, int tmem) {
    put(u(0x35, 56) | u(0, 53) | u(size, 51) | u(line, 41) | u(tmem, 32) | u(tile, 24));
}
static void load_block(int tile, int texels) { put(u(0x33, 56) | u(tile, 24) | u(texels - 1, 12) | 0); }
static void load_tile(int tile, int w, int h) { put(u(0x34, 56) | u(tile, 24) | u((uint64_t)(w - 1) * 4, 12) | (uint64_t)(h - 1) * 4); }
static void load_tlut(int tile, int n) { put(u(0x30, 56) | u(tile, 24) | u((uint64_t)(n - 1) * 4, 12)); }
static void tex_rect(int x, int y, int w, int h, int copy) {
    const int x1 = copy ? x + w - 1 : x + w, y1 = copy ? y + h - 1 : y + h;
    put(u(0x24, 56) | u((uint64_t)x1 * 4, 44) | u((uint64_t)y1 * 4, 32) | u(0, 24) | u((uint64_t)x * 4, 12) | (uint64_t)y * 4);
    put(u(0, 48) | u(0, 32) | u(copy ? 4 << 10 : 1 << 10, 16) | (1 << 10));
}

static void header(int csize) {
    set_scissor();
    set_color_image(csize, addr_c);
    set_z_image(addr_z);
    set_combine_prim();
    set_prim_color(0xFFFFFFFF);
    set_prim_depth(0);
}

// Limpa a cor com 0 e o Z com zval (fill), fora da medida.
static void prep(int csize, uint32_t zval) {
    set_scissor();
    set_other_modes(FILL, 0);
    set_color_image(2, addr_z);
    set_fill_color(zval | (zval << 16));
    fill_rect_incl(0, 0, W - 1, H - 1);
    put(u(0x27, 56));
    set_color_image(csize, addr_c);
    set_fill_color(0);
    fill_rect_incl(0, 0, W - 1, H - 1);
    run_list();
}

// ---------------------------------------------------------------- testes

typedef struct {
    const char *name;
    int csize;       // 2: 16 bits, 3: 32 bits
    int zother;      // Z em outro banco
    uint32_t zclear; // valor do Z antes do teste
    void (*build)(int arg);
    int arg;
} test_t;

static void t_base(int a) { (void)a; header(2); set_other_modes(CYC1, 0); }

static void t_rect(int a) {  // a: largura | modo << 16
    const int w = a & 0xFFFF, mode = a >> 16;
    header(mode == 6 ? 3 : 2);
    switch (mode) {
    case 0: set_other_modes(CYC1, 0); break;
    case 1: set_other_modes(CYC1, IMRD); break;
    case 2: set_other_modes(CYC1, ZCMP | ZUPD | ZPRIM); break;
    case 3: set_other_modes(CYC2, 0); break;
    case 4: set_other_modes(CYC2, ZCMP | ZUPD | ZPRIM); break;
    case 5: set_other_modes(CYC1, ZCMP | ZUPD | ZPRIM | IMRD); break;
    case 6: set_other_modes(CYC1, 0); break;
    case 7: set_other_modes(CYC1, ZCMP | ZPRIM); break;
    case 8: set_other_modes(CYC1, ONEPRIM); break;
    }
    if (mode == 8) {
        for (int i = 0; i < 100; ++i) rect((i % 40) * 8, (i / 40) * 8, 8, 8);
        return;
    }
    rect(0, 0, w, H);
}

static void t_fill(int csize) {
    header(csize);
    set_other_modes(FILL, 0);
    set_fill_color(0xFFFFFFFF);
    fill_rect_incl(0, 0, W - 1, H - 1);
}

static void t_tri(int a) {  // a: flags | forma << 8 | n << 16
    const int flags = a & 0xFF, shape = (a >> 8) & 0xFF, n = a >> 16;
    header(2);
    set_other_modes(CYC1, (flags & 1) ? (ZCMP | ZUPD) : 0);
    for (int i = 0; i < n; ++i) {
        switch (shape) {
        case 0: tri(flags, (i % 40) * 8, (i / 40) * 8, 8, 0); break;   // sem linhas
        case 1: tri(flags, (i % 40) * 8, (i / 40) * 8, 8, 8); break;   // 8x8
        case 2: tri(flags, (i % 160) * 2, (i / 160) * 32, 2, 32); break;  // 2x32
        case 3: tri(flags, (i % 10) * 32, (i / 10) * 8, 32, 8); break;  // 32x8
        case 4: tri(flags, 0, 0, W, H); break;                          // tela toda
        case 5: tri(flags, (i % 320), (i / 320) * 1, 1, 1); break;      // 1x1
        }
    }
}

static void t_load(int a) {  // a: tipo
    header(2);
    set_other_modes(CYC1, 0);
    for (int i = 0; i < 20; ++i) {
        switch (a) {
        case 0: break;
        case 1: set_texture_image(2, 64, addr_tex); set_tile(7, 2, 0, 0); load_block(7, 256); break;
        case 2: set_texture_image(2, 64, addr_tex); set_tile(7, 2, 0, 0); load_block(7, 1024); break;
        case 3: set_texture_image(2, 64, addr_tex); set_tile(7, 2, 0, 0); load_block(7, 2048); break;
        case 4: set_texture_image(2, 32, addr_tex); set_tile(7, 2, 8, 0); load_tile(7, 32, 32); break;
        case 5: set_texture_image(2, 320, addr_tex); set_tile(7, 2, 8, 0); load_tile(7, 32, 32); break;
        case 6: set_texture_image(2, 64, addr_tex); set_tile(7, 2, 16, 0); load_tile(7, 64, 16); break;
        case 7: set_texture_image(2, 8, addr_tex); set_tile(7, 2, 2, 0); load_tile(7, 8, 128); break;
        case 8: set_texture_image(2, 256, addr_tex); set_tile(7, 2, 0, 256); load_tlut(7, 256); break;
        case 9: set_texture_image(3, 32, addr_tex); set_tile(7, 3, 8, 0); load_tile(7, 32, 32); break;
        }
        put(u(0x26, 56));  // SYNC_LOAD
    }
}

static void t_texrect(int copy) {
    header(2);
    set_texture_image(2, 32, addr_tex);
    set_tile(7, 2, 8, 0);
    load_tile(7, 32, 32);
    put(u(0x26, 56));
    set_tile(0, 2, 8, 0);
    put(u(0x32, 56) | u(0, 24) | u(31 * 4, 12) | 31 * 4);  // SET_TILE_SIZE 32x32
    set_other_modes(copy ? COPY : CYC1, 0);
    for (int i = 0; i < 70; ++i) tex_rect((i % 10) * 32, (i / 10) * 32, 32, 32, copy);
}

static void t_cmd(int a) {  // 100 comandos de um tipo
    header(2);
    set_other_modes(CYC1, 0);
    for (int i = 0; i < 100; ++i) {
        switch (a) {
        case 0: put(u(0x27, 56)); break;                 // SYNC_PIPE
        case 1: put(u(0x28, 56)); break;                 // SYNC_TILE
        case 2: put(u(0x26, 56)); break;                 // SYNC_LOAD
        case 3: set_other_modes(CYC1, 0); break;         // SET_OTHER_MODES
        case 4: set_prim_color(0xFFFFFFFF); break;       // SET_PRIM_COLOR
        case 5: put(0); break;                           // NOP
        case 6: set_tile(1, 2, 8, 0); break;             // SET_TILE
        }
    }
}

#define R(w, m) ((w) | ((m) << 16))
#define T(f, s, n) ((f) | ((s) << 8) | ((n) << 16))

static const test_t tests[] = {
    {"base", 2, 0, 0xFFFC, t_base, 0},
    {"fill16 320", 2, 0, 0xFFFC, t_fill, 2},
    {"fill32 320", 3, 0, 0xFFFC, t_fill, 3},
    {"1c w 8", 2, 0, 0xFFFC, t_rect, R(8, 0)},
    {"1c w 32", 2, 0, 0xFFFC, t_rect, R(32, 0)},
    {"1c w 320", 2, 0, 0xFFFC, t_rect, R(320, 0)},
    {"1c32 w 320", 3, 0, 0xFFFC, t_rect, R(320, 6)},
    {"1c rd 8", 2, 0, 0xFFFC, t_rect, R(8, 1)},
    {"1c rd 32", 2, 0, 0xFFFC, t_rect, R(32, 1)},
    {"1c rd 320", 2, 0, 0xFFFC, t_rect, R(320, 1)},
    {"1c z 8", 2, 0, 0xFFFC, t_rect, R(8, 2)},
    {"1c z 32", 2, 0, 0xFFFC, t_rect, R(32, 2)},
    {"1c z 320", 2, 0, 0xFFFC, t_rect, R(320, 2)},
    {"1c zo 320", 2, 1, 0xFFFC, t_rect, R(320, 2)},
    {"1c zrd 320", 2, 0, 0xFFFC, t_rect, R(320, 5)},
    {"1c zfail 320", 2, 0, 0x0000, t_rect, R(320, 7)},
    {"2c w 320", 2, 0, 0xFFFC, t_rect, R(320, 3)},
    {"2c z 320", 2, 0, 0xFFFC, t_rect, R(320, 4)},
    {"1c 1prim x100", 2, 0, 0xFFFC, t_rect, R(8, 8)},
    {"tri0 nolin x500", 2, 0, 0xFFFC, t_tri, T(0, 0, 500)},
    {"tri7 nolin x500", 2, 0, 0xFFFC, t_tri, T(7, 0, 500)},
    {"tri0 1x1 x500", 2, 0, 0xFFFC, t_tri, T(0, 5, 500)},
    {"tri0 8x8 x300", 2, 0, 0xFFFC, t_tri, T(0, 1, 300)},
    {"tri4 8x8 x300", 2, 0, 0xFFFC, t_tri, T(4, 1, 300)},
    {"tri2 8x8 x300", 2, 0, 0xFFFC, t_tri, T(2, 1, 300)},
    {"tri1 8x8 x300", 2, 0, 0xFFFC, t_tri, T(1, 1, 300)},
    {"tri7 8x8 x300", 2, 0, 0xFFFC, t_tri, T(7, 1, 300)},
    {"tri0 2x32 x300", 2, 0, 0xFFFC, t_tri, T(0, 2, 300)},
    {"tri1 2x32 x300", 2, 0, 0xFFFC, t_tri, T(1, 2, 300)},
    {"tri0 32x8 x200", 2, 0, 0xFFFC, t_tri, T(0, 3, 200)},
    {"tri1 32x8 x200", 2, 0, 0xFFFC, t_tri, T(1, 3, 200)},
    {"tri0 320x240", 2, 0, 0xFFFC, t_tri, T(0, 4, 1)},
    {"tri1 320x240", 2, 0, 0xFFFC, t_tri, T(1, 4, 1)},
    {"ld none x20", 2, 0, 0xFFFC, t_load, 0},
    {"ldblk 512B x20", 2, 0, 0xFFFC, t_load, 1},
    {"ldblk 2K x20", 2, 0, 0xFFFC, t_load, 2},
    {"ldblk 4K x20", 2, 0, 0xFFFC, t_load, 3},
    {"ldtile 32x32 x20", 2, 0, 0xFFFC, t_load, 4},
    {"ldtile 32x32s x20", 2, 0, 0xFFFC, t_load, 5},
    {"ldtile 64x16 x20", 2, 0, 0xFFFC, t_load, 6},
    {"ldtile 8x128 x20", 2, 0, 0xFFFC, t_load, 7},
    {"ldtlut 256 x20", 2, 0, 0xFFFC, t_load, 8},
    {"ldtile32 32x32 x20", 2, 0, 0xFFFC, t_load, 9},
    {"texrect 1c x70", 2, 0, 0xFFFC, t_texrect, 0},
    {"texrect copy x70", 2, 0, 0xFFFC, t_texrect, 1},
    {"syncpipe x100", 2, 0, 0xFFFC, t_cmd, 0},
    {"synctile x100", 2, 0, 0xFFFC, t_cmd, 1},
    {"syncload x100", 2, 0, 0xFFFC, t_cmd, 2},
    {"othermodes x100", 2, 0, 0xFFFC, t_cmd, 3},
    {"primcolor x100", 2, 0, 0xFFFC, t_cmd, 4},
    {"nop x100", 2, 0, 0xFFFC, t_cmd, 5},
    {"settile x100", 2, 0, 0xFFFC, t_cmd, 6},
};
#define NTESTS (int)(sizeof tests / sizeof tests[0])
#define REPS 3

typedef struct {
    meas_t lo, hi;
    uint32_t px;
    int ok;
} result_t;
static result_t res[NTESTS];

static uint32_t count_px(int csize) {
    uint32_t n = 0;
    if (csize == 3) {
        volatile uint32_t *p = (volatile uint32_t *)(0xA0000000 | addr_c);
        for (int i = 0; i < W * H; ++i) n += p[i] != 0;
    } else {
        volatile uint16_t *p = (volatile uint16_t *)(0xA0000000 | addr_c);
        for (int i = 0; i < W * H; ++i) n += p[i] != 0;
    }
    return n;
}

static void run_tests(void) {
    for (int t = 0; t < NTESTS; ++t) {
        const test_t *T = &tests[t];
        addr_z = T->zother ? addr_zo : addr_zs;
        result_t *r = &res[t];
        r->ok = 1;
        for (int k = 0; k < REPS; ++k) {
            prep(T->csize, T->zclear);
            T->build(T->arg);
            const meas_t m = run_list();
            r->ok &= m.ok;
            if (k == 0) r->lo = r->hi = m;
            if (m.pipe < r->lo.pipe) r->lo.pipe = m.pipe;
            if (m.pipe > r->hi.pipe) r->hi.pipe = m.pipe;
            if (m.cmd < r->lo.cmd) r->lo.cmd = m.cmd;
            if (m.cmd > r->hi.cmd) r->hi.cmd = m.cmd;
            if (m.tmem < r->lo.tmem) r->lo.tmem = m.tmem;
            if (m.tmem > r->hi.tmem) r->hi.tmem = m.tmem;
            if (m.cpu < r->lo.cpu) r->lo.cpu = m.cpu;
            if (m.cpu > r->hi.cpu) r->hi.cpu = m.cpu;
            if (m.clock < r->lo.clock) r->lo.clock = m.clock;
            if (m.clock > r->hi.clock) r->hi.clock = m.clock;
        }
        r->px = count_px(T->csize);
    }
}

// ---------------------------------------------------------------- saida

static int sd_ok;
// O CSV tambem fica na RAM depois desta marca, para emuladores que despejam a
// RDRAM (pandora_run --rdram-dump; tools/hwtest/rdptime/compare.py).
static char csv_mem[16384] __attribute__((aligned(16)));

static void emit_csv(FILE *f) {
    fprintf(f, "# rdptime v1; ram=%d; bank=%08lX; c=%08lX zs=%08lX zo=%08lX tex=%08lX; reps=%d\n", get_memory_size(),
            (unsigned long)bank_base, (unsigned long)addr_c, (unsigned long)addr_zs, (unsigned long)addr_zo,
            (unsigned long)addr_tex, REPS);
    fprintf(f, "test,px,pipe_min,pipe_max,cmd_min,cmd_max,tmem_min,tmem_max,clock_min,cpu_min,cpu_max,ok\n");
    for (int t = 0; t < NTESTS; ++t) {
        const result_t *r = &res[t];
        fprintf(f, "%s,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d\n", tests[t].name, (unsigned long)r->px,
                (unsigned long)r->lo.pipe, (unsigned long)r->hi.pipe, (unsigned long)r->lo.cmd, (unsigned long)r->hi.cmd,
                (unsigned long)r->lo.tmem, (unsigned long)r->hi.tmem, (unsigned long)r->lo.clock, (unsigned long)r->lo.cpu,
                (unsigned long)r->hi.cpu, r->ok);
    }
}

static void write_csv(void) {
    FILE *f = fmemopen(csv_mem, sizeof csv_mem - 1, "w");
    if (f) {
        fprintf(f, "@@RDPTIME-CSV@@\n");
        emit_csv(f);
        fprintf(f, "@@END@@\n");
        fclose(f);
        data_cache_hit_writeback(csv_mem, sizeof csv_mem);
    }
    sd_ok = debug_init_sdfs("sd:/", -1);
    if (!sd_ok) return;
    f = fopen("sd:/rdptime.csv", "w");
    if (!f) {
        sd_ok = 0;
        return;
    }
    emit_csv(f);
    fclose(f);
}

static void draw(surface_t *s) {
    char line[100];
    graphics_fill_screen(s, graphics_make_color(0, 0, 0, 255));
    graphics_set_color(graphics_make_color(255, 255, 255, 255), graphics_make_color(0, 0, 0, 255));
    snprintf(line, sizeof line, "rdptime v1  ram %dMB  bank %08lX  sd:%s  (RCP cycles)", get_memory_size() >> 20,
             (unsigned long)bank_base, sd_ok ? "rdptime.csv OK" : "no");
    graphics_draw_text(s, 16, 8, line);
    graphics_draw_text(s, 16, 20, "test                    px    pipe min-max     cmd    tmem   cpu*4/3");
    for (int t = 0; t < NTESTS; ++t) {
        const result_t *r = &res[t];
        snprintf(line, sizeof line, "%-19s %6lu %8lu-%-8lu %7lu %6lu %8lu%s", tests[t].name, (unsigned long)r->px,
                 (unsigned long)r->lo.pipe, (unsigned long)r->hi.pipe, (unsigned long)r->lo.cmd, (unsigned long)r->lo.tmem,
                 (unsigned long)(r->lo.cpu * 4 / 3), r->ok ? "" : " TIMEOUT");
        graphics_draw_text(s, 16, 32 + t * 8, line);
    }
}

int main(void) {
    display_init(RESOLUTION_640x480, DEPTH_16_BPP, 2, GAMMA_NONE, FILTERS_DISABLED);
    cl = malloc_uncached_aligned(64, 16384 * 8);
    // Um banco de 1 MB inteiro para cor, Z e textura; o Z "outro banco" no seguinte.
    uint8_t *blk = malloc_uncached_aligned(64, 0x100000 + 0x130000);
    bank_base = (PhysicalAddr(blk) + 0xFFFFF) & ~0xFFFFFu;
    addr_c = bank_base;
    addr_zs = bank_base + 0x60000;
    addr_tex = bank_base + 0xA0000;
    addr_zo = bank_base + 0x100000;
    // Textura: bytes nao nulos.
    memset((void *)(0xA0000000 | addr_tex), 0xA5, 0x20000);
    run_tests();
    write_csv();
    for (;;) {
        surface_t *s = display_get();
        draw(s);
        display_show(s);
    }
}
