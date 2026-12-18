// Atlas: desenho da PPU. Cada pixel e calculado com os registradores como
// estao no momento em que o feixe passa por ele (o core avanca o desenho
// antes de cada escrita), entao trocas no meio da linha funcionam.
#include <algorithm>
#include <cstring>

#include "ppu.hpp"

namespace playtendo::atlas {

namespace {

// Camadas: BG1-BG4 = 0-3, OBJ = 4, fundo = 5.
constexpr int kObj = 4, kBack = 5;

// Profundidade de cor por modo e camada (0 = camada ausente).
constexpr uint8_t kBpp[8][4] = {
    {2, 2, 2, 2}, {4, 4, 2, 0}, {4, 4, 0, 0}, {8, 4, 0, 0},
    {8, 2, 0, 0}, {4, 2, 0, 0}, {4, 0, 0, 0}, {8, 0, 0, 0},
};

// Ordem de prioridade: posto de cada camada (maior = mais na frente) para
// cada combinacao de modo. Linhas 0-7 = modos; 8 = modo 1 com BG3 em
// destaque; 9 = modo 7 com EXTBG. Para BGs: [bg][bit de prioridade].
struct Ranks {
    uint8_t bg[4][2];
    uint8_t obj[4];
};
constexpr Ranks kRanks[10] = {
    // modo 0: S3 1H 2H S2 1L 2L S1 3H 4H S0 3L 4L
    {{{8, 11}, {7, 10}, {2, 5}, {1, 4}}, {3, 6, 9, 12}},
    // modo 1: S3 1H 2H S2 1L 2L S1 3H S0 3L
    {{{6, 9}, {5, 8}, {1, 3}, {0, 0}}, {2, 4, 7, 10}},
    // modos 2 a 5: S3 1H S2 2H S1 1L S0 2L
    {{{3, 7}, {1, 5}, {0, 0}, {0, 0}}, {2, 4, 6, 8}},
    {{{3, 7}, {1, 5}, {0, 0}, {0, 0}}, {2, 4, 6, 8}},
    {{{3, 7}, {1, 5}, {0, 0}, {0, 0}}, {2, 4, 6, 8}},
    {{{3, 7}, {1, 5}, {0, 0}, {0, 0}}, {2, 4, 6, 8}},
    // modo 6: S3 1H S2 S1 1L S0
    {{{2, 5}, {0, 0}, {0, 0}, {0, 0}}, {1, 3, 4, 6}},
    // modo 7: S3 S2 S1 BG1 S0
    {{{2, 2}, {0, 0}, {0, 0}, {0, 0}}, {1, 3, 4, 5}},
    // modo 1 com BG3 em destaque: 3H S3 1H 2H S2 1L 2L S1 S0 3L
    {{{5, 8}, {4, 7}, {1, 10}, {0, 0}}, {2, 3, 6, 9}},
    // modo 7 EXTBG: S3 S2 2H S1 BG1 S0 2L
    {{{3, 3}, {1, 5}, {0, 0}, {0, 0}}, {2, 4, 6, 7}},
};

// Tamanhos de sprite (pequeno, grande) em pixels: largura e altura.
constexpr uint8_t kObjSize[8][2][2] = {
    {{8, 8}, {16, 16}},   {{8, 8}, {32, 32}},   {{8, 8}, {64, 64}},   {{16, 16}, {32, 32}},
    {{16, 16}, {64, 64}}, {{32, 32}, {64, 64}}, {{16, 32}, {32, 64}}, {{16, 32}, {32, 32}},
};

int sext13(uint16_t v) { return int(int16_t(uint16_t(v << 3))) >> 3; }

// Origem do mode 7: 10 bits com o sinal estendido (o hardware usa 13 bits
// mas so os 10 de baixo entram no produto).
int m7_clip(int v) { return v < 0 ? (v | ~0x3FF) : (v & 0x3FF); }

uint16_t direct_color(uint8_t p, uint8_t pal) {
    const unsigned r = ((p & 7u) << 2) | ((pal & 1u) << 1);
    const unsigned g = (((p >> 3) & 7u) << 2) | (((pal >> 1) & 1u) << 1);
    const unsigned b = (((p >> 6) & 3u) << 3) | (((pal >> 2) & 1u) << 2);
    return uint16_t(r | (g << 5) | (b << 10));
}

} // namespace

// ---------------------------------------------------------------- quadro

void Ppu::frame_start() {
    if (!forced_blank()) r.time_over = r.range_over = 0;
    frame_hires_ = false;
    frame_interlace_ = interlace();
    cur_line_ = 0xFFFF;
    dot_line_ = 0xFFFF;  // mascara de dots vale so para o quadro em curso
    mosaic_y0_ = 1;
}

void Ppu::frame_end() {
    const uint32_t lines = vdisp_end - 1u;
    out_w_ = frame_hires_ ? 512 : 256;
    out_h_ = frame_interlace_ ? lines * 2 : lines;
    out_.resize(size_t(out_w_) * out_h_);
    for (uint32_t y = 0; y < out_h_; ++y) {
        const uint32_t* src = &fb_[size_t(y) * 512];
        uint32_t* dst = &out_[size_t(y) * out_w_];
        if (frame_hires_) std::memcpy(dst, src, 512 * sizeof(uint32_t));
        else for (int x = 0; x < 256; ++x) dst[x] = src[x * 2 + 1];
    }
}

// ---------------------------------------------------------------- linha

void Ppu::begin_line(uint16_t line) {
    cur_line_ = line;
    render_x_ = 0;
    // Mosaico vertical: blocos alinhados ao topo da tela; o bloco atual
    // termina com o tamanho que tinha antes de uma troca.
    const int size = (r.mosaic >> 4) + 1;
    if (line == 1 || line - mosaic_y0_ >= size) mosaic_y0_ = line;
    const uint8_t on = !forced_blank();
    if (dot_line_ == line - 1) {
        std::memcpy(prev_on_, dot_on_, dot_mark_);
        std::memset(prev_on_ + dot_mark_, on, kLineDots - dot_mark_);
    } else {
        std::memset(prev_on_, on, kLineDots);
    }
    evaluate_sprites(line);
}

void Ppu::evaluate_sprites(uint16_t line) {
    for (auto& o : obj_line_) o.on = 0;
    const uint8_t sz_eval = obsel_eval_ >> 5, sz = r.obsel >> 5;
    obsel_eval_ = r.obsel;
    const bool obj_interlace = r.setini & 0x02;
    const uint16_t first = (r.oamadd & 0x8000) ? uint16_t((r.oamadd >> 1) & 0x7F) : 0;

    // Varredura de alcance: ate 32 sprites, do mais prioritario em diante.
    // Dots 0-255 da linha anterior: no par a PPU le o sprite, no impar testa
    // o alcance e passa ao proximo. No forced blank nada acontece (a varredura
    // retoma do mesmo sprite); se a tela liga num dot impar, o teste usa o que
    // ficou lido de antes e o sprite da vez fica de fora.
    uint8_t order[128];
    int evaluated = 0, idx = 0;
    bool fetched = false;
    for (int d = 0; d < 256; ++d) {
        if (!prev_on_[d]) {
            fetched = false;
            continue;
        }
        if (!(d & 1)) {
            fetched = true;
        } else {
            if (fetched) order[evaluated++] = uint8_t(idx);
            idx = (idx + 1) & 127;
            fetched = false;
        }
    }
    uint8_t list[32];
    int count = 0;
    for (int i = 0; i < evaluated; ++i) {
        const int n = (first + order[i]) & 127;
        const uint8_t* e = &m.oam[n * 4];
        const uint8_t hi = uint8_t(m.oam[512 + (n >> 2)] >> ((n & 3) * 2));
        const int w = kObjSize[sz_eval][hi >> 1 & 1][0], h = kObjSize[sz_eval][hi >> 1 & 1][1];
        int x = e[0] | ((hi & 1) << 8);
        if (x >= 256) x -= 512;
        const int vis_h = obj_interlace ? h / 2 : h;
        const int row = (line - 1 - e[1]) & 0xFF;
        if (row >= vis_h) continue;
        if (!(x == -256 || (x > -w && x < 256))) continue;
        if (count == 32) {
            r.range_over = 1;
            break;
        }
        list[count++] = uint8_t(n);
    }
    obj_first_ = uint8_t(first);
    obj_last_ = count ? list[count - 1] : 0;

    // Busca de tiles: da ultima para a primeira da lista, 34 faixas no maximo.
    const bool split = obsel_split_line_ == line - 1;
    obsel_split_line_ = 0xFFFF;
    int slivers = 0;
    for (int k = count - 1; k >= 0; --k) {
        const int n = list[k];
        const uint8_t* e = &m.oam[n * 4];
        const uint8_t hi = uint8_t(m.oam[512 + (n >> 2)] >> ((n & 3) * 2));
        const int w = kObjSize[sz][hi >> 1 & 1][0], h = kObjSize[sz][hi >> 1 & 1][1];
        int x = e[0] | ((hi & 1) << 8);
        if (x >= 256) x -= 512;
        const uint8_t attr = e[3];
        int row = (line - 1 - e[1]) & 0xFF;
        if (obj_interlace) row = row * 2 + r.field;
        if (attr & 0x80) row = (h - 1) - row;
        const uint16_t tile = uint16_t(e[2] | ((attr & 1) << 8));
        const uint8_t pal = (attr >> 1) & 7, prio = (attr >> 4) & 3;
        for (int t = 0; t < w / 8; ++t) {
            const int sx = x + t * 8;
            if (x != -256 && (sx <= -8 || sx >= 256)) continue;
            if (slivers == 34) {
                r.time_over = 1;
                return;
            }
            const int fetch_dot = 273 + 2 * slivers;  // segundo ciclo da busca
            // O endereco do sliver sai no dot 271 + 2s, com o OBSEL de entao.
            const uint8_t os = (split && 271 + 2 * slivers <= obsel_split_dot_) ? obsel_old_ : r.obsel;
            const uint16_t base = uint16_t((os & 7) << 13);
            const uint16_t second = uint16_t((((os >> 3) & 3) + 1) << 12);
            ++slivers;
            if (x == -256 || !prev_on_[std::min(fetch_dot, kLineDots - 1)]) continue;
            const int col = (attr & 0x40) ? (w / 8 - 1 - t) : t;
            const uint16_t name = uint16_t((tile & 0x100) | ((((tile >> 4) + (row >> 3)) & 15) << 4) |
                                           (((tile & 15) + col) & 15));
            const uint16_t addr = uint16_t(base + ((name & 0x100) ? second : 0) + ((name & 0xFF) << 4));
            for (int p = 0; p < 8; ++p) {
                const int px = sx + p;
                if (px < 0 || px >= 256) continue;
                const int bit = (attr & 0x40) ? 7 - p : p;
                const uint8_t idx = char_pixel(addr, row & 7, bit, 4);
                if (!idx) continue;
                obj_line_[px] = {m.cgram[128 + pal * 16 + idx], prio, uint8_t(pal >= 4), 1};
            }
        }
    }
}

// ---------------------------------------------------------------- camadas

uint8_t Ppu::char_pixel(uint16_t addr, int row, int col, int bpp) const {
    uint8_t idx = 0;
    const int shift = 7 - col;
    for (int p = 0; p < bpp / 2; ++p) {
        const uint16_t w = m.vram[(addr + row + p * 8) & 0x7FFF];
        idx = uint8_t(idx | ((((w >> shift) & 1) | (((w >> (shift + 8)) & 1) << 1)) << (p * 2)));
    }
    return idx;
}

// Entrada do mapa de tiles nas coordenadas (tx, ty) em tiles.
uint16_t Ppu::map_entry(int bg, int tx, int ty) const {
    const uint8_t sc = r.bgsc[bg];
    uint16_t addr = uint16_t((sc & 0xFC) << 8);
    if ((sc & 1) && (tx & 32)) addr = uint16_t(addr + 0x400);
    if ((sc & 2) && (ty & 32)) addr = uint16_t(addr + ((sc & 1) ? 0x800 : 0x400));
    addr = uint16_t(addr + ((ty & 31) << 5) + (tx & 31));
    return m.vram[addr & 0x7FFF];
}

// Pixel do BG `bg` na coluna hx (meio-pixel nos modos 5/6, pixel inteiro
// nos demais).
Ppu::Pixel Ppu::bg_pixel(int bg, int hx, bool hires) const {
    const int mode = r.bgmode & 7;
    const int bpp = kBpp[mode][bg];
    const int fx = hires ? hx >> 1 : hx;  // pixel inteiro, para mosaico e OPT
    int hofs = r.bghofs[bg] & 0x3FF, vofs = r.bgvofs[bg] & 0x3FF;

    // Offset-per-tile: a coluna 0 nunca e afetada.
    if (mode == 2 || mode == 4 || mode == 6) {
        const int col = (fx + (hofs & 7)) >> 3;
        if (col >= 1) {
            const int ex = ((r.bghofs[2] & 0x3FF) >> 3) + col - 1, ey = (r.bgvofs[2] & 0x3FF) >> 3;
            const uint16_t bit = uint16_t(0x2000 << bg);
            uint16_t he = 0, ve = 0;
            if (mode == 4) {
                const uint16_t e = map_entry(2, ex, ey);
                if (e & 0x8000) ve = e;
                else he = e;
            } else {
                he = map_entry(2, ex, ey);
                ve = map_entry(2, ex, ey + 1);
            }
            if (he & bit) hofs = (he & 0x3F8) | (hofs & 7);
            if (ve & bit) vofs = ve & 0x3FF;
        }
    }

    // A coluna de tiles c e buscada nos dots 8c a 8c+7; buscada com a tela
    // desligada, ela repete os dados da ultima busca.
    int line = cur_line_;
    {
        const int col = (fx + (hofs & 7)) >> 3;
        if (dot_on(col * 8)) fetch_line_[bg][col] = cur_line_;
        else if (!fetch_line_[bg][col]) return {0, 0, 0};
        else line = fetch_line_[bg][col];
    }
    const bool mosaic = (r.mosaic >> bg) & 1;
    const int msize = (r.mosaic >> 4) + 1;
    int sx = hx;
    if (mosaic) {
        const int bx = fx - fx % msize;
        sx = hires ? bx * 2 : bx;
        line = mosaic_y0_;
    }
    int py = line + vofs;
    if (hires && interlace()) py = line * 2 + r.field + vofs;
    const int px = hires ? sx + hofs * 2 : sx + hofs;

    const bool big = (r.bgmode >> (4 + bg)) & 1;
    const int tw = (big || mode == 5 || mode == 6) ? 16 : 8, th = big ? 16 : 8;
    const int tx = px / tw, ty = py / th;
    const uint16_t e = map_entry(bg, tx, ty);
    int cx = px % tw, cy = py % th;
    if (e & 0x4000) cx = tw - 1 - cx;
    if (e & 0x8000) cy = th - 1 - cy;
    const uint16_t tile = uint16_t((e & 0x3FF) + (cx >> 3) + ((cy >> 3) << 4));
    const uint16_t base = uint16_t(((r.bgnba[bg >> 1] >> ((bg & 1) * 4)) & 15) << 12);
    const uint16_t addr = uint16_t(base + tile * (bpp * 4));
    const uint8_t idx = char_pixel(addr, cy & 7, cx & 7, bpp);
    if (!idx) return {0, 0, 0};
    const uint8_t pal = (e >> 10) & 7;
    uint16_t color;
    if (bpp == 8) color = (r.cgwsel & 1) ? direct_color(idx, pal) : m.cgram[idx];
    else if (bpp == 4) color = m.cgram[pal * 16 + idx];
    else color = m.cgram[(mode == 0 ? bg * 32 : 0) + pal * 4 + idx];
    return {color, uint8_t((e >> 13) & 1), 1};
}

Ppu::Pixel Ppu::mode7_pixel(int bg, int x) const {
    int sx = x, sy = cur_line_;
    if ((r.mosaic >> bg) & 1) {
        const int msize = (r.mosaic >> 4) + 1;
        sx = x - x % msize;
        sy = mosaic_y0_;
    }
    if (r.m7sel & 1) sx ^= 0xFF;
    if (r.m7sel & 2) sy ^= 0xFF;
    const int a = int16_t(r.m7[0]), b = int16_t(r.m7[1]), c = int16_t(r.m7[2]), d = int16_t(r.m7[3]);
    const int cx = sext13(r.m7[4]), cy = sext13(r.m7[5]);
    const int ox = m7_clip(sext13(r.m7hofs) - cx), oy = m7_clip(sext13(r.m7vofs) - cy);
    const int vx = ((a * ox) & ~63) + ((b * oy) & ~63) + cx * 256 + ((b * sy) & ~63) + a * sx;
    const int vy = ((c * ox) & ~63) + ((d * oy) & ~63) + cy * 256 + ((d * sy) & ~63) + c * sx;
    const int px = vx >> 8, py = vy >> 8;
    uint8_t tile;
    if ((px | py) & ~0x3FF) {
        if (!(r.m7sel & 0x80)) tile = uint8_t(m.vram[((py >> 3) & 127) * 128 + ((px >> 3) & 127)]);
        else if (r.m7sel & 0x40) tile = 0;
        else return {0, 0, 0};
    } else {
        tile = uint8_t(m.vram[(py >> 3) * 128 + (px >> 3)]);
    }
    const uint8_t p = uint8_t(m.vram[(tile * 64 + (py & 7) * 8 + (px & 7)) & 0x7FFF] >> 8);
    if (bg == 1) {  // EXTBG: bit 7 e a prioridade
        if (!(p & 0x7F)) return {0, 0, 0};
        return {m.cgram[p & 0x7F], uint8_t(p >> 7), 1};
    }
    if (!p) return {0, 0, 0};
    return {(r.cgwsel & 1) ? direct_color(p, 0) : m.cgram[p], 0, 1};
}

// Mascara da janela para a camada (0-3 BG, 4 OBJ, 5 cor): true = dentro.
bool Ppu::window(int layer, int x) const {
    uint8_t sel;
    switch (layer) {
    case 0: sel = r.w12sel & 15; break;
    case 1: sel = r.w12sel >> 4; break;
    case 2: sel = r.w34sel & 15; break;
    case 3: sel = r.w34sel >> 4; break;
    case 4: sel = r.wobjsel & 15; break;
    default: sel = r.wobjsel >> 4; break;
    }
    const bool e1 = sel & 2, e2 = sel & 8;
    if (!e1 && !e2) return false;
    const bool w1 = (x >= r.wh[0] && x <= r.wh[1]) != bool(sel & 1);
    const bool w2 = (x >= r.wh[2] && x <= r.wh[3]) != bool(sel & 4);
    if (!e2) return w1;
    if (!e1) return w2;
    const int logic = layer < 4 ? (r.wbglog >> (layer * 2)) & 3 : (r.wobjlog >> ((layer - 4) * 2)) & 3;
    switch (logic) {
    case 0: return w1 || w2;
    case 1: return w1 && w2;
    case 2: return w1 != w2;
    default: return w1 == w2;
    }
}

// ---------------------------------------------------------------- composicao

void Ppu::render_to(uint16_t line, int x_end) {
    if (line == 0 || line >= vdisp_end) return;
    if (line != cur_line_) begin_line(line);
    x_end = std::min(x_end, 256);
    if (render_x_ >= x_end) return;

    const int mode = r.bgmode & 7;
    const bool true_hires = mode == 5 || mode == 6;
    const bool hires = true_hires || (r.setini & 0x08);
    if (hires) frame_hires_ = true;
    const int variant = (mode == 1 && (r.bgmode & 0x08)) ? 8 : (mode == 7 && (r.setini & 0x40)) ? 9 : mode;
    const Ranks& rk = kRanks[variant];
    const uint8_t used = uint8_t(r.tm | r.ts);
    const unsigned bright = r.inidisp & 15;
    const bool blank = forced_blank();
    const size_t row = frame_interlace_ ? size_t((line - 1) * 2 + r.field) : size_t(line - 1);
    uint32_t* out = &fb_[row * 512];

    auto to_rgb = [&](uint16_t c) -> uint32_t {
        if (blank) return 0;
        // Brilho mestre: cada canal de 5 bits vai a N/15 do valor, truncando,
        // antes da expansao para 8 bits (0 apaga, 15 mantem).
        auto ch = [&](unsigned v) {
            const unsigned b = v * bright / 15;
            return (b << 3) | (b >> 2);
        };
        return (ch(c & 31) << 16) | (ch((c >> 5) & 31) << 8) | ch((c >> 10) & 31);
    };

    for (int x = render_x_; x < x_end; ++x) {
        // Pixels das camadas: [0] = coluna par (sub no hires), [1] = impar.
        Pixel bgp[2][4] = {};
        for (int bg = 0; bg < 4; ++bg) {
            const bool present = kBpp[mode][bg] || (bg == 1 && variant == 9);
            if (!(used & (1 << bg)) || !present) continue;
            if (mode == 6 && bg == 2) continue;
            for (int h = 0; h < (true_hires ? 2 : 1); ++h) {
                Pixel p = mode == 7 ? mode7_pixel(bg, x) : bg_pixel(bg, true_hires ? x * 2 + h : x, true_hires);
                if (p.math) p.rank = rk.bg[bg][p.rank];
                bgp[h][bg] = p;
            }
            if (!true_hires) bgp[1][bg] = bgp[0][bg];
        }
        Pixel objp{0, 0, 0};
        if ((used & 0x10) && obj_line_[x].on) {
            const ObjPixel& o = obj_line_[x];
            objp = {o.color, rk.obj[o.prio], o.math};
        }

        // Frente de uma tela: devolve camada e cor (fundo quando vazia).
        auto front = [&](const Pixel* bgs, uint8_t enable, uint8_t wmask, int& layer, uint16_t& color, bool& obj_math) {
            uint8_t best = 0;
            layer = kBack;
            obj_math = false;
            for (int bg = 0; bg < 4; ++bg) {
                if (!(enable & (1 << bg)) || !bgs[bg].math || bgs[bg].rank <= best) continue;
                if ((wmask & (1 << bg)) && window(bg, x)) continue;
                best = bgs[bg].rank;
                layer = bg;
                color = bgs[bg].color;
            }
            if ((enable & 0x10) && objp.rank > best && !((wmask & 0x10) && window(kObj, x))) {
                layer = kObj;
                color = objp.color;
                obj_math = objp.math;
            }
        };

        const bool cw = window(5, x);
        auto region = [&](int sel) { return sel == 0 ? false : sel == 1 ? !cw : sel == 2 ? cw : true; };
        const bool clip_black = region(r.cgwsel >> 6);

        // Tela principal com as camadas da coluna mh e sub com as da coluna sh
        // (iguais fora do modo 5/6).
        const bool hires_mix = true_hires || hires;
        auto compose = [&](int mh, int sh, uint32_t& main_out, uint32_t& sub_out) {
            int ml, sl;
            uint16_t mc = m.cgram[0], sc = r.coldata;
            bool mobj, sobj;
            front(bgp[mh], r.tm, r.tmw, ml, mc, mobj);
            if (ml == kBack) mc = m.cgram[0];
            front(bgp[sh], r.ts, r.tsw, sl, sc, sobj);
            const bool sub_backdrop = sl == kBack;
            uint16_t sub_display = sub_backdrop ? m.cgram[0] : sc;
            if (sub_backdrop) sc = r.coldata;
            if (!(r.cgwsel & 0x02)) sc = r.coldata;

            // Regioes da janela de cor: $2130 bits 5-4 = 0 sempre, 1 dentro,
            // 2 fora, 3 nunca (permitem o color math).
            const int ms = (r.cgwsel >> 4) & 3;
            const bool allowed = ms == 0 || (ms == 1 && cw) || (ms == 2 && !cw);
            const bool layer_math = ml == kObj ? (mobj && (r.cgadsub & 0x10)) : ((r.cgadsub >> ml) & 1);
            uint16_t res = clip_black ? 0 : mc;
            if (allowed && layer_math) {
                const bool sub_transparent = (r.cgwsel & 0x02) && sub_backdrop;
                const bool halve = (r.cgadsub & 0x40) && !clip_black && !sub_transparent;
                unsigned rr = res & 31, gg = (res >> 5) & 31, bb = (res >> 10) & 31;
                const unsigned r2 = sc & 31, g2 = (sc >> 5) & 31, b2 = (sc >> 10) & 31;
                auto op = [&](unsigned a, unsigned b) -> unsigned {
                    int v = (r.cgadsub & 0x80) ? int(a) - int(b) : int(a + b);
                    if (halve) v >>= 1;
                    return unsigned(std::clamp(v, 0, 31));
                };
                rr = op(rr, r2);
                gg = op(gg, g2);
                bb = op(bb, b2);
                res = uint16_t(rr | (gg << 5) | (bb << 10));
            }
            main_out = to_rgb(res);
            if (hires_mix) {
                // A metade da subtela passa pelo mesmo color math, tendo como
                // segundo operando o pixel principal anterior.
                uint16_t a = clip_black ? 0 : sub_display;
                if (allowed && (x == 0 ? layer_math : hires_prev_math_)) {
                    const bool use_prev = (r.cgwsel & 0x02) && !sub_backdrop;
                    const uint16_t b = use_prev ? (x == 0 ? uint16_t(0) : hires_prev_main_) : r.coldata;
                    const bool halve = (r.cgadsub & 0x40) && !clip_black && ((r.cgwsel & 0x02) ? !sub_backdrop : true);
                    auto op = [&](unsigned p, unsigned q) -> unsigned {
                        int v = (r.cgadsub & 0x80) ? int(p) - int(q) : int(p + q);
                        if (halve) v >>= 1;
                        return unsigned(std::clamp(v, 0, 31));
                    };
                    a = uint16_t(op(a & 31, b & 31) | (op((a >> 5) & 31, (b >> 5) & 31) << 5) |
                                 (op((a >> 10) & 31, (b >> 10) & 31) << 10));
                }
                hires_prev_main_ = res;
                hires_prev_math_ = layer_math;
                sub_out = to_rgb(a);
            } else {
                sub_out = to_rgb(sub_display);
            }
        };

        uint32_t m0, s0;
        if (true_hires) {
            compose(1, 0, m0, s0);
            out[x * 2] = s0;
            out[x * 2 + 1] = m0;
        } else {
            compose(0, 0, m0, s0);
            out[x * 2] = hires ? s0 : m0;
            out[x * 2 + 1] = m0;
        }
    }
    render_x_ = x_end;
}

} // namespace playtendo::atlas
