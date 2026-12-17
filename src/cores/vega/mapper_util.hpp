#pragma once
// Vega: utilitarios compartilhados pelos arquivos de mappers.
#include <cstring>

#include "cart.hpp"
#include "pod_state.hpp"

namespace playtendo::vega {

// Mapper com estado proprio numa struct POD (serializada com memcpy).
template <class S>
class MapperWith : public Mapper {
    static_assert(kPodStateOk<S>, "estado de mapper com padding: declare o padding explicitamente (pod_state.hpp)");

public:
    using Mapper::Mapper;

protected:
    size_t extra_size() const override { return sizeof(S); }
    void save_extra(uint8_t* out) const override { std::memcpy(out, &s_, sizeof(S)); }
    void load_extra(const uint8_t* in) override { std::memcpy(&s_, in, sizeof(S)); }
    S s_{};
};

// Filtro de A12 da PPU (MMC3 e clones): a borda de subida so conta se A12
// ficou baixo por pelo menos 3 ciclos de M2.
struct A12Watch {
    uint8_t level = 0;
    uint8_t pad_[7] = {};
    uint64_t low_since = 0;
    bool rise(uint16_t addr, uint64_t cycle) {
        const uint8_t a12 = (addr & 0x1000) ? 1 : 0;
        bool edge = false;
        if (a12 && !level) edge = cycle - low_since >= 4;
        else if (!a12 && level) low_since = cycle;
        level = a12;
        return edge;
    }
};

// IRQ dos VRC4, VRC6 e VRC7: contador de 8 bits com prescaler de scanline
// (341 dots = 113,667 ciclos de CPU, contado de 3 em 3) ou por ciclo.
struct VrcIrq {
    uint8_t latch = 0, counter = 0, enabled = 0, enable_after_ack = 0, cycle_mode = 0, flag = 0;
    int16_t prescaler = 341;
    void write_latch_lo(uint8_t v) { latch = uint8_t((latch & 0xF0) | (v & 0x0F)); }
    void write_latch_hi(uint8_t v) { latch = uint8_t((latch & 0x0F) | ((v & 0x0F) << 4)); }
    void write_control(uint8_t v) {
        enable_after_ack = v & 1;
        enabled = (v >> 1) & 1;
        cycle_mode = (v >> 2) & 1;
        if (enabled) {
            counter = latch;
            prescaler = 341;
        }
        flag = 0;
    }
    void ack() {
        flag = 0;
        enabled = enable_after_ack;
    }
    void cpu_cycle() {
        if (!enabled) return;
        if (!cycle_mode) {
            prescaler = int16_t(prescaler - 3);
            if (prescaler > 0) return;
            prescaler = int16_t(prescaler + 341);
        }
        if (counter == 0xFF) {
            counter = latch;
            flag = 1;
        } else {
            counter++;
        }
    }
};

std::unique_ptr<Mapper> create_mmc5(const CartInfo& info, std::span<const uint8_t> prg, std::span<const uint8_t> chr);

std::unique_ptr<Mapper> create_mapper_extra(const CartInfo& info, std::span<const uint8_t> prg,
                                            std::span<const uint8_t> chr);
std::unique_ptr<Mapper> create_mapper_jy(const CartInfo& info, std::span<const uint8_t> prg,
                                         std::span<const uint8_t> chr);
std::unique_ptr<Mapper> create_mapper_sachen(const CartInfo& info, std::span<const uint8_t> prg,
                                             std::span<const uint8_t> chr);
std::unique_ptr<Mapper> create_mapper_more(const CartInfo& info, std::span<const uint8_t> prg,
                                           std::span<const uint8_t> chr);

} // namespace playtendo::vega
