#include "obc1.hpp"

namespace playtendo::atlas {

uint8_t Obc1::read(uint16_t a) const {
    if (sram_.empty()) return 0;
    const uint32_t off = a - 0x6000u;
    switch (off) {
    case 0x1FF0: case 0x1FF1: case 0x1FF2: case 0x1FF3: return at(base() + index() * 4 + (off & 3));
    // A leitura devolve o byte inteiro da tabela alta, sem isolar os 2 bits.
    case 0x1FF4: return at(base() + 0x200 + (index() >> 2));
    default: return at(off);
    }
}

void Obc1::write(uint16_t a, uint8_t v) {
    if (sram_.empty()) return;
    const uint32_t off = a - 0x6000u;
    switch (off) {
    case 0x1FF0: case 0x1FF1: case 0x1FF2: case 0x1FF3: at(base() + index() * 4 + (off & 3)) = v; break;
    case 0x1FF4: {
        uint8_t& b = at(base() + 0x200 + (index() >> 2));
        const unsigned sh = (index() & 3) * 2;
        b = uint8_t((b & ~(3u << sh)) | ((v & 3u) << sh));
        break;
    }
    default: at(off) = v; break;
    }
}

} // namespace playtendo::atlas
