// Fuzzing da unidade vetorial do RSP: o caminho SIMD tem que bater bit a bit
// com a implementacao escalar de referencia em operacoes e estados aleatorios.
#include <cstdio>
#include <cstring>

#include "cores/pandora/rsp.hpp"

namespace playtendo::pandora {

struct RspTestAccess {
    static void simd(Rsp& r, uint32_t op) { r.vector_op(op); }
    static void ref(Rsp& r, uint32_t op) { r.vector_op_scalar(op); }
};

} // namespace playtendo::pandora

namespace {

using namespace playtendo::pandora;

struct NullBus final : RspBus {
    uint8_t mem[0x2000] = {};
    uint8_t* sp_mem() override { return mem; }
    uint32_t rsp_cop0_read(int) override { return 0; }
    void rsp_cop0_write(int, uint32_t) override {}
    void rsp_break() override {}
};

uint64_t g_rng = 0x9E3779B97F4A7C15ull;
uint64_t next() {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return g_rng;
}

// Valores com mais chance de cair nas bordas (saturacao, sinal, zero).
uint16_t value() {
    static const uint16_t edge[] = {0, 1, 2, 0x7FFF, 0x8000, 0x8001, 0xFFFF, 0xFFFE, 0x4000, 0xC000, 0x00FF, 0xFF00};
    const uint64_t r = next();
    if ((r & 3) == 0) return edge[(r >> 2) % (sizeof edge / sizeof edge[0])];
    return uint16_t(r >> 16);
}

void randomize(RspState& s) {
    for (auto& v : s.vr)
        for (auto& x : v) x = value();
    for (int i = 0; i < 8; ++i) {
        s.acc_l[i] = value();
        s.acc_m[i] = value();
        s.acc_h[i] = value();
    }
    s.vco = uint16_t(next());
    s.vcc = uint16_t(next());
    s.vce = uint8_t(next());
    s.divin = value();
    s.divout = value();
    s.dph = uint8_t(next() & 1);
}

} // namespace

int main() {
    NullBus bus_a, bus_b;
    Rsp a(bus_a), b(bus_b);
    a.power_on();
    b.power_on();
    long fails = 0;
    const long kIters = 4000000;
    for (long it = 0; it < kIters; ++it) {
        randomize(a.s);
        b.s = a.s;
        // COP2 com bit 25 (operacao vetorial): e, vt, vs, vd e funcao aleatorios.
        const uint32_t op = 0x4A000000u | (uint32_t(next()) & 0x01FFFFFFu);
        RspTestAccess::simd(a, op);
        RspTestAccess::ref(b, op);
        if (std::memcmp(&a.s, &b.s, sizeof a.s) != 0) {
            if (++fails <= 10) std::printf("diferenca: op=%08X funcao=%02X\n", op, op & 0x3F);
        }
    }
    std::printf("%ld de %ld operacoes diferentes\n", fails, kIters);
    return fails ? 1 : 0;
}
