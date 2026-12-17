#pragma once
// Atlas: coprocessador SuperFX (GSU, Mario Chip). Processador RISC de 16
// registradores de 16 bits, com pipeline de um byte (o byte depois de um
// salto e executado antes do destino), prefixos ALT/FROM/TO/WITH, cache de
// codigo de 512 bytes, buffer de leitura de ROM via R14 e escrita de pixels
// em tiles planares na RAM do cartucho.
//
// O tempo e contado em clocks mestre: um ciclo da GSU gasta 2 clocks a
// 10,74 MHz ou 1 clock a 21,4 MHz (CLSR). O core chama run() a cada avanco
// do relogio da CPU principal.
#include <cstdint>
#include <type_traits>
#include <vector>

namespace playtendo::atlas {

struct GsuState {
    uint64_t clock = 0;          // clocks mestre ja gastos pela GSU
    uint32_t cache_valid = 0;    // um bit por linha de 16 bytes
    uint16_t r[16] = {};
    uint16_t sfr = 0, cbr = 0, ramaddr = 0;
    uint8_t pbr = 0, rombr = 0, rambr = 0, scbr = 0, scmr = 0, colr = 0, por = 0, bramr = 0;
    uint8_t cfgr = 0, clsr = 0, pipe = 0x01, rombuf = 0, latch = 0;
    uint8_t sreg = 0, dreg = 0, r15_written = 0;
    uint8_t pad_[6] = {};
};
static_assert(std::is_trivially_copyable_v<GsuState> && std::has_unique_object_representations_v<GsuState>);

class Gsu {
public:
    // rom e ram pertencem ao core; ram e a RAM do cartucho (bateria em alguns).
    Gsu(const std::vector<uint8_t>& rom, std::vector<uint8_t>& ram) : rom_(rom), ram_(ram) {}

    void power(uint8_t version);
    void run(uint64_t target);

    // Acessos da CPU principal (registradores, cache, RAM e ROM).
    uint8_t snes_read(uint32_t addr, uint8_t mdr);
    void snes_write(uint32_t addr, uint8_t value);
    uint8_t snes_peek(uint32_t addr, uint8_t mdr);
    bool snes_irq() const { return (s.sfr & kIrq) && !(s.cfgr & 0x80); }

    GsuState s;
    uint8_t cache[0x200] = {};

private:
    enum : uint16_t {
        kZ = 0x0002, kCy = 0x0004, kS = 0x0008, kOv = 0x0010, kGo = 0x0020, kR = 0x0040,
        kAlt1 = 0x0100, kAlt2 = 0x0200, kB = 0x1000, kIrq = 0x8000
    };

    void tick(unsigned cycles) { s.clock += uint64_t(cycles) * ((s.clsr & 1) ? 1u : 2u); }
    unsigned mem_cycles() const { return (s.clsr & 1) ? 5u : 3u; }

    uint8_t bus_read(uint8_t bank, uint16_t addr) const;
    uint8_t ram_read(uint16_t addr) const;
    void ram_write(uint16_t addr, uint8_t v);
    uint32_t ram_offset(uint32_t addr) const;
    uint8_t fetch();
    uint8_t imm();
    void flush_cache() { s.cache_valid = 0; }

    void step();
    void exec(uint8_t op);
    void reset_prefix();
    uint16_t sr() const { return s.r[s.sreg]; }
    void set_dr(uint16_t v) { set_reg(s.dreg, v); }
    void set_reg(unsigned n, uint16_t v);
    void flags_sz(uint16_t v);
    void branch(bool cond);
    uint8_t color_rule(uint8_t src) const;
    unsigned bpp() const;
    uint32_t pixel_addr(uint8_t x, uint8_t y) const;
    void plot();
    uint8_t rpix();

    const std::vector<uint8_t>& rom_;
    std::vector<uint8_t>& ram_;
    uint8_t version_ = 4;
};

} // namespace playtendo::atlas
