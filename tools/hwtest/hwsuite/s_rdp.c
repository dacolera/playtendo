// Bateria do RDP: listas de comandos montadas a mao, 3 repeticoes cada, com
// os contadores do DPC (ciclos do RCP). Os 52 primeiros testes sao os da ROM
// rdptime (mesmos nomes); depois vem a extensao.
#include <string.h>

#include "common.h"

#define W 320
#define H 240

static uint32_t addr_z;

static uint64_t u(uint64_t v, int sh) { return v << sh; }

static void set_scissor(void) { put(u(0x2D, 56) | u(0, 44) | u(0, 32) | u(W * 4, 12) | (H * 4)); }
static void set_color_image(int size, uint32_t addr) { put(u(0x3F, 56) | u(0, 53) | u(size, 51) | u(W - 1, 32) | addr); }
static void set_z_image(uint32_t addr) { put(u(0x3E, 56) | addr); }
static void set_prim_color(uint32_t c) { put(u(0x3A, 56) | c); }
static void set_prim_depth(uint32_t z) { put(u(0x2E, 56) | u(z, 16)); }
static void set_fill_color(uint32_t c) { put(u(0x37, 56) | c); }
static void set_combine_prim(void) {
    put(u(0x3C, 56) | u(15, 52) | u(31, 47) | u(7, 44) | u(7, 41) | u(15, 37) | u(31, 32) | u(15, 28) | u(15, 24) |
        u(7, 21) | u(7, 18) | u(3, 15) | u(7, 12) | u(3, 9) | u(3, 6) | u(7, 3) | 3);
}
static void set_combine_raw(uint64_t w) { put(u(0x3C, 56) | (w & 0x00FFFFFFFFFFFFFFull)); }

enum { CYC1 = 0, CYC2 = 1, COPY = 2, FILL = 3 };
enum { ZCMP = 0x10, ZUPD = 0x20, ZPRIM = 0x04, IMRD = 0x40, ONEPRIM = 1 << 25 };

static void set_other_modes(int cycle, uint64_t flags) {
    uint64_t w = u(0x2F, 56) | u((uint64_t)cycle, 52) | u(3, 38) | u(3, 36);
    if (flags & ONEPRIM) w |= u(1, 55), flags &= ~(uint64_t)ONEPRIM;
    put(w | flags);
}
static void set_other_modes_raw(uint64_t w) { put(u(0x2F, 56) | (w & 0x00FFFFFFFFFFFFFFull)); }

static void rect(int x, int y, int w, int h) {
    put(u(0x36, 56) | u((uint64_t)(x + w) * 4, 44) | u((uint64_t)(y + h) * 4, 32) | u((uint64_t)x * 4, 12) | (uint64_t)y * 4);
}
static void fill_rect_incl(int x0, int y0, int x1, int y1) {
    put(u(0x36, 56) | u((uint64_t)x1 * 4, 44) | u((uint64_t)y1 * 4, 32) | u((uint64_t)x0 * 4, 12) | (uint64_t)y0 * 4);
}

// Triangulo em forma de retangulo w x h (arestas verticais, a maior a
// esquerda); h = 0: sem linhas. Com textura: s cresce 1 texel por pixel em x,
// t por linha, w = 1,0 (perspectiva).
static void tri(int flags, int x, int y, int w, int h) {
    const uint64_t yh = (uint64_t)y * 4, yl = (uint64_t)(y + h) * 4;
    put(u(0x08 | flags, 56) | u(1, 55) | u(yl & 0x3FFF, 32) | u(yh & 0x3FFF, 16) | (yh & 0x3FFF));
    const uint64_t xr = (uint32_t)((x + w) << 16), xl = (uint32_t)(x << 16);
    put(xr << 32);
    put(xl << 32);
    put(xr << 32);
    if (flags & 4) for (int i = 0; i < 8; ++i) put(0);
    if (flags & 2) {
        // s, t, w (inteiros) | ds/dx, dt/dx, dw/dx | fracoes | ...: s e t em 10.5 * w.
        put(u(0, 48) | u(0, 32) | u(0x7FFF, 16));  // s t w
        put(u(32, 48) | u(0, 32) | u(0, 16));      // ds/dx = 1 texel (10.5 x 1)
        put(0);
        put(0);
        put(u(0, 48) | u(32, 32));  // ds/de dt/de
        put(u(0, 48) | u(32, 32));  // ds/dy dt/dy
        put(0);
        put(0);
    }
    if (flags & 1) { put(0); put(0); }
}

static void set_texture_image(int fmt, int size, int width, uint32_t addr) { put(u(0x3D, 56) | u(fmt, 53) | u(size, 51) | u(width - 1, 32) | addr); }
static void set_tile(int tile, int fmt, int size, int line, int tmem) {
    put(u(0x35, 56) | u(fmt, 53) | u(size, 51) | u(line, 41) | u(tmem, 32) | u(tile, 24) | u(5, 14) | u(5, 4));  // mascara 32
}
static void set_tile_size(int tile, int w, int h) { put(u(0x32, 56) | u(tile, 24) | u((uint64_t)(w - 1) * 4, 12) | (uint64_t)(h - 1) * 4); }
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

// Texturas RGBA16 32x32 nos tiles 0 e 1 (mip), CI8 32x32 + TLUT no tile 2.
static void textures(void) {
    set_texture_image(0, 2, 32, addr_tex);
    set_tile(7, 0, 2, 8, 0);
    load_tile(7, 32, 32);
    put(u(0x26, 56));
    set_tile(0, 0, 2, 8, 0);
    set_tile_size(0, 32, 32);
    set_tile(1, 0, 2, 8, 0);
    set_tile_size(1, 32, 32);
}
static void textures_ci8(void) {
    set_texture_image(0, 1, 32, addr_tex + 0x4000);  // CI8: 1 byte por texel
    set_tile(7, 2, 1, 4, 0);
    load_tile(7, 32, 32);
    put(u(0x26, 56));
    set_texture_image(0, 2, 256, addr_tex + 0x8000);
    set_tile(6, 0, 2, 0, 256);
    load_tlut(6, 256);
    put(u(0x26, 56));
    set_tile(0, 2, 1, 4, 0);
    set_tile_size(0, 32, 32);
}

static void prep(int csize, uint32_t zval) {
    set_scissor();
    set_other_modes(FILL, 0);
    set_color_image(2, addr_z);
    set_fill_color(zval | (zval << 16));
    fill_rect_incl(0, 0, W - 1, H - 1);
    put(u(0x27, 56));
    set_color_image(csize, addr_c);
    set_fill_color(0);
    fill_rect_incl(0, 0, csize == 1 ? W / 2 - 1 : W - 1, H - 1);
    rdp_run();
}

typedef struct {
    const char *name;
    int csize;
    int zother;
    uint32_t zclear;
    void (*build)(int arg);
    int arg;
} test_t;

static void t_base(int a) { (void)a; header(2); set_other_modes(CYC1, 0); }

static void t_rect(int a) {  // a: largura | modo << 16
    const int w = a & 0xFFFF, mode = a >> 16;
    header(mode == 6 || mode == 9 || mode == 10 ? 3 : mode == 11 ? 1 : 2);
    switch (mode) {
    case 0: case 6: case 11: set_other_modes(CYC1, 0); break;
    case 1: case 9: set_other_modes(CYC1, IMRD); break;
    case 2: case 10: set_other_modes(CYC1, ZCMP | ZUPD | ZPRIM); break;
    case 3: set_other_modes(CYC2, 0); break;
    case 4: set_other_modes(CYC2, ZCMP | ZUPD | ZPRIM); break;
    case 5: set_other_modes(CYC1, ZCMP | ZUPD | ZPRIM | IMRD); break;
    case 7: set_other_modes(CYC1, ZCMP | ZPRIM); break;
    case 8: set_other_modes(CYC1, ONEPRIM); break;
    case 12: set_other_modes(CYC1, ZUPD | ZPRIM); break;  // so escrita do Z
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
    if (flags & 2) textures();
    set_other_modes(CYC1, (flags & 1) ? (ZCMP | ZUPD) : 0);
    for (int i = 0; i < n; ++i) {
        switch (shape) {
        case 0: tri(flags, (i % 40) * 8, (i / 40) * 8, 8, 0); break;
        case 1: tri(flags, (i % 40) * 8, (i / 40) * 8, 8, 8); break;
        case 2: tri(flags, (i % 160) * 2, (i / 160) * 32, 2, 32); break;
        case 3: tri(flags, (i % 10) * 32, (i / 10) * 8, 32, 8); break;
        case 4: tri(flags, 0, 0, W, H); break;
        case 5: tri(flags, (i % 320), (i / 320) * 1, 1, 1); break;
        case 6: tri(flags, (i % 40) * 8, (i / 40), 8, 1); break;     // 8x1
        case 7: tri(flags, (i % 10) * 32, (i / 10), 32, 1); break;   // 32x1
        case 8: tri(flags, 0, i % H, W, 1); break;                    // 320x1
        case 9: tri(flags, (i % 40) * 8, (i / 40) * 2, 8, 2); break; // 8x2
        case 10: tri(flags, (i % 80) * 4, (i / 80) * 4, 4, 4); break; // 4x4
        case 11: tri(flags, (i % 20) * 16, (i / 20) * 16, 16, 16); break; // 16x16
        }
    }
}

static void t_load(int a) {
    header(2);
    set_other_modes(CYC1, 0);
    for (int i = 0; i < 20; ++i) {
        switch (a) {
        case 0: break;
        case 1: set_texture_image(0, 2, 64, addr_tex); set_tile(7, 0, 2, 0, 0); load_block(7, 256); break;
        case 2: set_texture_image(0, 2, 64, addr_tex); set_tile(7, 0, 2, 0, 0); load_block(7, 1024); break;
        case 3: set_texture_image(0, 2, 64, addr_tex); set_tile(7, 0, 2, 0, 0); load_block(7, 2048); break;
        case 4: set_texture_image(0, 2, 32, addr_tex); set_tile(7, 0, 2, 8, 0); load_tile(7, 32, 32); break;
        case 5: set_texture_image(0, 2, 320, addr_tex); set_tile(7, 0, 2, 8, 0); load_tile(7, 32, 32); break;
        case 6: set_texture_image(0, 2, 64, addr_tex); set_tile(7, 0, 2, 16, 0); load_tile(7, 64, 16); break;
        case 7: set_texture_image(0, 2, 8, addr_tex); set_tile(7, 0, 2, 2, 0); load_tile(7, 8, 128); break;
        case 8: set_texture_image(0, 2, 256, addr_tex); set_tile(7, 0, 2, 0, 256); load_tlut(7, 256); break;
        case 9: set_texture_image(0, 3, 32, addr_tex); set_tile(7, 0, 3, 8, 0); load_tile(7, 32, 32); break;
        case 10: set_texture_image(2, 1, 32, addr_tex); set_tile(7, 2, 1, 4, 0); load_tile(7, 32, 32); break;   // CI8
        case 11: set_texture_image(2, 1, 64, addr_tex); set_tile(7, 2, 1, 0, 0); load_block(7, 2048); break;     // CI8 bloco
        case 12: set_texture_image(0, 2, 16, addr_tex); set_tile(7, 0, 2, 0, 256); load_tlut(7, 16); break;      // TLUT 16
        case 13: set_texture_image(2, 1, 64, addr_tex); set_tile(7, 2, 1, 8, 0); load_tile(7, 64, 64); break;   // CI8 64x64
        }
        put(u(0x26, 56));
    }
}

static void t_texrect(int mode) {  // 0: 1 ciclo, 1: copy, 2: 2 ciclos, 3: CI8+TLUT 1 ciclo, 4: CI8 copy
    header(2);
    if (mode >= 3) textures_ci8();
    else textures();
    switch (mode) {
    case 0: set_other_modes(CYC1, 0); break;
    case 1: set_other_modes(COPY, 0); break;
    case 2: set_other_modes(CYC2, 0); break;
    case 3: set_other_modes(CYC1, u(1, 47)); break;  // en_tlut
    case 4: set_other_modes(COPY, u(1, 47)); break;
    }
    const int copy = mode == 1 || mode == 4;
    for (int i = 0; i < 70; ++i) tex_rect((i % 10) * 32, (i / 10) * 32, 32, 32, copy);
}

static void t_cmd(int a) {
    header(2);
    set_other_modes(CYC1, 0);
    for (int i = 0; i < 100; ++i) {
        switch (a) {
        case 0: put(u(0x27, 56)); break;
        case 1: put(u(0x28, 56)); break;
        case 2: put(u(0x26, 56)); break;
        case 3: set_other_modes(CYC1, 0); break;
        case 4: set_prim_color(0xFFFFFFFF); break;
        case 5: put(0); break;
        case 6: set_tile(1, 0, 2, 8, 0); break;
        case 7: set_combine_prim(); break;
        case 8: set_scissor(); break;
        }
    }
}

// Modos tirados de um quadro do Donkey Kong 64: other_modes e combine.
static const uint64_t dk_om[3] = {0x992C0F0C192230ull, 0x882C0F00552078ull, 0x882C0F00552048ull};
static const uint64_t dk_cc[3] = {0xFC26A0041FFC93FCull, 0xFC121824FF33FFFFull, 0xFCFFFFFFFFFE793Cull};
static void t_dk(int a) {  // a: modo | forma << 8 | n << 16
    const int m = a & 0xFF, shape = (a >> 8) & 0xFF, n = a >> 16;
    header(2);
    textures();
    put(u(0x38, 56) | 0x80808080u);  // SET_BLEND_COLOR
    put(u(0x39, 56) | 0x80808080u);  // SET_FOG_COLOR
    put(u(0x3B, 56) | 0x80808080u);  // SET_ENV_COLOR
    set_combine_raw(dk_cc[m]);
    set_other_modes_raw(dk_om[m]);
    const int flags = m == 2 ? 4 : 7;
    for (int i = 0; i < n; ++i) {
        if (shape == 4) tri(flags, 0, 0, W, H);
        else if (shape == 1) tri(flags, (i % 40) * 8, (i / 40) * 8, 8, 8);
        else tri(flags, (i % 10) * 32, (i / 10) * 8, 32, 8);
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
    // ---- extensao (hwsuite v1)
    {"1c w 1", 2, 0, 0xFFFC, t_rect, R(1, 0)},
    {"1c w 2", 2, 0, 0xFFFC, t_rect, R(2, 0)},
    {"1c w 4", 2, 0, 0xFFFC, t_rect, R(4, 0)},
    {"1c w 16", 2, 0, 0xFFFC, t_rect, R(16, 0)},
    {"1c w 64", 2, 0, 0xFFFC, t_rect, R(64, 0)},
    {"1c w 128", 2, 0, 0xFFFC, t_rect, R(128, 0)},
    {"1c z 1", 2, 0, 0xFFFC, t_rect, R(1, 2)},
    {"1c z 2", 2, 0, 0xFFFC, t_rect, R(2, 2)},
    {"1c z 4", 2, 0, 0xFFFC, t_rect, R(4, 2)},
    {"1c z 16", 2, 0, 0xFFFC, t_rect, R(16, 2)},
    {"1c z 64", 2, 0, 0xFFFC, t_rect, R(64, 2)},
    {"1c z 128", 2, 0, 0xFFFC, t_rect, R(128, 2)},
    {"1c zo 8", 2, 1, 0xFFFC, t_rect, R(8, 2)},
    {"1c zo 32", 2, 1, 0xFFFC, t_rect, R(32, 2)},
    {"1c rd 2", 2, 0, 0xFFFC, t_rect, R(2, 1)},
    {"1c rd 128", 2, 0, 0xFFFC, t_rect, R(128, 1)},
    {"1c zw 320", 2, 0, 0xFFFC, t_rect, R(320, 12)},
    {"1c zfail 32", 2, 0, 0x0000, t_rect, R(32, 7)},
    {"1c zcmp 320", 2, 0, 0xFFFC, t_rect, R(320, 7)},
    {"1c8 w 160", 1, 0, 0xFFFC, t_rect, R(160, 11)},
    {"1c32 rd 320", 3, 0, 0xFFFC, t_rect, R(320, 9)},
    {"1c32 z 320", 3, 0, 0xFFFC, t_rect, R(320, 10)},
    {"fill8 160", 1, 0, 0xFFFC, t_fill, 1},
    {"tri0 8x1 x500", 2, 0, 0xFFFC, t_tri, T(0, 6, 500)},
    {"tri0 32x1 x300", 2, 0, 0xFFFC, t_tri, T(0, 7, 300)},
    {"tri0 320x1 x100", 2, 0, 0xFFFC, t_tri, T(0, 8, 100)},
    {"tri0 8x2 x300", 2, 0, 0xFFFC, t_tri, T(0, 9, 300)},
    {"tri0 4x4 x500", 2, 0, 0xFFFC, t_tri, T(0, 10, 500)},
    {"tri0 16x16 x200", 2, 0, 0xFFFC, t_tri, T(0, 11, 200)},
    {"tri1 8x1 x500", 2, 0, 0xFFFC, t_tri, T(1, 6, 500)},
    {"tri1 4x4 x500", 2, 0, 0xFFFC, t_tri, T(1, 10, 500)},
    {"tri1 16x16 x200", 2, 0, 0xFFFC, t_tri, T(1, 11, 200)},
    {"tri1 8x8 zfail x300", 2, 0, 0x0000, t_tri, T(1, 1, 300)},
    {"tri3 8x8 x300", 2, 0, 0xFFFC, t_tri, T(3, 1, 300)},
    {"tri2 320x240", 2, 0, 0xFFFC, t_tri, T(2, 4, 1)},
    {"tri7 320x240", 2, 0, 0xFFFC, t_tri, T(7, 4, 1)},
    {"ldtile ci8 32x32 x20", 2, 0, 0xFFFC, t_load, 10},
    {"ldblk ci8 2K x20", 2, 0, 0xFFFC, t_load, 11},
    {"ldtlut 16 x20", 2, 0, 0xFFFC, t_load, 12},
    {"ldtile ci8 64x64 x20", 2, 0, 0xFFFC, t_load, 13},
    {"texrect 2c x70", 2, 0, 0xFFFC, t_texrect, 2},
    {"texrect ci8 1c x70", 2, 0, 0xFFFC, t_texrect, 3},
    {"texrect ci8 copy x70", 2, 0, 0xFFFC, t_texrect, 4},
    {"combine x100", 2, 0, 0xFFFC, t_cmd, 7},
    {"scissor x100", 2, 0, 0xFFFC, t_cmd, 8},
    {"dk 2c mip z 320x240", 2, 0, 0xFFFC, t_dk, 0 | (4 << 8) | (1 << 16)},
    {"dk 2c mip z 8x8 x300", 2, 0, 0xFFFC, t_dk, 0 | (1 << 8) | (300 << 16)},
    {"dk 2c mip z 32x8 x200", 2, 0, 0xFFFC, t_dk, 0 | (3 << 8) | (200 << 16)},
    {"dk 1c aa zrd 320x240", 2, 0, 0xFFFC, t_dk, 1 | (4 << 8) | (1 << 16)},
    {"dk 1c aa zrd 8x8 x300", 2, 0, 0xFFFC, t_dk, 1 | (1 << 8) | (300 << 16)},
    {"dk 1c aa rd 320x240", 2, 0, 0xFFFC, t_dk, 2 | (4 << 8) | (1 << 16)},
    {"dk 1c aa rd 8x8 x300", 2, 0, 0xFFFC, t_dk, 2 | (1 << 8) | (300 << 16)},
};
#define NTESTS (int)(sizeof tests / sizeof tests[0])
#define REPS 3

static uint32_t count_px(int csize) {
    uint32_t n = 0;
    if (csize == 3) {
        volatile uint32_t *p = UNCACHED(addr_c);
        for (int i = 0; i < W * H; ++i) n += p[i] != 0;
    } else if (csize == 2) {
        volatile uint16_t *p = UNCACHED(addr_c);
        for (int i = 0; i < W * H; ++i) n += p[i] != 0;
    } else {
        volatile uint8_t *p = UNCACHED(addr_c);
        for (int i = 0; i < W * H; ++i) n += p[i] != 0;
    }
    return n;
}

void suite_rdp(void) {
    // Texturas: bytes nao nulos (o indice CI8 aponta para a TLUT).
    memset(UNCACHED(addr_tex), 0xA5, 0x10000);
    out_begin("rdp");
    out_printf("# rdptime v2 (hwsuite); bank=%08lX; c=%08lX zs=%08lX zo=%08lX tex=%08lX; reps=%d\n",
               (unsigned long)bank_base, (unsigned long)addr_c, (unsigned long)addr_zs, (unsigned long)addr_zo,
               (unsigned long)addr_tex, REPS);
    out_printf("test,px,pipe_min,pipe_max,cmd_min,cmd_max,tmem_min,tmem_max,clock_min,cpu_min,cpu_max,ok\n");
    for (int t = 0; t < NTESTS; ++t) {
        const test_t *T = &tests[t];
        addr_z = T->zother ? addr_zo : addr_zs;
        meas_t lo = {0}, hi = {0};
        int ok = 1;
        for (int k = 0; k < REPS; ++k) {
            prep(T->csize, T->zclear);
            T->build(T->arg);
            const meas_t m = rdp_run();
            ok &= m.ok;
            if (k == 0) lo = hi = m;
#define MM(f) if (m.f < lo.f) lo.f = m.f; if (m.f > hi.f) hi.f = m.f;
            MM(pipe) MM(cmd) MM(tmem) MM(cpu) MM(clock)
#undef MM
        }
        out_printf("%s,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%d\n", T->name, (unsigned long)count_px(T->csize),
                   (unsigned long)lo.pipe, (unsigned long)hi.pipe, (unsigned long)lo.cmd, (unsigned long)hi.cmd,
                   (unsigned long)lo.tmem, (unsigned long)hi.tmem, (unsigned long)lo.clock, (unsigned long)lo.cpu,
                   (unsigned long)hi.cpu, ok);
    }
    out_end();
}

// ---------------------------------------------------------------- extras

// Lista que se sobrescreve: a imagem de cor aponta para o proprio buffer de
// comandos e um FILL_RECT zera (vira NOP) as palavras K e K+1. Em K estava
// SET_COLOR_IMAGE(alvo) e em K+1 um FILL_RECT no alvo: se o alvo mudou, o RDP
// ja tinha lido os comandos originais antes da sobrescrita.
static void overwrite_list(void) {
    static const int ks[] = {4, 5, 6, 8, 10, 12, 16, 20, 24, 32, 40, 48, 64, 96, 128};
    const uint32_t target = addr_tex + 0x8000;
    for (unsigned i = 0; i < sizeof ks / sizeof ks[0]; ++i) {
        const int k = ks[i];
        for (int r = 0; r < 3; ++r) {
            volatile uint16_t *tg = UNCACHED(target);
            for (int p = 0; p < 16; ++p) tg[p] = 0xFFFF;
            const uint32_t self = PhysicalAddr(cl);
            cn = 0;
            put(u(0x3F, 56) | u(2, 51) | u(W - 1, 32) | self);  // 0
            put(u(0x2F, 56) | u(FILL, 52));                       // 1
            put(u(0x37, 56) | 0);                                 // 2
            fill_rect_incl(k * 4, 0, k * 4 + 7, 0);               // 3: zera as palavras k e k+1
            while (cn < k) put(0);                                // NOPs ate K
            put(u(0x3F, 56) | u(2, 51) | u(15, 32) | target);     // K
            fill_rect_incl(0, 0, 15, 0);                          // K+1 (cor 0)
            put(u(0x2D, 56) | u(W * 4, 12) | (H * 4));
            const meas_t m = rdp_run();
            int changed = 0;
            for (int p = 0; p < 16; ++p) changed += tg[p] != 0xFFFF;
            const volatile uint64_t *c = UNCACHED(cl);
            out_printf("overwrite,k%d,run%d,target_changed,%d,word_k,%016llX,pipe,%lu,ok,%d\n", k, r, changed,
                       (unsigned long long)c[k], (unsigned long)m.pipe, m.ok);
        }
    }
}

// Depois de um SYNC_FULL, o RDP segue no mesmo buffer? Lista: fill no alvo
// A, SYNC_FULL, fill no alvo B, SYNC_FULL, tudo numa submissao so. Depois da
// primeira interrupcao: modo 0 so espera, 1 confirma a interrupcao no MI, 2
// confirma e reescreve DP_END com o mesmo valor, 3 confirma e escreve um
// DP_START/DP_END novo so com o resto.
static void sync_continue(void) {
    const uint32_t ta = addr_tex + 0xE000, tb = addr_tex + 0xF000;
    for (int mode = 0; mode < 4; ++mode) {
        volatile uint16_t *pa = UNCACHED(ta), *pb = UNCACHED(tb);
        for (int p = 0; p < 16; ++p) pa[p] = pb[p] = 0xFFFF;
        cn = 0;
        set_scissor();
        put(u(0x2F, 56) | u(FILL, 52));
        put(u(0x37, 56) | 0);
        put(u(0x3F, 56) | u(2, 51) | u(15, 32) | ta);
        fill_rect_incl(0, 0, 15, 0);
        put(0x29ull << 56);
        const int second = cn;
        put(u(0x3F, 56) | u(2, 51) | u(15, 32) | tb);
        fill_rect_incl(0, 0, 15, 0);
        put(0x29ull << 56);
        const uint32_t a = PhysicalAddr(cl);
        disable_interrupts();
        HW_MI_MODE = 0x800;
        DPC[3] = 0x1 | 0x4 | 0x10 | 0x40 | 0x80 | 0x100 | 0x200;
        const uint32_t c0 = C0_COUNT();
        DPC[0] = a;
        DPC[1] = a + (uint32_t)cn * 8;
        uint32_t t1 = 0, t2 = 0, st1 = 0;
        while (!(HW_MI_INTR & 0x20) && C0_COUNT() - c0 < 4687500) {}
        t1 = C0_COUNT() - c0;
        st1 = DPC[3];
        if (mode >= 1) HW_MI_MODE = 0x800;
        if (mode == 2) DPC[1] = a + (uint32_t)cn * 8;
        if (mode == 3) {
            DPC[0] = a + (uint32_t)second * 8;
            DPC[1] = a + (uint32_t)cn * 8;
        }
        const uint32_t c1 = C0_COUNT();
        while (C0_COUNT() - c1 < 468750) {  // 10 ms
            if (HW_MI_INTR & 0x20) {
                t2 = C0_COUNT() - c0;
                break;
            }
        }
        const uint32_t st2 = DPC[3], cur = DPC[2] & 0xFFFFFF;
        HW_MI_MODE = 0x800;
        enable_interrupts();
        int ca = 0, cb = 0;
        for (int p = 0; p < 16; ++p) ca += pa[p] != 0xFFFF, cb += pb[p] != 0xFFFF;
        out_printf("synccont,mode%d,first_irq,%lu,status1,%08lX,second_irq,%lu,status2,%08lX,cur_words,%ld,a,%d,b,%d\n", mode,
                   (unsigned long)t1, (unsigned long)st1, (unsigned long)t2, (unsigned long)st2, (long)((cur - a) / 8), ca, cb);
        // Se ficou preso, um SYNC_FULL novo para nao contaminar o resto.
        if (!t2) {
            cn = 0;
            rdp_run();
        }
    }
}

// LOAD_TLUT: paleta de 16 cores carregada de enderecos com deslocamento 0 a
// 7 bytes, lida por um retangulo CI4 de 16 texels (indices 0 a 15).
static void tlut_odd(void) {
    const uint32_t pal = addr_tex + 0xC000, tex = addr_tex + 0xD000;
    volatile uint8_t *pp = UNCACHED(pal);
    for (int i = 0; i < 64; ++i) pp[i] = (uint8_t)(i * 37 + 11);
    volatile uint8_t *tp = UNCACHED(tex);
    for (int i = 0; i < 8; ++i) tp[i] = (uint8_t)((2 * i) << 4 | (2 * i + 1));
    for (int off = 0; off < 8; ++off) {
        cn = 0;
        set_scissor();
        set_color_image(2, addr_c);
        set_other_modes(FILL, 0);
        set_fill_color(0);
        fill_rect_incl(0, 0, 31, 0);
        put(u(0x27, 56));
        set_texture_image(0, 1, 8, tex);  // 8 bytes como 8 bits
        set_tile(7, 0, 1, 1, 0);
        load_tile(7, 8, 1);
        put(u(0x26, 56));
        set_texture_image(0, 2, 16, pal + off);
        set_tile(6, 0, 2, 0, 256);
        load_tlut(6, 16);
        put(u(0x26, 56));
        set_tile(0, 2, 0, 1, 0);  // CI4, paleta 0
        set_tile_size(0, 16, 1);
        // combine: cor e alfa = TEXEL0
        put(u(0x3C, 56) | u(15, 52) | u(31, 47) | u(7, 44) | u(7, 41) | u(15, 37) | u(31, 32) | u(15, 28) | u(15, 24) |
            u(7, 21) | u(7, 18) | u(1, 15) | u(7, 12) | u(1, 9) | u(1, 6) | u(7, 3) | 1);
        set_other_modes(CYC1, u(1, 47));  // en_tlut, ponto, sem pontilhado
        tex_rect(0, 0, 16, 1, 0);
        rdp_run();
        volatile uint16_t *c = UNCACHED(addr_c);
        out_printf("tlut,off%d", off);
        for (int p = 0; p < 16; ++p) out_printf(",%04X", c[p]);
        out_printf("\n");
    }
}

// Distribuicao: 32 repeticoes de alguns testes, todos os valores.
static void distribution(void) {
    static const char *pick[] = {"1c z 320", "tri1 8x8 x300", "fill16 320", "texrect 1c x70"};
    for (unsigned q = 0; q < sizeof pick / sizeof pick[0]; ++q) {
        const test_t *T = NULL;
        for (int t = 0; t < NTESTS; ++t)
            if (!strcmp(tests[t].name, pick[q])) T = &tests[t];
        if (!T) continue;
        addr_z = T->zother ? addr_zo : addr_zs;
        out_printf("dist,%s", T->name);
        for (int r = 0; r < 32; ++r) {
            prep(T->csize, T->zclear);
            T->build(T->arg);
            const meas_t m = rdp_run();
            out_printf(",%lu", (unsigned long)m.pipe);
        }
        out_printf("\n");
    }
}

void suite_rdp_extra(void) {
    out_begin("rdpx");
    out_printf("kind,a,b,c,d,e,f,g,h\n");
    overwrite_list();
    tlut_odd();
    distribution();
    out_end();
}

// Por ultimo: no console o synccont deixa o RDP parado com comandos no buffer
// (status 0xC0) e o que roda depois sai errado (TLUT, replays).
void suite_rdp_last(void) {
    out_begin("rdpsync");
    out_printf("kind,a,b,c,d,e,f,g,h\n");
    sync_continue();
    out_end();
}
