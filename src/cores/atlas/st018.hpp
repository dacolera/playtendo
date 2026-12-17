#pragma once
// Atlas: Seta ST018, uma CPU ARM com firmware proprio (128 KB de programa e
// 32 KB de dados, fornecidos pelo frontend) e 16 KB de RAM. Conversa com a
// CPU principal por um registrador de 8 bits em cada sentido, com flags de
// dado presente.
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

#include "arm.hpp"

namespace playtendo::atlas {

struct St018State {
    int64_t debt = 0;
    uint8_t to_snes = 0, from_snes = 0, stat = 0, running = 0, pad_[4] = {};
    uint8_t ram[0x4000] = {};
};
static_assert(std::is_trivially_copyable_v<St018State> && std::has_unique_object_representations_v<St018State>);

class St018 : private ArmBus {
public:
    St018() : cpu(*this) {}

    bool load(std::span<const uint8_t> fw);
    bool loaded() const { return loaded_; }
    void power();
    void run(uint32_t master_delta, int64_t master_hz);

    // Portas do lado SNES: a = 0x3800-0x38FF.
    uint8_t read(uint16_t a);
    uint8_t peek(uint16_t a) const;
    void write(uint16_t a, uint8_t v);

    // Bits de STAT.
    enum : uint8_t { kToSnes = 0x01, kFlag = 0x04, kFromSnes = 0x08, kReady = 0x80 };

    Arm cpu;
    St018State s;

private:
    uint32_t arm_read(uint32_t addr, bool byte) override;
    void arm_write(uint32_t addr, uint32_t v, bool byte) override;
    uint8_t status() const { return uint8_t(s.stat | (s.running ? kReady : 0)); }

    std::vector<uint8_t> prog_, data_;
    bool loaded_ = false;
};

} // namespace playtendo::atlas
