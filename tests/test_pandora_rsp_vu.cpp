// Fuzzing da unidade vetorial do RSP: o caminho SIMD tem que bater bit a bit
// com a implementacao escalar de referencia em operacoes e estados aleatorios.
#include <algorithm>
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

    // Recompilador: o mesmo programa de operacoes vetoriais aleatorias (com
    // algumas escalares no meio) no JIT e no interpretador, estado inteiro igual.
    long jit_fails = 0, jit_runs = 0;
    const long kProgs = 20000;
    for (long it = 0; it < kProgs; ++it) {
        uint32_t prog[34];
        for (int k = 0; k < 32; ++k) {
            const uint64_t r = next();
            if ((r & 15) == 1) {
                // BEQ/BNE curto para a frente: com limite curto o par nao cabe,
                // o interpretador faz o desvio e o JIT entra no delay slot.
                const uint32_t rs = uint32_t(r >> 8) & 3, rt = uint32_t(r >> 12) & 3, off = 1 + uint32_t(r >> 16) % 4;
                prog[k] = ((r & 16) ? 0x14000000u : 0x10000000u) | (rs << 21) | (rt << 16) | off;
            } else if ((r & 7) == 0) prog[k] = 0x24000000u | (uint32_t(r >> 8) & 0x03FFFFFFu & ~(31u << 16)) | ((1u + uint32_t(r >> 40) % 31) << 16);
            else prog[k] = 0x4A000000u | (uint32_t(r >> 8) & 0x01FFFFFFu);
        }
        // Metade termina em BREAK; a outra volta ao comeco (J 0 e NOP), e o
        // bloco encadeia nele mesmo.
        prog[32] = (it & 2) ? 0x08000000u : 0x0000000Du;
        prog[33] = 0;
        for (int k = 0; k < 34; ++k) {
            const uint32_t w = prog[k];
            const uint8_t be[4] = {uint8_t(w >> 24), uint8_t(w >> 16), uint8_t(w >> 8), uint8_t(w)};
            std::memcpy(bus_a.mem + 0x1000 + 4 * k, be, 4);
            std::memcpy(bus_b.mem + 0x1000 + 4 * k, be, 4);
        }
        a.power_on();
        b.power_on();
        randomize(a.s);
        for (auto& g : a.s.gpr) g = uint32_t(next());
        a.s.gpr[0] = 0;
        a.set_pc(0);
        b.s = a.s;
        uint32_t ca = 0;
        for (int guard = 0; guard < 256 && a.s.pc < 34 * 4 && ca < 200; ++guard) {
            // Limites curtos as vezes: o bloco sai no meio (acumulador nos
            // registros do recompilador tem que voltar para a memoria).
            const uint32_t lim = (it & 1) ? 1 + uint32_t(next() % 12) : 200 - ca;
            const uint32_t c = a.run_jit(std::min(lim, 200 - ca));
            if (!c) {
                ca += a.step();
                continue;
            }
            ca += c;
            ++jit_runs;
        }
        uint32_t cb = 0;
        for (int guard = 0; guard < 400 && cb < ca; ++guard) cb += b.step();
        if (cb != ca || std::memcmp(&a.s, &b.s, sizeof a.s) != 0) {
            if (++jit_fails <= 10) {
                std::printf("jit diferente: programa %ld (ciclos %u x %u)\n", it, ca, cb);
                const auto* pa = reinterpret_cast<const uint8_t*>(&a.s);
                const auto* pb = reinterpret_cast<const uint8_t*>(&b.s);
                for (size_t i = 0; i < sizeof a.s; ++i)
                    if (pa[i] != pb[i]) {
                        std::printf("  primeiro byte diferente em %zu\n", i);
                        break;
                    }
            }
        }
    }
    std::printf("jit: %ld de %ld programas diferentes (%ld entradas no JIT)\n", jit_fails, kProgs, jit_runs);
    return fails || jit_fails || !jit_runs ? 1 : 0;
}
