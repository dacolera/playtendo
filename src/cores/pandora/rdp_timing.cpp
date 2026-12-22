#include "cores/pandora/rdp_timing.hpp"

#include <algorithm>
#include <cmath>

#include "cores/pandora/rdp.hpp"

// Modelo de tempo do RDP. Os numeros vem de medidas no console e da
// documentacao; o que ainda nao tem medida esta marcado como estimativa.
// Detalhes e fontes em docs/pandora_rdp_timing.md.
namespace playtendo::pandora {
namespace {

inline int32_t sext(uint32_t v, int n) { return int32_t(v << (32 - n)) >> (32 - n); }
inline uint32_t bits(uint64_t w, int lo, int n) { return uint32_t(w >> lo) & ((1u << n) - 1); }

// Custo fixo de cada primitiva (medido com retangulos: ~12 ciclos).
constexpr uint32_t kPrimSetup = 12;
// G_PM_1PRIMITIVE: o manual fala em 30 a 40 ciclos vazios depois da primitiva.
constexpr uint32_t kOnePrimitive = 35;

} // namespace

void RdpTiming::sync_from(const RdpState& s) {
    other_modes_ = s.other_modes;
    ci_size_ = s.ci_size;
    ci_width_ = s.ci_width ? s.ci_width : 1;
    ci_addr_ = s.ci_addr;
    zi_addr_ = s.zi_addr;
    ti_size_ = s.ti_size;
    ti_width_ = s.ti_width ? s.ti_width : 1;
    sc_xh_ = s.sc_xh;
    sc_yh_ = s.sc_yh;
    sc_xl_ = s.sc_xl;
    sc_yl_ = s.sc_yl;
}

// Ciclos por pixel em 1 e 2 ciclos: o maior entre o pipeline (1 ou 2 por
// pixel) e a memoria. A memoria foi medida no console com imagem de 16 bits
// (retangulos de 320x240, contadores do DPC): so escrita de cor 1,03 por
// pixel, leitura da imagem (image_read) mais 1,10, leitura do Z mais 0,38,
// escrita do Z mais 1,53, e imagem e Z no mesmo banco de 1 MB mais 0,64. A
// soma reproduz todas as combinacoes medidas (a maior, 4,69, inclusive); por
// isso com Z o modo de 2 ciclos custa o mesmo que o de 1. Cor de 32 bits e de
// 8 bits escalam os termos da cor pelo tamanho (estimativa).
double RdpTiming::pixel_cycles() const {
    const uint32_t cycle = uint32_t(other_modes_ >> 52) & 3;
    const double pipe = cycle == 1 ? 2.0 : 1.0;
    const double color = ci_size_ == 3 ? 2.0 : ci_size_ == 2 ? 1.0 : 0.5;
    const bool z_read = other_modes_ & 0x10, z_write = other_modes_ & 0x20;
    double mem = 1.0 + 0.03 * color;
    if (other_modes_ & 0x40) mem += 1.10 * color;
    if (z_read) mem += 0.38;
    if (z_write) mem += 1.53;
    if ((z_read || z_write) && (ci_addr_ >> 20) == (zi_addr_ >> 20)) mem += 0.64;
    return std::max(pipe, mem);
}

// Ciclos por linha da primitiva: 4 em 1 ciclo e 6 em 2 ciclos (medidos).
uint32_t RdpTiming::line_cycles() const { return (uint32_t(other_modes_ >> 52) & 3) == 1 ? 6 : 4; }

uint32_t RdpTiming::cost(const uint64_t* w, uint32_t op) {
    const uint64_t w0 = w[0];
    const double sx0 = double(sc_xh_) / 4, sx1 = double(sc_xl_) / 4;
    const double sy0 = double(sc_yh_) / 4, sy1 = double(sc_yl_) / 4;
    const double sw = sx1 > sx0 ? sx1 - sx0 : 0;
    const uint32_t cycle = uint32_t(other_modes_ >> 52) & 3;
    const uint32_t after = (other_modes_ >> 55) & 1 ? kOnePrimitive : 0;
    switch (op) {
    // Sincronismos: espera fixa documentada.
    case 0x27: return 50;  // SYNC_PIPE
    case 0x28: return 33;  // SYNC_TILE
    case 0x26: return 25;  // SYNC_LOAD
    case 0x2D: sc_xh_ = bits(w0, 44, 12); sc_yh_ = bits(w0, 32, 12); sc_xl_ = bits(w0, 12, 12); sc_yl_ = bits(w0, 0, 12); return 1;
    case 0x2F: other_modes_ = w0 & 0x00FFFFFFFFFFFFFFull; return 1;
    case 0x3D: ti_size_ = bits(w0, 51, 2); ti_width_ = bits(w0, 32, 10) + 1; return 1;
    case 0x3E: zi_addr_ = bits(w0, 0, 26); return 1;
    case 0x3F: ci_size_ = bits(w0, 51, 2); ci_width_ = bits(w0, 32, 10) + 1; ci_addr_ = bits(w0, 0, 26); return 1;
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F: {
        const double yl = sext(bits(w0, 32, 14), 14) / 4.0, ym = sext(bits(w0, 16, 14), 14) / 4.0, yh = sext(bits(w0, 0, 14), 14) / 4.0;
        auto fx = [](uint64_t v) { return double(int32_t(uint32_t(v))) / 65536.0; };
        const double xl = fx(w[1] >> 32), dxl = fx(w[1]), xh = fx(w[2] >> 32), dxh = fx(w[2]), xm = fx(w[3] >> 32), dxm = fx(w[3]);
        // Largura de cada metade (linear em y), integrada so nas linhas do scissor.
        auto area = [&](double y0, double y1, auto width) {
            y0 = std::max(y0, sy0);
            y1 = std::min(y1, sy1);
            if (y1 <= y0) return 0.0;
            const double a = std::min(std::fabs(width(y0)), sw), b = std::min(std::fabs(width(y1)), sw);
            return (a + b) / 2 * (y1 - y0);
        };
        const double px = area(yh, ym, [&](double y) { return (xh + dxh * (y - yh)) - (xm + dxm * (y - yh)); }) +
                          area(ym, yl, [&](double y) { return (xh + dxh * (y - yh)) - (xl + dxl * (y - ym)); });
        const double rows = std::max(0.0, std::min(yl, sy1) - std::max(yh, sy0));
        // Linhas acima do scissor: 1 ciclo cada para avancar (documentado).
        const double skipped = std::max(0.0, std::min(yl, sy0) - yh);
        // Modos de 1 e 2 ciclos (fill e copy num triangulo: estimativa igual).
        return kPrimSetup + after + uint32_t(skipped) + uint32_t(rows) * line_cycles() + uint32_t(px * pixel_cycles());
    }
    case 0x24: case 0x25: case 0x36: {
        double x0 = bits(w0, 12, 12) / 4.0, y0 = bits(w0, 0, 12) / 4.0, x1 = bits(w0, 44, 12) / 4.0, y1 = bits(w0, 32, 12) / 4.0;
        if (cycle >= 2) {  // fill e copy incluem a borda
            x1 += 1;
            y1 += 1;
        }
        x0 = std::max(x0, sx0);
        x1 = std::min(x1, sx1);
        y0 = std::max(y0, sy0);
        y1 = std::min(y1, sy1);
        if (x1 <= x0 || y1 <= y0) return kPrimSetup;
        const double rows = y1 - y0, px = (x1 - x0) * rows;
        double per_px;
        if (cycle == 3) per_px = ci_size_ == 3 ? 0.5 : ci_size_ == 2 ? 0.25 : 0.125;  // fill: 64 bits por ciclo
        else if (cycle == 2) per_px = 0.25;                                            // copy: 4 pixels por ciclo
        else per_px = pixel_cycles();
        return kPrimSetup + after + uint32_t(rows) * line_cycles() + uint32_t(px * per_px);
    }
    // Cargas da TMEM: sem medida publicada. Estimativa: 64 bits por ciclo,
    // mais o custo fixo e, no LOAD_TILE e no LOAD_TLUT, um custo por linha.
    case 0x33: {  // LOAD_BLOCK
        const uint64_t texels = (bits(w0, 12, 12) - bits(w0, 44, 12) + 1) & 0xFFF;
        return kPrimSetup + uint32_t(((texels << ti_size_) / 2 + 7) / 8);
    }
    case 0x34: case 0x30: {  // LOAD_TILE, LOAD_TLUT
        const uint64_t s0 = bits(w0, 44, 12) >> 2, t0 = bits(w0, 32, 12) >> 2, s1 = bits(w0, 12, 12) >> 2, t1 = bits(w0, 0, 12) >> 2;
        const uint64_t cols = s1 >= s0 ? s1 - s0 + 1 : 1, lines = t1 >= t0 ? t1 - t0 + 1 : 1;
        return kPrimSetup + uint32_t(lines * 4 + lines * ((((cols << ti_size_) / 2) + 7) / 8));
    }
    default:
        return 1;
    }
}

} // namespace playtendo::pandora
