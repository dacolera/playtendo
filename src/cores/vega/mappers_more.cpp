// Vega: mais mappers (FFE, CPROM, NTDEC 2722, Sunsoft-3, VRC3, Active
// Enterprises). Cada um segue a descricao do hardware da placa.
#include "mapper_util.hpp"

namespace playtendo::vega {
namespace {

constexpr Mirroring kMirVHAB[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA,
                                   Mirroring::SingleB};

// 8: FFE F3xxx. Um registro: CHR de 8 KB nos bits 0-2, PRG de 16 KB nos bits 3-7.
class Ffe8 final : public Mapper {
public:
    Ffe8(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_prg16(0, 0);
        set_prg16(1, 1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg16(0, v >> 3);
        set_chr8(v & 7);
    }
};

// 13: CPROM (Videomation). 16 KB de CHR RAM: $0000 fixo no banco 0, $1000 escolhido.
class Cprom final : public Mapper {
public:
    Cprom(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        if (chr_is_ram_ && chr_.size() < 16384) chr_.assign(16384, 0);
        set_chr4(0, 0);
        set_chr4(1, 0);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        v &= cpu_read(addr, 0xFF);  // conflito de barramento
        set_chr4(1, v & 3);
    }
};

// 40: NTDEC 2722 (conversao do SMB2 do Famicom Disk System). $6000 mostra o
// banco 6 da PRG; IRQ depois de 4096 ciclos de CPU.
struct Ntdec2722State { uint16_t counter = 0; uint8_t enabled = 0, flag = 0; };
class Ntdec2722 final : public MapperWith<Ntdec2722State> {
public:
    Ntdec2722(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        set_prg8(0, 4);
        set_prg8(1, 5);
        set_prg8(2, 0);
        set_prg8(3, 7);
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000) return prg_rom_[(6u * 8192u + (addr & 0x1FFF)) % prg_rom_.size()];
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        switch (addr & 0xE000) {
        case 0x8000: s_.enabled = 0; s_.counter = 0; s_.flag = 0; break;
        case 0xA000: s_.enabled = 1; break;
        case 0xE000: set_prg8(2, v & 7); break;
        default: break;
        }
    }
    void cpu_cycle() override {
        if (!s_.enabled) return;
        if (++s_.counter >= 4096) {
            s_.flag = 1;
            s_.enabled = 0;
        }
    }
    bool irq() const override { return s_.flag; }
};

// 67: Sunsoft-3. CHR em 4 bancos de 2 KB, PRG de 16 KB, contador de IRQ de 16
// bits que desce a cada ciclo e dispara ao passar de $0000 para $FFFF.
struct Sunsoft3State { uint16_t counter = 0; uint8_t enabled = 0, flag = 0, toggle = 0, pad_ = 0; };
class Sunsoft3 final : public MapperWith<Sunsoft3State> {
public:
    Sunsoft3(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        set_prg16(1, -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        if (!(addr & 0x0800)) {
            if (addr < 0x8800) s_.flag = 0;  // $8000: reconhece o IRQ
            return;
        }
        switch (addr & 0xF000) {
        case 0x8000: set_chr2(0, v); break;
        case 0x9000: set_chr2(1, v); break;
        case 0xA000: set_chr2(2, v); break;
        case 0xB000: set_chr2(3, v); break;
        case 0xC000:
            if (s_.toggle) s_.counter = uint16_t((s_.counter & 0xFF00) | v);
            else s_.counter = uint16_t((s_.counter & 0x00FF) | (v << 8));
            s_.toggle ^= 1;
            break;
        case 0xD000:
            s_.enabled = (v >> 4) & 1;
            s_.toggle = 0;
            s_.flag = 0;
            break;
        case 0xE000: set_mirroring(kMirVHAB[v & 3]); break;
        case 0xF000: set_prg16(0, v); break;
        }
    }
    void cpu_cycle() override {
        if (!s_.enabled) return;
        if (s_.counter-- == 0) {
            s_.flag = 1;
            s_.enabled = 0;
        }
    }
    bool irq() const override { return s_.flag; }
};

// 73: VRC3 (Salamander). Contador de 16 bits (ou 8 no modo curto) que sobe a
// cada ciclo e, ao estourar, recarrega do latch e pede IRQ.
struct Vrc3State {
    uint16_t latch = 0, counter = 0;
    uint8_t enabled = 0, enable_after_ack = 0, short_mode = 0, flag = 0;
};
class Vrc3 final : public MapperWith<Vrc3State> {
public:
    Vrc3(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        set_prg16(1, -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        const int shift = ((addr >> 12) & 3) * 4;
        switch (addr & 0xF000) {
        case 0x8000: case 0x9000: case 0xA000: case 0xB000:
            s_.latch = uint16_t((s_.latch & ~(0xF << shift)) | ((v & 0xF) << shift));
            break;
        case 0xC000:
            s_.enable_after_ack = v & 1;
            s_.enabled = (v >> 1) & 1;
            s_.short_mode = (v >> 2) & 1;
            if (s_.enabled) s_.counter = s_.latch;
            s_.flag = 0;
            break;
        case 0xD000:
            s_.flag = 0;
            s_.enabled = s_.enable_after_ack;
            break;
        case 0xF000: set_prg16(0, v & 7); break;
        default: break;
        }
    }
    void cpu_cycle() override {
        if (!s_.enabled) return;
        if (s_.short_mode) {
            if ((s_.counter & 0xFF) == 0xFF) {
                s_.counter = uint16_t((s_.counter & 0xFF00) | (s_.latch & 0xFF));
                s_.flag = 1;
            } else {
                s_.counter++;
            }
        } else if (s_.counter == 0xFFFF) {
            s_.counter = s_.latch;
            s_.flag = 1;
        } else {
            s_.counter++;
        }
    }
    bool irq() const override { return s_.flag; }
};

// 228: Active Enterprises (Action 52, Cheetahmen II). O endereco da escrita
// carrega quase tudo: espelhamento (A13), chip de PRG (A12-A11, o chip 3 nao
// existe e responde como o 2), pagina de 16 KB (A10-A6), modo 16/32 KB (A5) e
// os bits altos da CHR (A3-A0); os bits 0-1 do dado completam a CHR.
class Active228 final : public Mapper {
public:
    Active228(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        write(0x8000, 0);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return;
        write(addr, v);
    }
    void reset(bool) override { write(0x8000, 0); }

private:
    void write(uint16_t addr, uint8_t v) {
        int chip = (addr >> 11) & 3;
        if (chip == 3) chip = 2;
        const int page = (chip << 5) | ((addr >> 6) & 0x1F);
        if (addr & 0x20) {
            set_prg16(0, page);
            set_prg16(1, page);
        } else {
            set_prg16(0, page & ~1);
            set_prg16(1, page | 1);
        }
        set_chr8(((addr & 0x0F) << 2) | (v & 3));
        set_mirroring((addr & 0x2000) ? Mirroring::Horizontal : Mirroring::Vertical);
    }
};

} // namespace

std::unique_ptr<Mapper> create_mapper_more(const CartInfo& info, std::span<const uint8_t> prg,
                                           std::span<const uint8_t> chr) {
    switch (info.mapper) {
    case 8: return std::make_unique<Ffe8>(info, prg, chr);
    case 13: return std::make_unique<Cprom>(info, prg, chr);
    case 40: return std::make_unique<Ntdec2722>(info, prg, chr);
    case 67: return std::make_unique<Sunsoft3>(info, prg, chr);
    case 73: return std::make_unique<Vrc3>(info, prg, chr);
    case 228: return std::make_unique<Active228>(info, prg, chr);
    default: return create_mapper_jy(info, prg, chr);
    }
}

} // namespace playtendo::vega
