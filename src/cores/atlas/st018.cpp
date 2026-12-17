#include "st018.hpp"

namespace playtendo::atlas {

namespace {
constexpr int64_t kChipHz = 21440000;  // oscilador de 21,44 MHz da placa

uint32_t word_at(const std::vector<uint8_t>& m, uint32_t off) {
    off &= uint32_t(m.size() - 1) & ~3u;
    return m[off] | (m[off + 1] << 8) | (m[off + 2] << 16) | (uint32_t(m[off + 3]) << 24);
}
} // namespace

// Firmware: 128 KB de programa seguidos de 32 KB de dados, little endian.
bool St018::load(std::span<const uint8_t> fw) {
    loaded_ = false;
    if (fw.size() < 0x28000) return false;
    prog_.assign(fw.begin(), fw.begin() + 0x20000);
    data_.assign(fw.begin() + 0x20000, fw.begin() + 0x28000);
    loaded_ = true;
    return true;
}

void St018::power() {
    s = St018State{};
    cpu.reset();
    s.running = 1;
}

void St018::run(uint32_t master_delta, int64_t master_hz) {
    if (!s.running) {
        s.debt = 0;
        return;
    }
    s.debt += int64_t(master_delta) * kChipHz;
    while (s.debt > 0) s.debt -= int64_t(cpu.step()) * master_hz;
}

// ---------------------------------------------------------------- lado ARM

uint32_t St018::arm_read(uint32_t addr, bool byte) {
    const uint32_t region = addr >> 29;
    uint32_t w = 0;
    switch (region) {
    case 0: w = word_at(prog_, addr); break;
    case 2:  // E/S
        switch (addr & 0xFF) {
        case 0x10:
            s.stat &= uint8_t(~kFromSnes);
            w = s.from_snes;
            break;
        case 0x20: w = status(); break;
        default: break;
        }
        return w;  // registradores de 8 bits
    case 5: {
        // ROM de dados: barramento de 8 bits, os jogos so leem bytes.
        const uint8_t b = data_[addr & 0x7FFF];
        return byte ? b : uint32_t(b) * 0x01010101u;
    }
    case 7: {
        const uint32_t o = addr & 0x3FFC;
        w = s.ram[o] | (s.ram[o + 1] << 8) | (s.ram[o + 2] << 16) | (uint32_t(s.ram[o + 3]) << 24);
        break;
    }
    default: return 0;
    }
    return byte ? uint8_t(w >> ((addr & 3) * 8)) : w;
}

void St018::arm_write(uint32_t addr, uint32_t v, bool byte) {
    switch (addr >> 29) {
    case 2:
        switch (addr & 0xFF) {
        case 0x00:
            s.to_snes = uint8_t(v);
            s.stat |= kToSnes;
            break;
        case 0x10: s.stat |= kFlag; break;
        default: break;  // $20-$2C: configuracao sem efeito conhecido
        }
        break;
    case 7:
        if (byte) {
            s.ram[addr & 0x3FFF] = uint8_t(v);
        } else {
            const uint32_t o = addr & 0x3FFC;
            for (int i = 0; i < 4; ++i) s.ram[o + i] = uint8_t(v >> (i * 8));
        }
        break;
    default: break;
    }
}

// ---------------------------------------------------------------- lado SNES

uint8_t St018::peek(uint16_t a) const {
    switch (a & 0xFF) {
    case 0x00: return s.to_snes;
    case 0x04: return status();
    default: return 0;
    }
}

uint8_t St018::read(uint16_t a) {
    switch (a & 0xFF) {
    case 0x00:
        s.stat &= uint8_t(~kToSnes);
        return s.to_snes;
    case 0x02:
        s.stat &= uint8_t(~kFlag);
        return 0;
    case 0x04: return status();
    default: return 0;
    }
}

void St018::write(uint16_t a, uint8_t v) {
    switch (a & 0xFF) {
    case 0x02:
        s.from_snes = v;
        s.stat |= kFromSnes;
        break;
    case 0x04:
        // 00h = roda, 01h = reset mantido, FFh = reset e volta a rodar.
        if (v & 1) {
            cpu.reset();
            s.stat = 0;
            s.running = v == 0xFF;
        } else {
            s.running = 1;
        }
        break;
    default: break;
    }
}

} // namespace playtendo::atlas
