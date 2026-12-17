#pragma once
// Atlas: coprocessador SA-1. Uma segunda CPU 65C816 a 10,74 MHz dentro do
// cartucho, com 2 KB de I-RAM, a BW-RAM do cartucho, mapeamento de ROM em
// blocos de 1 MB, DMA, conversao de caracteres, unidade aritmetica, leitura
// de bits de tamanho variavel e um timer H/V.
//
// O tempo do SA-1 e contado em clocks mestre (21,47 MHz): cada ciclo dele
// gasta 2 clocks, e cada acesso a BW-RAM gasta 4 (5,37 MHz). O core chama
// run() a cada avanco do relogio da CPU principal, entao as duas CPUs andam
// intercaladas instrucao a instrucao.
#include <cstdint>
#include <type_traits>
#include <vector>

#include "cpu.hpp"

namespace playtendo::atlas {

struct Sa1State {
    uint64_t clock = 0;          // clocks mestre ja gastos pelo SA-1
    uint64_t mr = 0;             // resultado aritmetico de 40 bits
    uint32_t sda = 0, dda = 0;   // enderecos do DMA
    uint32_t va = 0;             // endereco da leitura de bits variaveis
    uint32_t timer_frac = 0;     // clocks mestre ainda nao convertidos em dots
    uint16_t crv = 0, cnv = 0, civ = 0, snv = 0, siv = 0;
    uint16_t hcnt = 0, vcnt = 0, h = 0, v = 0, hlatch = 0, vlatch = 0;
    uint16_t ma = 0, mb = 0, dtc = 0;
    uint8_t ccnt = 0x20, sie = 0, scnt = 0, cie = 0;
    uint8_t snes_flags = 0;      // SFR bit 7 (IRQ do SA-1) e bit 5 (conversao pronta)
    uint8_t sa1_flags = 0;       // CFR bits 4-7 (NMI, DMA, timer, IRQ do SNES)
    uint8_t tmc = 0, xb[4] = {0, 1, 2, 3};
    uint8_t bmaps = 0, bmap = 0, sbwe = 0, cbwe = 0, bwpa = 0xFF, siwp = 0, ciwp = 0;
    uint8_t dcnt = 0, cdma = 0, bbf = 0, mcnt = 0, vbd = 0, vbit = 0, of = 0, mdr = 0;
    uint8_t brf[16] = {};
    uint8_t cc2_line = 0, cc1_active = 0, nmi_pending = 0, reset_pending = 0;
    uint8_t pad_[6] = {};
};
static_assert(std::is_trivially_copyable_v<Sa1State> && std::has_unique_object_representations_v<Sa1State>);

class Sa1 final : private CpuBus {
public:
    // rom e bwram pertencem ao core; bwram e a RAM de bateria do cartucho.
    Sa1(const std::vector<uint8_t>& rom, std::vector<uint8_t>& bwram) : cpu_(*this), rom_(rom), bwram_(bwram) {}

    void power(bool pal);
    // Executa o SA-1 ate o relogio mestre chegar a target.
    void run(uint64_t target);

    // Acessos da CPU principal ao cartucho (registradores, I-RAM, BW-RAM e
    // ROM). snes_peek nao tem efeito colateral.
    uint8_t snes_read(uint32_t addr, uint8_t mdr);
    void snes_write(uint32_t addr, uint8_t value);
    uint8_t snes_peek(uint32_t addr, uint8_t mdr);
    // Linha de IRQ do SA-1 para a CPU principal.
    bool snes_irq() const {
        return ((s.sie & 0x80) && (s.snes_flags & 0x80)) || ((s.sie & 0x20) && (s.snes_flags & 0x20));
    }

    Sa1State s;
    uint8_t iram[0x800] = {};
    Cpu& cpu() { return cpu_; }
    const Cpu& cpu() const { return cpu_; }

private:
    // CpuBus (lado do SA-1)
    uint8_t read(uint32_t addr) override;
    void write(uint32_t addr, uint8_t value) override;
    void idle() override { tick(2); }
    uint8_t peek(uint32_t addr) override;
    bool nmi_sampled() const override { return s.nmi_pending; }
    bool irq_sampled() const override { return (s.cie & s.sa1_flags & 0xE0) != 0; }
    void nmi_taken() override { s.nmi_pending = 0; }
    bool wake_line() const override { return s.nmi_pending || irq_sampled(); }

    void tick(unsigned clocks);
    void timer_dot();

    uint32_t rom_offset(uint32_t addr) const;
    uint8_t rom_read(uint32_t addr) const;
    uint32_t bw_offset(uint32_t off) const;
    bool bw_writable(uint32_t off) const;
    uint8_t bitmap_read(uint32_t p) const;
    void bitmap_write(uint32_t p, uint8_t v);

    uint8_t io_read(uint16_t a, uint8_t mdr, bool snes);
    void io_write(uint16_t a, uint8_t v, bool snes);
    void normal_dma();
    void math();
    uint16_t vdp() const;
    void vbit_advance();
    unsigned bpp() const;
    void planar_row(uint32_t dst, unsigned row, const uint8_t* px);
    void cc1_tile(uint32_t tile);
    uint8_t cc1_read(uint32_t off);
    void cc2_row(unsigned bank);

    Cpu cpu_;
    const std::vector<uint8_t>& rom_;
    std::vector<uint8_t>& bwram_;
    bool pal_ = false;
};

} // namespace playtendo::atlas
