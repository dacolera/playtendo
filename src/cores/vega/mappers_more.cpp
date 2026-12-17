// Vega: mais mappers (FFE, CPROM, NTDEC 2722, Sunsoft-3, VRC3, Active
// Enterprises). Cada um segue a descricao do hardware da placa.
#include "mapper_util.hpp"

#include <cstring>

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


// ---------------------------------------------------------------- 77: Irem (Napoleon Senki)
// $8000-$FFFF (conflito de barramento): CCCC PPPP. 2 KB de CHR ROM em
// $0000; os 8 KB de RAM da placa cobrem $0800-$1FFF e a nametable de
// $2000-$27FF; $2800-$2FFF fica na CIRAM do console.
struct Irem77State {
    uint8_t ram[8192] = {};
};
class Irem77 final : public MapperWith<Irem77State> {
public:
    Irem77(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        set_prg32(0);
        set_chr2(0, 0);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        v &= Mapper::cpu_read(addr, 0xFF);
        set_prg32(v & 0x0F);
        set_chr2(0, v >> 4);
    }
    uint8_t ppu_read(uint16_t addr) override {
        if (addr < 0x0800) return Mapper::ppu_read(addr);
        if (addr < 0x2000) return s_.ram[2048 + (addr - 0x0800)];
        if (addr < 0x2800) return s_.ram[addr & 0x7FF];
        return ciram_[addr & 0x7FF];
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x0800) return;
        if (addr < 0x2000) s_.ram[2048 + (addr - 0x0800)] = v;
        else if (addr < 0x2800) s_.ram[addr & 0x7FF] = v;
        else ciram_[addr & 0x7FF] = v;
    }
};

// ---------------------------------------------------------------- 144: Color Dreams com D0 so da ROM
// Um resistor em serie no D0 da CPU: no conflito de barramento o bit 0
// vem sempre da ROM.
class ColorDreams144 final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        v = uint8_t(Mapper::cpu_read(addr, 0xFF) & (v | 1));
        set_prg32(v & 3);
        set_chr8(v >> 4);
    }
};

// ---------------------------------------------------------------- 240
// $4020-$5FFF: PPPP CCCC (32 KB de PRG, 8 KB de CHR); WRAM em $6000.
class M240 final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6000) return Mapper::cpu_write(addr, v);
        if (addr < 0x4100) return;
        set_prg32(v >> 4);
        set_chr8(v & 0x0F);
    }
};

// ---------------------------------------------------------------- 241
// BxROM com WRAM e sem conflito de barramento.
class M241 final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg32(v);
    }
};

// ---------------------------------------------------------------- 242
// Trava de endereco em $8000-$FFFF: S (A0), M (A1), PPp (A4-A2), QQ
// (A6-A5, bloco de 128 KB), O (A7), L (A9).
struct M242State {
    uint16_t latch = 0;
};
class M242 final : public MapperWith<M242State> {
public:
    M242(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        update();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        s_.latch = addr;
        update();
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        // Multicarts sem bateria protegem a CHR RAM com O = 1.
        if (addr < 0x2000 && !info_.battery && (s_.latch & 0x80)) return;
        Mapper::ppu_write(addr, v);
    }
    void reset(bool) override {
        s_.latch = 0;
        update();
    }

private:
    void update() {
        const int a = s_.latch;
        const int outer = ((a >> 5) & 3) * 8, inner = (a >> 2) & 7;
        const bool s = a & 1, o = a & 0x80, l = a & 0x200;
        if (!o) {
            set_prg16(0, outer + (s ? (inner & ~1) : inner));
            set_prg16(1, outer + (l ? 7 : 0));
        } else if (!s) {
            set_prg16(0, outer + inner);
            set_prg16(1, outer + inner);
        } else {
            set_prg16(0, outer + (inner & ~1));
            set_prg16(1, outer + (inner | 1));
        }
        set_mirroring((a & 2) ? Mirroring::Horizontal : Mirroring::Vertical);
    }
};

// ---------------------------------------------------------------- 246: G0151-1
// $6000-$6003: bancos de 8 KB; $6004-$6007: bancos de 2 KB de CHR; 2 KB de
// WRAM em $6800-$6FFF. Ler os vetores ($FFE4-$FFE7, $FFEC-$FFEF,
// $FFF4-$FFF7, $FFFC-$FFFF) forca PRG A17 alto.
struct M246State {
    uint8_t prg[4] = {0, 0, 0, 0xFF};
};
class M246 final : public MapperWith<M246State> {
public:
    M246(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        for (int n = 0; n < 4; ++n) set_prg8(n, s_.prg[n]);
        for (int n = 0; n < 4; ++n) set_chr2(n, 0);
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0xFFE0 && (addr & 4)) {
            const size_t banks = prg_rom_.size() / 8192;
            return prg_rom_[(size_t(s_.prg[3] | 0x10) % banks) * 8192 + (addr & 0x1FFF)];
        }
        if (addr >= 0x8000) return Mapper::cpu_read(addr, open_bus);
        if (addr >= 0x6800 && addr < 0x7000 && !prg_ram_.empty()) return prg_ram_[addr & 0x7FF];
        return open_bus;
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6800 && addr < 0x7000) {
            if (!prg_ram_.empty()) prg_ram_[addr & 0x7FF] = v;
            return;
        }
        if (addr < 0x6000 || addr > 0x67FF || (addr & 0x7F8) != 0) return;
        const int r = addr & 7;
        if (r < 4) {
            s_.prg[r] = v & 0x3F;
            set_prg8(r, s_.prg[r]);
        } else {
            set_chr2(r - 4, v);
        }
    }
};

// ---------------------------------------------------------------- 112: Asder
// $8000 escolhe o registro, $A000 grava (0-1: PRG de 8 KB em $8000/$A000,
// 2-3: CHR de 2 KB, 4-7: CHR de 1 KB), $E000 bit 0: espelhamento.
struct M112State {
    uint8_t select = 0;
    uint8_t regs[8] = {};
};
class M112 final : public MapperWith<M112State> {
public:
    M112(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        update();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        switch (addr & 0xE001) {
        case 0x8000: s_.select = v & 7; return;
        case 0xA000: s_.regs[s_.select] = v; break;
        case 0xE000: set_mirroring((v & 1) ? Mirroring::Horizontal : Mirroring::Vertical); return;
        default: return;
        }
        update();
    }

private:
    void update() {
        set_prg8(0, s_.regs[0]);
        set_prg8(1, s_.regs[1]);
        set_prg8(2, -2);
        set_prg8(3, -1);
        set_chr2(0, s_.regs[2] >> 1);
        set_chr2(1, s_.regs[3] >> 1);
        for (int n = 0; n < 4; ++n) set_chr1(4 + n, s_.regs[4 + n]);
    }
};

// ---------------------------------------------------------------- 188: Bandai Karaoke Studio
// $8000-$FFFF (conflito): .LXR BBBB. R = 1: ROM interna (128 KB, primeira
// metade do dump); R = 0: cartucho de expansao (segunda metade; sem ele, open
// bus). $C000 fixo no ultimo banco interno. Leitura de $6000-$7FFF: botoes A
// e B do microfone (0 = apertado) e o ADC de 1 bit.
struct M188State {
    uint8_t open = 0;
};
class M188 final : public MapperWith<M188State> {
public:
    M188(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        set_prg16(0, 0);
        set_prg16(1, 7);
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000) return uint8_t((open_bus & 0xF8) | 0x03);
        if (addr >= 0x8000 && addr < 0xC000 && s_.open) return open_bus;
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return;
        v &= Mapper::cpu_read(addr, 0xFF);
        const bool internal = v & 0x10;
        const bool has_expansion = prg_rom_.size() > 128 * 1024;
        s_.open = !internal && !has_expansion;
        set_prg16(0, internal ? (v & 7) : (8 | (v & 7)));
        set_mirroring((v & 0x20) ? Mirroring::Horizontal : Mirroring::Vertical);
    }
};

// ---------------------------------------------------------------- 225: ET-4310 / K-1010
// Trava de endereco: H (A14) como bit alto, M (A13), O (A12), PRG (A11-A6),
// CHR (A5-A0). 4 x 4 bits de RAM em $5800-$5FFF.
struct M225State {
    uint8_t ram[4] = {};
};
class M225 final : public MapperWith<M225State> {
public:
    M225(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        write(0x8000);
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x5800 && addr < 0x6000) return uint8_t((open_bus & 0xF0) | (s_.ram[addr & 3] & 0x0F));
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x5800 && addr < 0x6000) {
            s_.ram[addr & 3] = v & 0x0F;
            return;
        }
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        write(addr);
    }
    void reset(bool) override { write(0x8000); }

private:
    void write(uint16_t a) {
        const int hi = (a >> 14) & 1;
        const int prg = ((a >> 6) & 0x3F) | (hi << 6);
        set_chr8((a & 0x3F) | (hi << 6));
        if (a & 0x1000) {
            set_prg16(0, prg);
            set_prg16(1, prg);
        } else {
            set_prg32(prg >> 1);
        }
        set_mirroring((a & 0x2000) ? Mirroring::Horizontal : Mirroring::Vertical);
    }
};

// ---------------------------------------------------------------- 42: conversoes de FDS
// $8000: CHR de 8 KB; $E000: PRG de 8 KB em $6000; $E001 bit 3:
// espelhamento; $E002 bit 1: IRQ. $8000-$FFFF fixo nos ultimos 32 KB. A IRQ
// conta M2 num contador de 15 bits e fica ativa com os dois bits altos em 1
// (24576 ciclos apagada, 8192 acesa).
struct M42State {
    uint8_t prg6000 = 0, irq_enabled = 0;
    uint16_t counter = 0;
};
class M42 final : public MapperWith<M42State> {
public:
    M42(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        set_prg32(-1);
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000) {
            const size_t banks = prg_rom_.size() / 8192;
            return prg_rom_[(s_.prg6000 % banks) * 8192 + (addr & 0x1FFF)];
        }
        return Mapper::cpu_read(addr, open_bus);
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return;
        switch (addr & 0xE003) {
        case 0x8000: if (!chr_is_ram_) set_chr8(v & 0x0F); break;
        case 0xE000: s_.prg6000 = v & 0x0F; break;
        case 0xE001: set_mirroring((v & 8) ? Mirroring::Horizontal : Mirroring::Vertical); break;
        case 0xE002:
            s_.irq_enabled = (v >> 1) & 1;
            if (!s_.irq_enabled) s_.counter = 0;
            break;
        default: break;
        }
    }
    void cpu_cycle() override {
        if (s_.irq_enabled) s_.counter = uint16_t((s_.counter + 1) & 0x7FFF);
    }
    bool irq() const override { return s_.irq_enabled && (s_.counter & 0x6000) == 0x6000; }
};


// ---------------------------------------------------------------- 117: Future Media
// $8000-$8002: PRG de 8 KB; $A000-$A007: CHR de 1 KB; $C001 latch da IRQ,
// $C002 reconhece, $C003 recarrega; $D000 bit 0: espelhamento; $E000 bit 0
// liga a IRQ. O contador desce a cada scanline (borda de A12) e para em 0.
struct M117State {
    uint8_t latch = 0, counter = 0, enabled = 0, flag = 0, a12 = 0;
    uint8_t pad_[3] = {};
    uint64_t cycle = 0, a12_low_since = 0;
};
class M117 final : public MapperWith<M117State> {
public:
    M117(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        set_prg8(0, 0);
        set_prg8(1, 1);
        set_prg8(2, -2);
        set_prg8(3, -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        switch (addr & 0xF000) {
        case 0x8000: if ((addr & 0xF) < 3) set_prg8(addr & 3, v); break;
        case 0xA000: if ((addr & 0xF) < 8) set_chr1(addr & 7, v); break;
        case 0xC000:
            switch (addr & 3) {
            case 1: s_.latch = v; break;
            case 2: s_.flag = 0; break;
            case 3: s_.counter = s_.latch; break;
            default: break;
            }
            break;
        case 0xD000: set_mirroring((v & 1) ? Mirroring::Horizontal : Mirroring::Vertical); break;
        case 0xE000:
            s_.enabled = v & 1;
            s_.flag = 0;
            break;
        default: break;
        }
    }
    void cpu_cycle() override { s_.cycle++; }
    bool irq() const override { return s_.flag; }
    uint8_t ppu_read(uint16_t addr) override {
        watch(addr);
        return Mapper::ppu_read(addr);
    }
    void ppu_addr(uint16_t addr) override { watch(addr); }

private:
    void watch(uint16_t addr) {
        A12Watch w;
        w.level = s_.a12;
        w.low_since = s_.a12_low_since;
        if (w.rise(addr, s_.cycle) && s_.counter) {
            if (--s_.counter == 0 && s_.enabled) s_.flag = 1;
        }
        s_.a12 = w.level;
        s_.a12_low_since = w.low_since;
    }
};

// ---------------------------------------------------------------- 190: Zemina (Magic Kid Googoo)
// $8000-$9FFF e $C000-$DFFF: banco de 16 KB em $8000 (A14 entra como bit 3);
// $A000-$BFFF: CHR de 2 KB na janela A1-A0; $C000-$FFFF fixo no banco 0.
class M190 final : public Mapper {
public:
    M190(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_prg16(0, 0);
        set_prg16(1, 0);
        set_mirroring(Mirroring::Vertical);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        if ((addr & 0xE000) == 0xA000) set_chr2(addr & 3, v);
        else if ((addr & 0xA000) == 0x8000) set_prg16(0, (v & 7) | ((addr >> 11) & 8));
    }
};

// ---------------------------------------------------------------- 193: NTDEC TC-112
// $6000: CHR de 4 KB em $0000; $6001/$6002: CHR de 2 KB em $1000/$1800;
// $6003: PRG de 8 KB em $8000 (o resto fixo nos tres ultimos); $6004 bit 0:
// espelhamento. Mascara $E007, sem SRAM.
class M193 final : public Mapper {
public:
    M193(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_prg8(0, 0);
        set_prg8(1, -3);
        set_prg8(2, -2);
        set_prg8(3, -1);
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr < 0x8000) return open_bus;
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x6000 || addr >= 0x8000) return;
        switch (addr & 7) {
        case 0: for (int k = 0; k < 4; ++k) set_chr1(k, (v & 0xFC) + k); break;
        case 1: set_chr1(4, v & 0xFE); set_chr1(5, v | 1); break;
        case 2: set_chr1(6, v & 0xFE); set_chr1(7, v | 1); break;
        case 3: set_prg8(0, v & 0x0F); break;
        case 4: set_mirroring((v & 1) ? Mirroring::Horizontal : Mirroring::Vertical); break;
        default: break;
        }
    }
};


// ---------------------------------------------------------------- 167 (Subor) e 166
// Quatro registros em $8000/$A000/$C000/$E000; o banco de 16 KB e o XOR de
// dois pares (F^f em A19, EDCBA^edcba em A18-A14). MM: 0 UNROM-512 com o
// fixo em $20, 1 reverso com o fixo em $1F, 2-3 NROM-256 com A14 invertido.
// O 166 sao dumps com a ordem errada: fixo $07 no modo 0 e A14 sem inverter.
struct SuborState {
    uint8_t r[4] = {};
};
class Subor final : public MapperWith<SuborState> {
public:
    Subor(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        update();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        s_.r[(addr >> 13) & 3] = v;
        update();
    }

private:
    void update() {
        const int x = (((s_.r[0] ^ s_.r[1]) & 0x10) << 1) | ((s_.r[2] ^ s_.r[3]) & 0x1F);
        const bool old = info_.mapper == 166;
        switch ((s_.r[1] >> 2) & 3) {
        case 0: set_prg16(0, x); set_prg16(1, old ? 0x07 : 0x20); break;
        case 1: set_prg16(0, 0x1F); set_prg16(1, x); break;
        default:
            if (old) { set_prg16(0, x & ~1); set_prg16(1, x | 1); }
            else { set_prg16(0, x | 1); set_prg16(1, x & ~1); }
            break;
        }
        set_mirroring((s_.r[0] & 1) ? Mirroring::Vertical : Mirroring::Horizontal);
    }
};

// ---------------------------------------------------------------- 168: Racermate Challenge 2
// $8000-$BFFF: PPxx CCCC (PRG de 16 KB em $8000, CHR RAM de 4 KB em $1000,
// 64 KB no total). $C000-$FFFF bit 2: 1 reconhece e congela a IRQ em 0, 0
// deixa contar M2; a linha fica ativa enquanto o bit de 1024 estiver em 1.
struct M168State {
    uint8_t frozen = 1;
    uint8_t locked = 1;  // RAM com bateria (bancos fisicos 8-15) protegida ao ligar
    uint16_t counter = 0;
};
class M168 final : public MapperWith<M168State> {
public:
    M168(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        if (chr_is_ram_ && chr_.size() < 65536) chr_.assign(65536, 0);
        set_prg16(0, 0);
        set_prg16(1, -1);
        set_chr4(0, 0);
        set_chr4(1, 0);
        set_mirroring(Mirroring::Vertical);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return;
        if (addr < 0xC000) {
            set_prg16(0, v >> 6);
            set_chr4(1, 0x0F - (v & 0x0F));  // placa usa o complemento do registro
            return;
        }
        const uint8_t bit = (v >> 2) & 1;
        if (s_.frozen && !bit) s_.locked = 0;  // 1 -> 0 libera a RAM
        s_.frozen = bit;
        if (s_.frozen) s_.counter = 0;
    }
    uint8_t ppu_read(uint16_t addr) override {
        if (addr < 0x2000 && s_.locked && protected_slot(addr)) return 0;
        return Mapper::ppu_read(addr);
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x2000 && s_.locked && protected_slot(addr)) return;
        Mapper::ppu_write(addr, v);
    }
    void cpu_cycle() override {
        if (!s_.frozen) s_.counter = uint16_t((s_.counter + 1) & 0x7FF);
    }
    bool irq() const override { return s_.counter & 0x400; }

private:
    bool protected_slot(uint16_t addr) const { return base_.chr_off[addr >> 10] >= 8 * 4096; }
};

// ---------------------------------------------------------------- 234: Maxi 15
// Os registros mudam pelo valor lido (ou pelo valor que sobra do conflito de
// barramento numa escrita): $FF80-$FF9F externo (MOQq BBBb, trava quando
// qualquer bit de Q/q/BBBb liga), $FFE8-$FFF7 interno (.cCC ...P).
struct M234State {
    uint8_t outer = 0, inner = 0;
};
class M234 final : public MapperWith<M234State> {
public:
    M234(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        update();
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        const uint8_t v = Mapper::cpu_read(addr, open_bus);
        latch(addr, v);
        return v;
    }
    uint8_t peek(uint16_t addr) override { return Mapper::cpu_read(addr, 0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return;
        latch(addr, uint8_t(v & Mapper::cpu_read(addr, 0xFF)));
    }
    void reset(bool) override {
        s_ = M234State{};
        update();
    }

private:
    void latch(uint16_t addr, uint8_t v) {
        if (addr >= 0xFF80 && addr <= 0xFF9F) {
            if (s_.outer & 0x3F) return;
            s_.outer = v;
        } else if (addr >= 0xFFE8 && addr <= 0xFFF7) {
            s_.inner = v;
        } else {
            return;
        }
        update();
    }
    void update() {
        const int o = s_.outer, n = s_.inner;
        const int q = (o & 0x20) && !(o & 0x10) ? 1 : 0;  // ROMs 3+4
        if (o & 0x40) {  // NINA-03
            set_prg32((q << 4) | (o & 0x0E) | (n & 1));
            set_chr8((q << 6) | ((o & 0x0E) << 2) | ((n >> 4) & 7));
        } else {  // CNROM
            set_prg32((q << 4) | (o & 0x0F));
            set_chr8((q << 6) | ((o & 0x0F) << 2) | ((n >> 4) & 3));
        }
        set_mirroring((o & 0x80) ? Mirroring::Horizontal : Mirroring::Vertical);
    }
};

// ---------------------------------------------------------------- 521: DREAMTECH01 (Korean Igo)
// $5020 (mascara $F030): banco de 16 KB em $8000; $C000 fixo no ultimo
// banco do arquivo, que vem de outro chip.
class Dreamtech01 final : public Mapper {
public:
    Dreamtech01(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_prg16(0, 0);
        set_prg16(1, -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if ((addr & 0xF030) == 0x5020) set_prg16(0, v & 0x1F);
        else Mapper::cpu_write(addr, v);
    }
};


// ---------------------------------------------------------------- 83: Cony/Yoko
// Base de PRG em $8000, modo em $8100 (C D 6 PP . NN), contador de IRQ de
// 16 bits em $8200/$8201, quatro bancos de 8 KB em $8300-$8303 ($6000 pelo
// quarto), oito de CHR em $8310-$8317 e a fonte da IRQ em $8318. O 83.1
// (CHR de 512 KB) usa so os registros 0, 1, 6 e 7 como bancos de 2 KB.
struct M83State {
    uint8_t base = 0, mode = 0, src = 0, irq_enabled = 0, irq_flag = 0, a12 = 0;
    uint8_t prg[4] = {};
    uint8_t chr[8] = {};
    uint8_t scratch[4] = {};
    uint16_t counter = 0;
};
class M83 final : public MapperWith<M83State> {
public:
    M83(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        wide_chr_ = info_.submapper == 1 || (info_.submapper == 0 && chr_.size() >= 512 * 1024);
        update();
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if ((addr & 0xF100) == 0x5000) return uint8_t(open_bus & 0xFC);  // jumpers em 0
        if ((addr & 0xF100) == 0x5100) return s_.scratch[addr & 3];
        if (addr >= 0x6000 && addr < 0x8000 && (s_.mode & 0x20)) {
            const size_t banks = prg_rom_.size() / 8192;
            return prg_rom_[(size_t(outer8() | (s_.prg[3] & 0x1F)) % banks) * 8192 + (addr & 0x1FFF)];
        }
        return Mapper::cpu_read(addr, open_bus);
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if ((addr & 0xF100) == 0x5100) { s_.scratch[addr & 3] = v; return; }
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        if ((addr & 0x8300) == 0x8000) s_.base = v;
        else if ((addr & 0x8300) == 0x8100) s_.mode = v;
        else if ((addr & 0x8301) == 0x8200) { s_.counter = uint16_t((s_.counter & 0xFF00) | v); s_.irq_flag = 0; }
        else if ((addr & 0x8301) == 0x8201) {
            s_.counter = uint16_t((s_.counter & 0x00FF) | (v << 8));
            if (s_.mode & 0x80) s_.irq_enabled = 1;
        } else if ((addr & 0x8310) == 0x8300) s_.prg[addr & 3] = v;
        else if ((addr & 0x8318) == 0x8310) s_.chr[addr & 7] = v;
        else if ((addr & 0x8318) == 0x8318) s_.src = v;
        update();
    }
    void cpu_cycle() override {
        if (!s_.src) clock();
    }
    void ppu_addr(uint16_t addr) override {
        const uint8_t a12 = (addr & 0x1000) ? 1 : 0;
        if (a12 && !s_.a12 && s_.src) clock();  // A12 sem filtro
        s_.a12 = a12;
    }
    bool irq() const override { return s_.irq_flag; }

private:
    int outer8() const { return (s_.base >> 4) << 5; }  // A18 e acima, em bancos de 8 KB
    void clock() {
        if (!s_.irq_enabled || s_.counter == 0) return;
        s_.counter = uint16_t(s_.counter + ((s_.mode & 0x40) ? -1 : 1));
        if (s_.counter == 0) {
            s_.irq_enabled = 0;
            s_.irq_flag = 1;
        }
    }
    void update() {
        switch ((s_.mode >> 3) & 3) {
        case 0:  // UxROM: $C000 com A17-A14 em 1
            set_prg16(0, s_.base);
            set_prg16(1, s_.base | 0x0F);
            break;
        case 1:  // NROM-128
            set_prg16(0, s_.base);
            set_prg16(1, s_.base);
            break;
        default:
            for (int i = 0; i < 3; ++i) set_prg8(i, outer8() | (s_.prg[i] & 0x1F));
            set_prg8(3, outer8() | 0x1F);
            break;
        }
        if (wide_chr_) {
            static constexpr int kReg[4] = {0, 1, 6, 7};
            for (int w = 0; w < 4; ++w) {
                set_chr1(w * 2, s_.chr[kReg[w]] << 1);
                set_chr1(w * 2 + 1, (s_.chr[kReg[w]] << 1) | 1);
            }
        } else {
            for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i]);
        }
        static constexpr Mirroring kMm[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA,
                                             Mirroring::SingleB};
        set_mirroring(kMm[s_.mode & 3]);
    }
    bool wide_chr_ = false;
};

// ---------------------------------------------------------------- 91: J.Y. (submapper 0)
// $6000-$6003: CHR de 2 KB; $7000/$7001: PRG de 8 KB em $8000/$A000;
// $7006 para e reconhece a IRQ, $7007 zera e liga; o contador conta 64
// subidas de A12 sem filtro. $8000-$9FFF: banco externo pelo endereco
// (A0 = CHR A19, A2-A1 = PRG A18-A17). $C000 fixo no ultimo banco.
struct M91State {
    uint8_t chr[4] = {}, prg[2] = {};
    uint8_t outer = 0, running = 0, flag = 0, a12 = 0, count = 0;
    uint8_t pad_[1] = {};
};
class M91 final : public MapperWith<M91State> {
public:
    M91(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        update();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x8000 && addr < 0xA000) {
            s_.outer = uint8_t(addr & 7);
            update();
            return;
        }
        if (addr < 0x6000 || addr >= 0x8000) return;
        if ((addr & 0xF000) == 0x6000) s_.chr[addr & 3] = v;
        else switch (addr & 3) {
            case 0: case 1: s_.prg[addr & 1] = v; break;
            case 2: s_.running = 0; s_.flag = 0; break;  // $7006
            default: s_.running = 1; s_.count = 0; break;  // $7007
            }
        update();
    }
    void ppu_addr(uint16_t addr) override {
        const uint8_t a12 = (addr & 0x1000) ? 1 : 0;
        if (a12 && !s_.a12 && s_.running && ++s_.count >= 64) {
            s_.count = 0;
            s_.flag = 1;
        }
        s_.a12 = a12;
    }
    bool irq() const override { return s_.flag; }

private:
    void update() {
        const int prg_outer = ((s_.outer >> 1) & 3) << 4, chr_outer = (s_.outer & 1) << 8;
        set_prg8(0, prg_outer | (s_.prg[0] & 0x0F));
        set_prg8(1, prg_outer | (s_.prg[1] & 0x0F));
        set_prg8(2, prg_outer | 0x0E);
        set_prg8(3, prg_outer | 0x0F);
        for (int w = 0; w < 4; ++w) set_chr2(w, chr_outer | s_.chr[w]);
    }
};


// ---------------------------------------------------------------- 93C66 (Microwire, x8)
// EEPROM serial de 512 bytes com ORG em GND: bit de start, opcode de 2 bits
// e endereco de 9 bits, amostrados na subida do clock com CS alto. READ
// devolve um 0 de preambulo e os bytes em sequencia; WRITE, ERASE, ERAL e
// WRAL so valem depois de EWEN. DO alto = pronto.
struct Eeprom93C66 {
    uint8_t data[512];
    uint8_t cs = 0, clk = 0, phase = 0, bits = 0, ewen = 0, dout = 1, op = 0, all = 0;
    uint16_t sr = 0, addr = 0;
    uint8_t pad_[4] = {};
    enum : uint8_t { kIdle, kCmd, kDataIn, kOut, kDone };

    void reset() {
        cs = clk = bits = 0;
        phase = kIdle;
        dout = 1;
    }
    void write(uint8_t new_cs, uint8_t new_clk, uint8_t di) {
        if (!new_cs) {
            cs = 0;
            clk = new_clk;
            phase = kIdle;
            dout = 1;
            return;
        }
        const bool rise = new_clk && !clk;
        cs = 1;
        clk = new_clk;
        if (rise) step(di);
    }

private:
    void step(uint8_t di) {
        switch (phase) {
        case kIdle:
            if (di) { phase = kCmd; sr = 0; bits = 0; }
            break;
        case kCmd:
            sr = uint16_t((sr << 1) | di);
            if (++bits < 11) break;
            op = uint8_t(sr >> 9);
            addr = sr & 0x1FF;
            bits = 0;
            sr = 0;
            if (op == 2) { phase = kOut; dout = 0; }  // preambulo 0
            else if (op == 1) { phase = kDataIn; all = 0; }
            else if (op == 3) { if (ewen) data[addr] = 0xFF; phase = kDone; dout = 1; }
            else {
                switch (addr >> 7) {
                case 3: ewen = 1; phase = kDone; break;
                case 0: ewen = 0; phase = kDone; break;
                case 2: if (ewen) std::memset(data, 0xFF, sizeof data); phase = kDone; break;
                default: phase = kDataIn; all = 1; break;
                }
                dout = 1;
            }
            break;
        case kDataIn:
            sr = uint16_t((sr << 1) | di);
            if (++bits < 8) break;
            if (ewen) {
                if (all) std::memset(data, uint8_t(sr), sizeof data);
                else data[addr] = uint8_t(sr);
            }
            phase = kDone;
            dout = 1;
            break;
        case kOut:
            dout = (data[addr] >> (7 - bits)) & 1;
            if (++bits == 8) { bits = 0; addr = (addr + 1) & 0x1FF; }
            break;
        default: break;
        }
    }
};

// ---------------------------------------------------------------- 164: PEC-9588 (Dongda)
// $5000 CSQM PPPp, $5100 PRG A20-A19, $5200 linhas do 93C66 (D bit 0, CLK
// bit 2, CS bit 4), $5300 bit 7 espelhamento no modo BxROM, $5500 bit 2 le o
// DO invertido. C liga o modo de 1 bpp (CHR A3 = PPU A0, CHR A12 = PPU A9).
struct M164State {
    uint8_t r5000 = 0, r5100 = 0, r5300 = 0;
    uint8_t pad_[5] = {};
    Eeprom93C66 eeprom;
};
class M164 final : public MapperWith<M164State> {
public:
    M164(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        std::memset(s_.eeprom.data, 0xFF, sizeof s_.eeprom.data);
        update();
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if ((addr & 0xFF00) == 0x5500) return uint8_t((open_bus & ~4) | (s_.eeprom.dout ? 0 : 4));
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        switch (addr & 0xFF00) {
        case 0x5000: s_.r5000 = v; break;
        case 0x5100: s_.r5100 = v; break;
        case 0x5200: s_.eeprom.write((v >> 4) & 1, (v >> 2) & 1, v & 1); return;
        case 0x5300: s_.r5300 = v; break;
        default: Mapper::cpu_write(addr, v); return;
        }
        update();
    }
    uint8_t ppu_read(uint16_t addr) override { return Mapper::ppu_read(remap(addr)); }
    void ppu_write(uint16_t addr, uint8_t v) override { Mapper::ppu_write(remap(addr), v); }
    void reset(bool) override {
        s_.r5000 = s_.r5100 = s_.r5300 = 0;
        s_.eeprom.reset();
        update();
    }

private:
    uint16_t remap(uint16_t addr) const {
        if (addr >= 0x2000 || !(s_.r5000 & 0x80)) return addr;
        return uint16_t((addr & ~0x1008) | ((addr & 1) << 3) | (((addr >> 9) & 1) << 12));
    }
    void update() {
        const int v = s_.r5000, hi = s_.r5100 & 3;
        if (v & 0x10) {  // BxROM
            set_prg32((hi << 4) | (v & 0x0F));
            set_mirroring((s_.r5300 & 0x80) ? Mirroring::Vertical : Mirroring::Horizontal);
        } else {  // UxROM
            set_prg16(0, (hi << 5) | (((v >> 5) & 1) << 4) | (v & 0x0F));
            set_prg16(1, (hi << 5) | ((v & 0x40) ? (0x1C | ((v & 1) << 1)) : 0x1F));
            set_mirroring(Mirroring::Vertical);
        }
    }
};


// ---------------------------------------------------------------- 96: Oeka Kids
// $8000-$FFFF (com conflito de barramento): bits 1-0 = 32 KB de PRG, bit 2 =
// metade de 16 KB da CHR RAM. A metade interna de 4 KB em $0000 vem de PPU
// A9-A8, capturados quando o endereco da PPU entra em $2000-$2FFF (A13 = 1,
// A12 = 0) vindo de qualquer outra regiao; $1000 fica no banco 3 da metade.
struct M96State {
    uint8_t outer = 0, inner = 0, in_nt = 0;
    uint8_t pad_[5] = {};
};
class M96 final : public MapperWith<M96State> {
public:
    M96(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        if (chr_is_ram_ && chr_.size() < 32768) chr_.assign(32768, 0);
        update();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        s_.outer = uint8_t(v & Mapper::cpu_read(addr, 0xFF));
        update();
    }
    uint8_t ppu_read(uint16_t addr) override {
        watch(addr);
        return Mapper::ppu_read(addr);
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        watch(addr);
        Mapper::ppu_write(addr, v);
    }
    void ppu_addr(uint16_t addr) override { watch(addr); }

private:
    void watch(uint16_t addr) {
        const uint8_t nt = (addr & 0x3000) == 0x2000;
        if (nt && !s_.in_nt) {
            s_.inner = uint8_t((addr >> 8) & 3);
            update();
        }
        s_.in_nt = nt;
    }
    void update() {
        set_prg32(s_.outer & 3);
        const int half = (s_.outer & 4) ? 4 : 0;
        set_chr4(0, half | s_.inner);
        set_chr4(1, half | 3);
    }
};


// ---------------------------------------------------------------- 162/163: Waixing FS304 e Nanjing FC-001
// 32 KB de PRG montados de $5000 (A18-A15), $5200 (A20-A19) e do modo em
// $5300; 8 KB de CHR RAM. Com $5000 bit 7, CHR A12 vira o PPU A9 capturado
// na ultima subida de PPU A13: a metade de cima de cada nametable usa a
// tabela da esquerda e a de baixo a da direita. O 163 troca D0/D1 nas
// escritas em $5000-$5200 com $5300 bit 0 e tem o bit de protecao F
// ($5100 captura, $5101 com E inverte), lido invertido no bit 2.
struct NanjingState {
    uint8_t r5000 = 0, r5100 = 0, r5200 = 0, r5300 = 0;
    uint8_t f = 0, e = 0, latch = 0, a13 = 0;
};
class Nanjing final : public MapperWith<NanjingState> {
public:
    Nanjing(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        update();
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (info_.mapper == 163 && (addr & 0xF300) == 0x5100) return uint8_t((open_bus & ~4) | (s_.f ? 0 : 4));
        return Mapper::cpu_read(addr, open_bus);
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x5000 || addr >= 0x6000) return Mapper::cpu_write(addr, v);
        const bool n163 = info_.mapper == 163;
        if (n163 && (addr & 0xFF00) < 0x5300 && (s_.r5300 & 1))
            v = uint8_t((v & 0xFC) | ((v & 1) << 1) | ((v >> 1) & 1));
        switch (addr & 0xFF00) {
        case 0x5000: s_.r5000 = v; break;
        case 0x5100:
            s_.r5100 = v;
            if (n163) {
                if (!(addr & 1)) {
                    s_.f = (v >> 2) & 1;
                    s_.e = v & 1;
                } else if (v & 1) {
                    s_.f ^= 1;
                }
            }
            break;
        case 0x5200: s_.r5200 = v; break;
        case 0x5300: s_.r5300 = v; break;
        default: return;
        }
        update();
    }
    void reset(bool) override {
        s_ = NanjingState{};
        update();
    }
    uint8_t ppu_read(uint16_t addr) override {
        watch(addr);
        return Mapper::ppu_read(addr);
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        watch(addr);
        Mapper::ppu_write(addr, v);
    }
    void ppu_addr(uint16_t addr) override { watch(addr); }

private:
    void watch(uint16_t addr) {
        const uint8_t a13 = (addr >> 13) & 1;
        if (a13 && !s_.a13) {
            const uint8_t l = (addr >> 9) & 1;
            if (l != s_.latch) {
                s_.latch = l;
                if (s_.r5000 & 0x80) update();
            }
        }
        s_.a13 = a13;
    }
    void update() {
        const int a = (s_.r5300 >> 2) & 1, b = s_.r5300 & 1;
        int a15, a16;
        if (info_.mapper == 163) {
            a15 = a ? (s_.r5000 & 1) : 1;
            a16 = a ? ((s_.r5000 >> 1) & 1) : 1;
        } else {
            a16 = a ? ((s_.r5000 >> 1) & 1) : 1;
            a15 = !b ? ((s_.r5100 >> 1) & 1) : (a ? (s_.r5000 & 1) : 1);
        }
        set_prg32(a15 | (a16 << 1) | (((s_.r5000 >> 2) & 3) << 2) | ((s_.r5200 & 3) << 4));
        if (s_.r5000 & 0x80) {
            set_chr4(0, s_.latch);
            set_chr4(1, s_.latch);
        } else {
            set_chr8(0);
        }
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
    case 42: return std::make_unique<M42>(info, prg, chr);
    case 77: return std::make_unique<Irem77>(info, prg, chr);
    case 112: return std::make_unique<M112>(info, prg, chr);
    case 144: return std::make_unique<ColorDreams144>(info, prg, chr);
    case 188: return std::make_unique<M188>(info, prg, chr);
    case 225: return std::make_unique<M225>(info, prg, chr);
    case 240: return std::make_unique<M240>(info, prg, chr);
    case 241: return std::make_unique<M241>(info, prg, chr);
    case 242: return std::make_unique<M242>(info, prg, chr);
    case 246: return std::make_unique<M246>(info, prg, chr);
    case 117: return std::make_unique<M117>(info, prg, chr);
    case 190: return std::make_unique<M190>(info, prg, chr);
    case 193: return std::make_unique<M193>(info, prg, chr);
    case 166: case 167: return std::make_unique<Subor>(info, prg, chr);
    case 168: return std::make_unique<M168>(info, prg, chr);
    case 234: return std::make_unique<M234>(info, prg, chr);
    case 521: return std::make_unique<Dreamtech01>(info, prg, chr);
    case 83: return std::make_unique<M83>(info, prg, chr);
    case 91: return std::make_unique<M91>(info, prg, chr);
    case 164: return std::make_unique<M164>(info, prg, chr);
    case 96: return std::make_unique<M96>(info, prg, chr);
    case 162: case 163: return std::make_unique<Nanjing>(info, prg, chr);
    default: return create_mapper_jy(info, prg, chr);
    }
}

} // namespace playtendo::vega
