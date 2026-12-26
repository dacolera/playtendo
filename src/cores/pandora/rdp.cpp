#include <array>
#include <atomic>
#include <bit>
#include <utility>
#include "rdp.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "pandora_core.hpp"

namespace playtendo::pandora {
namespace {

inline int32_t sext(uint32_t v, int bits) { return int32_t(v << (32 - bits)) >> (32 - bits); }
inline uint32_t bits(uint64_t w, int lo, int n) { return uint32_t(w >> lo) & ((1u << n) - 1); }

// Saturacao de 9 bits do RCP: 0x100-0x17F estourou para cima, 0x180-0x1FF
// e negativo.
inline int32_t clamp9(int32_t v) {
    v &= 0x1FF;
    if (v & 0x100) return (v & 0x80) ? 0 : 255;
    return v;
}

// Extensao de 9 bits em que de 0x100 a 0x17F o valor continua positivo e so
// de 0x180 a 0x1FF e negativo: vale para o K4 (o CombinerLongTailConstants do
// PeterLemon so bate assim) e para o ruido. Comportamento visto no
// angrylion-rdp-plus.
inline int32_t ext9a(uint32_t v) {
    v &= 0x1FF;
    return v >= 0x180 ? int32_t(v) - 0x200 : int32_t(v);
}

// Matrizes de dither da documentacao do RDP (quadrado magico e Bayer 4x4).
constexpr uint8_t kMagic[16] = {0, 6, 1, 7, 4, 2, 5, 3, 3, 5, 2, 4, 7, 1, 6, 0};
constexpr uint8_t kBayer[16] = {0, 4, 1, 5, 4, 0, 5, 1, 3, 7, 2, 6, 7, 3, 6, 2};

// Compressao do Z de 18 bits para 14 (expoente de 3 bits + mantissa de 11).
struct ZFormat { uint32_t base, shift; };
constexpr ZFormat kZ[8] = {{0x00000, 6}, {0x20000, 5}, {0x30000, 4}, {0x38000, 3},
                           {0x3C000, 2}, {0x3E000, 1}, {0x3F000, 0}, {0x3F800, 0}};

uint32_t z_compress(uint32_t z) {
    int e = 0;
    while (e < 7 && z >= kZ[e + 1].base) ++e;
    return (uint32_t(e) << 11) | (((z - kZ[e].base) >> kZ[e].shift) & 0x7FF);
}

uint32_t z_decompress(uint32_t c) {
    const uint32_t e = (c >> 11) & 7;
    return kZ[e].base + ((c & 0x7FF) << kZ[e].shift);
}

// dz de 16 bits -> 4 bits: cada bit do resultado diz em que metade, quarto,
// oitavo e dezesseis avos estao os bits ligados (log2 quando dz e potencia de 2).
uint32_t dz_encode(uint32_t dz) {
    return ((dz & 0xFF00) ? 8u : 0u) | ((dz & 0xF0F0) ? 4u : 0u) | ((dz & 0xCCCC) ? 2u : 0u) | ((dz & 0xAAAA) ? 1u : 0u);
}

// Divisor do blender sem force: um divisor sem restauracao de 8 bits de
// quociente com resto de so 3 bits. Indice = divisor de 4 bits (a soma dos
// fatores sem os 2 bits baixos, mais 4, dividida por 4) << 11 | numerador de
// 11 bits (soma dos produtos >> 2). Ate d = 8 da o quociente inteiro em 8
// bits; com fatores somando mais que 1 (d > 8) o resto truncado da o lixo do
// hardware. Comportamento do angrylion-rdp-plus (analise, nao copia).
struct BlendDivTable {
    uint8_t v[0x8000];
    constexpr BlendDivTable() : v{} {
        for (uint32_t i = 0; i < 0x8000; ++i) {
            const uint32_t d = (i >> 11) & 15, n = i & 0x7FF;
            uint32_t rem = ((n >> 8) - d) & 7, q = 0;
            bool sub = false;
            for (int bit = 7; bit >= 0; --bit) {
                const uint32_t t = (rem << 1) + ((n >> bit) & 1) + (sub ? 16 - d : d);
                rem = t & 7;
                sub = t & 16;
                q |= uint32_t(sub) << bit;
            }
            v[i] = uint8_t(q);
        }
    }
};
const BlendDivTable kBlendDivT;  // montada na carga (grande demais para constexpr)
const uint8_t* const kBlendDiv = kBlendDivT.v;

// Posicoes horizontais das duas amostras de cobertura em cada subscanline
// (oitavos de pixel).
constexpr int kCvgX[4][2] = {{0, 4}, {2, 6}, {0, 4}, {2, 6}};

uint32_t cmd_words(uint32_t op) {
    if (op >= 0x08 && op <= 0x0F) return 4 + ((op & 4) ? 8 : 0) + ((op & 2) ? 8 : 0) + ((op & 1) ? 2 : 0);
    if (op == 0x24 || op == 0x25) return 2;
    return 1;
}

} // namespace

// k passos do gerador x = a*x + c de uma vez, por quadrados sucessivos.
static uint32_t lcg_jump(uint32_t x, uint32_t k) {
    uint32_t A = 1, C = 0, a = 1103515245u, c = 12345u;
    while (k) {
        if (k & 1) {
            A *= a;
            C = C * a + c;
        }
        c = c * a + c;
        a *= a;
        k >>= 1;
    }
    return A * x + C;
}

uint32_t Rdp::rand9() {
    s.noise = s.noise * 1103515245u + 12345u;
    return (s.noise >> 16) & 0x1FF;
}

// ---------------------------------------------------------------- lista de comandos

void Rdp::write_start(DpRegs& r, uint32_t v) {
    // Com um inicio ainda pendente (start-valid) a escrita e ignorada.
    if (!s.start_pending) r.start = v & 0xFFFFF8;
    s.start_pending = 1;
    r.status |= 0x400;
}

bool Rdp::write_end(DpRegs& r, uint32_t v) {
    r.end = v & 0xFFFFF8;
    if (s.start_pending) {
        // Um comando pela metade continua no buffer do RDP: a troca de
        // DP_START so muda de onde vem o resto (o microcodigo pode trocar de
        // buffer no meio de um texrect).
        r.current = r.start;
        s.start_pending = 0;
        r.status &= ~0x400u;
    }
    if (r.status & 2) return false;  // congelado
    bool irq = false;
    const bool xbus = r.status & 1;
    const bool async = async_ && !trace_ && !hook_;
    if (hook_ && r.current < r.end) hook_(hook_ctx_, 0, nullptr, 0, rdram_, hidden_.data(), rdram_size_);
    // Entrega o lote de comandos lidos a thread do RDP.
    auto submit = [&] {
        if (batch_.empty()) return;
        submitted_ += batch_.size();
        {
            std::lock_guard<std::mutex> lk(qm_);
            if (queue_.empty()) queue_.swap(batch_);
            else queue_.insert(queue_.end(), batch_.begin(), batch_.end());
        }
        batch_.clear();
        qcv_.notify_one();
    };
    while (r.current < r.end) {
        const uint32_t a = r.current;
        // A lista na RDRAM e lida antes de executar: se o trabalho pendente,
        // inclusive o dos comandos ja lidos desta mesma lista, escreve na
        // palavra seguinte, entrega o lote e espera, como no modo sincrono.
        if (async && !xbus && marked_range(a, a + 8)) {
            submit();
            sync_slow();
        }
        uint64_t w;
        if (xbus) {
            w = 0;
            for (int i = 0; i < 8; ++i) w = (w << 8) | dmem_[(a + uint32_t(i)) & 0xFFF];
        } else {
            w = rd64(a);
        }
        r.current += 8;
        s.cmd[s.cmd_len++] = w;
        const uint32_t op = uint32_t(s.cmd[0] >> 56) & 0x3F;
        if (s.cmd_len >= cmd_words(op)) {
            // Tempo do hardware: fim de cada SYNC_FULL, em ciclos do RDP
            // desde o comeco do lote (take_timing).
            t_cost_ += timing_.cost(s.cmd, op);
            if (op == 0x29) t_syncs_.push_back(t_cost_);
            traffic_add(timing_.traffic(), timing_.banks());
            if (async) {
                ++cmd_seq_;
                pre_command(s.cmd, op);
                batch_.insert(batch_.end(), s.cmd, s.cmd + s.cmd_len);
                irq |= op == 0x29;  // SYNC_FULL
            } else {
                irq |= execute(s.cmd, op);
                if (hook_) hook_(hook_ctx_, 1, s.cmd, s.cmd_len, rdram_, hidden_.data(), rdram_size_);
            }
            s.cmd_len = 0;
        }
    }
    submit();
    if (!async && gpu_) gpu_->finish();
    r.status |= 0x80;            // buffer de comandos pronto
    r.status &= ~0x170u;         // pipe, cmd e tmem livres
    return irq;
}

bool Rdp::execute(const uint64_t* w, uint32_t op) {
    const uint64_t w0 = w[0];
    if (gpu_ready_.load(std::memory_order_acquire)) [[unlikely]] adopt_gpu();
    if (gpu_ && gpu_->pending() && !gpu_takes(w, op)) gpu_->finish();
    if (trace_) std::fprintf(trace_, "RDP %02X %016llX\n", op, static_cast<unsigned long long>(w0));
    switch (op) {
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:
        triangle(w, op & 4, op & 2, op & 1);
        break;
    case 0x24: case 0x25:
        rectangle(int(bits(w0, 12, 12)), int(bits(w0, 0, 12)), int(bits(w0, 44, 12)), int(bits(w0, 32, 12)), true, w, op == 0x25);
        break;
    case 0x29: return true;  // SYNC_FULL
    // Chave: guardada como (largura << 16) | (centro << 8) | escala.
    case 0x2A: s.key_g = (bits(w0, 48, 12) << 16) | bits(w0, 16, 16); s.key_b = (bits(w0, 36, 12) << 16) | bits(w0, 0, 16); break;
    case 0x2B: s.key_r = bits(w0, 0, 28); break;
    case 0x2C:
        s.k[0] = bits(w0, 45, 9); s.k[1] = bits(w0, 36, 9); s.k[2] = bits(w0, 27, 9);
        s.k[3] = bits(w0, 18, 9); s.k[4] = bits(w0, 9, 9); s.k[5] = bits(w0, 0, 9);
        break;
    case 0x2D:
        s.sc_xh = bits(w0, 44, 12); s.sc_yh = bits(w0, 32, 12);
        s.sc_field = bits(w0, 25, 1); s.sc_odd = bits(w0, 24, 1);
        s.sc_xl = bits(w0, 12, 12); s.sc_yl = bits(w0, 0, 12);
        break;
    case 0x2E: s.prim_z = bits(w0, 16, 16); s.prim_dz = bits(w0, 0, 16); break;
    case 0x2F: s.other_modes = w0 & 0x00FFFFFFFFFFFFFFull; break;
    case 0x30: load_tlut(w0); break;
    case 0x32: {
        RdpTile& t = s.tile[bits(w0, 24, 3)];
        t.sl = bits(w0, 44, 12); t.tl = bits(w0, 32, 12); t.sh = bits(w0, 12, 12); t.th = bits(w0, 0, 12);
        break;
    }
    case 0x33: load_block(w0); break;
    case 0x34: load_tile(w0); break;
    case 0x35: {
        RdpTile& t = s.tile[bits(w0, 24, 3)];
        t.format = bits(w0, 53, 3); t.size = bits(w0, 51, 2); t.line = bits(w0, 41, 9); t.tmem = bits(w0, 32, 9);
        t.palette = bits(w0, 20, 4); t.ct = bits(w0, 19, 1); t.mt = bits(w0, 18, 1);
        t.mask_t = bits(w0, 14, 4); t.shift_t = bits(w0, 10, 4); t.cs = bits(w0, 9, 1); t.ms = bits(w0, 8, 1);
        t.mask_s = bits(w0, 4, 4); t.shift_s = bits(w0, 0, 4);
        break;
    }
    case 0x36:
        rectangle(int(bits(w0, 12, 12)), int(bits(w0, 0, 12)), int(bits(w0, 44, 12)), int(bits(w0, 32, 12)), false, w, false);
        break;
    case 0x37: s.fill_color = uint32_t(w0); break;
    case 0x38: s.fog_color = uint32_t(w0); break;
    case 0x39: s.blend_color = uint32_t(w0); break;
    case 0x3A: s.prim_color = uint32_t(w0); s.prim_lod_frac = bits(w0, 32, 8); s.min_level = bits(w0, 40, 5); break;
    case 0x3B: s.env_color = uint32_t(w0); break;
    case 0x3C: s.combine = w0 & 0x00FFFFFFFFFFFFFFull; break;
    case 0x3D: s.ti_format = bits(w0, 53, 3); s.ti_size = bits(w0, 51, 2); s.ti_width = bits(w0, 32, 10) + 1; s.ti_addr = bits(w0, 0, 26); break;
    case 0x3E: s.zi_addr = bits(w0, 0, 26); break;
    case 0x3F: s.ci_format = bits(w0, 53, 3); s.ci_size = bits(w0, 51, 2); s.ci_width = bits(w0, 32, 10) + 1; s.ci_addr = bits(w0, 0, 26); break;
    default: break;  // syncs e NOPs
    }
    return false;
}

// ---------------------------------------------------------------- TMEM

void Rdp::load_tile(const uint64_t w) {
    RdpTile& t = s.tile[bits(w, 24, 3)];
    t.sl = bits(w, 44, 12); t.tl = bits(w, 32, 12); t.sh = bits(w, 12, 12); t.th = bits(w, 0, 12);
    const int s0 = int(t.sl >> 2), t0 = int(t.tl >> 2), t1 = int(t.th >> 2);
    // A TMEM recebe palavras de 64 bits inteiras: a linha vai ate o fim da
    // palavra em que termina (16, 8, 4 ou 2 texels por palavra).
    const int per_word = 16 >> s.ti_size;
    const int s1 = s0 + ((int(t.sh >> 2) - s0) / per_word + 1) * per_word - 1;
    const uint32_t base = t.tmem * 8, stride = t.line * 8;
    for (int y = t0; y <= t1; ++y) {
        const uint32_t row = base + uint32_t(y - t0) * stride;
        const uint32_t swap = ((y - t0) & 1) ? 4 : 0;
        for (int x = s0; x <= s1; ++x) {
            const uint32_t i = uint32_t(x - s0);
            switch (s.ti_size) {
            case 0: case 1: {  // 4 e 8 bits sao copiados como bytes
                if (s.ti_size == 0 && (i & 1)) break;
                const uint32_t src = s.ti_addr + (uint32_t(y) * s.ti_width + uint32_t(x)) / (s.ti_size == 0 ? 2 : 1);
                const uint32_t dst = (row + (s.ti_size == 0 ? i / 2 : i)) ^ swap;
                s.tmem[dst & 0xFFF] = rd8(src);
                break;
            }
            case 2: {
                const uint32_t src = s.ti_addr + (uint32_t(y) * s.ti_width + uint32_t(x)) * 2;
                if (t.format == 1) {  // YUV: U ou V na metade baixa, Y na alta, um byte por texel
                    s.tmem[((row + i) ^ swap) & 0x7FF] = rd8(src);
                    s.tmem[(((row + i) ^ swap) & 0x7FF) | 0x800] = rd8(src + 1);
                    break;
                }
                const uint32_t dst = (row + i * 2) ^ swap;
                s.tmem[dst & 0xFFF] = rd8(src);
                s.tmem[(dst + 1) & 0xFFF] = rd8(src + 1);
                break;
            }
            default: {  // 32 bits: RG na metade baixa, BA na alta
                const uint32_t src = s.ti_addr + (uint32_t(y) * s.ti_width + uint32_t(x)) * 4;
                const uint32_t dst = ((row + i * 2) ^ swap) & 0x7FF;
                s.tmem[dst] = rd8(src);
                s.tmem[dst + 1] = rd8(src + 1);
                s.tmem[dst | 0x800] = rd8(src + 2);
                s.tmem[(dst + 1) | 0x800] = rd8(src + 3);
                break;
            }
            }
        }
    }
}

void Rdp::load_block(const uint64_t w) {
    RdpTile& t = s.tile[bits(w, 24, 3)];
    const uint32_t sl = bits(w, 44, 12), tl = bits(w, 32, 12), sh = bits(w, 12, 12), dxt = bits(w, 0, 12);
    t.sl = sl; t.tl = tl; t.sh = sh; t.th = dxt;
    const uint32_t bpp_shift = s.ti_size;  // 0=4b .. 3=32b, em potencias de meio byte
    const uint32_t texels = sh - sl + 1;
    const uint32_t bytes = (texels << bpp_shift) / 2;
    const uint32_t words = (bytes + 7) / 8;
    uint32_t src = s.ti_addr + ((tl * s.ti_width + sl) << bpp_shift) / 2;
    const uint32_t base = t.tmem * 8;
    uint32_t tcount = 0;
    for (uint32_t i = 0; i < words; ++i, src += 8) {
        const uint32_t swap = ((tcount >> 11) & 1) ? 4 : 0;
        tcount += dxt;
        if (s.ti_size == 2 && t.format == 1) {  // YUV: bytes pares na metade baixa, impares na alta
            for (uint32_t k = 0; k < 4; ++k) {
                const uint32_t d = ((base + i * 4 + k) ^ swap) & 0x7FF;
                s.tmem[d] = rd8(src + k * 2);
                s.tmem[d | 0x800] = rd8(src + k * 2 + 1);
            }
        } else if (s.ti_size == 3) {
            const uint32_t dst = base + i * 4;
            for (uint32_t k = 0; k < 2; ++k) {
                const uint32_t d = ((dst + k * 2) ^ swap) & 0x7FF;
                s.tmem[d] = rd8(src + k * 4);
                s.tmem[d + 1] = rd8(src + k * 4 + 1);
                s.tmem[d | 0x800] = rd8(src + k * 4 + 2);
                s.tmem[(d + 1) | 0x800] = rd8(src + k * 4 + 3);
            }
        } else {
            for (uint32_t k = 0; k < 8; ++k) s.tmem[((base + i * 8 + k) ^ swap) & 0xFFF] = rd8(src + k);
        }
    }
}

void Rdp::load_tlut(const uint64_t w) {
    RdpTile& t = s.tile[bits(w, 24, 3)];
    t.sl = bits(w, 44, 12); t.tl = bits(w, 32, 12); t.sh = bits(w, 12, 12); t.th = bits(w, 0, 12);
    // LOAD_TLUT passa pelo mesmo caminho de carga do LOAD_TILE, com tres
    // diferencas: so carrega se o comando ficar numa linha so; a coordenada
    // s anda em quartos de texel (a cada passo, 4 texels da imagem: uma
    // palavra de 64 bits da TMEM num tile de 4 bits); e com o endereco par
    // o dado lido e a meia palavra do endereco repetida 4 vezes. Imagem de
    // 4 bits trava o carregamento (nada e gravado). O lugar na TMEM segue o
    // formato e o tamanho do tile, como numa carga comum. Regras dos testes
    // LoadTLUT do PeterLemon (capturas de console).
    const uint32_t yh = t.tl, yl = t.th | 3;
    if ((yl >> 2) > (yh >> 2) || s.ti_size == 0) return;
    const uint32_t row = yh >> 2;
    const uint32_t xend = t.sl >> 2;
    const uint32_t xstart = yh < yl ? (t.sh >> 2) & 0xFFF : 0;  // sem subscanline valida: 0
    const uint32_t length = (xstart - xend + 1) & 0xFFF;
    const uint32_t tiadv = s.ti_size == 2 ? 2 : 8, spanadv = s.ti_size == 1 ? 8 : s.ti_size == 2 ? 1 : 2;
    const uint32_t ds = 0x200u >> s.ti_size;  // s10.5 por passo
    uint32_t tiptr = (s.ti_addr + (((s.ti_width * row + xend) << s.ti_size) >> 1)) & 0xFFFFFF;
    const uint32_t fmt = t.format == 1 ? 0 : (t.format == 0 && t.size == 3) ? 1 : 2;
    auto put16 = [&](uint32_t idx, uint16_t v) {
        s.tmem[(idx * 2) & 0xFFF] = uint8_t(v >> 8);
        s.tmem[(idx * 2 + 1) & 0xFFF] = uint8_t(v);
    };
    uint32_t sv = (t.sl << 3) & 0xFFFF;
    for (uint32_t j = 0; j < length; j += spanadv, sv = (sv + ds) & 0xFFFF, tiptr += tiadv) {
        const int32_t sss = (int32_t(int16_t(uint16_t(sv))) - int32_t(t.sl << 3)) >> 3;
        // Indices dos 4 bancos (linha 0 do tile: t = 0).
        uint32_t sh16 = t.size == 1 || t.format == 1 ? uint32_t(sss) >> 1 : t.size >= 2 ? uint32_t(sss) : uint32_t(sss) >> 2;
        sh16 &= 0x7FF;
        const bool bit3 = (sh16 & 2) != 0;
        const uint32_t a0 = ((t.tmem << 2) + sh16) & 0x7FD;
        const bool hibit = (a0 & 0x400) != 0;
        uint32_t idx[4] = {0, 0, 0, 0};
        for (uint32_t k = 0; k < 4; ++k) {
            const uint32_t v = (a0 + k) & 0x7FF;
            idx[v & 3] = v & 0x3FF;
        }
        // 8 bytes a partir de tiptr; com endereco par, a meia palavra repetida.
        uint64_t q = 0;
        if (!(tiptr & 1)) {
            const uint64_t h = (uint64_t(rd8(tiptr)) << 8) | rd8(tiptr + 1);
            q = (h << 48) | (h << 32) | (h << 16) | h;
        } else {
            for (uint32_t k = 0; k < 8; ++k) q = (q << 8) | rd8(((tiptr & ~7u) + (tiptr & 7) + k));
        }
        auto sh = [&](int k) { return uint16_t(q >> (48 - 16 * k)); };
        if (fmt == 2) {
            const uint32_t hi = hibit ? 0x400 : 0;
            for (int k = 0; k < 4; ++k) put16(idx[k] | hi, sh(k));
        } else {
            uint32_t v0, v1;
            if (fmt == 0) {  // YUV: bytes pares numa metade, impares na outra
                auto by = [&](int k) { return uint32_t(q >> (56 - 8 * k)) & 0xFF; };
                v0 = (by(0) << 24) | (by(2) << 16) | (by(4) << 8) | by(6);
                v1 = (by(1) << 24) | (by(3) << 16) | (by(5) << 8) | by(7);
            } else {  // RGBA 32: RG numa metade, BA na outra
                v0 = (uint32_t(sh(0)) << 16) | sh(2);
                v1 = (uint32_t(sh(1)) << 16) | sh(3);
            }
            const uint32_t i0 = bit3 ? idx[2] : idx[0], i1 = bit3 ? idx[3] : idx[1];
            put16(i0, uint16_t(v0 >> 16));
            put16(i1, uint16_t(v0));
            put16(i0 | 0x400, uint16_t(v1 >> 16));
            put16(i1 | 0x400, uint16_t(v1));
        }
    }
}

// ---------------------------------------------------------------- texturas

int32_t Rdp::wrap(const RdpTile& tl, int32_t c, bool is_t) {
    const uint32_t mask = is_t ? tl.mask_t : tl.mask_s;
    const uint32_t mirror = is_t ? tl.mt : tl.ms;
    if (!mask) return c;
    const int32_t m = (1 << std::min<uint32_t>(mask, 10)) - 1;
    if (mirror && (c & (m + 1))) c = ~c;
    return c & m;
}

// Coordenada s10.5 -> texel inteiro: shift, subtracao do canto do tile,
// clamp. Devolve a fracao de 5 bits em frac.
namespace {
// Reciproco de W do hardware: 64 pontos de 2^14 / (1 + i/64) arredondados,
// com uma excecao medida no hardware (entrada 6 vale 14979, nao 14980), e
// interpolacao linear entre um ponto e o seguinte.
struct RcpTable {
    int32_t p[65];
    constexpr RcpTable() : p{} {
        for (int i = 0; i <= 64; ++i) p[i] = (2 * (1 << 14) * 64 + (64 + i)) / (2 * (64 + i));
        p[6] = 14979;
    }
};
constexpr RcpTable kRcp;
}  // namespace

// Divisao de perspectiva como o RDP faz: W (16 bits, positivo) e normalizado,
// o reciproco de 15 bits sai da tabela com interpolacao, e s e t sao
// multiplicados por ele. O resultado tem 17 bits mais dois avisos de estouro
// (0x40000 para cima, 0x20000 para baixo); W <= 0 conta como estouro para cima.
void Rdp::persp_raw(int32_t ss, int32_t st, int32_t sw, int32_t& out_s, int32_t& out_t) {
    const bool w_carry = sext(uint32_t(sw), 16) <= 0;
    const uint32_t w = uint32_t(sw) & 0x7FFF;
    const int shift = w ? std::min(14, 15 - int(std::bit_width(w))) : 14;
    const uint32_t norm = (w << shift) & 0x3FFF;
    const uint32_t idx = norm >> 8, wn = (norm & 0xFF) << 2;
    const int32_t rcp = ((((kRcp.p[idx + 1] - kRcp.p[idx]) * int32_t(wn)) >> 10) + kRcp.p[idx]) & 0x7FFF;
    const int32_t oob_mask = ((1 << 30) - 1) & -((1 << 29) >> shift);
    auto one = [&](int32_t c) -> int32_t {
        const int32_t prod = sext(uint32_t(c), 16) * rcp;
        const int32_t oob = prod & oob_mask;
        int32_t flags = 0;
        if (oob != 0 && oob != oob_mask) flags = (prod & (1 << 29)) ? 0x20000 : 0x40000;
        if (w_carry) flags |= 0x40000;
        const int32_t r = shift != 14 ? prod >> (13 - shift) : int32_t(uint32_t(prod) << 1);
        return (r & 0x1FFFF) | flags;
    };
    out_s = one(ss);
    out_t = one(st);
}

namespace {
// Coordenada de 17 bits com avisos -> 16 bits saturados.
inline int32_t tc_sat(int32_t raw) {
    if (raw & 0x40000) return 0x7FFF;
    if (raw & 0x20000) return -0x8000;
    return std::clamp(sext(uint32_t(raw) & 0x1FFFF, 17), -0x8000, 0x7FFF);
}
}  // namespace

void Rdp::persp_div(int32_t ss, int32_t st, int32_t sw, int32_t& out_s, int32_t& out_t) {
    persp_raw(ss, st, sw, out_s, out_t);
    out_s = tc_sat(out_s);
    out_t = tc_sat(out_t);
}

// LOD do pixel: a maior diferenca de s ou t (17 bits) entre o pixel e os
// vizinhos que o hardware olha. Em 2 ciclos sao o pixel seguinte na span e o
// da linha de baixo; em 1 ciclo o pipeline ja esta um pixel adiante e compara
// o seguinte com o outro depois dele, com trocas no fim da span (o de tras, ou
// o inicio da linha de baixo). Daqui saem o tile de cada ciclo (nivel do
// mipmap, com detail e sharpen) e a fracao LOD_FRAC do combiner.
void Rdp::pixel_lod(const TriSetup& t, const TriRow& r, int x, const int64_t* v, Pixel& px, LodReuse& lr) const {
    auto coord = [&](int32_t s32, int32_t t32, int32_t w32, int32_t& rs, int32_t& rt) {
        if (t.persp) {
            persp_raw(s32 >> 16, t32 >> 16, w32 >> 16, rs, rt);
        } else {
            rs = sext(uint32_t(s32 >> 16), 16) & 0x1FFFF;
            rt = sext(uint32_t(t32 >> 16), 16) & 0x1FFFF;
        }
    };
    auto at = [&](int k, int32_t add) { return int32_t(uint32_t(v[k]) + uint32_t(add)); };
    const int32_t inc[3] = {t.lft ? t.ddx[4] : -t.ddx[4], t.lft ? t.ddx[5] : -t.ddx[5], t.lft ? t.ddx[6] : -t.ddx[6]};
    auto delta = [](int32_t c, int32_t n) {
        int32_t d = sext(uint32_t(n), 17) - sext(uint32_t(c), 17);
        if (d & 0x20000) d = ~d & 0x1FFFF;
        return d;
    };
    int32_t lod = 0;
    bool lodclamp;
    if (t.cycle == 1) {
        int32_t cs, ct, xs, xt, ys, yt;
        // Divisoes ja feitas (persp_raw so depende da entrada): a do proprio
        // pixel, que tri_row fez para a coordenada; a do vizinho na span, que
        // e a do pixel anterior (aresta maior a direita) ou fica para o
        // seguinte (a esquerda).
        if (lr.own_ok) {
            cs = lr.own_s;
            ct = lr.own_t;
        } else {
            coord(at(4, 0), at(5, 0), at(6, 0), cs, ct);
        }
        if (lr.own_ok && !t.lft && lr.prev_x == x - 1) {
            xs = lr.prev_s;
            xt = lr.prev_t;
        } else {
            coord(at(4, inc[0]), at(5, inc[1]), at(6, inc[2]), xs, xt);
            if (lr.own_ok && t.lft) {
                lr.next_x = x + 1;
                lr.next_s = xs;
                lr.next_t = xt;
            }
        }
        coord(at(4, t.dsdy[0]), at(5, t.dsdy[1]), at(6, t.dsdy[2]), ys, yt);
        lodclamp = ((cs | ct | xs | xt | ys | yt) & 0x60000) != 0;
        if (!lodclamp) lod = std::max({delta(cs, xs), delta(ct, xt), delta(cs, ys), delta(ct, yt)});
    } else {
        const int length = r.x1 - r.x0;
        const int j = t.lft ? x - r.x0 : r.x1 - x;
        const int scdiff = std::max(0, t.lft ? r.x0 - r.unscrx : r.unscrx - r.x1);
        const int lodlength = length + scdiff;
        const bool longspan = lodlength > 7, midspan = lodlength == 7;
        const bool endspan = j == length, preendspan = j == length - 1;
        int32_t ns, nt, fs, ft;
        if (r.nvalid && endspan && longspan) {
            coord(r.nsp[0], r.nsp[1], r.nsp[2], ns, nt);
            coord(r.nsp[0] + inc[0], r.nsp[1] + inc[1], r.nsp[2] + inc[2], fs, ft);
        } else {
            coord(at(4, inc[0]), at(5, inc[1]), at(6, inc[2]), ns, nt);
            if (r.nvalid && ((preendspan && longspan) || (endspan && midspan)))
                coord(at(4, -inc[0]), at(5, -inc[1]), at(6, -inc[2]), fs, ft);
            else
                coord(at(4, 2 * inc[0]), at(5, 2 * inc[1]), at(6, 2 * inc[2]), fs, ft);
        }
        lodclamp = ((ns | nt | fs | ft) & 0x60000) != 0;
        if (!lodclamp) lod = std::max(delta(ns, fs), delta(nt, ft));
    }
    if (lod & 0x1C000) lod = (lod & 0x7FFF) | 0x4000;
    else lod &= 0x7FFF;

    // Nivel, ampliacao (menos de um texel por pixel), distante (passou do
    // ultimo nivel) e a fracao entre um nivel e o seguinte.
    uint32_t l_tile = 0;
    bool magnify = false, distant;
    int32_t lf;
    const bool plain = !t.sharpen && !t.detail;
    if ((lod & 0x4000) || lodclamp) {
        distant = true;
        lf = 0xFF;
    } else if (lod < int32_t(s.min_level) || lod < 32) {
        magnify = true;
        distant = t.max_level == 0;
        if (plain) lf = distant ? 0xFF : 0;
        else lf = ((lod < int32_t(s.min_level) ? int32_t(s.min_level) : lod) << 3) | (t.sharpen ? 0x100 : 0);
    } else {
        l_tile = uint32_t(std::bit_width(uint32_t(lod >> 5) & 0xFF)) - 1;
        distant = t.max_level == 0 || (lod & 0x6000) || l_tile >= t.max_level;
        lf = (plain && distant) ? 0xFF : ((lod << 3) >> l_tile) & 0xFF;
    }
    px.lod_frac = lf;
    if (!t.lod_en) return;
    if (distant) l_tile = t.max_level;
    const uint32_t prim = t.tile;
    if (t.cycle == 1) {
        if (!t.detail) {
            px.tile1 = (prim + l_tile) & 7;
            const uint32_t t1 = px.tile1;
            px.tile1 = (distant || (!t.sharpen && magnify)) ? t1 : (t1 + 1) & 7;
            px.tile0 = t1;
        } else {
            px.tile0 = (prim + l_tile + (magnify ? 0 : 1)) & 7;
            px.tile1 = (!distant && !magnify) ? (prim + l_tile + 2) & 7 : (prim + l_tile + 1) & 7;
        }
    } else {
        px.tile0 = (prim + l_tile + ((t.detail && !magnify) ? 1 : 0)) & 7;
    }
}

// Coordenada de textura: shift (com o sinal de 16 bits antes de deslocar
// para a direita), canto do tile e clamp. O clamp vale com cs/ct ou sem
// mascara: abaixo de zero vira o texel 0, e a partir do canto final do tile
// (comparado ja com o shift, em 10.2) vira a largura do tile em texels
// inteiros, com 10 bits; nos dois casos a fracao zera. O modo copia nao
// tem clamp. Regras dos testes TexturesMaskShiftMirror (capturas de console).
int32_t Rdp::tex_coord(const RdpTile& tl, int32_t c, bool is_t, int32_t* frac, bool copy) {
    const uint32_t shift = is_t ? tl.shift_t : tl.shift_s;
    if (shift < 11) c = sext(uint32_t(c), 16) >> shift;
    else c = sext(uint32_t(c) << (16 - shift), 16);
    const int32_t lo = int32_t(is_t ? tl.tl : tl.sl), hi = int32_t(is_t ? tl.th : tl.sh);
    const bool maxed = (c >> 3) >= hi;
    c -= lo << 3;
    const uint32_t mask = is_t ? tl.mask_t : tl.mask_s;
    if (!copy && ((is_t ? tl.ct : tl.cs) || !mask)) {
        if (maxed) {
            *frac = 0;
            return ((hi >> 2) - (lo >> 2)) & 0x3FF;
        }
        if (c < 0) {
            *frac = 0;
            return 0;
        }
    }
    *frac = c & 31;
    return c >> 5;
}

uint32_t Rdp::raw_texel(const RdpTile& tl, int32_t x, int32_t y) {
    const bool tlut = (s.other_modes >> 47) & 1;
    const uint32_t base = tl.tmem * 8 + uint32_t(y) * tl.line * 8;
    const uint32_t swap = (y & 1) ? 4 : 0;
    const uint32_t amask = tlut ? 0x7FF : 0xFFF;
    switch (tl.size) {
    case 0: {
        const uint8_t b = s.tmem[((base + uint32_t(x) / 2) ^ swap) & amask];
        return (x & 1) ? (b & 0xF) : (b >> 4);
    }
    case 1: return s.tmem[((base + uint32_t(x)) ^ swap) & amask];
    case 2: {
        const uint32_t a = ((base + uint32_t(x) * 2) ^ swap) & amask;
        return (uint32_t(s.tmem[a]) << 8) | s.tmem[(a + 1) & 0xFFF];
    }
    default: {
        const uint32_t a = ((base + uint32_t(x) * 2) ^ swap) & 0x7FF;
        return (uint32_t(s.tmem[a]) << 24) | (uint32_t(s.tmem[a + 1]) << 16) | (uint32_t(s.tmem[a | 0x800]) << 8) | s.tmem[(a + 1) | 0x800];
    }
    }
}

Rdp::Color Rdp::texel(uint32_t tile, int32_t x, int32_t y, bool* alpha_bit) {
    const RdpTile& tl = s.tile[tile & 7];
    x = wrap(tl, x, false);
    y = wrap(tl, y, true);
    uint32_t v = raw_texel(tl, x, y);
    const bool tlut = (s.other_modes >> 47) & 1;
    Color c{};
    if (tlut) {
        // Indice da TLUT: 4 bits com a paleta, 8 bits direto; em 16 e 32 bits o
        // byte alto da meia palavra na metade baixa (sem paleta), e no YUV 16 o
        // byte do texel.
        uint32_t idx;
        if (tl.size == 0) idx = (tl.palette << 4) | v;
        else if (tl.size == 1) idx = v;
        else if (tl.size == 2 && tl.format == 1) idx = s.tmem[((tl.tmem * 8 + uint32_t(y) * tl.line * 8 + uint32_t(x)) ^ ((y & 1) ? 4 : 0)) & 0x7FF];
        else if (tl.size == 2) idx = v >> 8;
        else idx = v >> 24;
        const uint32_t a = 0x800 + idx * 8;
        const uint32_t e = (uint32_t(s.tmem[a & 0xFFF]) << 8) | s.tmem[(a + 1) & 0xFFF];
        if (alpha_bit) *alpha_bit = e & 1;
        if ((s.other_modes >> 46) & 1) {  // IA16
            c.r = c.g = c.b = int32_t(e >> 8);
            c.a = int32_t(e & 0xFF);
        } else {
            const uint32_t r = (e >> 11) & 31, g = (e >> 6) & 31, b = (e >> 1) & 31;
            c = {int32_t((r << 3) | (r >> 2)), int32_t((g << 3) | (g >> 2)), int32_t((b << 3) | (b >> 2)), (e & 1) ? 255 : 0};
        }
        return c;
    }
    switch (tl.size) {
    case 0:
        if (tl.format == 3) {  // IA4
            const uint32_t i = v >> 1;
            c.r = c.g = c.b = int32_t((i << 5) | (i << 2) | (i >> 1));
            c.a = (v & 1) ? 255 : 0;
        } else {
            c.r = c.g = c.b = c.a = int32_t(v * 0x11);
        }
        break;
    case 1:
        if (tl.format == 3) {  // IA8
            c.r = c.g = c.b = int32_t((v >> 4) * 0x11);
            c.a = int32_t((v & 0xF) * 0x11);
        } else {
            c.r = c.g = c.b = c.a = int32_t(v);
        }
        break;
    case 2:
        if (tl.format == 0) {
            const uint32_t r = (v >> 11) & 31, g = (v >> 6) & 31, b = (v >> 1) & 31;
            c = {int32_t((r << 3) | (r >> 2)), int32_t((g << 3) | (g >> 2)), int32_t((b << 3) | (b >> 2)), (v & 1) ? 255 : 0};
        } else if (tl.format == 1) {  // YUV: entrega os componentes para o conversor
            c = {int32_t(v >> 8), int32_t(v >> 8), int32_t(v >> 8), int32_t(v & 0xFF)};
        } else {
            c.r = c.g = c.b = int32_t(v >> 8);
            c.a = int32_t(v & 0xFF);
        }
        if (alpha_bit) *alpha_bit = v & 1;
        break;
    default:
        c = {int32_t(v >> 24), int32_t((v >> 16) & 0xFF), int32_t((v >> 8) & 0xFF), int32_t(v & 0xFF)};
        break;
    }
    return c;
}

template <uint32_t Size, uint32_t F, uint32_t Tl>
Rdp::Color Rdp::sample_t(const RdpTile& tl, int32_t s105, int32_t t105) {
    int32_t fs, ft;
    const int32_t x = tex_coord(tl, s105, false, &fs);
    const int32_t y = tex_coord(tl, t105, true, &ft);
    constexpr uint32_t amask = Tl ? 0x7FF : 0xFFF;
    const uint8_t* tm = s.tmem;
    // Mesmo endereco e decodificacao de raw_texel/texel, com o formato fixo.
    auto fetch = [&](int32_t wx, int32_t wy) -> Color {
        const uint32_t base = tl.tmem * 8 + uint32_t(wy) * tl.line * 8;
        const uint32_t swap = (wy & 1) ? 4 : 0;
        uint32_t v;
        if constexpr (Size == 0) {
            const uint8_t b = tm[((base + uint32_t(wx) / 2) ^ swap) & amask];
            v = (wx & 1) ? (b & 0xF) : (b >> 4);
        } else if constexpr (Size == 1) {
            v = tm[((base + uint32_t(wx)) ^ swap) & amask];
        } else if constexpr (Size == 2) {
            const uint32_t a = ((base + uint32_t(wx) * 2) ^ swap) & amask;
            v = (uint32_t(tm[a]) << 8) | tm[(a + 1) & 0xFFF];
        } else {
            const uint32_t a = ((base + uint32_t(wx) * 2) ^ swap) & 0x7FF;
            v = (uint32_t(tm[a]) << 24) | (uint32_t(tm[a + 1]) << 16) | (uint32_t(tm[a | 0x800]) << 8) | tm[(a + 1) | 0x800];
        }
        if constexpr (Tl != 0) {  // indice como em texel()
            uint32_t idx;
            if constexpr (Size == 0) idx = (tl.palette << 4) | v;
            else if constexpr (Size == 1) idx = v;
            else if constexpr (Size == 2 && F == 1) idx = tm[((base + uint32_t(wx)) ^ swap) & 0x7FF];
            else if constexpr (Size == 2) idx = v >> 8;
            else idx = v >> 24;
            const uint32_t a = 0x800 + idx * 8;
            const uint32_t e = (uint32_t(tm[a & 0xFFF]) << 8) | tm[(a + 1) & 0xFFF];
            if constexpr (Tl == 2) {
                const int32_t i = int32_t(e >> 8);
                return {i, i, i, int32_t(e & 0xFF)};
            } else {
                const uint32_t r = (e >> 11) & 31, g = (e >> 6) & 31, b = (e >> 1) & 31;
                return {int32_t((r << 3) | (r >> 2)), int32_t((g << 3) | (g >> 2)), int32_t((b << 3) | (b >> 2)), (e & 1) ? 255 : 0};
            }
        } else if constexpr (Size == 0) {
            if constexpr (F == 1) {  // IA4
                const uint32_t i = v >> 1;
                const int32_t c = int32_t((i << 5) | (i << 2) | (i >> 1));
                return {c, c, c, (v & 1) ? 255 : 0};
            } else {
                const int32_t c = int32_t(v * 0x11);
                return {c, c, c, c};
            }
        } else if constexpr (Size == 1) {
            if constexpr (F == 1) {  // IA8
                const int32_t c = int32_t((v >> 4) * 0x11);
                return {c, c, c, int32_t((v & 0xF) * 0x11)};
            } else {
                return {int32_t(v), int32_t(v), int32_t(v), int32_t(v)};
            }
        } else if constexpr (Size == 2) {
            if constexpr (F == 0) {
                const uint32_t r = (v >> 11) & 31, g = (v >> 6) & 31, b = (v >> 1) & 31;
                return {int32_t((r << 3) | (r >> 2)), int32_t((g << 3) | (g >> 2)), int32_t((b << 3) | (b >> 2)), (v & 1) ? 255 : 0};
            } else {  // YUV entrega os componentes para o conversor; IA16 igual
                const int32_t c = int32_t(v >> 8);
                return {c, c, c, int32_t(v & 0xFF)};
            }
        } else {
            return {int32_t(v >> 24), int32_t((v >> 16) & 0xFF), int32_t((v >> 8) & 0xFF), int32_t(v & 0xFF)};
        }
    };
    if (!((s.other_modes >> 45) & 1)) return fetch(wrap(tl, x, false), wrap(tl, y, true));  // amostra pontual
    // Filtro de tres pontos do RDP.
    const int32_t x0 = wrap(tl, x, false), x1 = wrap(tl, x + 1, false);
    const int32_t y0 = wrap(tl, y, true), y1 = wrap(tl, y + 1, true);
    const Color t0 = fetch(x0, y0), t1 = fetch(x1, y0), t2 = fetch(x0, y1), t3 = fetch(x1, y1);
    Color c;
    if (fs == 16 && ft == 16 && ((s.other_modes >> 44) & 1)) {  // mid_texel: no centro, a media dos quatro
        auto avg = [&](int32_t Color::*m) { return t3.*m + ((((t1.*m + t2.*m) << 6) - (t3.*m << 7) + ((~(t3.*m) + t0.*m) << 6) + 0xC0) >> 8); };
        c = {avg(&Color::r), avg(&Color::g), avg(&Color::b), avg(&Color::a)};
    } else if (fs + ft < 32) {
        c.r = t0.r + ((fs * (t1.r - t0.r) + ft * (t2.r - t0.r) + 16) >> 5);
        c.g = t0.g + ((fs * (t1.g - t0.g) + ft * (t2.g - t0.g) + 16) >> 5);
        c.b = t0.b + ((fs * (t1.b - t0.b) + ft * (t2.b - t0.b) + 16) >> 5);
        c.a = t0.a + ((fs * (t1.a - t0.a) + ft * (t2.a - t0.a) + 16) >> 5);
    } else {
        const int32_t is = 32 - fs, it = 32 - ft;
        c.r = t3.r + ((is * (t2.r - t3.r) + it * (t1.r - t3.r) + 16) >> 5);
        c.g = t3.g + ((is * (t2.g - t3.g) + it * (t1.g - t3.g) + 16) >> 5);
        c.b = t3.b + ((is * (t2.b - t3.b) + it * (t1.b - t3.b) + 16) >> 5);
        c.a = t3.a + ((is * (t2.a - t3.a) + it * (t1.a - t3.a) + 16) >> 5);
    }
    return c;
}

Rdp::Color Rdp::sample(uint32_t tile, int32_t s105, int32_t t105) {
    static constexpr auto table = []<uint32_t... I>(std::integer_sequence<uint32_t, I...>) {
        return std::array<SampleFn, 36>{&Rdp::sample_t<I / 9, (I / 3) % 3, I % 3>...};
    }(std::make_integer_sequence<uint32_t, 36>{});
    const RdpTile& tl = s.tile[tile & 7];
    const uint32_t size = tl.size & 3;
    uint32_t f = 0;
    if (size <= 1) f = tl.format == 3 ? 1 : 0;
    else if (size == 2) f = tl.format == 0 ? 0 : tl.format == 1 ? 1 : 2;
    const uint32_t tlut = !((s.other_modes >> 47) & 1) ? 0 : ((s.other_modes >> 46) & 1) ? 2 : 1;
    return (this->*table[size * 9 + f * 3 + tlut])(tl, s105, t105);
}

// Filtro de textura com o conversor de cor (SET_CONVERT K0 a K3), usado
// quando o modo desliga o filtro de um ciclo (bi_lerp), liga convert_one ou
// o tile e YUV. Devolve os canais com 9 bits.
//  - YUV 16: Y vem da metade alta da TMEM, um byte por texel; o par UV vem
//    da metade baixa, um por dois texels, e no filtro o UV usa meia
//    resolucao em s (fracao propria e o par seguinte, dois texels adiante).
//  - Sem filtro: o texel (ou o mais proximo dos dois cantos do triangulo do
//    filtro) passa pelo conversor: R = Y + K0*V, G = Y + K1*U + K2*V,
//    B = Y + K3*U, A = Y, com K = 2*K + 1 em 9 bits com sinal.
//  - convert_one no segundo ciclo: a entrada do conversor e a saida do
//    primeiro ciclo; com filtro ela da os pesos (R e G) e a base (B).
//  - mid_texel: no centro exato entre os quatro texels, a media deles.
// Regras das capturas YUV do PeterLemon, com o comportamento do
// angrylion-rdp-plus como guia.
Rdp::Color Rdp::sample_conv(uint32_t tile, int32_t s105, int32_t t105, int cycle, const Color& prev) {
    const RdpTile& tl = s.tile[tile & 7];
    const uint64_t om = s.other_modes;
    const bool bilerp = (om >> (cycle ? 42 : 43)) & 1;
    const bool convert = cycle && ((om >> 41) & 1);
    const bool filt = ((om >> 45) & 1) || ((om >> 47) & 1);
    const bool yuv = tl.format == 1;
    const bool yuv16 = yuv && tl.size == 2 && !((om >> 47) & 1);  // com TLUT o texel vem da paleta (texel())
    auto kk = [&](int i) { return sext(s.k[i], 9) * 2 + 1; };
    auto conv = [&](const Color& base, const Color& uv) {
        return Color{(base.b + ((kk(0) * uv.g + 0x80) >> 8)) & 0x1FF, (base.b + ((kk(1) * uv.r + kk(2) * uv.g + 0x80) >> 8)) & 0x1FF,
                     (base.b + ((kk(3) * uv.r + 0x80) >> 8)) & 0x1FF, base.b & 0x1FF};
    };
    const Color pv{sext(uint32_t(prev.r), 9), sext(uint32_t(prev.g), 9), sext(uint32_t(prev.b), 9), sext(uint32_t(prev.a), 9)};
    int32_t fs, ft;
    const int32_t x = tex_coord(tl, s105, false, &fs);
    const int32_t y = tex_coord(tl, t105, true, &ft);
    const int32_t x0 = wrap(tl, x, false), x1 = wrap(tl, x + 1, false);
    const int32_t y0 = wrap(tl, y, true), y1 = wrap(tl, y + 1, true);
    // Texel na coordenada ja recortada; uvx escolhe o par UV no YUV 16.
    auto fetch = [&](int32_t wx, int32_t wy, int32_t uvx) -> Color {
        if (yuv16) {
            const uint32_t base = tl.tmem * 8 + uint32_t(wy) * tl.line * 8;
            const int32_t yv = s.tmem[(((base + uint32_t(wx)) ^ ((wy & 1) ? 4 : 0)) & 0x7FF) | 0x800];
            const uint32_t h = (((base + uint32_t(uvx)) >> 1) ^ ((wy & 1) ? 2 : 0)) & 0x3FF;
            return {int32_t(s.tmem[h * 2]) - 0x80, int32_t(s.tmem[h * 2 + 1]) - 0x80, yv, yv};
        }
        return texel(tile, wx, wy);  // as coordenadas ja recortadas nao mudam com o wrap
    };
    const int32_t sd = x1 - x0;
    if (filt) {
        const int32_t upper = (fs + ft) & 0x20;
        const int32_t fsrg = yuv ? ((fs >> 1) | ((x & 1) << 4)) : fs;
        const int32_t upperrg = yuv ? ((fsrg + ft) & 0x20) : upper;
        Color t0, t1, t2, t3;
        if (convert && !bilerp) {
            t0 = t3 = pv;
        } else {
            t0 = fetch(x0, y0, x0);
            t1 = fetch(x1, y0, x1 + sd);
            t2 = fetch(x0, y1, x0);
            t3 = fetch(x1, y1, x1 + sd);
        }
        Color c;
        if (bilerp) {
            const bool mid = (om >> 44) & 1;
            const bool center = mid && fs == 0x10 && ft == 0x10, centerrg = mid && fsrg == 0x10 && ft == 0x10;
            // Um canal pelo triangulo do filtro: pesos (wa, wb) sobre t3 ou t0,
            // ou a media dos quatro no centro; com convert os pesos vem do
            // primeiro ciclo (8 bits de fracao) e a base e o B dele.
            auto ch = [&](int32_t Color::*m, bool up, int32_t fr, bool ctr) -> int32_t {
                if (!convert) {
                    if (ctr) return t3.*m + ((((t1.*m + t2.*m) << 6) - (t3.*m << 7) + ((~(t3.*m) + t0.*m) << 6) + 0xC0) >> 8);
                    if (up) return t3.*m + (((0x20 - fr) * (t2.*m - t3.*m) + (0x20 - ft) * (t1.*m - t3.*m) + 0x10) >> 5);
                    return t0.*m + ((fr * (t1.*m - t0.*m) + ft * (t2.*m - t0.*m) + 0x10) >> 5);
                }
                if (ctr) return pv.b + ((pv.r * (t2.*m - t3.*m) + pv.g * (t1.*m - t3.*m) + ((~(t3.*m) + t0.*m) << 6) + 0xC0) >> 8);
                if (up) return pv.b + ((pv.r * (t2.*m - t3.*m) + pv.g * (t1.*m - t3.*m) + 0x80) >> 8);
                return pv.b + ((pv.r * (t1.*m - t0.*m) + pv.g * (t2.*m - t0.*m) + 0x80) >> 8);
            };
            c.r = ch(&Color::r, upperrg, fsrg, centerrg);
            c.g = ch(&Color::g, upperrg, fsrg, centerrg);
            c.b = ch(&Color::b, upper, fs, center);
            c.a = ch(&Color::a, upper, fs, center);
        } else {
            const Color& base = upper ? t3 : t0;
            c = conv(base, upperrg ? t3 : t0);
        }
        return {c.r & 0x1FF, c.g & 0x1FF, c.b & 0x1FF, c.a & 0x1FF};
    }
    // Amostra pontual.
    if (bilerp) {
        if (convert) return {pv.b & 0x1FF, pv.b & 0x1FF, pv.b & 0x1FF, pv.b & 0x1FF};
        const Color t0 = fetch(x0, y0, x0);
        return {t0.r & 0x1FF, t0.g & 0x1FF, t0.b & 0x1FF, t0.a & 0x1FF};
    }
    return conv(convert ? pv : fetch(x0, y0, x0), convert ? pv : fetch(x0, y0, x0));
}

// ---------------------------------------------------------------- pixels

void Rdp::fill_pixel(int x, int y) {
    const uint32_t a = s.ci_addr + uint32_t(y) * s.ci_width * (s.ci_size == 3 ? 4 : s.ci_size == 2 ? 2 : 1);
    switch (s.ci_size) {
    case 3: wr32(a + uint32_t(x) * 4, s.fill_color); break;
    case 2: {
        const uint16_t v = uint16_t((x & 1) ? s.fill_color : s.fill_color >> 16);
        wr16(a + uint32_t(x) * 2, v);
        hid_wr(a + uint32_t(x) * 2, (v & 1) ? 3 : 0);
        break;
    }
    default: wr8(a + uint32_t(x), uint8_t(s.fill_color >> (24 - 8 * (x & 3)))); break;
    }
}

void Rdp::copy_pixel(int x, int y, int32_t s105, int32_t t105, uint32_t tile, int texel) {
    const RdpTile& tl = s.tile[tile & 7];
    int32_t fs, ft;
    const int32_t tx = wrap(tl, tex_coord(tl, s105, false, &fs, true) + texel, false);
    const int32_t ty = wrap(tl, tex_coord(tl, t105, true, &ft, true), true);
    uint32_t v = raw_texel(tl, tx, ty);
    const bool tlut = (s.other_modes >> 47) & 1;
    if (tlut && tl.size <= 1) {
        const uint32_t idx = tl.size == 0 ? ((tl.palette << 4) | v) : v;
        const uint32_t a = 0x800 + idx * 8;
        v = (uint32_t(s.tmem[a & 0xFFF]) << 8) | s.tmem[(a + 1) & 0xFFF];
    } else if (tl.size == 0) {
        v = v * 0x11;
    }
    const bool alpha_cmp = s.other_modes & 1;
    if (s.ci_size == 2) {
        if (tl.size <= 1 && !tlut) v = (v << 8) | v;
        if (alpha_cmp && !(v & 1)) return;
        const uint32_t ca = s.ci_addr + (uint32_t(y) * s.ci_width + uint32_t(x)) * 2;
        wr16(ca, uint16_t(v));
        hid_wr(ca, (v & 1) ? 3 : 0);
    } else if (s.ci_size == 1) {
        // Em 8 bits a copia grava o byte alto do valor de 16 bits da TLUT.
        wr8(s.ci_addr + uint32_t(y) * s.ci_width + uint32_t(x), uint8_t(tlut && tl.size <= 1 ? v >> 8 : v));
    } else if (s.ci_size == 3) {
        wr32(s.ci_addr + (uint32_t(y) * s.ci_width + uint32_t(x)) * 4, v);
    }
}

void Rdp::prepare_plan() {
    const uint64_t om = s.other_modes;
    const bool two = ((om >> 52) & 3) == 1;
    const uint64_t cb = s.combine;
    int32_t* sl = plan_.slot;
    auto put = [&](int at, uint32_t v) {
        sl[at] = int32_t(v >> 24);
        sl[at + 1] = int32_t((v >> 16) & 0xFF);
        sl[at + 2] = int32_t((v >> 8) & 0xFF);
        sl[at + 3] = int32_t(v & 0xFF);
    };
    put(kPrim, s.prim_color);
    put(kEnv, s.env_color);
    for (int i = 0; i < 4; ++i) {
        sl[kOne + i] = 256;
        sl[kZero + i] = 0;
        sl[kK4 + i] = ext9a(s.k[4]);
        sl[kK5 + i] = sext(s.k[5], 9);
    }
    const uint32_t keys[3] = {s.key_r, s.key_g, s.key_b};
    for (int i = 0; i < 3; ++i) {
        sl[kKeyC + i] = int32_t((keys[i] >> 8) & 0xFF);
        sl[kKeyS + i] = int32_t(keys[i] & 0xFF);
    }
    sl[kKeyC + 3] = sl[kKeyS + 3] = 0;
    sl[kLod] = ((om >> 48) & 1) ? 0 : 255;  // sem LOD a fracao fica no maximo
    sl[kPrimLod] = int32_t(s.prim_lod_frac);
    for (int cyc = 0; cyc < 2; ++cyc) {
        const uint32_t sa = cyc ? bits(cb, 37, 4) : bits(cb, 52, 4);
        const uint32_t sb = cyc ? bits(cb, 24, 4) : bits(cb, 28, 4);
        const uint32_t mu = cyc ? bits(cb, 32, 5) : bits(cb, 47, 5);
        const uint32_t ad = cyc ? bits(cb, 6, 3) : bits(cb, 15, 3);
        const uint32_t saa = cyc ? bits(cb, 21, 3) : bits(cb, 44, 3);
        const uint32_t sba = cyc ? bits(cb, 3, 3) : bits(cb, 12, 3);
        const uint32_t mua = cyc ? bits(cb, 18, 3) : bits(cb, 41, 3);
        const uint32_t ada = cyc ? bits(cb, 0, 3) : bits(cb, 9, 3);
        // No segundo ciclo do modo 2 ciclos as entradas de textura chegam trocadas.
        const bool swap = two && cyc;
        const uint8_t src[6] = {kComb, uint8_t(swap ? kTex1 : kTex0), uint8_t(swap ? kTex0 : kTex1), kPrim, kShade, kEnv};
        for (int ch = 0; ch < 3; ++ch) {
            plan_.a[cyc][ch] = uint8_t(sa < 6 ? src[sa] + ch : sa == 6 ? kOne : sa == 7 ? kNoise + ch : kZero);
            plan_.b[cyc][ch] = uint8_t(sb < 6 ? src[sb] + ch : sb == 6 ? kKeyC + ch : sb == 7 ? kK4 : kZero);
            uint8_t c;
            if (mu < 6) c = uint8_t(src[mu] + ch);
            else switch (mu) {
                case 6: c = uint8_t(kKeyS + ch); break;
                case 7: c = kComb + 3; break;
                case 8: c = uint8_t(src[1] + 3); break;
                case 9: c = uint8_t(src[2] + 3); break;
                case 10: c = kPrim + 3; break;
                case 11: c = kShade + 3; break;
                case 12: c = kEnv + 3; break;
                case 13: c = kLod; break;
                case 14: c = kPrimLod; break;
                case 15: c = kK5; break;
                default: c = kZero; break;
            }
            plan_.c[cyc][ch] = c;
            plan_.d[cyc][ch] = uint8_t(ad < 6 ? src[ad] + ch : ad == 6 ? kOne : kZero);
        }
        auto pick_a = [&](uint32_t i) -> uint8_t { return uint8_t(i < 6 ? src[i] + 3 : i == 6 ? kOne : kZero); };
        plan_.a[cyc][3] = pick_a(saa);
        plan_.b[cyc][3] = pick_a(sba);
        plan_.d[cyc][3] = pick_a(ada);
        plan_.c[cyc][3] = mua == 0 ? kLod : mua == 6 ? kPrimLod : mua == 7 ? kZero : pick_a(mua);
    }
    PixMode& m = mode_;
    std::memcpy(m.ia, plan_.a, sizeof m.ia);
    std::memcpy(m.ib, plan_.b, sizeof m.ib);
    std::memcpy(m.ic, plan_.c, sizeof m.ic);
    std::memcpy(m.id, plan_.d, sizeof m.id);
    auto unpack = [](uint32_t v) { return Color{int32_t(v >> 24), int32_t((v >> 16) & 0xFF), int32_t((v >> 8) & 0xFF), int32_t(v & 0xFF)}; };
    m.blend = unpack(s.blend_color);
    m.fog = unpack(s.fog_color);
    m.ci_addr = s.ci_addr;
    m.ci_width = s.ci_width;
    m.ci_size = uint8_t(s.ci_size);
    m.zi_addr = s.zi_addr;
    m.prim_z = (s.prim_z & 0x7FFF) << 3;
    m.prim_dz = s.prim_dz & 0xFFFF;
    for (int cyc = 0; cyc < 2; ++cyc) {
        m.m1a[cyc] = uint8_t(cyc ? bits(om, 28, 2) : bits(om, 30, 2));
        m.m1b[cyc] = uint8_t(cyc ? bits(om, 24, 2) : bits(om, 26, 2));
        m.m2a[cyc] = uint8_t(cyc ? bits(om, 20, 2) : bits(om, 22, 2));
        m.m2b[cyc] = uint8_t(cyc ? bits(om, 16, 2) : bits(om, 18, 2));
    }
    m.tex_conv = ((om >> 41) & 7) != 6;  // bi_lerp0, bi_lerp1 ligados e convert_one desligado: filtro comum
    m.aa = (om >> 3) & 1;
    m.cvg_x_alpha = (om >> 12) & 1;
    m.alpha_cvg_sel = (om >> 13) & 1;
    m.alpha_cmp = om & 1;
    m.alpha_rand = (om >> 1) & 1;
    m.z_prim = (om >> 2) & 1;
    m.zcmp = (om >> 4) & 1;
    m.zupd = (om >> 5) & 1;
    m.image_read = (om >> 6) & 1;
    m.color_on_cvg = (om >> 7) & 1;
    m.force = (om >> 14) & 1;
    m.zmode = uint8_t((om >> 10) & 3);
    m.cvg_dest = uint8_t((om >> 8) & 3);
    m.dither = uint8_t((om >> 38) & 3);
    m.alpha_dither = uint8_t((om >> 36) & 3);
}

// Teste de Z de um pixel (o pixel e o modo de mode_): passa ou nao, a
// cobertura depois da interpenetracao, o estouro da cobertura, se esta mais
// longe que o z guardado e os deslocamentos do alfa da memoria no blender.
// Le so o Z e a cobertura do proprio pixel.
inline Rdp::ZTest Rdp::z_test(uint32_t za, uint32_t z, int32_t dz, uint32_t dzc, uint32_t pcvg, uint32_t mem_cvg) const {
    const PixMode& md = mode_;
    // Superficie vizinha (dentro de dz) com cobertura que ainda cabe: o
    // pixel soma cobertura e mistura em vez de substituir.
    ZTest r{true, pcvg, pcvg + mem_cvg >= 8, true, 0, std::min<uint32_t>(15 - dzc, 4)};
    if (md.zcmp) {
        const uint32_t zw = rd16(za);
        const uint32_t zc = zw >> 2;
        const uint32_t mdzc = ((zw & 3) << 2) | hid_rd(za);
        const int32_t oz = int32_t(z_decompress(zc));
        int32_t mdz = 1 << mdzc;
        r.shift_a = uint32_t(std::clamp<int32_t>(int32_t(dzc) - int32_t(mdzc), 0, 4));
        r.shift_b = uint32_t(std::clamp<int32_t>(int32_t(mdzc) - int32_t(dzc), 0, 4));
        // Pouca precisao no z guardado: dz da memoria cresce.
        const uint32_t prec = (zc >> 11) & 0xF;
        bool coplanar = false;
        if (prec < 3) {
            if (mdz != 0x8000) mdz = std::max(mdz << 1, 16 >> prec);
            else { coplanar = true; mdz = 0xFFFF; }
        }
        const uint32_t both = uint32_t(dz | mdz);
        const int32_t cdz16 = both ? int32_t(1u << (31 - std::countl_zero(both))) : 0;
        const int32_t cdz = cdz16 << 3;
        const int32_t zi = int32_t(z);
        r.farther = coplanar || zi + cdz >= oz;
        const bool max_z = oz == 0x3FFFF;
        const bool front = zi < oz;
        const bool nearer = coplanar || zi - cdz <= oz;
        bool pass;
        switch (md.zmode) {
        case 0: pass = max_z || (r.overflow ? front : nearer); break;
        case 1:
            if (!front || !r.farther || !r.overflow) {
                pass = max_z || (r.overflow ? front : nearer);
            } else {
                // Interpenetracao: a cobertura cai com a distancia ate o z
                // guardado. O estouro (e com ele a mistura) ja foi decidido com
                // a cobertura original e nao muda aqui.
                const uint32_t sh = dz_encode(uint32_t(cdz16) & 0xFFFF);
                const uint32_t k = uint32_t((oz >> sh) - (zi >> sh)) & 0xF;
                r.pcvg = ((k * r.pcvg) >> 3) & 0xF;
                pass = true;
            }
            break;
        case 2: pass = front || max_z; break;
        default: pass = r.farther && nearer && !max_z; break;
        }
        r.pass = pass;
    }
    return r;
}

template <bool Two, bool Bpp32, bool Tex>
void Rdp::span_pixel_t(PixCtx& cx, int x, int y, const Pixel& p, uint32_t cvg, uint32_t tile) {
    const PixMode& md = mode_;
    constexpr bool two = Two;
    const bool aa = md.aa;
    const Color& blend = md.blend;
    const Color& fog = md.fog;
    auto unpack = [](uint32_t v) { return Color{int32_t(v >> 24), int32_t((v >> 16) & 0xFF), int32_t((v >> 8) & 0xFF), int32_t(v & 0xFF)}; };
    int32_t* sl = cx.sl;
    auto rand9 = [&cx] {
        *cx.noise = *cx.noise * 1103515245u + 12345u;
        return (*cx.noise >> 16) & 0x1FF;
    };

    // Indices do combiner em copia local: sendo uint8_t, os do membro teriam
    // de ser relidos depois de cada escrita em sl (aliasing de char).
    uint8_t ia[2][4], ib[2][4], ic[2][4], id[2][4];
    std::memcpy(ia, md.ia, sizeof ia);
    std::memcpy(ib, md.ib, sizeof ib);
    std::memcpy(ic, md.ic, sizeof ic);
    std::memcpy(id, md.id, sizeof id);
    if constexpr (Tex) {
        Color t0, t1;
        if (md.tex_conv || s.tile[tile & 7].format == 1 || (two && s.tile[p.tile1 & 7].format == 1)) {
            const Color r0 = sample_conv(tile, p.s, p.t, 0, Color{});
            const Color r1 = two ? sample_conv(p.tile1, p.s, p.t, 1, r0) : r0;
            t0 = {ext9a(uint32_t(r0.r)), ext9a(uint32_t(r0.g)), ext9a(uint32_t(r0.b)), ext9a(uint32_t(r0.a))};
            t1 = {ext9a(uint32_t(r1.r)), ext9a(uint32_t(r1.g)), ext9a(uint32_t(r1.b)), ext9a(uint32_t(r1.a))};
        } else {
            t0 = sample(tile, p.s, p.t);
            t1 = two ? sample(p.tile1, p.s, p.t) : t0;
        }
        if (p.lod_frac >= 0) sl[kLod] = p.lod_frac;
        sl[kTex0] = t0.r; sl[kTex0 + 1] = t0.g; sl[kTex0 + 2] = t0.b; sl[kTex0 + 3] = t0.a;
        sl[kTex1] = t1.r; sl[kTex1 + 1] = t1.g; sl[kTex1 + 2] = t1.b; sl[kTex1 + 3] = t1.a;
    } else {
        for (int i = 0; i < 8; ++i) sl[kTex0 + i] = 0;
    }
    const Color shade = p.shade;
    sl[kShade] = shade.r; sl[kShade + 1] = shade.g; sl[kShade + 2] = shade.b; sl[kShade + 3] = shade.a;
    // Um sorteio por pixel: o ruido do combiner tem so 8 valores, 0x20 a 0x1E0
    // de 0x40 em 0x40, e os acima de 0x17F contam como negativos (9 bits). Os
    // mesmos 3 bits servem de ruido para o dither do alpha.
    const uint32_t nz = rand9() & 7;
    const int32_t noise = int32_t((nz << 6) | 0x20);
    sl[kNoise] = sl[kNoise + 1] = sl[kNoise + 2] = sl[kNoise + 3] = ext9a(uint32_t(noise));
    // Dither: o padrao da cor (0 quadrado magico, 1 Bayer, 2 ruido, 3 nenhum)
    // e o do alpha (0 o mesmo padrao, 1 o padrao invertido, 2 ruido, 3 nenhum);
    // com a cor em ruido ou nenhum, o padrao do alpha e o quadrado magico ou
    // Bayer. Com os dois no quadrado magico o alpha tambem recebe o padrao
    // (capturas AlphaCoverage e AlphaCompare do PeterLemon).
    const uint32_t didx = (uint32_t(y) & 3) * 4 + (uint32_t(x) & 3);
    const bool pat_magic = (md.dither & 1) == 0;
    const uint32_t pat = pat_magic ? kMagic[didx] : kBayer[didx];
    int32_t adith;
    switch (md.alpha_dither) {
    case 0: adith = int32_t(pat); break;
    case 1: adith = int32_t(~pat & 7); break;
    case 2: adith = int32_t(nz); break;
    default: adith = 0; break;
    }
    // COMBINED do pixel anterior (1 ciclo): o valor de 9 bits sem saturar.
    for (int i = 0; i < 4; ++i) sl[kComb + i] = sext(uint32_t(cx.comb[i]), 9);

    // Combiner: (A - B) * C + D em cada canal, resultado com 9 bits de sinal
    // sem saturar entre os ciclos.
    int32_t raw[4] = {};
    auto run_cycle = [&](int cyc) {
        int32_t r[4];
        for (int ch = 0; ch < 4; ++ch) {
            const int32_t v = ((sl[ia[cyc][ch]] - sl[ib[cyc][ch]]) * sl[ic[cyc][ch]] + (sl[id[cyc][ch]] << 8) + 0x80) >> 8;
            r[ch] = v & 0x1FF;
        }
        // O COMBINED entra no ciclo seguinte com a extensao de sinal comum de
        // 9 bits em todas as entradas: o angrylion trata 0x100-0x17F como
        // positivo em A, B e D, mas a captura de console do CombinerOverflow
        // (PeterLemon) mostra o contrario.
        for (int ch = 0; ch < 4; ++ch) sl[kComb + ch] = sext(uint32_t(r[ch]), 9);
        for (int ch = 0; ch < 4; ++ch) raw[ch] = r[ch];
    };
    if constexpr (two) run_cycle(0);
    run_cycle(1);
    // So a saida final satura.
    const Color combined{clamp9(raw[0]), clamp9(raw[1]), clamp9(raw[2]), clamp9(raw[3])};
    for (int ch = 0; ch < 4; ++ch) cx.comb[ch] = raw[ch];

    // Alpha usado no blender e no teste de alpha.
    // cvg_times_alpha multiplica a cobertura pelo alpha; alpha_cvg_select troca o alpha pela cobertura.
    // O alpha 255 vale 256 nessas contas.
    int32_t alpha = combined.a == 255 ? 256 : combined.a;
    const bool cvg_x_alpha = md.cvg_x_alpha;
    uint32_t pcvg = cvg;  // 0..8
    const int32_t ta = (alpha * int32_t(cvg) + 4) >> 3;
    if (cvg_x_alpha) pcvg = uint32_t(ta >> 5) & 0xF;
    if (!md.alpha_cvg_sel) {
        alpha += adith;
        if (alpha & 0x100) alpha = 255;
    } else {
        alpha = std::min<int32_t>(cvg_x_alpha ? ta : int32_t(cvg) << 5, 255);
    }
    int32_t shade_a = shade.a + adith;  // shade alpha do blender tambem recebe o dither
    if (shade_a & 0x100) shade_a = 255;
    if (md.alpha_cmp) {
        const int32_t thr = md.alpha_rand ? int32_t(rand9() & 0xFF) : blend.a;
        if (alpha < thr) return;
    }

    // Leitura do framebuffer. Imagens de 4 e 8 bits tem 1 byte por pixel:
    // em 8 bits o byte e o cinza da cor da memoria, em 4 bits a cor e zero;
    // as duas sem cobertura guardada (7) e com alfa 0xE0.
    constexpr uint32_t bpp = Bpp32 ? 4 : 2;
    const bool small = !Bpp32 && md.ci_size <= 1;
    const uint32_t ca = md.ci_addr + (uint32_t(y) * md.ci_width + uint32_t(x)) * (small ? 1 : bpp);
    Color mem{0, 0, 0, 0};
    uint32_t mem_cvg = 7;
    if constexpr (bpp == 4) {
        const uint32_t v = rd32(ca);
        mem = unpack(v);
        mem_cvg = (v >> 5) & 7;
    } else if (small) {
        const int32_t v = md.ci_size == 1 ? int32_t(rd8(ca)) : 0;
        mem = {v, v, v, 0xE0};
    } else {
        const uint32_t v = rd16(ca);
        const uint32_t r = (v >> 11) & 31, g = (v >> 6) & 31, b = (v >> 1) & 31;
        mem = {int32_t(r << 3), int32_t(g << 3), int32_t(b << 3), (v & 1) ? 0xE0 : 0};  // leitura sem replicar os bits baixos
        mem_cvg = ((v & 1) << 2) | hid_rd(ca);
    }
    if (!md.image_read) mem_cvg = 7;

    // Z-buffer. Cada pixel guarda z comprimido (14 bits) e dz em 4 bits:
    // os 2 altos nos bits baixos da palavra, os 2 baixos nos bits ocultos.
    const bool zupd = md.zupd;
    const uint32_t z = md.z_prim ? md.prim_z : p.z;
    const uint32_t za = md.zi_addr + (uint32_t(y) * md.ci_width + uint32_t(x)) * 2;
    const int32_t dz = md.z_prim ? int32_t(md.prim_dz) : std::max<int32_t>(p.dzpix, 1);
    const uint32_t dzc = dz_encode(uint32_t(dz));
    const ZTest zt = z_test(za, z, dz, dzc, pcvg, mem_cvg);
    if (!zt.pass) return;
    pcvg = zt.pcvg;
    const bool overflow = zt.overflow, farther = zt.farther;
    const uint32_t shift_a = zt.shift_a, shift_b = zt.shift_b;
    if (aa && pcvg == 0) return;

    // Blender: (P * A + M * B) / (A + B), fatores de 5 bits.
    // Sem force o hardware divide pela soma dos fatores (kBlendDiv); com force
    // so desloca 5 bits, com wrap em 8 bits. O 1o ciclo do modo 2 ciclos nunca
    // divide. Partial reject: com A = alpha do pixel e B = 1 - A, alpha >= 255
    // devolve P sem misturar.
    auto blend_cycle = [&](int cyc, const Color& pix, int32_t pa, bool apply, bool divide) -> Color {
        const uint32_t m1a = md.m1a[cyc], m1b = md.m1b[cyc], m2a = md.m2a[cyc], m2b = md.m2b[cyc];
        const Color* sel[4] = {&pix, &mem, &blend, &fog};
        const Color& P = *sel[m1a];
        const Color& M = *sel[m2a];
        if (!apply) return P;
        if (divide && m1b == 0 && m2b == 0 && pa >= 255) return P;
        int32_t A = m1b == 0 ? pa : m1b == 1 ? fog.a : m1b == 2 ? shade_a : 0;
        int32_t B = m2b == 0 ? (255 - A) : m2b == 1 ? int32_t(mem_cvg << 5) : m2b == 2 ? 255 : 0;
        int32_t a5 = A >> 3, b5 = B >> 3;
        if (m2b == 1) {  // alfa da memoria: os fatores andam pela diferenca de dz
            a5 = (a5 >> shift_a) & 0x3C;
            b5 = (b5 >> shift_b) | 3;
        }
        const uint32_t dsel = uint32_t((((a5 & ~3) + (b5 & ~3) + 4) >> 2) & 15) << 11;
        const bool div = divide && !md.force;
        auto mix = [&](int32_t pc, int32_t mc) {
            const int32_t sum = pc * a5 + mc * (b5 + 1);
            return div ? int32_t(kBlendDiv[dsel | (uint32_t(sum >> 2) & 0x7FF)]) : (sum >> 5) & 0xFF;
        };
        return Color{mix(P.r, M.r), mix(P.g, M.g), mix(P.b, M.b), pix.a};
    };
    const bool force = md.force;
    const bool blend_on = force || (!overflow && aa && farther);
    Color out;
    if constexpr (two) {
        const Color first = blend_cycle(0, combined, alpha, true, false);
        out = blend_cycle(1, first, alpha, blend_on, true);
    } else {
        out = blend_cycle(0, combined, alpha, blend_on, true);
    }
    // color_on_cvg: sem estouro da cobertura so a cobertura muda; a cor sai da entrada M do blender.
    if (md.color_on_cvg && !overflow) {
        const uint32_t m2a = md.m2a[two ? 1 : 0];
        const Color* sel[4] = {&combined, &mem, &blend, &fog};
        out = *sel[m2a];
    }

    // Cobertura gravada.
    uint32_t new_cvg;
    switch (md.cvg_dest) {
    case 0: new_cvg = blend_on ? std::min<uint32_t>(pcvg + mem_cvg, 7) : (pcvg - 1) & 7; break;
    case 1: new_cvg = (pcvg + mem_cvg) & 7; break;
    case 2: new_cvg = 7; break;
    default: new_cvg = mem_cvg; break;
    }

    // Dither da cor antes de gravar, nos dois tamanhos: o canal sobe para o
    // proximo multiplo de 8 (ou 255) quando o limiar e menor que os 3 bits
    // baixos. Com ruido cada canal usa 3 bits proprios do sorteio.
    int32_t r = out.r, g = out.g, b = out.b;
    if (md.dither != 3) {
        uint32_t dr, dg, db;
        if (md.dither == 2) {
            const uint32_t n9 = rand9();
            dr = n9 & 7; dg = (n9 >> 3) & 7; db = (n9 >> 6) & 7;
        } else {
            dr = dg = db = pat;
        }
        auto dith = [](int32_t c, uint32_t d) { return d < uint32_t(c & 7) ? (c > 247 ? 255 : (c & 0xF8) + 8) : c; };
        r = dith(r, dr); g = dith(g, dg); b = dith(b, db);
    }
    if constexpr (bpp == 4) {
        wr32(ca, (uint32_t(r) << 24) | (uint32_t(g) << 16) | (uint32_t(b) << 8) | (new_cvg << 5));
    } else {
        if (!small) {
            wr16(ca, uint16_t(((r >> 3) << 11) | ((g >> 3) << 6) | ((b >> 3) << 1) | (new_cvg >> 2)));
            hid_wr(ca, new_cvg);
        } else {
            // 8 bits: o byte par recebe o vermelho e o impar o verde; 4 bits
            // grava zero. Os bits ocultos ficam como no preenchimento e na copia.
            wr8(ca, md.ci_size == 1 ? uint8_t((ca & 1) ? g : r) : 0);
        }
    }
    if (zupd) {
        wr16(za, uint16_t((z_compress(z) << 2) | (dzc >> 2)));
        hid_wr(za, dzc);
    }
}

// O pixel chega a gravar (e a sortear o ruido do dither)? As contas de
// span_pixel_t ate a gravacao, para os modos de z_draws_only: sem teste de
// alpha e sem a cobertura vezes alpha, so o teste de Z e a cobertura zerada
// com antialias podem parar o pixel, e eles nao dependem do combiner.
bool Rdp::pixel_survives(int x, int y, uint32_t pz, int32_t dzpix, uint32_t cvg) const {
    const PixMode& md = mode_;
    const bool b32 = s.ci_size == 3;
    const uint32_t ca = md.ci_addr + (uint32_t(y) * md.ci_width + uint32_t(x)) * (b32 ? 4 : 2);
    uint32_t mem_cvg = 7;
    if (md.image_read && s.ci_size >= 2) mem_cvg = b32 ? (rd32(ca) >> 5) & 7 : ((rd16(ca) & 1) << 2) | hid_rd(ca);
    const uint32_t z = md.z_prim ? md.prim_z : pz;
    const uint32_t za = md.zi_addr + (uint32_t(y) * md.ci_width + uint32_t(x)) * 2;
    const int32_t dz = md.z_prim ? int32_t(md.prim_dz) : std::max<int32_t>(dzpix, 1);
    const ZTest zt = z_test(za, z, dz, dz_encode(uint32_t(dz)), cvg, mem_cvg);
    return zt.pass && !(md.aa && zt.pcvg == 0);
}

// Modos em que so o dither da cor torna variavel o numero de sorteios por
// pixel: dither da cor em ruido, sem teste de alpha e sem a cobertura vezes
// alpha. Cada pixel com cobertura sorteia uma vez no combiner e outra se
// chegar a gravar (pixel_survives).
bool Rdp::z_draws_only() const {
    const PixMode& md = mode_;
    return md.dither == 2 && !md.alpha_cmp && !md.cvg_x_alpha;
}

void Rdp::span_pixel(int x, int y, const Pixel& p, uint32_t cvg, uint32_t tile) {
    PixCtx cx{plan_.slot, &s.noise, s.comb};
    span_pixel(cx, x, y, p, cvg, tile);
}

void Rdp::span_pixel(PixCtx& cx, int x, int y, const Pixel& p, uint32_t cvg, uint32_t tile) {
    const bool two = ((s.other_modes >> 52) & 3) == 1;
    const bool b32 = s.ci_size == 3;
    const bool tex = tile != ~0u;
    switch ((two ? 4 : 0) | (b32 ? 2 : 0) | (tex ? 1 : 0)) {
    case 0: span_pixel_t<false, false, false>(cx, x, y, p, cvg, tile); break;
    case 1: span_pixel_t<false, false, true>(cx, x, y, p, cvg, tile); break;
    case 2: span_pixel_t<false, true, false>(cx, x, y, p, cvg, tile); break;
    case 3: span_pixel_t<false, true, true>(cx, x, y, p, cvg, tile); break;
    case 4: span_pixel_t<true, false, false>(cx, x, y, p, cvg, tile); break;
    case 5: span_pixel_t<true, false, true>(cx, x, y, p, cvg, tile); break;
    case 6: span_pixel_t<true, true, false>(cx, x, y, p, cvg, tile); break;
    default: span_pixel_t<true, true, true>(cx, x, y, p, cvg, tile); break;
    }
}

// ---------------------------------------------------------------- primitivas

void Rdp::rectangle(int xh, int yh, int xl, int yl, bool textured, const uint64_t* w, bool flip) {
    const uint32_t cycle = (s.other_modes >> 52) & 3;
    const bool fillcopy = cycle >= 2;
    int x0 = xh >> 2, y0 = yh >> 2, x1, y1;
    if (fillcopy) {
        x1 = xl >> 2;
        y1 = yl >> 2;
    } else {
        x1 = ((xl + 3) >> 2) - 1;
        y1 = ((yl + 3) >> 2) - 1;
    }
    const int sx0 = int(s.sc_xh >> 2), sy0 = int(s.sc_yh >> 2);
    const int sx1 = int((s.sc_xl + 3) >> 2) - 1, sy1 = int((s.sc_yl + 3) >> 2) - 1;
    const int cx0 = std::max(x0, sx0), cy0 = std::max(y0, sy0);
    const int cx1 = std::min({x1, sx1, int(s.ci_width) - 1}), cy1 = std::min(y1, sy1);
    const uint32_t tile = textured ? bits(w[0], 24, 3) : ~0u;
    if (use_gpu() && fillcopy) {
        // Preenchimento e copia: todos os pixels do retangulo cortado (a
        // copia sem textura nao desenha nada).
        if (cx0 > cx1 || (cycle == 2 && !textured)) return;
        const uint32_t st = gpu_->state(gpu_state(cycle, textured ? tile : 0));
        GpuItem it{};
        it.kind = GpuItem::kRect;
        it.x0 = cx0;
        it.x1 = cx1;
        it.state = st;
        it.p[0] = x0;
        it.p[1] = y0;
        if (textured) {
            it.p[2] = int16_t(w[1] >> 48);
            it.p[3] = int16_t(w[1] >> 32);
            it.p[4] = int16_t(w[1] >> 16);
            it.p[5] = int16_t(w[1]);
            it.p[6] = flip;
        }
        for (int y = cy0; y <= cy1; ++y) {
            it.y = y;
            gpu_->item(it);
        }
        return;
    }
    if (!fillcopy) prepare_plan();
    if (use_gpu() && !fillcopy) {
        if (gpu_pixel_ok()) {
            if (cx0 > cx1 || cy0 > cy1) return;
            GpuState gs = gpu_state(cycle, textured ? tile : 0);
            gpu_pixel_state(gs);
            if (textured) gs.flags |= GpuState::kTex;
            const uint32_t st = gpu_->state(gs);
            const uint32_t width = uint32_t(cx1 - cx0 + 1), steps = noise_steps();
            const uint32_t noise0 = s.noise;
            GpuItem it{};
            it.kind = GpuItem::kRect;
            it.x0 = cx0;
            it.x1 = cx1;
            it.state = st;
            it.p[0] = x0;
            it.p[1] = y0;
            if (textured) {
                it.p[2] = int16_t(w[1] >> 48);
                it.p[3] = int16_t(w[1] >> 32);
                it.p[4] = int16_t(w[1] >> 16);
                it.p[5] = int16_t(w[1]);
                it.p[6] = flip;
            }
            for (int y = cy0; y <= cy1; ++y) {
                it.y = y;
                it.p[GpuItem::kNoiseAt] = int32_t(lcg_jump(noise0, uint32_t(y - cy0) * width * steps));
                gpu_->item(it);
            }
            s.noise = lcg_jump(noise0, uint32_t(cy1 - cy0 + 1) * width * steps);
            return;
        }
        gpu_wait();
    }
    int32_t S = 0, T = 0, dsdx = 0, dtdy = 0;
    if (textured) {
        S = int16_t(w[1] >> 48);
        T = int16_t(w[1] >> 32);
        dsdx = int16_t(w[1] >> 16);
        dtdy = int16_t(w[1]);
    }
    // Preenchimento e copia nao guardam estado entre pixels: linhas grandes
    // vao para as threads sempre que a imagem de cor nao da a volta nos 24 bits.
    if (pool_ && fillcopy && (cycle == 3 || textured) && cx0 <= cx1 && cy1 - cy0 + 1 >= 4) {
        const uint64_t bpp = s.ci_size == 3 ? 4 : s.ci_size == 2 ? 2 : 1;
        const uint64_t area = uint64_t(cx1 - cx0 + 1) * uint64_t(cy1 - cy0 + 1);
        const bool fits = uint64_t(s.ci_addr & 0xFFFFFF) + uint64_t(cy1 + 1) * s.ci_width * bpp <= 0x1000000;
        if (fits && area >= (cycle == 3 ? 4096u : 1024u)) {
            std::atomic<int> next{cy0};
            pool_->run([&](unsigned) {
                for (int y; (y = next.fetch_add(1, std::memory_order_relaxed)) <= cy1;) {
                    for (int x = cx0; x <= cx1; ++x) {
                        if (cycle == 3) {
                            fill_pixel(x, y);
                            continue;
                        }
                        const int dx = x - x0, dy = y - y0;
                        int32_t sc, tc;
                        if (flip) {
                            sc = S + ((dsdx * dy) >> 5);
                            tc = T + ((dtdy * dx) >> 7);
                        } else {
                            sc = S + ((dsdx * dx) >> 7);
                            tc = T + ((dtdy * dy) >> 5);
                        }
                        copy_pixel(x, y, sc, tc, tile);
                    }
                }
            });
            return;
        }
    }
    // Retangulo em 1 ou 2 ciclos: um span_pixel por pixel, entao as linhas
    // podem ir para as threads nas mesmas condicoes dos triangulos.
    const uint32_t steps = cycle < 2 ? noise_steps() : 0;
    const bool zdraws = cycle < 2 && steps == 0 && z_draws_only();
    if (pool_ && cycle < 2 && cx0 <= cx1 && cy1 - cy0 + 1 >= 4 &&
        uint64_t(cx1 - cx0 + 1) * uint64_t(cy1 - cy0 + 1) >= 256 && (steps || zdraws) && parallel_rows_ok(cy0, cy1)) {
        const uint32_t width = uint32_t(cx1 - cx0 + 1) * steps, rows = uint32_t(cy1 - cy0 + 1);
        const uint32_t noise0 = s.noise;
        int32_t last_comb[4] = {};
        // Passos do gerador antes de cada linha. Com o dither da cor em ruido e
        // teste de Z (z_draws_only) cada pixel sorteia uma vez no combiner e
        // outra se chegar a gravar; o teste so le o Z e a cobertura do proprio
        // pixel, entao as threads contam antes os sorteios de cada linha.
        rect_at_.resize(rows + 1);
        rect_at_[0] = 0;
        if (zdraws) {
            const uint32_t pz = (s.prim_z & 0x7FFF) << 3, px_n = uint32_t(cx1 - cx0 + 1);
            std::atomic<uint32_t> next_c{0};
            pool_->run([&](unsigned) {
                for (uint32_t i; (i = next_c.fetch_add(1, std::memory_order_relaxed)) < rows;) {
                    const int y = cy0 + int(i);
                    uint32_t n = px_n;
                    for (int x = cx0; x <= cx1; ++x) n += pixel_survives(x, y, pz, 0, 8);
                    rect_at_[i + 1] = n;
                }
            });
            for (uint32_t i = 0; i < rows; ++i) rect_at_[i + 1] += rect_at_[i];
        } else {
            for (uint32_t i = 0; i < rows; ++i) rect_at_[i + 1] = (i + 1) * width;
        }
        std::atomic<uint32_t> next{0};
        pool_->run([&](unsigned) {
            int32_t sl[kSlots];
            std::copy(std::begin(plan_.slot), std::end(plan_.slot), sl);
            uint32_t noise = 0;
            int32_t comb[4] = {s.comb[0], s.comb[1], s.comb[2], s.comb[3]};
            PixCtx cx{sl, &noise, comb};
            // Linhas distribuidas sob demanda: cada uma nao depende da ordem.
            for (uint32_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < rows;) {
                const int y = cy0 + int(i);
                noise = lcg_jump(noise0, rect_at_[i]);
                for (int x = cx0; x <= cx1; ++x) {
                    int32_t sc = 0, tc = 0;
                    if (textured) {
                        const int dx = x - x0, dy = y - y0;
                        if (flip) {
                            sc = S + ((dsdx * dy) >> 5);
                            tc = T + ((dtdy * dx) >> 5);
                        } else {
                            sc = S + ((dsdx * dx) >> 5);
                            tc = T + ((dtdy * dy) >> 5);
                        }
                    }
                    Pixel p{};
                    p.s = sc;
                    p.t = tc;
                    p.tile0 = tile;
                    p.tile1 = (tile + 1) & 7;
                    p.lod_frac = -1;
                    p.z = (s.prim_z & 0x7FFF) << 3;
                    span_pixel(cx, x, y, p, 8, tile);
                }
                if (i == rows - 1) std::copy(comb, comb + 4, last_comb);
            }
        });
        s.noise = lcg_jump(noise0, rect_at_[rows]);
        std::copy(last_comb, last_comb + 4, s.comb);
        return;
    }
    for (int y = cy0; y <= cy1; ++y) {
        for (int x = cx0; x <= cx1; ++x) {
            if (cycle == 3) { fill_pixel(x, y); continue; }
            int32_t sc = 0, tc = 0;
            if (textured) {
                const int dx = x - x0, dy = y - y0;
                const int shx = cycle == 2 ? 7 : 5;
                if (flip) {
                    sc = S + ((dsdx * dy) >> 5);
                    tc = T + ((dtdy * dx) >> shx);
                } else {
                    sc = S + ((dsdx * dx) >> shx);
                    tc = T + ((dtdy * dy) >> 5);
                }
            }
            if (cycle == 2) {
                if (textured) copy_pixel(x, y, sc, tc, tile);
                continue;
            }
            Pixel p{};
            p.s = sc;
            p.t = tc;
            p.tile0 = tile;
            p.tile1 = (tile + 1) & 7;
            p.lod_frac = -1;
            p.z = (s.prim_z & 0x7FFF) << 3;
            span_pixel(x, y, p, 8, tile);
        }
    }
}

void Rdp::triangle(const uint64_t* w, bool shade, bool tex, bool zbuf) {
    const uint64_t w0 = w[0];
    const bool lft = (w0 >> 55) & 1;
    const uint32_t tile = bits(w0, 48, 3);
    const int32_t yl = sext(bits(w0, 32, 14), 14), ym = sext(bits(w0, 16, 14), 14), yh = sext(bits(w0, 0, 14), 14);
    const int32_t xl = int32_t(w[1] >> 32), dxl = int32_t(w[1]);
    const int32_t xh = int32_t(w[2] >> 32), dxh = int32_t(w[2]);
    const int32_t xm = int32_t(w[3] >> 32), dxm = int32_t(w[3]);

    // Atributos: R, G, B, A, S, T, W, Z (s15.16).
    int32_t base[8] = {}, ddx[8] = {}, dde[8] = {}, ddy[8] = {};
    const uint64_t* p = w + 4;
    auto join = [](uint64_t hi, uint64_t lo, int f) {
        return int32_t((uint32_t(hi >> (48 - 16 * f)) << 16) | (uint32_t(lo >> (48 - 16 * f)) & 0xFFFF));
    };
    if (shade) {
        for (int i = 0; i < 4; ++i) {
            base[i] = join(p[0], p[2], i);
            ddx[i] = join(p[1], p[3], i);
            dde[i] = join(p[4], p[6], i);
            ddy[i] = join(p[5], p[7], i);
        }
        p += 8;
    }
    if (tex) {
        for (int i = 0; i < 3; ++i) {
            base[4 + i] = join(p[0], p[2], i);
            ddx[4 + i] = join(p[1], p[3], i);
            dde[4 + i] = join(p[4], p[6], i);
            ddy[4 + i] = join(p[5], p[7], i);
        }
        p += 8;
    }
    if (zbuf) {
        base[7] = int32_t(p[0] >> 32);
        ddx[7] = int32_t(p[0]);
        dde[7] = int32_t(p[1] >> 32);
    }
    const int32_t dzdy = zbuf ? int32_t(p[1]) : 0;
    ddy[7] = dzdy;
    // dz do pixel em unidades de z de 16 bits: |dzdx| + |dzdy| (negativos em
    // complemento de um), arredondado para a potencia de 2 acima.
    const int32_t dzx = ddx[7] >> 16, dzy = dzdy >> 16;
    int32_t dzpix = (dzx < 0 ? (~dzx & 0x7FFF) : dzx) + (dzy < 0 ? (~dzy & 0x7FFF) : dzy);
    if (dzpix >= 0x8000) dzpix = 0x8000;
    else if (dzpix == 0) dzpix = 1;
    else dzpix = 1 << (32 - std::countl_zero(uint32_t(dzpix)));

    const uint32_t cycle = (s.other_modes >> 52) & 3;
    const bool persp = (s.other_modes >> 51) & 1;
    if (cycle < 2) prepare_plan();
    const int32_t y0s = yh & ~3;
    const int yfirst = std::max<int>(yh >> 2, int(s.sc_yh >> 2));
    const int ylast = std::min<int>((yl - 1) >> 2, int((s.sc_yl + 3) >> 2) - 1);
    const int32_t scx0 = int32_t(s.sc_xh) << 14, scx1 = int32_t(s.sc_xl) << 14;  // 10.2 -> 16.16

    // Passo por pixel: o hardware descarta os 5 bits baixos das derivadas em
    // x (menos a do Z).
    TriSetup t;
    for (int k = 0; k < 8; ++k) { t.ddx[k] = k < 7 ? int32_t(uint32_t(ddx[k]) & ~0x1Fu) : ddx[k]; t.ddy[k] = ddy[k]; }
    // Inicio de cada linha: o valor no topo da linha, no x inteiro da aresta
    // maior medida numa subscanline que depende do sentido dela (a 0, ou a 3).
    // Na 3 o valor anda o deslocamento da aresta nessas 3 subscanlines vezes a
    // derivada em x. O angrylion-rdp-plus faz esse desvio com 3/4 de (DxDe -
    // DxDy), o que da o mesmo com derivadas coerentes; mas os testes de
    // triangulo do PeterLemon mandam DxDy zerado e, na cor, as capturas de
    // console so batem com o desvio geometrico; em s, t e w batem com os 3/4 de
    // (DE - DY) (os triangulos texturizados e YUV do PeterLemon; o parallel-rdp
    // faz igual). No modo copia mede-se so na 0. O valor da
    // aresta perde os 9 bits baixos, a fracao de x usa 8 bits e o resultado
    // perde os 10 bits baixos.
    const bool edge_off = ((uint32_t(dxh) >> 31) != 0) == lft && cycle != 2;
    const int32_t xh_w = int32_t(uint32_t(sext(uint32_t(xh), 28)) & ~1u);
    const int32_t dxh_w = int32_t(uint32_t(sext(uint32_t(dxh), 30) >> 2) & ~1u);
    int32_t adiff[8] = {}, adx[8] = {};
    for (int k = 0; k < 8; ++k) {
        if (edge_off) {
            if (k >= 4 && k <= 6) {  // s, t, w: 3/4 da diferenca entre DE e DY (sem os 9 bits baixos)
                const int32_t eh = int32_t(uint32_t(dde[k]) & ~0x1FFu), yh = int32_t(uint32_t(ddy[k]) & ~0x1FFu);
                adiff[k] = eh - (eh >> 2) - yh + (yh >> 2);
            } else {
                adiff[k] = int32_t((int64_t(ddx[k]) * (3 * int64_t(dxh_w))) >> 16);
            }
        }
        adx[k] = cycle == 2 ? 0 : int32_t(uint32_t(ddx[k] >> 8) & ~1u);
    }
    t.dzpix = dzpix;
    t.cycle = cycle;
    // Sem AA (nos modos de 1 e 2 ciclos) so conta a primeira amostra: dois
    // triangulos com uma aresta em comum nunca desenham o mesmo pixel.
    s0_only_ = cycle < 2 && !((s.other_modes >> 3) & 1);
    t.tile = tile;
    t.tex = tex;
    t.persp = persp;
    {
        const uint64_t om = s.other_modes;
        t.lod_en = (om >> 48) & 1;
        t.sharpen = (om >> 49) & 1;
        t.detail = (om >> 50) & 1;
        t.lft = lft;
        t.max_level = bits(w0, 51, 3);
        for (int k = 0; k < 3; ++k) t.dsdy[k] = int32_t(uint32_t(ddy[4 + k]) & ~0x7FFFu);
        // LOD_FRAC no combiner: multiplicador de cor 13 ou de alpha 0, nos
        // dois ciclos em 2 ciclos e so no segundo em 1 ciclo.
        const uint64_t cb = s.combine;
        auto lf_used = [&](int cyc) { return (cyc ? bits(cb, 32, 5) : bits(cb, 47, 5)) == 13 || (cyc ? bits(cb, 18, 3) : bits(cb, 41, 3)) == 0; };
        const bool lf = cycle == 1 ? (lf_used(0) || lf_used(1)) : cycle == 0 && lf_used(1);
        t.dolod = tex && cycle < 2 && (t.lod_en || lf);
    }

    // Posicao de uma aresta n subscanlines abaixo do inicio: o hardware soma
    // a cada subscanline o passo sem os 2 bits baixos e com o bit 0 zerado,
    // num registrador de 28 bits. Se ym fica acima da primeira subscanline a
    // aresta menor nunca troca.
    auto edge_x = [](int32_t x0, int32_t dx, int32_t n) -> int64_t {
        const uint32_t base = uint32_t(sext(uint32_t(x0), 28)) & ~1u;
        const uint32_t inc = uint32_t(sext(uint32_t(dx), 30) >> 2) & ~1u;
        return sext((base + uint32_t(n) * inc) & 0xFFFFFFFu, 28);
    };
    // Bordas de uma linha e atributos no primeiro x; false se nao ha pixel.
    auto setup_row = [&](int y, TriRow& r) -> bool {
        r.y = y;
    int64_t minx = INT64_MAX, maxx = INT64_MIN;
    for (int i = 0; i < 4; ++i) {
        const int32_t sy = y * 4 + i;
        r.valid[i] = sy >= yh && sy < yl && sy >= int32_t(s.sc_yh) && sy < int32_t(s.sc_yl);
        const int64_t xhs = edge_x(xh, dxh, sy - y0s);
        const int64_t xms = (sy < ym || ym < y0s) ? edge_x(xm, dxm, sy - y0s) : edge_x(xl, dxl, sy - ym);
        int64_t lx = lft ? xhs : xms, rx = lft ? xms : xhs;
        lx = std::max<int64_t>(lx, scx0);
        rx = std::min<int64_t>(rx, scx1);
        if (lx >= rx) r.valid[i] = false;
        r.left[i] = int32_t(std::clamp<int64_t>(lx, INT32_MIN, INT32_MAX));
        r.right[i] = int32_t(std::clamp<int64_t>(rx, INT32_MIN, INT32_MAX));
        if (r.valid[i]) {
            minx = std::min<int64_t>(minx, lx >> 16);
            maxx = std::max<int64_t>(maxx, (rx - 1) >> 16);
        }
    }
    if (minx > maxx) return false;
    r.x0 = int(std::max<int64_t>(minx, 0));
    r.x1 = int(std::min<int64_t>(maxx, int64_t(s.ci_width) - 1));
    if (r.x0 > r.x1) return false;  // nenhum x dentro da imagem: nada a desenhar
    const int64_t dy = y - (yh >> 2);
    // Faixa de x em que todas as amostras das sublinhas validas caem dentro:
    // la a cobertura e o total, sem conferir amostra por amostra.
    r.in_lo = INT64_MIN;
    r.in_hi = INT64_MAX;
    r.full = 0;
    for (int i = 0; i < 4; ++i) {
        if (!r.valid[i]) continue;
        r.full += 2;
        for (int j = 0; j < 2; ++j) {
            const int64_t off = kCvgX[i][j] << 13;
            // (x << 16) + off >= left  e  (x << 16) + off < right
            r.in_lo = std::max(r.in_lo, -((off - int64_t(r.left[i])) >> 16));    // ceil((left - off) / 65536)
            r.in_hi = std::min(r.in_hi, (int64_t(r.right[i]) - 1 - off) >> 16);  // floor((right - 1 - off) / 65536)
        }
    }
    const int32_t xr = int32_t(uint32_t(xh_w) + uint32_t(y * 4 + (edge_off ? 3 : 0) - y0s) * uint32_t(dxh_w));
    const int32_t xfrac = (xr >> 8) & 0xFF, unscrx = sext(uint32_t(xr >> 16), 12);
    for (int k = 0; k < 8; ++k) {
        const uint32_t at = uint32_t(base[k]) + uint32_t(dde[k]) * uint32_t(dy);
        const int32_t sp = int32_t(((at & ~0x1FFu) + uint32_t(adiff[k]) - uint32_t(xfrac) * uint32_t(adx[k])) & ~0x3FFu);
        r.v0[k] = int64_t(sp) + int64_t(t.ddx[k]) * (r.x0 - unscrx);
        if (k >= 4 && k <= 6) r.sp[k - 4] = sp;
    }
    r.unscrx = unscrx;
    r.nvalid = false;
    if (t.dolod && y + 1 <= ylast) {
        r.nvalid = true;
        const int32_t nxr = int32_t(uint32_t(xh_w) + uint32_t((y + 1) * 4 + (edge_off ? 3 : 0) - y0s) * uint32_t(dxh_w));
        const int32_t nxfrac = (nxr >> 8) & 0xFF;
        for (int k = 4; k <= 6; ++k) {
            const uint32_t at = uint32_t(base[k]) + uint32_t(dde[k]) * uint32_t(dy + 1);
            r.nsp[k - 4] = int32_t(((at & ~0x1FFu) + uint32_t(adiff[k]) - uint32_t(nxfrac) * uint32_t(adx[k])) & ~0x3FFu);
        }
    }
    r.count = 0;
    r.noise_at = 0;
        return true;
    };

    if (use_gpu() && cycle < 2) {
        if (gpu_pixel_ok()) {
            GpuState gs = gpu_state(cycle, t.tile);
            gpu_pixel_state(gs);
            gs.dzpix = t.dzpix;
            if (t.tex) gs.flags |= GpuState::kTex;
            if (t.persp) gs.flags |= GpuState::kPersp;
            gs.ddx[0] = t.ddx[4];
            gs.ddx[1] = t.ddx[5];
            gs.ddx[2] = t.ddx[6];
            gs.max_level = t.max_level;
            gs.lod_bits = (t.lod_en ? GpuState::kLodEn : 0) | (t.sharpen ? GpuState::kSharpen : 0) |
                          (t.detail ? GpuState::kDetail : 0) | (t.lft ? GpuState::kLft : 0) | (t.dolod ? GpuState::kDoLod : 0);
            for (int k = 0; k < 3; ++k) gs.dsdy[k] = t.dsdy[k];
            for (int k = 0; k < 5; ++k) {
                const int a = k < 4 ? k : 7;
                gs.sddx[k] = t.ddx[a];
                gs.sddy[k] = t.ddy[a];
            }
            const uint32_t st = gpu_->state(gs);
            uint32_t at = 0;
            const uint32_t noise0 = s.noise, steps = noise_steps();
            for (int y = yfirst; y <= ylast; ++y) {
                TriRow r{};
                if (!setup_row(y, r)) continue;
                const uint32_t n = tri_row_count(r);
                if (!n) continue;
                GpuItem it{};
                it.y = y;
                it.x0 = r.x0;
                it.x1 = r.x1;
                it.state = st;
                for (int i = 0; i < 4; ++i) {
                    it.left[i] = r.left[i];
                    it.right[i] = r.right[i];
                    if (r.valid[i]) it.valid |= 1u << i;
                }
                it.in_lo = int32_t(std::clamp<int64_t>(r.in_lo, INT32_MIN, INT32_MAX));
                it.in_hi = int32_t(std::clamp<int64_t>(r.in_hi, INT32_MIN, INT32_MAX));
                it.full = r.full;
                for (int k = 0; k < 5; ++k) {
                    const uint64_t v = uint64_t(r.v0[k < 4 ? k : 7]);
                    it.p[9 + 2 * k] = int32_t(uint32_t(v));
                    it.p[9 + 2 * k + 1] = int32_t(uint32_t(v >> 32));
                }
                for (int k = 0; k < 3; ++k) {
                    const uint64_t v = uint64_t(r.v0[4 + k]);
                    it.p[2 * k] = int32_t(uint32_t(v));
                    it.p[2 * k + 1] = int32_t(uint32_t(v >> 32));
                    it.p[GpuItem::kNsp + k] = r.nsp[k];
                }
                it.p[GpuItem::kUnscrx] = r.unscrx;
                it.p[GpuItem::kNValid] = r.nvalid;
                it.p[GpuItem::kNoiseAt] = int32_t(lcg_jump(noise0, at));
                at += n * steps;
                gpu_->item(it);
            }
            s.noise = lcg_jump(noise0, at);
            return;
        }
        gpu_wait();
    }

    // Sem ruido no combiner os valores do gerador nao importam, so quantos
    // passos foram dados: cada thread prepara e desenha as suas linhas numa
    // passada so.
    if (pool_ && cycle < 2 && ylast - yfirst + 1 >= 4 && !plan_uses_noise()) {
        TriRow mid;
        const int rows = ylast - yfirst + 1;
        const bool big = setup_row(yfirst + rows / 2, mid) && uint64_t(rows) * uint64_t(mid.x1 - mid.x0 + 1) >= 256;
        if (big && parallel_ok(yfirst, ylast)) {
            struct Part {
                uint32_t total = 0;
                int last_y = INT32_MIN;
                int32_t comb[4] = {};
            };
            Part parts[8];
            const unsigned n = pool_->size();
            const uint32_t noise0 = s.noise;
            std::atomic<int> next{yfirst};
            pool_->run([&](unsigned id) {
                int32_t sl[kSlots];
                std::copy(std::begin(plan_.slot), std::end(plan_.slot), sl);
                uint32_t noise = noise0;
                int32_t comb[4] = {s.comb[0], s.comb[1], s.comb[2], s.comb[3]};
                PixCtx cx{sl, &noise, comb};
                Part& pt = parts[id];
                // Cada thread pega linhas em ordem crescente: a ultima com pixels
                // de cada uma e a maior que ela desenhou.
                for (int y; (y = next.fetch_add(1, std::memory_order_relaxed)) <= ylast;) {
                    TriRow r;
                    if (!setup_row(y, r)) continue;
                    const uint32_t c = tri_row(t, r, cx);
                    if (!c) continue;
                    pt.total += c;
                    pt.last_y = y;
                    std::copy(comb, comb + 4, pt.comb);
                }
            });
            uint32_t total = 0;
            const Part* last = nullptr;
            for (unsigned i = 0; i < n; ++i) {
                total += parts[i].total;
                if (parts[i].total && (!last || parts[i].last_y > last->last_y)) last = &parts[i];
            }
            s.noise = lcg_jump(noise0, total);
            if (last) std::copy(last->comb, last->comb + 4, s.comb);
            return;
        }
    }

    if (use_gpu() && cycle >= 2) {
        GpuState gs = gpu_state(cycle, t.tile);
        gs.ddx[0] = t.ddx[4];
        gs.ddx[1] = t.ddx[5];
        gs.ddx[2] = t.ddx[6];
        if (t.tex) gs.flags |= GpuState::kTex;
        if (t.persp) gs.flags |= GpuState::kPersp;
        if (cycle == 2 && t.tex && t.lft && s.ci_size == 2) gs.flags |= GpuState::kGroupCopy;
        const uint32_t st = gpu_->state(gs);
        for (int y = yfirst; y <= ylast; ++y) {
            TriRow r;
            if (!setup_row(y, r)) continue;
            GpuItem it{};
            it.y = y;
            it.x0 = r.x0;
            it.x1 = r.x1;
            it.state = st;
            for (int i = 0; i < 4; ++i) {
                it.left[i] = r.left[i];
                it.right[i] = r.right[i];
                if (r.valid[i]) it.valid |= 1u << i;
            }
            it.in_lo = int32_t(std::clamp<int64_t>(r.in_lo, INT32_MIN, INT32_MAX));
            it.in_hi = int32_t(std::clamp<int64_t>(r.in_hi, INT32_MIN, INT32_MAX));
            it.full = r.full;
            for (int k = 0; k < 3; ++k) {
                it.p[2 * k] = int32_t(uint32_t(uint64_t(r.v0[4 + k])));
                it.p[2 * k + 1] = int32_t(uint32_t(uint64_t(r.v0[4 + k]) >> 32));
                it.p[6 + k] = r.sp[k];
            }
            gpu_->item(it);
        }
        return;
    }

    // Primeira fase: todas as linhas preparadas.
    rows_.clear();
    uint64_t area = 0;
    for (int y = yfirst; y <= ylast; ++y) {
        TriRow r;
        if (!setup_row(y, r)) continue;
        area += uint64_t(r.x1 - r.x0 + 1);
        rows_.push_back(r);
    }
    if (rows_.empty()) return;

    // Segunda fase: os pixels. Linhas diferentes nao dividem nada quando cada
    // pixel so le o ruido (um passo por pixel, sem o alpha e o dither
    // aleatorios), o combiner nao usa a saida do pixel anterior e as imagens
    // de cor e de Z nao se sobrepoem; entao as linhas vao para as threads e o
    // ruido de cada uma sai do gerador avancado ate ela.
    // Com o dither da cor em ruido e teste de Z (z_draws_only) os sorteios de
    // cada linha dependem de quantos pixels passam no teste; como cada pixel
    // so le o proprio Z e a propria cobertura, que nenhum outro pixel do
    // triangulo grava, as threads contam antes os sorteios de cada linha.
    const uint32_t steps = noise_steps();
    const bool zdraws = steps == 0 && z_draws_only();
    if (pool_ && cycle < 2 && rows_.size() >= 4 && area >= 256 && (steps || zdraws) &&
        parallel_rows_ok(int(rows_.front().y), int(rows_.back().y))) {
        uint32_t total = 0;
        if (zdraws) {
            std::atomic<size_t> next_c{0};
            pool_->run([&](unsigned) {
                for (size_t i; (i = next_c.fetch_add(1, std::memory_order_relaxed)) < rows_.size();) {
                    TriRow& r = rows_[i];
                    r.count = tri_row_count(r);
                    r.draws = r.count ? tri_row_draws(t, r) : 0;
                }
            });
            for (TriRow& r : rows_) {
                r.noise_at = total;
                total += r.draws;
            }
        } else {
            for (TriRow& r : rows_) {
                r.noise_at = total;
                r.count = tri_row_count(r);
                total += r.count * steps;
            }
        }
        const uint32_t noise0 = s.noise;
        std::atomic<size_t> next{0};
        pool_->run([&](unsigned) {
            int32_t sl[kSlots];
            std::copy(std::begin(plan_.slot), std::end(plan_.slot), sl);
            uint32_t noise = 0;
            int32_t comb[4] = {s.comb[0], s.comb[1], s.comb[2], s.comb[3]};
            PixCtx cx{sl, &noise, comb};
            for (size_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < rows_.size();) {
                TriRow& r = rows_[i];
                if (!r.count) continue;
                noise = lcg_jump(noise0, r.noise_at);
                tri_row(t, r, cx);
                std::copy(comb, comb + 4, r.comb_out);
            }
        });
        s.noise = lcg_jump(noise0, total);
        for (size_t i = rows_.size(); i-- > 0;) {
            if (rows_[i].count) {
                std::copy(rows_[i].comb_out, rows_[i].comb_out + 4, s.comb);
                break;
            }
        }
        return;
    }
    PixCtx cx{plan_.slot, &s.noise, s.comb};
    for (TriRow& r : rows_) tri_row(t, r, cx);
}

// Pixels com cobertura numa linha (as mesmas contas de tri_row).
uint32_t Rdp::tri_row_count(const TriRow& r) const {
    uint32_t n = 0;
    // O miolo da linha (in_lo a in_hi) conta de uma vez; so as pontas
    // precisam olhar as amostras pixel a pixel.
    const int64_t mlo = std::max<int64_t>(r.x0, r.in_lo), mhi = std::min<int64_t>(r.x1, r.in_hi);
    if (mlo <= mhi && (s0_only_ ? r.valid[0] : r.full != 0)) n += uint32_t(mhi - mlo + 1);
    for (int x = r.x0; x <= r.x1; ++x) {
        if (x >= r.in_lo && x <= r.in_hi) {
            if (mhi >= mlo) x = int(mhi);  // pula o miolo, ja contado
            continue;
        }
        if (s0_only_) {
            if (sample0(r, x)) ++n;
            continue;
        }
        bool any = false;
        for (int i = 0; i < 4 && !any; ++i) {
            if (!r.valid[i]) continue;
            for (int j = 0; j < 2; ++j) {
                const int64_t sx = (int64_t(x) << 16) + (kCvgX[i][j] << 13);
                if (sx >= r.left[i] && sx < r.right[i]) any = true;
            }
        }
        if (any) ++n;
    }
    return n;
}

// Z do pixel x da linha (v: atributos em x). Pixel de cobertura parcial: Z e
// levado ate a primeira amostra coberta (offx quartos de pixel, offy quartos
// de linha), com 6 bits de fracao e derivadas de 22 bits.
inline uint32_t Rdp::tri_z(const TriSetup& t, const int64_t* v, bool corr, int offx, int offy) {
    int32_t zr;
    const int32_t sz = int32_t((v[7] >> 10) & 0x3FFFFF);
    if (!corr) {
        zr = sz >> 3;
    } else {
        const int32_t dx = sext(uint32_t(t.ddx[7] >> 10), 22), dy = sext(uint32_t(t.ddy[7] >> 10), 22);
        zr = ((sz << 2) + offx * dx + offy * dy) >> 5;
    }
    // Bits 17 e 18 do resultado: so o 18 ligado satura no maximo, os dois
    // ligados (negativo) dao 0.
    switch ((zr >> 17) & 3) {
    case 2: return 0x3FFFF;
    case 3: return 0;
    default: return uint32_t(zr) & 0x3FFFF;
    }
}

// Count: so conta os sorteios do gerador da linha (pixels com cobertura mais
// os que chegam a gravar, pixel_survives), sem desenhar; so 1 e 2 ciclos.
template <bool Count>
uint32_t Rdp::tri_row_t(const TriSetup& t, TriRow& r, PixCtx& cx) {
    const int y = r.y;
    uint32_t calls = 0;
    if (!Count && t.cycle == 2 && t.tex && t.lft && s.ci_size == 2) {
        // Copia em triangulo (aresta maior a esquerda): sem cobertura, todos
        // os pixels do span; a coordenada e avaliada uma vez por grupo de 4
        // pixels (8 bytes), contados do inicio do span, a partir do valor do
        // inicio nao cortado (o scissor nao desloca a textura), e anda um
        // passo de s/t/w por grupo; o grupo le 4 texels seguidos.
        for (int x = r.x0; x <= r.x1; ++x) {
            const int g = (x - r.x0) >> 2;
            int32_t sc = int32_t((int64_t(r.sp[0]) + int64_t(t.ddx[4]) * g) >> 16);
            int32_t tc = int32_t((int64_t(r.sp[1]) + int64_t(t.ddx[5]) * g) >> 16);
            if (t.persp) persp_div(sc, tc, int32_t((int64_t(r.sp[2]) + int64_t(t.ddx[6]) * g) >> 16), sc, tc);
            copy_pixel(x, y, sc, tc, t.tile, (x - r.x0) & 3);
            ++calls;
        }
        return calls;
    }
    int64_t v[8];
    for (int k = 0; k < 8; ++k) v[k] = r.v0[k];
    LodReuse lr;
    for (int x = r.x0; x <= r.x1; ++x, [&] { for (int k = 0; k < 8; ++k) v[k] += t.ddx[k]; }()) {
        uint32_t cvg = 0;
        int offx = 0, offy = -1;  // primeira amostra coberta (quartos de pixel e de linha)
        if (x >= r.in_lo && x <= r.in_hi) {
            // No miolo todas as amostras das sublinhas validas estao cobertas;
            // sem AA so a amostra (0,0) conta, e ela e da sublinha 0.
            // (hwsuite shade, execucao 35: a amostra (0,0) decide se o
            // pixel sai, mas a cobertura gravada e a contagem de verdade.)
            cvg = s0_only_ ? (r.valid[0] ? r.full : 0) : r.full;
        } else if (!s0_only_ || sample0(r, x)) {
            for (int i = 0; i < 4; ++i) {
                if (!r.valid[i]) continue;
                for (int j = 0; j < 2; ++j) {
                    const int64_t sx = (int64_t(x) << 16) + (kCvgX[i][j] << 13);
                    if (sx >= r.left[i] && sx < r.right[i]) {
                        ++cvg;
                        if (offy < 0) { offy = i; offx = kCvgX[i][j] >> 1; }
                    }
                }
            }
        }
        if (!cvg) continue;
        const bool corr = cvg < 8 && offy >= 0;
        if constexpr (Count) {
            calls += 1 + pixel_survives(x, y, tri_z(t, v, corr, offx, offy), t.dzpix, cvg);
            continue;
        }
        if (t.cycle == 3) { fill_pixel(x, y); continue; }
        int32_t sc = int32_t(v[4] >> 16), tc = int32_t(v[5] >> 16);
        lr.own_ok = false;
        if (t.tex && t.persp) {
            // A divisao deste pixel, guardada sem saturar para o LOD.
            if (lr.next_x == x) {
                lr.own_s = lr.next_s;
                lr.own_t = lr.next_t;
            } else {
                persp_raw(sc, tc, int32_t(v[6] >> 16), lr.own_s, lr.own_t);
            }
            lr.own_ok = true;
            sc = tc_sat(lr.own_s);
            tc = tc_sat(lr.own_t);
        }
        if (t.cycle == 2) {
            if (t.tex) copy_pixel(x, y, sc, tc, t.tile);
            continue;
        }
        Pixel px{};
        // Pixel de cobertura parcial: shade e Z sao levados ate a primeira
        // amostra coberta (offx quartos de pixel, offy quartos de linha), com
        // as truncagens do hardware: shade com 2 bits de fracao e derivadas de
        // 13 bits, Z com 6 bits de fracao e derivadas de 22 bits.
        auto shade_at = [&](int k) {
            if (!corr) return clamp9(int32_t(v[k] >> 16));
            const int32_t dx = sext(uint32_t(t.ddx[k] >> 14), 13), dy = sext(uint32_t(t.ddy[k] >> 14), 13);
            return clamp9(((int32_t(v[k] >> 14) << 2) + offx * dx + offy * dy) >> 4);
        };
        px.shade = {shade_at(0), shade_at(1), shade_at(2), shade_at(3)};
        px.s = sc;
        px.t = tc;
        px.tile0 = t.tile;
        px.tile1 = (t.tile + 1) & 7;
        px.lod_frac = -1;
        if (t.dolod) pixel_lod(t, r, x, v, px, lr);
        if (lr.own_ok) {
            lr.prev_x = x;
            lr.prev_s = lr.own_s;
            lr.prev_t = lr.own_t;
        }
        px.z = tri_z(t, v, corr, offx, offy);
        px.dzpix = t.dzpix;
        span_pixel(cx, x, y, px, cvg, t.tex ? px.tile0 : ~0u);
        ++calls;
    }
    return calls;
}

uint32_t Rdp::tri_row(const TriSetup& t, TriRow& r, PixCtx& cx) { return tri_row_t<false>(t, r, cx); }

// Sorteios do gerador numa linha nos modos de z_draws_only.
uint32_t Rdp::tri_row_draws(const TriSetup& t, TriRow& r) {
    PixCtx cx{nullptr, nullptr, nullptr};
    return tri_row_t<true>(t, r, cx);
}

// O caminho paralelo so vale quando nenhum pixel depende do anterior: um
// passo do ruido por pixel, combiner sem a entrada COMBINED no primeiro ciclo
// e imagens de cor e Z sem sobreposicao nas linhas y0 a y1.
// Passos do gerador por pixel com cobertura: um do combiner e outro no teste
// de alpha com limite aleatorio (todo pixel coberto chega ate ele) ou, com o
// dither da cor em ruido, na gravacao. O do dither so e fixo se nenhum pixel
// com cobertura pode parar antes de gravar: sem teste de alpha, sem teste de
// Z e sem a cobertura vezes alpha zerando a cobertura com antialias. Devolve
// 0 quando o numero de passos depende do pixel.
uint32_t Rdp::noise_steps() const {
    const uint64_t om = s.other_modes;
    if ((om & 1) && ((om >> 1) & 1)) return ((om >> 38) & 3) == 2 ? 0 : 2;
    if (((om >> 38) & 3) != 2) return 1;
    const bool alpha_cmp = om & 1, z_cmp = (om >> 4) & 1, aa = (om >> 3) & 1, cvg_x_alpha = (om >> 12) & 1;
    if (alpha_cmp || z_cmp || (aa && cvg_x_alpha)) return 0;
    return 2;
}

bool Rdp::plan_uses_noise() const {
    if (((s.other_modes >> 36) & 3) == 2) return true;  // dither do alpha com ruido
    if (((s.other_modes >> 38) & 3) == 2) return true;  // dither da cor com ruido
    if ((s.other_modes & 3) == 3) return true;          // teste de alpha com limite aleatorio
    const bool two = ((s.other_modes >> 52) & 3) == 1;
    for (int cyc = two ? 0 : 1; cyc < 2; ++cyc)
        for (int ch = 0; ch < 4; ++ch)
            for (uint8_t v : {plan_.a[cyc][ch], plan_.b[cyc][ch], plan_.c[cyc][ch], plan_.d[cyc][ch]})
                if (v >= kNoise && v < kNoise + 4) return true;
    return false;
}

bool Rdp::parallel_ok(int y0, int y1) const {
    return noise_steps() != 0 && parallel_rows_ok(y0, y1);  // sem sorteios por pixel que dependem do pixel
}

// Linhas y0 a y1 independentes entre si fora o gerador de ruido: combiner sem
// a entrada COMBINED no primeiro ciclo e imagens de cor e Z sem sobreposicao.
bool Rdp::parallel_rows_ok(int y0, int y1) const {
    // Imagem de cor de 4 ou 8 bits (desenho em textura): rara, fica no
    // caminho serial, que e o unico que grava 1 byte por pixel nos ciclos
    // 1 e 2 (a GPU tambem nao a recebe, ver gpu_pixel_ok).
    if (s.ci_size <= 1) return false;
    const uint64_t om = s.other_modes;
    const bool two = ((om >> 52) & 3) == 1;
    const int cyc = two ? 0 : 1;
    for (int ch = 0; ch < 4; ++ch)
        for (uint8_t v : {plan_.a[cyc][ch], plan_.b[cyc][ch], plan_.c[cyc][ch], plan_.d[cyc][ch]})
            if (v < kComb + 4) return false;
    if (((om >> 4) & 1) || ((om >> 5) & 1)) {
        const uint64_t bpp = s.ci_size == 3 ? 4 : 2;
        const uint64_t c0 = uint64_t(s.ci_addr & 0xFFFFFF) + uint64_t(y0) * s.ci_width * bpp;
        const uint64_t c1 = uint64_t(s.ci_addr & 0xFFFFFF) + uint64_t(y1 + 1) * s.ci_width * bpp;
        const uint64_t z0 = uint64_t(s.zi_addr & 0xFFFFFF) + uint64_t(y0) * s.ci_width * 2;
        const uint64_t z1 = uint64_t(s.zi_addr & 0xFFFFFF) + uint64_t(y1 + 1) * s.ci_width * 2;
        if (c0 < z1 && z0 < c1) return false;
        if (c1 > 0x1000000 || z1 > 0x1000000) return false;  // daria a volta nos 24 bits
    } else {
        const uint64_t bpp = s.ci_size == 3 ? 4 : 2;
        if (uint64_t(s.ci_addr & 0xFFFFFF) + uint64_t(y1 + 1) * s.ci_width * bpp > 0x1000000) return false;
    }
    return true;
}

void Rdp::for_rows(int rows, const std::function<void(int)>& fn) {
    if (!pool_ || rows < 8) {
        for (int y = 0; y < rows; ++y) fn(y);
        return;
    }
    // Com trabalho na fila o pool e da thread do RDP: as linhas comecam aqui,
    // e o que sobrar quando a fila esvaziar e dividido entre todas as threads.
    int y0 = 0;
    while (y0 < rows && done_.load(std::memory_order_acquire) != submitted_) {
        const int y1 = std::min(rows, y0 + 4);
        for (; y0 < y1; ++y0) fn(y0);
    }
    if (rows - y0 < 8) {
        for (; y0 < rows; ++y0) fn(y0);
        return;
    }
    std::atomic<int> next{y0};
    pool_->run([&](unsigned) {
        for (int y; (y = next.fetch_add(1, std::memory_order_relaxed)) < rows;) fn(y);
    });
}

// ---------------------------------------------------------------- modo assincrono

Rdp::~Rdp() {
    set_async(false, nullptr, nullptr, 0);
    stop_gpu_init();
}

void Rdp::set_async(bool on, uint8_t* ld_marks, uint8_t* st_marks, uint32_t pages) {
    if (async_thread_.joinable()) {
        sync_slow();
        {
            std::lock_guard<std::mutex> lk(qm_);
            stop_ = true;
        }
        qcv_.notify_one();
        async_thread_.join();
        stop_ = false;
    }
    async_ = on;
    ld_marks_ = ld_marks;
    st_marks_ = st_marks;
    mark_pages_ = pages;
    wseq_.assign(pages, 0);
    aseq_.assign(pages, 0);
    cmd_seq_ = exec_seq_ = 0;
    done_seq_.store(0, std::memory_order_relaxed);
    exec_pub_.store(0, std::memory_order_relaxed);
    marked_ = false;
    marked_list_.clear();
    refresh_pre();
    if (on) async_thread_ = std::thread([this] { async_loop(); });
}

void Rdp::refresh_pre() {
    pre_ = Pre{};
    pre_.ti_size = s.ti_size; pre_.ti_width = s.ti_width; pre_.ti_addr = s.ti_addr;
    pre_.ci_size = s.ci_size; pre_.ci_width = s.ci_width; pre_.ci_addr = s.ci_addr; pre_.zi_addr = s.zi_addr;
    pre_.sc_yh = s.sc_yh; pre_.sc_yl = s.sc_yl; pre_.other_modes = s.other_modes;
}

void Rdp::async_loop() {
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(qm_);
            qcv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
            if (queue_.empty()) return;
            work_.swap(queue_);
        }
        for (size_t i = 0; i < work_.size();) {
            const uint32_t op = uint32_t(work_[i] >> 56) & 0x3F;
            execute(&work_[i], op);
            i += cmd_words(op);
            ++exec_seq_;
            // Progresso por comando, para quem espera so um bloco (sync_load,
            // sync_store). Com a GPU o desenho so acaba quando ela acaba: o
            // progresso das escritas sai no fim do lote, o das leituras ja.
            exec_pub_.store(exec_seq_, std::memory_order_seq_cst);
            if (!gpu_) done_seq_.store(exec_seq_, std::memory_order_seq_cst);
            if (waiting_.load(std::memory_order_seq_cst)) {
                { std::lock_guard<std::mutex> lk(qm_); }
                done_cv_.notify_all();
            }
        }
        if (gpu_) {
            // O lote vai para a GPU e a thread espera ela acabar, mas uma
            // lista que chegue antes ja roda aqui (o progresso das duas sai
            // quando a GPU acabar), a nao ser que alguem espere o fim do
            // desenho: ai so a GPU.
            gpu_->flush();
            bool more = false;
            for (;;) {
                {
                    std::lock_guard<std::mutex> lk(qm_);
                    more = !queue_.empty();
                }
                if (more && !waiting_done_.load(std::memory_order_seq_cst)) break;
                if (gpu_->finish_for(50000)) {
                    more = false;
                    break;
                }
            }
            if (more) {
                deferred_done_ += work_.size();
                work_.clear();
                continue;
            }
            done_seq_.store(exec_seq_, std::memory_order_seq_cst);
        }
        done_.fetch_add(work_.size() + deferred_done_, std::memory_order_release);
        deferred_done_ = 0;
        work_.clear();
        if (waiting_.load(std::memory_order_seq_cst)) {
            { std::lock_guard<std::mutex> lk(qm_); }
            done_cv_.notify_all();
        }
    }
}

// Espera a fila acabar (girando um pouco, depois dormindo) e limpa as marcas.
void Rdp::sync_load(uint32_t block) {
    if (!marked_ || block >= mark_pages_ || !ld_marks_[block]) return;
    const uint32_t target = wseq_[block];
    auto reached = [&] { return int32_t(done_seq_.load(std::memory_order_acquire) - target) >= 0; };
    if (!reached()) {
        for (int spin = 0; spin < (1 << 12) && !reached(); ++spin) {
#if defined(__x86_64__)
            _mm_pause();
#endif
        }
        if (!reached()) {
            waiting_done_.store(true, std::memory_order_seq_cst);
            waiting_.store(true, std::memory_order_seq_cst);
            std::unique_lock<std::mutex> lk(qm_);
            done_cv_.wait(lk, reached);
            waiting_.store(false, std::memory_order_relaxed);
            waiting_done_.store(false, std::memory_order_relaxed);
        }
    }
    ld_marks_[block] = 0;  // nada pendente escreve mais ali
}

void Rdp::sync_store(uint32_t block) {
    if (!marked_ || block >= mark_pages_ || !st_marks_[block]) return;
    const bool written = ld_marks_[block];
    const uint32_t at = aseq_[block], wt = wseq_[block];
    auto reached = [&] {
        return int32_t(exec_pub_.load(std::memory_order_acquire) - at) >= 0 &&
               (!written || int32_t(done_seq_.load(std::memory_order_acquire) - wt) >= 0);
    };
    if (!reached()) {
        for (int spin = 0; spin < (1 << 12) && !reached(); ++spin) {
#if defined(__x86_64__)
            _mm_pause();
#endif
        }
        if (!reached()) {
            waiting_done_.store(written, std::memory_order_seq_cst);
            waiting_.store(true, std::memory_order_seq_cst);
            std::unique_lock<std::mutex> lk(qm_);
            done_cv_.wait(lk, reached);
            waiting_.store(false, std::memory_order_relaxed);
            waiting_done_.store(false, std::memory_order_relaxed);
        }
    }
    st_marks_[block] = 0;  // nada pendente le nem escreve mais ali
    ld_marks_[block] = 0;
}

void Rdp::sync_slow() {
    if (done_.load(std::memory_order_acquire) != submitted_) {
        for (int spin = 0; spin < (1 << 12) && done_.load(std::memory_order_acquire) != submitted_; ++spin) {
#if defined(__x86_64__)
            _mm_pause();
#endif
        }
        if (done_.load(std::memory_order_acquire) != submitted_) {
            waiting_done_.store(true, std::memory_order_seq_cst);
            waiting_.store(true, std::memory_order_seq_cst);
            std::unique_lock<std::mutex> lk(qm_);
            done_cv_.wait(lk, [&] { return done_.load(std::memory_order_acquire) == submitted_; });
            waiting_.store(false, std::memory_order_relaxed);
            waiting_done_.store(false, std::memory_order_relaxed);
        }
    }
    if (marked_) {
        if (marked_list_.size() > 256) {
            std::memset(ld_marks_, 0, mark_pages_);
            std::memset(st_marks_, 0, mark_pages_);
        } else {
            for (const auto& [p0, p1] : marked_list_) {
                std::memset(ld_marks_ + p0, 0, p1 - p0);
                std::memset(st_marks_ + p0, 0, p1 - p0);
            }
        }
        marked_list_.clear();
        marked_ = false;
    }
    pre_.ci_range[0] = pre_.zi_range[0] = ~0ull;
    pre_.ci_range[1] = pre_.zi_range[1] = 0;
}

// Marca os blocos de 64 bytes de [lo, hi) (enderecos de 24 bits do RDP, que dao a volta).
bool Rdp::mark_blocks(uint64_t lo, uint64_t hi, uint32_t& p0, uint32_t& p1) const {
    if (hi <= lo) return false;
    if (hi - lo >= 0x1000000 || (lo >> 24) != ((hi - 1) >> 24)) {
        p0 = 0;
        p1 = mark_pages_;
    } else {
        p0 = uint32_t(lo & 0xFFFFFF) >> kMarkShift;
        p1 = (uint32_t((hi - 1) & 0xFFFFFF) >> kMarkShift) + 1;
        if (p1 > mark_pages_) p1 = mark_pages_;
    }
    return p0 < p1;
}

void Rdp::mark(uint64_t lo, uint64_t hi, bool written) {
    uint32_t p0, p1;
    if (!mark_blocks(lo, hi, p0, p1)) return;
    std::memset(st_marks_ + p0, 1, p1 - p0);
    mark_access(p0, p1);
    if (written) {
        std::memset(ld_marks_ + p0, 1, p1 - p0);
        mark_writer(p0, p1);
    }
    if (marked_list_.size() <= 256) marked_list_.emplace_back(p0, p1);
    marked_ = true;
}

bool Rdp::marked_range(uint32_t lo, uint32_t hi) const {
    if (!marked_) return false;
    for (uint32_t p = (lo & 0xFFFFFF) >> kMarkShift; p <= ((hi - 1) & 0xFFFFFF) >> kMarkShift && p < mark_pages_; ++p)
        if (ld_marks_[p]) return true;
    return false;
}

// Acompanha os registros que dizem o que um comando le e escreve na RDRAM e
// marca essas paginas, sempre por cima (faixas maiores que as reais).
void Rdp::pre_command(const uint64_t* w, uint32_t op) {
    const uint64_t w0 = w[0];
    Pre& p = pre_;
    auto tex_bytes = [&](uint64_t texels) { return (texels << p.ti_size) / 2; };
    switch (op) {
    case 0x3D: p.ti_size = bits(w0, 51, 2); p.ti_width = bits(w0, 32, 10) + 1; p.ti_addr = bits(w0, 0, 26); break;
    case 0x3E: p.zi_addr = bits(w0, 0, 26); p.zi_range[0] = ~0ull; p.zi_range[1] = 0; break;
    case 0x3F: p.ci_range[0] = ~0ull; p.ci_range[1] = 0; p.ci_size = bits(w0, 51, 2); p.ci_width = bits(w0, 32, 10) + 1; p.ci_addr = bits(w0, 0, 26); break;
    case 0x2D: p.sc_yh = bits(w0, 32, 12); p.sc_yl = bits(w0, 0, 12); break;
    case 0x2F: p.other_modes = w0 & 0x00FFFFFFFFFFFFFFull; break;
    case 0x30: {  // LOAD_TLUT: as contas de Rdp::load_tlut
        const uint64_t yh = bits(w0, 32, 12), yl = bits(w0, 0, 12) | 3;
        if ((yl >> 2) > (yh >> 2) || p.ti_size == 0) break;  // nada e lido
        const uint64_t s0 = bits(w0, 44, 12) >> 2, row = yh >> 2;
        const uint64_t xstart = yh < yl ? (bits(w0, 12, 12) >> 2) & 0xFFF : 0;
        const uint64_t len = (xstart - s0 + 1) & 0xFFF;
        const uint64_t adv = p.ti_size == 2 ? 2 : 8, span = p.ti_size == 1 ? 8 : p.ti_size == 2 ? 1 : 2;
        const uint64_t steps = (len + span - 1) / span;
        if (!steps) break;
        const uint64_t lo = p.ti_addr + uint32_t(tex_bytes(row * p.ti_width + s0));
        // O passo e par: a paridade do endereco nao muda. Endereco par le so
        // a meia palavra (2 bytes) por passo; impar le 8 bytes.
        mark(lo, lo + (steps - 1) * adv + ((lo & 1) ? 8 : 2), false);
        break;
    }
    case 0x33: {  // LOAD_BLOCK
        const uint64_t sl = bits(w0, 44, 12), tl = bits(w0, 32, 12), sh = bits(w0, 12, 12);
        const uint64_t texels = uint32_t(sh - sl + 1);  // a mesma conta de 32 bits de load_block
        const uint64_t words = (uint32_t(tex_bytes(texels)) + 7) / 8;
        const uint64_t lo = p.ti_addr + uint32_t(tex_bytes(tl * p.ti_width + sl));
        mark(lo, lo + words * 8, false);
        break;
    }
    case 0x34: {  // LOAD_TILE: as contas de Rdp::load_tile
        // A linha vai ate o fim da palavra de 64 bits em que termina; o ultimo
        // texel lido, s1 da linha t1, tem 1 byte (4 e 8 bits), 2 ou 4.
        const int64_t s0 = int64_t(bits(w0, 44, 12) >> 2), t0 = int64_t(bits(w0, 32, 12) >> 2), t1 = int64_t(bits(w0, 0, 12) >> 2);
        const int64_t per_word = 16 >> p.ti_size;
        const int64_t s1 = s0 + ((int64_t(bits(w0, 12, 12) >> 2) - s0) / per_word + 1) * per_word - 1;
        if (t1 >= t0 && s1 >= s0) {
            const uint64_t last = p.ti_size <= 1 ? 1 : p.ti_size == 2 ? 2 : 4;
            mark(p.ti_addr + tex_bytes(uint64_t(t0) * p.ti_width + uint64_t(s0)),
                 p.ti_addr + tex_bytes(uint64_t(t1) * p.ti_width + uint64_t(s1)) + last, false);
        }
        break;
    }
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:
    case 0x24: case 0x25: case 0x36: {
        // Linhas que o desenho pode tocar: as do comando dentro das do
        // scissor; x fica sempre abaixo da largura da imagem.
        int64_t y0, y1;
        if (op <= 0x0F) {
            y0 = sext(bits(w0, 0, 14), 14) >> 2;
            y1 = (sext(bits(w0, 32, 14), 14) - 1) >> 2;
        } else {
            y0 = bits(w0, 0, 12) >> 2;
            y1 = bits(w0, 32, 12) >> 2;
        }
        y0 = std::max<int64_t>(y0, p.sc_yh >> 2);
        y1 = std::min<int64_t>(y1, int64_t((p.sc_yl + 3) >> 2) - 1);
        if (y1 < y0) break;
        const uint64_t w = p.ci_width;
        // 4 e 8 bits usam 1 byte por pixel em todos os modos.
        const uint64_t bpp = p.ci_size == 3 ? 4 : p.ci_size == 2 ? 2 : 1, blo = bpp;
        auto put = [&](uint64_t base, uint64_t b0, uint64_t b, uint64_t (&range)[2]) {
            const uint64_t lo = base + uint64_t(y0) * w * b0, hi = base + uint64_t(y1 + 1) * w * b;
            if (lo >= range[0] && hi <= range[1]) {
                // Faixa ja marcada: muda o ultimo escritor e repoe a marca de
                // escrita pendente, que um sync_load pode ter apagado bloco a
                // bloco (sem isso uma leitura posterior ali nao esperaria).
                uint32_t p0, p1;
                if (mark_blocks(lo, hi, p0, p1)) {
                    std::memset(ld_marks_ + p0, 1, p1 - p0);
                    std::memset(st_marks_ + p0, 1, p1 - p0);
                    mark_writer(p0, p1);
                    mark_access(p0, p1);
                }
                return;
            }
            mark(lo, hi, true);
            if (hi >= range[0] && lo <= range[1]) {
                range[0] = std::min(range[0], lo);
                range[1] = std::max(range[1], hi);
            } else {
                range[0] = lo;
                range[1] = hi;
            }
        };
        put(p.ci_addr, blo, bpp, p.ci_range);
        const uint32_t cycle = (p.other_modes >> 52) & 3;
        if (cycle < 2 && (p.other_modes & 0x30)) put(p.zi_addr, 2, 2, p.zi_range);
        break;
    }
    default: break;
    }
}

// ---------------------------------------------------------------- GPU

bool Rdp::set_gpu(bool on, std::string* info, bool background) {
    sync();
    stop_gpu_init();
    gpu_.reset();
    gpu_err_.clear();
    if (!on) return true;
    if (background) {
        gpu_init_ = std::thread([this] {
            std::string err;
            gpu_next_ = RdpGpu::create(&err);
            if (!gpu_next_) gpu_next_err_ = err;
            gpu_ready_.store(true, std::memory_order_release);
        });
        if (info) *info = "iniciando em segundo plano";
        return true;
    }
    std::string err;
    gpu_ = RdpGpu::create(&err);
    if (!gpu_) {
        if (info) *info = err;
        return false;
    }
    if (info) *info = gpu_->device_name();
    if (rdram_) bind_gpu();
    if (gpu_) {
        gpu_->set_tmem(s.tmem);
        gpu_->set_comb(s.comb);
    }
    if (!gpu_ && info) *info = "a GPU nao importou a RDRAM";
    return gpu_ != nullptr;
}

// Chamado por quem executa comandos (ou com a fila parada), entre comandos.
void Rdp::adopt_gpu() {
    gpu_init_.join();
    gpu_ready_.store(false, std::memory_order_relaxed);
    gpu_ = std::move(gpu_next_);
    if (!gpu_) {
        gpu_err_ = gpu_next_err_;
        return;
    }
    if (rdram_) bind_gpu();
    if (gpu_) {
        gpu_->set_tmem(s.tmem);
        gpu_->set_comb(s.comb);
    } else {
        gpu_err_ = "a GPU nao importou a RDRAM";
    }
}

void Rdp::stop_gpu_init() {
    if (!gpu_init_.joinable()) return;
    gpu_init_.join();
    gpu_ready_.store(false, std::memory_order_relaxed);
    gpu_next_.reset();
}

void Rdp::bind_gpu() {
    if (!gpu_ || !rdram_) return;
    if (!rdram_bytes_ || !gpu_->bind(rdram_, rdram_size_, rdram_bytes_, hidden_.data(), uint32_t(hidden_.size()),
                                     PageAlloc<uint8_t>::capacity_bytes(hidden_.size())))
        gpu_.reset();
}

GpuState Rdp::gpu_state(uint32_t cycle, uint32_t tile) const {
    GpuState g{};
    g.ci_addr = s.ci_addr;
    g.ci_width = s.ci_width;
    g.ci_size = s.ci_size;
    g.fill_color = s.fill_color;
    g.cycle = cycle;
    g.s0_only = s0_only_;
    g.om_lo = uint32_t(s.other_modes);
    g.om_hi = uint32_t(s.other_modes >> 32);
    g.prim_tile = tile & 7;
    const RdpTile& t = s.tile[tile & 7];
    const uint32_t f[17] = {t.format, t.size, t.line, t.tmem, t.palette, t.ct, t.mt, t.mask_t, t.shift_t,
                            t.cs, t.ms, t.mask_s, t.shift_s, t.sl, t.tl, t.sh, t.th};
    std::copy(std::begin(f), std::end(f), g.tile);
    return g;
}

// Faixa de RDRAM que uma carga da TMEM le (conservadora; a conta em 64 bits
// passa de 2^24 quando daria a volta, e a GPU entao conta como sobreposta).
uint64_t Rdp::load_lo(uint64_t w, uint32_t op) const {
    const uint64_t sl = bits(w, 44, 12) >> 2, tl = bits(w, 32, 12) >> 2;
    const uint64_t sz = s.ti_size, width = s.ti_width, base = s.ti_addr & 0xFFFFFF;
    if (op == 0x33) return base + (((uint64_t(bits(w, 32, 12)) * width + bits(w, 44, 12)) << sz) >> 1);
    return base + (((tl * width + sl) << sz) >> 1);
}

uint64_t Rdp::load_hi(uint64_t w, uint32_t op) const {
    const uint64_t sz = s.ti_size;
    if (op == 0x33) {
        const uint64_t texels = uint64_t((bits(w, 12, 12) - bits(w, 44, 12) + 1) & 0xFFFFFFFFu);
        return load_lo(w, op) + (((texels << sz) / 2 + 7) / 8) * 8 + 8;
    }
    if (op == 0x30) return load_lo(w, op) + 0x1000 * 8 + 16;  // ate 4096 passos de 8 bytes
    const uint64_t sh = bits(w, 12, 12) >> 2, th = bits(w, 0, 12) >> 2;
    return (s.ti_addr & 0xFFFFFF) + (((th * s.ti_width + sh) << sz) >> 1) + 8;
}

bool Rdp::gpu_pixel_ok() const {
    const int sy1 = int((s.sc_yl + 3) >> 2) - 1;
    return sy1 >= 0 && parallel_ok(0, sy1);
}

void Rdp::gpu_pixel_state(GpuState& g) const {
    g.zi_addr = s.zi_addr;
    g.prim_z = (s.prim_z & 0x7FFF) << 3;
    g.prim_dz = s.prim_dz & 0xFFFF;
    g.blend = s.blend_color;
    g.fog = s.fog_color;
    const uint8_t* idx[4] = {&plan_.a[0][0], &plan_.b[0][0], &plan_.c[0][0], &plan_.d[0][0]};
    for (int k = 0; k < 4; ++k)
        for (int h = 0; h < 2; ++h)
            g.plan[k * 2 + h] = uint32_t(idx[k][h * 4]) | uint32_t(idx[k][h * 4 + 1]) << 8 |
                                uint32_t(idx[k][h * 4 + 2]) << 16 | uint32_t(idx[k][h * 4 + 3]) << 24;
    std::copy(std::begin(plan_.slot), std::end(plan_.slot), g.slot);
    if (plan_uses_noise()) g.flags |= GpuState::kNoise;
    for (int i = 0; i < 8; ++i) {
        const RdpTile& t = s.tile[i];
        const uint32_t f[17] = {t.format, t.size, t.line, t.tmem, t.palette, t.ct, t.mt, t.mask_t, t.shift_t,
                                t.cs, t.ms, t.mask_s, t.shift_s, t.sl, t.tl, t.sh, t.th};
        std::copy(std::begin(f), std::end(f), g.tiles + i * 17);
    }
    for (int i = 0; i < 4; ++i) g.kconv[i] = s.k[i];
    g.min_level = s.min_level;
}

// Comandos que podem rodar com trabalho ainda na GPU: os que so mudam estado
// e as primitivas que a GPU faz. Os demais (cargas da TMEM, primitivas no
// software) leem ou gravam a RDRAM e esperam a GPU antes.
bool Rdp::gpu_takes(const uint64_t* w, uint32_t op) const {
    const uint32_t cycle = (s.other_modes >> 52) & 3;
    switch (op) {
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: case 0x0F:
    case 0x24: case 0x25: case 0x36:
        // Preenchimento e copia; em 1 e 2 ciclos a primitiva decide e espera
        // a GPU se ficar no software (gpu_wait).
        (void)cycle;
        return true;
    case 0x30: case 0x33: case 0x34:
        // Cargas da TMEM: a TMEM tem versoes por lote (RdpGpu::state); so
        // esperam se leem RDRAM que a GPU ainda vai escrever.
        return !gpu_->writes(load_lo(w[0], op), load_hi(w[0], op));
    default:
        return true;
    }
}

void Rdp::set_threads(unsigned helpers) {
    sync();  // o pool pode estar com a thread do RDP
    helpers = std::min(helpers, 7u);  // os resultados parciais por thread cabem em 8 entradas
    threads_ = helpers;
    pool_.reset();
    if (helpers) pool_ = std::make_unique<WorkerPool>(helpers);
}

// Trechos de trafego do RDP (take_timing). Comando sem trafego (estado,
// sincronismo) estica o trecho anterior; trecho com menos de kMinSeg ciclos
// se junta ao seguinte (uniao dos bancos, o trafego mais pesado), para a fila
// do core continuar curta.
void Rdp::traffic_add(uint8_t kind, uint8_t banks) {
    constexpr uint64_t kMinSeg = 1000;
    if (!t_segs_.empty()) {
        TrafficSeg& b = t_segs_.back();
        const uint64_t from = t_segs_.size() >= 2 ? t_segs_[t_segs_.size() - 2].end : 0;
        if (kind == 0 || (b.kind == kind && b.banks == banks) || b.end - from < kMinSeg) {
            b.end = t_cost_;
            if (kind > b.kind) b.kind = kind;
            b.banks |= banks;
            return;
        }
    }
    t_segs_.push_back({t_cost_, kind, banks});
}

} // namespace playtendo::pandora
