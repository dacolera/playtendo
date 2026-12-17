#include "dsp.hpp"

#include <cstring>

namespace playtendo::atlas {

void Dsp::power() {
    std::memset(s.regs, 0, sizeof s.regs);
    s.phase = 0;
    reset();
}

void Dsp::reset() {
    s.regs[0x6C] = 0xE0;  // FLG: reset suave, mudo, eco desligado
}

void Dsp::write(uint8_t addr, uint8_t value) {
    addr &= 0x7F;
    if (addr == 0x7C) value = 0;  // escrever em ENDX zera todos os bits
    s.regs[addr] = value;
}

void Dsp::clock() {
    s.phase = (s.phase + 1) & 31;
}

} // namespace playtendo::atlas
