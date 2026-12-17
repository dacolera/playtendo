#pragma once
// Atlas: S-DD1, o descompressor de dados de Star Ocean e Street Fighter
// Alpha 2. Mapeia a ROM em blocos de 1 MB nos bancos C0-FF e, quando um
// canal de DMA armado em $4800/$4801 le a ROM, entrega os dados
// descomprimidos (codigo de Golomb adaptativo por contexto, 2/4/8
// bitplanes ou 8 bits crus) no lugar dos bytes da ROM.
#include <cstdint>
#include <type_traits>
#include <vector>

namespace playtendo::atlas {

struct Sdd1State {
    uint32_t src = 0;              // proximo byte comprimido (endereco do barramento)
    uint32_t input = 0;
    int32_t valid_bits = 0;
    uint16_t prev_bits[8] = {};
    uint16_t hi_ctx = 0, lo_ctx = 0;
    uint8_t regs[8] = {0, 0, 0, 0, 0, 1, 2, 3};
    uint8_t bit_ctr[8] = {};
    uint8_t ctx_state[32] = {};
    uint8_t ctx_mps[32] = {};
    uint8_t planes = 0, plane = 0, yloc = 0, raw = 0, active = 0, pad_[3] = {};
};
static_assert(std::is_trivially_copyable_v<Sdd1State> && std::has_unique_object_representations_v<Sdd1State>);

class Sdd1 {
public:
    explicit Sdd1(const std::vector<uint8_t>& rom) : rom_(rom) {}

    void power() { s = Sdd1State{}; }
    uint8_t read_reg(uint16_t a) const { return s.regs[a & 7]; }
    void write_reg(uint16_t a, uint8_t v) { s.regs[a & 7] = v; }

    // Endereco do barramento em C0-FF (HiROM, pelos registradores $4804-7)
    // ou em 00-3F/80-BF:8000-FFFF (LoROM linear) para offset na ROM.
    bool rom_offset(uint32_t addr, uint32_t& off) const;
    uint8_t rom_read(uint32_t addr) const;

    // DMA: o canal ch comeca a ler de addr; se estiver armado e o endereco
    // for ROM, as leituras passam a vir do descompressor.
    bool dma_begin(unsigned ch, uint32_t addr);
    uint8_t dma_byte();
    void dma_end(unsigned ch);

    Sdd1State s;

private:
    void init(uint32_t addr);
    void get_bit(unsigned plane);
    uint8_t prob_bit(unsigned ctx);
    uint8_t codeword(unsigned size);
    uint8_t next_src() { return rom_read(s.src++ & 0xFFFFFF); }

    const std::vector<uint8_t>& rom_;
};

} // namespace playtendo::atlas
