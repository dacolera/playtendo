#include "sdd1.hpp"

#include <array>

#include "cart.hpp"

namespace playtendo::atlas {

namespace {
// Maquina de estados da estimativa de probabilidade: tamanho do codigo de
// Golomb por estado e proximo estado depois de um MPS ou de um LPS. Fatos
// do hardware (documentacao nocash); nao ha formula que os gere.
constexpr uint8_t kCodeSize[33] = {0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3,
                                   4, 4, 5, 5, 6, 6, 7, 7, 0, 1, 2, 3, 4, 5, 6, 7};
constexpr uint8_t kMpsNext[33] = {25, 2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17,
                                  18, 19, 20, 21, 22, 23, 24, 24, 26, 27, 28, 29, 30, 31, 32, 24};
constexpr uint8_t kLpsNext[33] = {25, 1,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
                                  16, 17, 18, 19, 20, 21, 22, 23, 1,  2,  4,  8,  12, 16, 18, 22};

// Comprimento da sequencia que termina em LPS, pelos bits do codigo: o
// codigo e o comprimento-1 escrito com os bits invertidos (7 bits).
constexpr std::array<uint8_t, 128> make_runs() {
    std::array<uint8_t, 128> t{};
    for (unsigned i = 0; i < 128; ++i) {
        unsigned r = 0;
        for (unsigned b = 0; b < 7; ++b)
            if (i & (1u << b)) r |= 0x40u >> b;
        t[i] = uint8_t(128 - r);
    }
    return t;
}
constexpr std::array<uint8_t, 128> kRuns = make_runs();
static_assert(kRuns[0] == 128 && kRuns[1] == 64 && kRuns[2] == 96 && kRuns[16] == 124 && kRuns[127] == 1);
} // namespace

bool Sdd1::rom_offset(uint32_t addr, uint32_t& off) const {
    const uint32_t bank = (addr >> 16) & 0xFF, a = addr & 0xFFFF;
    if (bank >= 0xC0) {
        off = (uint32_t(s.regs[4 + ((bank >> 4) & 3)] & 0x0F) << 20) | ((bank & 0x0F) << 16) | a;
    } else if (!(bank & 0x40) && a >= 0x8000) {
        off = ((bank & 0x3F) << 15) | (a & 0x7FFF);
    } else {
        return false;
    }
    off = mirror_address(off, uint32_t(rom_.size()));
    return true;
}

uint8_t Sdd1::rom_read(uint32_t addr) const {
    uint32_t off = 0;
    return rom_offset(addr, off) ? rom_[off] : 0;
}

bool Sdd1::dma_begin(unsigned ch, uint32_t addr) {
    s.active = 0;
    const uint8_t bit = uint8_t(1u << ch);
    uint32_t off = 0;
    if (!(s.regs[0] & s.regs[1] & bit) || !rom_offset(addr, off)) return false;
    init(addr);
    s.active = 1;
    return true;
}

void Sdd1::dma_end(unsigned ch) {
    if (!s.active) return;
    s.active = 0;
    s.regs[1] = uint8_t(s.regs[1] & ~(1u << ch));  // $4801 se apaga sozinho
}

// Cabeçalho: bits 7-6 = numero de bitplanes (0 = 8 bits crus), bits 5-4 =
// quais bits anteriores formam o contexto. Os 4 bits baixos ja sao dados.
void Sdd1::init(uint32_t addr) {
    s.src = addr;
    const uint8_t h = next_src();
    static constexpr uint8_t kPlanes[4] = {2, 8, 4, 0};
    static constexpr uint16_t kHi[4] = {0x01C0, 0x0180, 0x00C0, 0x0180};
    static constexpr uint16_t kLo[4] = {0x0001, 0x0001, 0x0001, 0x0003};
    s.planes = kPlanes[h >> 6];
    s.hi_ctx = kHi[(h >> 4) & 3];
    s.lo_ctx = kLo[(h >> 4) & 3];
    s.input = (uint32_t(h) << 11) | (uint32_t(next_src()) << 3);
    s.valid_bits = 5;
    for (auto& c : s.bit_ctr) c = 0;
    for (auto& p : s.prev_bits) p = 0;
    for (auto& c : s.ctx_state) c = 0;
    for (auto& c : s.ctx_mps) c = 0;
    s.plane = s.yloc = s.raw = 0;
}

// Le um codigo de Golomb de ordem `size`: 0 = sequencia de 2^size MPS sem
// LPS (marcada com o bit 7); 1 seguido de size bits = sequencia curta que
// termina em LPS.
uint8_t Sdd1::codeword(unsigned size) {
    if (s.valid_bits == 0) {
        s.input |= next_src();
        s.valid_bits = 8;
    }
    s.input = (s.input << 1) & 0xFFFF;
    s.valid_bits--;
    if (!(s.input & 0x8000)) return uint8_t(0x80 + (1u << size));
    const unsigned t = ((s.input >> 8) & 0x7F) | (0x7Fu >> size);
    s.input = (s.input << size) & 0xFFFF;
    s.valid_bits -= int32_t(size);
    if (s.valid_bits < 0) {
        s.input = (s.input | (uint32_t(next_src()) << -s.valid_bits)) & 0xFFFF;
        s.valid_bits += 8;
    }
    return kRuns[t];
}

uint8_t Sdd1::prob_bit(unsigned ctx) {
    const uint8_t state = s.ctx_state[ctx];
    const uint8_t size = kCodeSize[state];
    uint8_t& ctr = s.bit_ctr[size];
    if (!(ctr & 0x7F)) ctr = codeword(size);
    uint8_t bit = s.ctx_mps[ctx];
    ctr--;
    if (ctr == 0x00) {
        s.ctx_state[ctx] = kLpsNext[state];
        bit ^= 1;
        if (state < 2) s.ctx_mps[ctx] = bit;
    } else if (ctr == 0x80) {
        s.ctx_state[ctx] = kMpsNext[state];
    }
    return bit;
}

void Sdd1::get_bit(unsigned plane) {
    uint16_t& prev = s.prev_bits[plane];
    const unsigned ctx = ((plane & 1) << 4) | ((prev & s.hi_ctx) >> 5) | (prev & s.lo_ctx);
    const uint8_t bit = prob_bit(ctx);
    prev = uint16_t((prev << 1) | bit);
    if (s.planes == 0) s.raw = uint8_t((s.raw >> 1) | (bit << 7));
}

// Um byte de saida: nos modos de bitplane os pares de planos saem
// intercalados por linha (como os tiles do PPU), 8 linhas por par.
uint8_t Sdd1::dma_byte() {
    if (s.planes == 0) {
        for (unsigned p = 0; p < 8; ++p) get_bit(p);
        return s.raw;
    }
    if (!(s.plane & 1)) {
        for (unsigned i = 0; i < 8; ++i) {
            get_bit(s.plane);
            get_bit(s.plane + 1u);
        }
        const uint8_t v = uint8_t(s.prev_bits[s.plane]);
        s.plane++;
        return v;
    }
    const uint8_t v = uint8_t(s.prev_bits[s.plane]);
    s.plane--;
    if (++s.yloc == 8) {
        s.yloc = 0;
        s.plane = uint8_t((s.plane + 2) & (s.planes - 1));
    }
    return v;
}

} // namespace playtendo::atlas
