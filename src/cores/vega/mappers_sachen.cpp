// Vega: placas da Sachen.
//  - 8259 A/B/C/D (141, 138, 139, 137): registros por indice em $4100 e
//    dado em $4101 (mascara $C101), PRG de 32 KB e CHR em blocos de 2 KB que
//    cada variante liga deslocada de 0, 1 ou 2 linhas de endereco.
//  - 74LS374N (150 e 243): oito registros de 3 bits legiveis, PRG de 32 KB,
//    CHR de 8 KB montada de bits espalhados.
//  - SA-NROM (143): NROM com leitura de protecao em $4100.
//  - SA-72007 (145): CHR de 8 KB pelo bit 7 de $4100.
//  - SA-0037 (148): trava em $8000 com conflito de barramento.
// Escrito a partir das descricoes de hardware das placas.
#include "mapper_util.hpp"

namespace playtendo::vega {
namespace {

bool is_index(uint16_t addr) { return (addr & 0xC101) == 0x4100; }
bool is_data(uint16_t addr) { return (addr & 0xC101) == 0x4101; }

struct SachenRegs {
    uint8_t index = 0;
    uint8_t regs[8] = {};
};

// ---------------------------------------------------------------- 8259
class Sachen8259 final : public MapperWith<SachenRegs> {
public:
    Sachen8259(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        switch (info_.mapper) {
        case 141: shift_ = 1; break;
        case 139: shift_ = 2; break;
        default: shift_ = 0; break;  // 138; o 137 tem banco proprio
        }
        update();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (is_index(addr)) s_.index = v & 7;
        else if (is_data(addr)) {
            s_.regs[s_.index] = v & 7;
            update();
        } else {
            Mapper::cpu_write(addr, v);
        }
    }
    void reset(bool) override {
        s_ = SachenRegs{};
        update();
    }

private:
    void set_nt(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
        base_.nt_page[0] = a;
        base_.nt_page[1] = b;
        base_.nt_page[2] = c;
        base_.nt_page[3] = d;
    }
    void update() {
        const uint8_t* r = s_.regs;
        const bool simple = r[7] & 1;
        set_prg32(r[5] & 7);
        const int mm = (r[7] >> 1) & 3;
        const bool d = info_.mapper == 137;
        if (simple) {
            set_mirroring(d ? Mirroring::Horizontal : Mirroring::Vertical);
        } else {
            switch (mm) {
            case 0: set_mirroring(d ? Mirroring::Horizontal : Mirroring::Vertical); break;
            case 1: set_mirroring(d ? Mirroring::Vertical : Mirroring::Horizontal); break;
            case 2: set_nt(0, 1, 1, 1); break;
            default: set_mirroring(Mirroring::SingleA); break;
            }
        }
        if (chr_is_ram_) {  // Q-Boy: 8 KB de CHR RAM sem banco
            set_chr8(0);
            return;
        }
        if (d) {
            // 8259D: quatro janelas de 1 KB em $0000-$0FFF; bits altos de
            // R4 e R6; $1000-$1FFF fixo nos ultimos 4 KB.
            const int lo[4] = {r[0], r[simple ? 0 : 1], r[simple ? 0 : 2], r[simple ? 0 : 3]};
            set_chr1(0, lo[0]);
            set_chr1(1, ((r[4] & 1) << 4) | lo[1]);
            set_chr1(2, ((r[4] & 2) << 3) | lo[2]);
            set_chr1(3, ((r[4] & 4) << 2) | ((r[6] & 1) << 3) | lo[3]);
            set_chr4(1, -1);
            return;
        }
        // A/B/C: bloco de 6 bits (R4 em cima, Rn embaixo) em CHR A[16+s:11+s];
        // as s linhas de baixo vem direto do endereco da PPU.
        const int win_bits = 11 + shift_;
        for (int k = 0; k < 8; ++k) {
            const int reg = simple ? 0 : (k >> 1);
            const int block = (r[4] << 3) | r[reg];
            const unsigned addr = (unsigned(block) << win_bits) | (unsigned(k * 1024) & ((1u << win_bits) - 1));
            set_chr1(k, int(addr >> 10));
        }
    }
    int shift_ = 0;
};

// ---------------------------------------------------------------- 74LS374N (150, 243)
class Sachen374 final : public MapperWith<SachenRegs> {
public:
    Sachen374(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        update();
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (is_data(addr)) return uint8_t((open_bus & 0xF8) | (s_.regs[s_.index] & 7));
        return Mapper::cpu_read(addr, open_bus);
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (is_index(addr)) s_.index = v & 7;
        else if (is_data(addr)) {
            s_.regs[s_.index] = v & 7;
            update();
        } else {
            Mapper::cpu_write(addr, v);
        }
    }
    void reset(bool) override {
        s_ = SachenRegs{};
        update();
    }

private:
    void update() {
        const uint8_t* r = s_.regs;
        set_prg32(r[5] & 3);
        // 243 (SA-020A): conferido nos dois jogos da placa (Honey Peach e
        // Poker III), A13 vem de R4, A15-A14 de R6 e A16 de R2.
        if (info_.mapper == 243) set_chr8((r[4] & 1) | ((r[6] & 3) << 1) | ((r[2] & 1) << 3));
        else set_chr8(((r[4] & 1) << 2) | (r[6] & 3));
        switch ((r[7] >> 1) & 3) {
        case 0:
            base_.nt_page[0] = base_.nt_page[1] = base_.nt_page[2] = 0;
            base_.nt_page[3] = 1;
            break;
        case 1: set_mirroring(Mirroring::Horizontal); break;
        case 2: set_mirroring(Mirroring::Vertical); break;
        default: set_mirroring(Mirroring::SingleB); break;
        }
    }
};

// ---------------------------------------------------------------- 143: SA-NROM
// Leitura em A = 010x xxx1 xxDD DDDD devolve os 6 bits de baixo do endereco
// invertidos (bits 7-6 de open bus).
class SaNrom final : public Mapper {
public:
    using Mapper::Mapper;
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if ((addr & 0xE100) == 0x4100) return uint8_t((open_bus & 0xC0) | (~addr & 0x3F));
        return Mapper::cpu_read(addr, open_bus);
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }
};

// ---------------------------------------------------------------- 145: SA-72007
class Sa72007 final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if ((addr & 0xE100) == 0x4100) set_chr8(v >> 7);
        else Mapper::cpu_write(addr, v);
    }
};

// ---------------------------------------------------------------- 148: SA-0037 / Tengen 800008
class Sa0037 final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        v &= Mapper::cpu_read(addr, 0xFF);
        set_prg32((v >> 3) & 1);
        set_chr8(v & 7);
    }
};

} // namespace

std::unique_ptr<Mapper> create_mapper_sachen(const CartInfo& info, std::span<const uint8_t> prg,
                                             std::span<const uint8_t> chr) {
    switch (info.mapper) {
    case 137: case 138: case 139: case 141: return std::make_unique<Sachen8259>(info, prg, chr);
    case 150: case 243: return std::make_unique<Sachen374>(info, prg, chr);
    case 143: return std::make_unique<SaNrom>(info, prg, chr);
    case 145: return std::make_unique<Sa72007>(info, prg, chr);
    case 148: return std::make_unique<Sa0037>(info, prg, chr);
    default: return nullptr;
    }
}

} // namespace playtendo::vega
