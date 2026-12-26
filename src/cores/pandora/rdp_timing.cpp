#include "cores/pandora/rdp_timing.hpp"

#include <algorithm>
#include <cmath>

#include "cores/pandora/rdp.hpp"

// Modelo de tempo do RDP, ajustado a medidas no console com a ROM
// tools/hwtest/rdptime (resultado em tools/hwtest/rdptime/console.csv,
// contador PIPEBUSY). Detalhes em docs/pandora_rdp_timing.md.
namespace playtendo::pandora {
namespace {

inline int32_t sext(uint32_t v, int n) { return int32_t(v << (32 - n)) >> (32 - n); }
inline uint32_t bits(uint64_t w, int lo, int n) { return uint32_t(w >> lo) & ((1u << n) - 1); }

// Cada palavra de 64 bits da lista: ~2,7 ciclos para chegar ao RDP (100
// comandos de estado: 268 ciclos; cada palavra a mais de um triangulo: ~3).
constexpr double kWord = 2.7;
// Preparo de uma primitiva alem das palavras: triangulo sem linhas de 4
// palavras = 23 ciclos, de 22 palavras = 78.
constexpr double kPrim = 11.0;
// G_PM_1PRIMITIVE: retangulos 8x8 em sequencia custam 48 a mais cada.
constexpr double kOnePrim = 48.0;
// Cargas da TMEM: 0,43 ciclo por byte; cada linha do LOAD_TILE custa 6 mais
// o maior entre os bytes e a latencia de ~20,6 ciclos da RDRAM.
constexpr double kLoadByte = 0.43, kLoadRow = 6.0, kLoadLatency = 20.6;
// Cargas e o bloco de 64 bytes da RDRAM (hwsuite loadgeo e loadblk, execucoes
// 25 a 27; o megabyte da origem nao muda nada).
// LOAD_BLOCK: 17 ciclos a mais quando a origem nao comeca num bloco.
// LOAD_TILE, linha de 32 bytes ou mais: se comeca em multiplo de 32 bytes e
// nao toca mais blocos do que o minimo, custa 6,3 + 27,2 por bloco, menos
// 4,3 quando o ultimo bloco e usado ate a metade (32 B 29,2, 64 B 33,5, 96 B
// 56,4, 128 B 60,7). Senao custa 25,1 + 0,42 por byte (32 B 38,5, 64 B 52,0,
// 96 B 65,4, 128 B 78,9), qualquer que seja o deslocamento. Linhas de menos
// de 32 bytes nao foram varridas e seguem a regra antiga.
constexpr double kLoadBlock = 17.0;
static double load_tile_row(uint64_t addr, uint64_t bytes) {
    const uint64_t touched = ((addr + bytes - 1) >> 6) - (addr >> 6) + 1, least = (bytes + 63) >> 6;
    if ((addr & 31) == 0 && touched == least) {
        const uint64_t rem = bytes & 63;
        return 6.3 + 27.2 * double(least) - ((rem != 0 && rem <= 32) ? 4.3 : 0.0);
    }
    return 25.1 + 0.42 * double(bytes);
}

} // namespace

void RdpTiming::sync_from(const RdpState& s) {
    other_modes_ = s.other_modes;
    ci_size_ = s.ci_size;
    ci_width_ = s.ci_width ? s.ci_width : 1;
    ci_addr_ = s.ci_addr;
    zi_addr_ = s.zi_addr;
    ti_size_ = s.ti_size;
    ti_width_ = s.ti_width ? s.ti_width : 1;
    ti_addr_ = s.ti_addr;
    sc_xh_ = s.sc_xh;
    sc_yh_ = s.sc_yh;
    sc_xl_ = s.sc_xl;
    sc_yl_ = s.sc_yl;
}

uint32_t RdpTiming::whole(double c) {
    frac_ += c;
    const uint32_t r = uint32_t(frac_);
    frac_ -= r;
    return r;
}

// Linha do fill pelos bytes escritos, sem troca de pagina da RDRAM
// (hwsuite fillgeo no console, 16 e 32 bits iguais pelos bytes): 16 B 13,0,
// 32 B 16,1, 64 B 24,3, 128 B 38,3 e dai 0,2975 por byte (256 B 76,2, 640 B
// 190,3). A parte fixa encolhe com a largura: o pipeline do fill sobrepoe a
// escrita da linha anterior.
static double fill_row(double bytes) {
    if (bytes <= 16) return 9.9 + 0.194 * bytes;
    if (bytes <= 32) return 13.0 + 0.194 * (bytes - 16);
    if (bytes <= 64) return 16.1 + 0.256 * (bytes - 32);
    if (bytes <= 128) return 24.3 + 0.219 * (bytes - 64);
    return 38.3 + 0.2975 * (bytes - 128);
}

// Linha de 1 ciclo, 2 ciclos e copy sem Z numa imagem de 16 bits, medida no
// console. De 8 a 640 pixels: hwsuite texgeo (retangulos de 32 linhas; liso,
// texturizado e pelo caminho do triangulo dao o mesmo numero, e a largura da
// imagem muda menos de 2%). Em 1, 2, 4 e 16 pixels: hwsuite zclean (execucao
// 25, retangulos de 32 linhas menos o de 1 linha) e narrow (execucao 27: 2
// ciclos com leitura da imagem e copy; o copy so foi medido de 4 pixels para
// cima, e 1 e 2 repetem o de 4). Entre os pontos a reta, fora deles a reta do
// trecho vizinho.
constexpr int kRowN = 9;
struct RowTable { double c[kRowN]; };
constexpr double kRowPx[kRowN] = {1, 2, 4, 8, 16, 32, 128, 320, 640};
constexpr RowTable kRow1c = {{13.4, 13.4, 16.5, 23.0, 29.1, 45.7, 144.9, 345.0, 679.4}};
constexpr RowTable kRow1cImrd = {{40.1, 45.0, 47.1, 44.7, 60.2, 94.9, 280.8, 693.3, 1384.9}};
constexpr RowTable kRow2c = {{13.4, 16.5, 18.5, 22.7, 47.1, 78.2, 273.2, 662.3, 1321.6}};
constexpr RowTable kRow2cImrd = {{40.3, 45.3, 47.4, 49.1, 58.5, 113.8, 294.7, 687.7, 1347.4}};
constexpr RowTable kRowCopy = {{21.0, 21.0, 21.0, 20.8, 20.9, 27.6, 86.8, 212.8, 425.3}};
// Linha estreita com Z numa imagem de 16 bits (hwsuite narrow, execucao 27,
// retangulo e triangulo iguais): ciclos por linha em 1, 2, 4, 8 e 16 pixels.
// De 16 a 32 pixels a reta ate a formula geral. Passar ou falhar no teste da
// o mesmo numero nessas larguras. Sem medicao: comparacao sem escrita com
// leitura da imagem ou em 2 ciclos, e escrita sem comparacao; usam a tabela
// do modo mais proximo.
struct ZNarrow { double c[5]; };
constexpr ZNarrow kZ1c = {{28.9, 34.2, 34.9, 29.3, 47.8}};
constexpr ZNarrow kZ1cCmp = {{47.3, 53.6, 55.6, 50.0, 67.5}};
constexpr ZNarrow kZ1cImrd = {{53.9, 57.8, 54.2, 56.4, 77.7}};
constexpr ZNarrow kZ2c = {{34.2, 34.6, 28.4, 29.0, 50.4}};
constexpr ZNarrow kZ2cImrd = {{52.0, 52.0, 54.0, 56.1, 80.4}};
// Triangulos de cenas de jogos (hwsuite cuts, execucao 34: 19 cenas cortadas
// em 1848 trechos, cada um medido sozinho no console). As tabelas acima
// vieram de primitivas de lados verticais desenhadas sempre no mesmo lugar;
// nos triangulos dos jogos a linha custa outra coisa, e a diferenca cresce
// com a comparacao de Z. Aqui fica a diferenca medida, por linha nao vazia,
// por pixel e por pixel alem de 32 (linhas largas com Z saem mais baratas,
// provavelmente pelos pixels reprovados). A causa ainda nao foi isolada
// (alinhamento do inicio da linha, inclinacao do Z ou troca de pagina da
// RDRAM): vale so para triangulos. Ajuste com uma cena de fora de cada vez:
// com isto e com a largura medida linha a linha dentro do scissor o erro
// por trecho cai de 19,3% para 8,0% e o da cena inteira de 12,0% para 3,2%.
struct GameRow { double row, px, wide; };
constexpr GameRow kGameFlat[2] = {{-5.5, 0.29, 0.11}, {-5.8, 0.40, 0.41}};  // 16 bits sem Z: sem e com leitura da imagem
// 1 ciclo, 1 ciclo com leitura da imagem, 2 ciclos, 2 ciclos com leitura.
constexpr GameRow kGameZ[4] = {{6.0, 0.88, 1.3}, {28.0, 0.0, 1.5}, {22.0, 0.56, 1.1}, {22.0, 0.19, 0.5}};
constexpr double kGameZEmpty = -10.0;  // linha de triangulo sem nenhum pixel
static double z_narrow(const ZNarrow& t, double px, double at32) {
    if (px <= 1.0) return t.c[0];
    if (px >= 16.0) return t.c[4] + (at32 - t.c[4]) * (px - 16.0) / 16.0;
    int i = 0;
    double lo = 1.0;
    while (px > lo * 2) lo *= 2, ++i;
    return t.c[i] + (t.c[i + 1] - t.c[i]) * (px - lo) / lo;
}
static double row_table(const RowTable& t, double px) {
    int i = 0;
    while (i < kRowN - 2 && px > kRowPx[i + 1]) ++i;
    const double c = t.c[i] + (t.c[i + 1] - t.c[i]) * (px - kRowPx[i]) / (kRowPx[i + 1] - kRowPx[i]);
    return c > 1.0 ? c : 1.0;
}

// Uma linha (span) de px pixels:
// - fill: fill_row (retangulos somam a troca de pagina);
// - imagem de 16 bits sem Z: as tabelas acima;
// - o resto (Z, imagem de 8 ou 32 bits): base + px * max(pipeline, memoria).
//   O pipeline faz 1 pixel por ciclo (2 ciclos: 1 a cada 2). A memoria soma
//   por pixel: escrita da cor 0,92, leitura da imagem 1,13 (os dois escalam
//   com o tamanho da cor), leitura do Z 1,31, escrita do Z 0,61 e, com cor
//   e Z no mesmo banco de 1 MB, mais 0,75 quando o Z e escrito e 0,33 quando
//   so e comparado (zclean: linha de 320 so com comparacao custa 833). A base e 14, mais 12 com leitura da
//   imagem e 8 com Z; com Z uma linha nunca custa menos de 62 (abaixo de 32
//   pixels em 16 bits vale a tabela de linhas estreitas); copy: 8 +
//   0,29 por byte.
// O Z conta como se todo pixel passasse no teste (texgeo: com todos passando
// a linha de 320 custa 1175, o modelo da 1171). A linha em que todos falham
// custa 1,30 por pixel mais 30 (zclean: 445 em 320 pixels), mas com pixels
// alternados falhando ela custa o mesmo que com todos passando: o desconto
// so vale para trechos inteiros reprovados. O modelo ainda nao sabe quantos
// falham, porque o custo sai antes do desenho.
double RdpTiming::line(double px, bool rect) const {
    const uint32_t cycle = uint32_t(other_modes_ >> 52) & 3;
    const double bytes = ci_size_ == 3 ? 4.0 : ci_size_ == 2 ? 2.0 : 1.0;
    if (cycle == 3) return fill_row(bytes * px);
    if (cycle == 2) return ci_size_ == 2 ? row_table(kRowCopy, px) : 8.0 + 0.29 * bytes * px;
    const double sz = bytes / 2;
    const bool imrd = other_modes_ & 0x40, zr = other_modes_ & 0x10, zw = other_modes_ & 0x20;
    if (ci_size_ == 2 && !zr && !zw) {
        const double c = row_table(cycle == 1 ? (imrd ? kRow2cImrd : kRow2c) : (imrd ? kRow1cImrd : kRow1c), px);
        if (rect || px < 0.01) return c;
        const GameRow& g = kGameFlat[imrd ? 1 : 0];
        return std::max(c + g.row + g.px * px - g.wide * std::max(px - 32.0, 0.0), 4.0);
    }
    double mem = 0.92 * sz;
    double base = 14.0;
    if (imrd) {
        mem += 1.13 * sz;
        base += 12.0;
    }
    if (zr) mem += 1.31;
    if (zw) mem += 0.61;
    if (zr || zw) {
        base += 8.0;
        if ((ci_addr_ >> 20) == (zi_addr_ >> 20)) mem += zw ? 0.75 : 0.33;
    }
    const double pipe = cycle == 1 ? 2.0 : 1.0;
    const double slope = std::max(pipe, mem);
    const bool game = zr && !rect;
    const GameRow& g = kGameZ[(cycle == 1 ? 2 : 0) + (imrd ? 1 : 0)];
    const double extra = !game ? 0.0 : px < 0.01 ? kGameZEmpty : g.row + g.px * px;
    if ((zr || zw) && ci_size_ == 2 && px < 32.0) {
        const ZNarrow& t = cycle == 1 ? (imrd ? kZ2cImrd : kZ2c) : imrd ? kZ1cImrd : (zr && !zw) ? kZ1cCmp : kZ1c;
        return z_narrow(t, px, std::max(base + 32.0 * slope, 62.0)) + extra;
    }
    double c = base + px * slope;
    if (game && px > 32.0) c -= (px - 32.0) * std::min(g.wide, slope - 1.0);
    return ((zr || zw) ? std::max(c, 62.0) : c) + extra;
}

// Desenho: fill e copy so escrevem a cor; 1 e 2 ciclos leem tambem com Z ou
// com leitura da imagem.
void RdpTiming::draw_traffic() {
    const uint32_t cycle = uint32_t(other_modes_ >> 52) & 3;
    const uint8_t cb = uint8_t(1u << ((ci_addr_ >> 20) & 7));
    if (cycle >= 2) {
        traffic_ = 1;
        banks_ = cb;
        return;
    }
    const bool z = other_modes_ & 0x30;
    traffic_ = (z || (other_modes_ & 0x40)) ? 2 : 1;
    banks_ = uint8_t(cb | (z ? 1u << ((zi_addr_ >> 20) & 7) : 0));
}

uint32_t RdpTiming::cost(const uint64_t* w, uint32_t op) {
    const uint64_t w0 = w[0];
    traffic_ = 0;
    banks_ = 0;
    const double sx0 = double(sc_xh_) / 4, sx1 = double(sc_xl_) / 4;
    const double sy0 = double(sc_yh_) / 4, sy1 = double(sc_yl_) / 4;
    const uint32_t cycle = uint32_t(other_modes_ >> 52) & 3;
    const double after = (other_modes_ >> 55) & 1 ? kOnePrim : 0;
    switch (op) {
    // Sincronismos: espera fixa (medida igual a documentada).
    case 0x27: return whole(50);  // SYNC_PIPE
    case 0x28: return whole(33);  // SYNC_TILE
    case 0x26: return whole(25);  // SYNC_LOAD
    case 0x2D: sc_xh_ = bits(w0, 44, 12); sc_yh_ = bits(w0, 32, 12); sc_xl_ = bits(w0, 12, 12); sc_yl_ = bits(w0, 0, 12); break;
    case 0x2F: other_modes_ = w0 & 0x00FFFFFFFFFFFFFFull; break;
    case 0x3D: ti_size_ = bits(w0, 51, 2); ti_width_ = bits(w0, 32, 10) + 1; ti_addr_ = bits(w0, 0, 26); break;
    case 0x3E: zi_addr_ = bits(w0, 0, 26); break;
    case 0x3F: ci_size_ = bits(w0, 51, 2); ci_width_ = bits(w0, 32, 10) + 1; ci_addr_ = bits(w0, 0, 26); break;
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F: {
        const double yl = sext(bits(w0, 32, 14), 14) / 4.0, ym = sext(bits(w0, 16, 14), 14) / 4.0, yh = sext(bits(w0, 0, 14), 14) / 4.0;
        auto fx = [](uint64_t v) { return double(int32_t(uint32_t(v))) / 65536.0; };
        const double xl = fx(w[1] >> 32), dxl = fx(w[1]), xh = fx(w[2] >> 32), dxh = fx(w[2]), xm = fx(w[3] >> 32), dxm = fx(w[3]);
        const double rows = std::floor(std::max(0.0, std::min(yl, sy1) - std::max(yh, sy0)));
        // Linhas acima do scissor: 1 ciclo cada para avancar (n64brew).
        const double skipped = std::max(0.0, std::min(yl, sy0) - yh);
        const uint32_t words = 4 + ((op & 4) ? 8 : 0) + ((op & 2) ? 8 : 0) + ((op & 1) ? 2 : 0);
        // Linha a linha: a largura vale so dentro do scissor (a parte do
        // triangulo fora da tela nao e desenhada) e o custo de uma linha nao
        // e linear na largura.
        double span = 0.0;
        if (rows > 0) {
            const double ytop = std::max(yh, sy0);
            for (int r = 0, n = int(rows); r < n; ++r) {
                const double yc = ytop + r + 0.5;
                const double xa = xh + dxh * (yc - yh);
                const double xb = yc < ym ? xm + dxm * (yc - yh) : xl + dxl * (yc - ym);
                const double lo = std::max(std::min(xa, xb), sx0), hi = std::min(std::max(xa, xb), sx1);
                span += line(std::max(hi - lo, 0.0), false);
            }
        }
        if (span > 0) draw_traffic();
        return whole(kPrim + kWord * words + after + skipped + span);
    }
    case 0x24: case 0x25: case 0x36: {
        double x0 = bits(w0, 12, 12) / 4.0, y0 = bits(w0, 0, 12) / 4.0, x1 = bits(w0, 44, 12) / 4.0, y1 = bits(w0, 32, 12) / 4.0;
        // Linhas: toda linha de varredura com algum quarto de pixel coberto
        // e desenhada e custa a linha inteira (hwsuite split, execucao 27:
        // 299 retangulos de 439 pixels com menos de 1 pixel de altura custam
        // 515 ciclos cada no console). Fill e copy incluem a linha de YL.
        int64_t yq0 = int64_t(bits(w0, 0, 12)), yq1 = int64_t(bits(w0, 32, 12));
        if (cycle >= 2) {  // fill e copy incluem a borda
            x1 += 1;
            y1 += 1;
            yq1 = (yq1 & ~int64_t(3)) + 4;
        }
        yq0 = std::max(yq0, int64_t(sy0 * 4));
        yq1 = std::min(yq1, int64_t(sy1 * 4));
        x0 = std::max(x0, sx0);
        x1 = std::min(x1, sx1);
        y0 = std::max(y0, sy0);
        y1 = std::min(y1, sy1);
        const double words = op == 0x36 ? 1 : 2;
        if (x1 <= x0 || y1 <= y0) return whole(kPrim + kWord * words);
        const double rows = yq1 > yq0 ? double(((yq1 - 1) >> 2) - (yq0 >> 2) + 1) : 0.0;
        draw_traffic();
        if (cycle == 3) {
            // Fill: cada linha que comeca numa pagina de 2 KB da RDRAM
            // diferente da linha anterior custa 5,5 ciclos a mais; o retangulo
            // custa 1,8 alem das linhas e nunca menos de 24 (fillgeo: passo
            // de 128 B, 640 B e 2 KB entre as linhas; altura 1 e 32).
            const uint32_t bpp = ci_size_ == 3 ? 4 : ci_size_ == 2 ? 2 : 1;
            const uint32_t stride = ci_width_ * bpp, xs = uint32_t(x0) * bpp;
            uint32_t a = ci_addr_ + uint32_t(y0) * stride + xs, changes = 0;
            for (uint32_t r = 0, n = uint32_t(rows); r < n; ++r, a += stride) {
                changes += (a >> 11) != fill_page_;
                fill_page_ = a >> 11;
            }
            const double c = 1.8 + rows * fill_row(double(x1 - x0) * bpp) + 5.5 * changes;
            return whole(after + std::max(24.0, c));
        }
        return whole(kPrim + kWord * words + after + rows * line(x1 - x0, true));
    }
    case 0x33: case 0x34: case 0x30:
        traffic_ = 2;
        banks_ = uint8_t(1u << ((ti_addr_ >> 20) & 7));
        break;
    default:
        break;
    }
    switch (op) {
    case 0x33: {  // LOAD_BLOCK
        const uint64_t texels = (bits(w0, 12, 12) - bits(w0, 44, 12) + 1) & 0xFFF;
        const uint64_t bytes = (texels << ti_size_) / 2;
        return whole(kWord + 12.0 + kLoadByte * double(bytes) + ((ti_addr_ & 63) ? kLoadBlock : 0.0));
    }
    case 0x34: {  // LOAD_TILE
        const uint64_t s0 = bits(w0, 44, 12) >> 2, t0 = bits(w0, 32, 12) >> 2, s1 = bits(w0, 12, 12) >> 2, t1 = bits(w0, 0, 12) >> 2;
        const uint64_t cols = s1 >= s0 ? s1 - s0 + 1 : 1, lines = t1 >= t0 ? t1 - t0 + 1 : 1;
        const double row_bytes = double((cols << ti_size_) / 2);
        const uint64_t stride = (uint64_t(ti_width_) << ti_size_) / 2, rb = (cols << ti_size_) / 2;
        if (rb < 32) return whole(kWord + double(lines) * (kLoadRow + std::max(row_bytes * kLoadByte, kLoadLatency)));
        double sum = 0.0;
        for (uint64_t l = 0; l < lines; ++l) sum += load_tile_row(ti_addr_ + (t0 + l) * stride + ((s0 << ti_size_) / 2), rb);
        return whole(kWord + sum);
    }
    case 0x30: {  // LOAD_TLUT (hwsuite loaddxt, execucao 28): 16 entradas 50, 64 105, 256 314; o deslocamento da origem nao muda
        const uint64_t s0 = bits(w0, 44, 12) >> 2, s1 = bits(w0, 12, 12) >> 2;
        const uint64_t n = s1 >= s0 ? s1 - s0 + 1 : 1;
        return whole(kWord + 32.4 + 1.1 * double(n));
    }
    default:
        break;
    }
    return whole(kWord);
}

} // namespace playtendo::pandora
