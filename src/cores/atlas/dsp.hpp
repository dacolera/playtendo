#pragma once
// Atlas: S-DSP (oito vozes BRR, envelopes, eco e mixagem). Gera uma amostra
// estereo a cada 32 ciclos do SMP (32 kHz).
#include <cstdint>
#include <type_traits>

namespace playtendo::atlas {

struct DspState {
    uint8_t regs[128];
    uint32_t phase = 0;   // ciclo do SMP dentro da amostra (0-31)
};
static_assert(std::has_unique_object_representations_v<DspState>);

class Dsp {
public:
    void power();
    void reset();
    uint8_t read(uint8_t addr) const { return s.regs[addr & 0x7F]; }
    void write(uint8_t addr, uint8_t value);
    void clock();

    DspState s{};
};

} // namespace playtendo::atlas
