// Vega: mappers alem do conjunto basico (Konami VRC, Bandai, Namco, Sunsoft,
// Jaleco, Taito, Irem, Tengen e discretos). Cada um segue a descricao do
// hardware; o estado proprio fica numa struct POD.
#include <cstring>

#include "expansion_audio.hpp"
#include "mapper_util.hpp"

namespace playtendo::vega {
namespace {

constexpr Mirroring kMirVHAB[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA,
                                   Mirroring::SingleB};
constexpr Mirroring kMirHVAB[4] = {Mirroring::Horizontal, Mirroring::Vertical, Mirroring::SingleA,
                                   Mirroring::SingleB};

// ======================================================================
// Discretos simples: um registro escrito em $8000-$FFFF (ou outra faixa).
// ======================================================================

// 15: K-1029/K-1030 (multicarts 100-in-1).
struct M15State { uint8_t mode = 0, value = 0; };
class M15 final : public MapperWith<M15State> {
public:
    M15(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void reset(bool) override { s_ = {}; update(); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        s_.mode = addr & 3;
        s_.value = v;
        update();
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        // Modos 0 e 3 protegem a CHR RAM contra escrita na K-1029. So os dois
        // multicarts reais usam a placa; os outros ROMs marcados como 15 sao
        // conversoes de 164/227 que gravam CHR em qualquer modo, entao a
        // protecao so vale para dumps NES 2.0.
        if (addr < 0x2000 && info_.nes2 && (s_.mode == 0 || s_.mode == 3)) return;
        Mapper::ppu_write(addr, v);
    }

private:
    void update() {
        const int bank = s_.value & 0x3F, sub = (s_.value >> 7) & 1;
        set_mirroring((s_.value & 0x40) ? Mirroring::Horizontal : Mirroring::Vertical);
        switch (s_.mode) {
        case 0: set_prg16(0, bank & ~1); set_prg16(1, bank | 1); break;
        case 1: set_prg16(0, bank); set_prg16(1, bank | 7); break;
        case 2: for (int i = 0; i < 4; ++i) set_prg8(i, bank * 2 + sub); break;
        case 3: set_prg16(0, bank); set_prg16(1, bank); break;
        }
    }
};

// 70 e 152: Bandai discretos (PRG 16 KB + CHR 8 KB; o 152 tem tela unica).
class Bandai74161 final : public Mapper {
public:
    Bandai74161(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c, bool one_screen)
        : Mapper(i, p, c), one_screen_(one_screen) {
        set_prg16(1, -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg16(0, (v >> 4) & (one_screen_ ? 7 : 15));
        set_chr8(v & 15);
        if (one_screen_) set_mirroring((v & 0x80) ? Mirroring::SingleB : Mirroring::SingleA);
    }

private:
    bool one_screen_;
};

// 72 e 92: Jaleco JF-17/JF-19. Bancos trancados na borda de subida dos bits 7 e 6.
struct Jf17State { uint8_t last = 0; };
class Jf17 final : public MapperWith<Jf17State> {
public:
    Jf17(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c, bool high)
        : MapperWith(i, p, c), high_(high) {
        set_prg16(0, 0);
        set_prg16(1, high_ ? 0 : -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        const uint8_t rise = uint8_t(v & ~s_.last);
        if (rise & 0x80) set_prg16(high_ ? 1 : 0, v & 15);
        if (rise & 0x40) set_chr8(v & 15);
        s_.last = v;
    }

private:
    bool high_;
};

// 78: Irem 74HC161 (Holy Diver: espelhamento H/V; Cosmo Carrier: tela unica).
class M78 final : public Mapper {
public:
    M78(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_prg16(1, -1);
        one_screen_ = info_.submapper == 1;
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg16(0, v & 7);
        set_chr8(v >> 4);
        if (one_screen_) set_mirroring((v & 8) ? Mirroring::SingleB : Mirroring::SingleA);
        else set_mirroring((v & 8) ? Mirroring::Vertical : Mirroring::Horizontal);
    }

private:
    bool one_screen_;
};

// 79, 113 e 146: AVE NINA-03/06 e HES. Registro em $4100-$5FFF (A8 alto).
class Nina06 final : public Mapper {
public:
    Nina06(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c, bool hes)
        : Mapper(i, p, c), hes_(hes) {
        set_prg32(0);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x4100 && addr < 0x6000 && (addr & 0x100)) {
            if (hes_) {
                set_prg32((v >> 3) & 7);
                set_chr8((v & 7) | ((v >> 3) & 8));
                set_mirroring((v & 0x80) ? Mirroring::Vertical : Mirroring::Horizontal);
            } else {
                set_prg32((v >> 3) & 1);
                set_chr8(v & 7);
            }
            return;
        }
        Mapper::cpu_write(addr, v);
    }

private:
    bool hes_;
};

// 86: Jaleco JF-13 (registro em $6000-$6FFF).
class M86 final : public Mapper {
public:
    M86(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) { set_prg32(0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6000 && addr < 0x7000) {
            set_prg32((v >> 4) & 3);
            set_chr8((v & 3) | ((v >> 4) & 4));
        }
    }
};

// 87: Jaleco/Konami (bits 0 e 1 trocados).
class M87 final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6000 && addr < 0x8000) set_chr8(((v & 1) << 1) | ((v >> 1) & 1));
    }
};

// 89: Sunsoft-2 (Tenka no Goikenban).
class M89 final : public Mapper {
public:
    M89(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) { set_prg16(1, -1); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg16(0, (v >> 4) & 7);
        set_chr8((v & 7) | ((v >> 4) & 8));
        set_mirroring((v & 8) ? Mirroring::SingleB : Mirroring::SingleA);
    }
};

// 93: Sunsoft-2 (Fantasy Zone). 94: UN1ROM. 180: UNROM invertido.
// 97: Irem TAM-S1. 107: Magic Dragon. 140: Jaleco JF-11/14.
class SimpleLatch final : public Mapper {
public:
    enum Kind { K93, K94, K97, K107, K140, K180 };
    SimpleLatch(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c, Kind k)
        : Mapper(i, p, c), kind_(k) {
        switch (kind_) {
        case K93: case K94: set_prg16(0, 0); set_prg16(1, -1); break;
        case K97: set_prg16(0, -1); set_prg16(1, 0); break;
        case K107: case K140: set_prg32(0); break;
        case K180: set_prg16(0, 0); set_prg16(1, 0); break;
        }
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (kind_ == K140) {
            if (addr >= 0x6000 && addr < 0x8000) {
                set_prg32((v >> 4) & 3);
                set_chr8(v & 15);
            }
            return;
        }
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        switch (kind_) {
        case K93: set_prg16(0, (v >> 4) & 7); break;
        case K94: set_prg16(0, (v >> 2) & 7); break;
        case K97: {
            set_prg16(1, v & 0x1F);
            static constexpr Mirroring kMir[4] = {Mirroring::SingleA, Mirroring::Horizontal, Mirroring::Vertical,
                                                  Mirroring::SingleB};
            set_mirroring(kMir[v >> 6]);
            break;
        }
        case K107: set_prg32(v >> 1); set_chr8(v); break;
        case K180: set_prg16(1, v & 7); break;
        case K140: break;
        }
    }

private:
    Kind kind_;
};

// 184: Sunsoft-1 (dois bancos de CHR de 4 KB em $6000).
class Sunsoft1 final : public Mapper {
public:
    Sunsoft1(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) { set_prg32(0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6000 && addr < 0x8000) {
            set_chr4(0, v & 7);
            set_chr4(1, (v >> 4) & 7);
        }
    }
};

// 185: CNROM com protecao (a CHR so responde com a chave certa).
struct M185State { uint8_t enabled = 1; };
class M185 final : public MapperWith<M185State> {
public:
    using MapperWith::MapperWith;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        if (info_.submapper >= 4) s_.enabled = (v & 3) == (info_.submapper & 3);
        else s_.enabled = (v & 0x0F) != 0 && v != 0x13;
    }
    uint8_t ppu_read(uint16_t addr) override {
        if (addr < 0x2000 && !s_.enabled) return 0xFF;
        return Mapper::ppu_read(addr);
    }
};

// 232: Camerica BF9096 (Quattro): bloco de 64 KB + banco de 16 KB.
struct M232State { uint8_t outer = 0, inner = 0; };
class M232 final : public MapperWith<M232State> {
public:
    M232(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        if (addr < 0xC000) s_.outer = (v >> 3) & 3;
        else s_.inner = v & 3;
        update();
    }

private:
    void update() {
        set_prg16(0, s_.outer * 4 + s_.inner);
        set_prg16(1, s_.outer * 4 + 3);
    }
};

// ======================================================================
// Konami
// ======================================================================

// 75: VRC1.
struct Vrc1State { uint8_t prg[3] = {0, 1, 2}, chr[2] = {}, ctrl = 0; };
class Vrc1 final : public MapperWith<Vrc1State> {
public:
    Vrc1(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        switch (addr & 0xF000) {
        case 0x8000: s_.prg[0] = v & 15; break;
        case 0x9000: s_.ctrl = v; break;
        case 0xA000: s_.prg[1] = v & 15; break;
        case 0xC000: s_.prg[2] = v & 15; break;
        case 0xE000: s_.chr[0] = v & 15; break;
        case 0xF000: s_.chr[1] = v & 15; break;
        default: return Mapper::cpu_write(addr, v);
        }
        update();
    }

private:
    void update() {
        for (int i = 0; i < 3; ++i) set_prg8(i, s_.prg[i]);
        set_prg8(3, -1);
        if (info_.mirroring != Mirroring::FourScreen)
            set_mirroring((s_.ctrl & 1) ? Mirroring::Horizontal : Mirroring::Vertical);
        set_chr4(0, s_.chr[0] | ((s_.ctrl & 2) << 3));
        set_chr4(1, s_.chr[1] | ((s_.ctrl & 4) << 2));
    }
};

// 21, 22, 23, 25: VRC2 e VRC4. Os registros usam duas linhas de endereco que
// variam por placa; sem submapper aceitamos as duas variantes de cada numero.
struct Vrc24State {
    uint8_t prg[2] = {0, 1}, mirroring = 0, prg_mode = 0;
    uint16_t chr[8] = {};
    VrcIrq irq;
    uint8_t latch6000 = 0;
    uint8_t pad_[1] = {};
};
class Vrc24 final : public MapperWith<Vrc24State> {
public:
    Vrc24(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        const int m = info_.mapper, sub = info_.submapper;
        vrc2_ = m == 22 || ((m == 23 || m == 25) && sub == 3);
        update();
    }
    void cpu_cycle() override { if (!vrc2_) s_.irq.cpu_cycle(); }
    bool irq() const override { return s_.irq.flag; }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        // VRC2 sem RAM: o bit 0 de $6000-$6FFF devolve o ultimo valor escrito.
        if (vrc2_ && addr >= 0x6000 && addr < 0x7000 && prg_ram_.empty())
            return uint8_t((open_bus & 0xFE) | (s_.latch6000 & 1));
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (vrc2_ && addr >= 0x6000 && addr < 0x7000) s_.latch6000 = v;
            return Mapper::cpu_write(addr, v);
        }
        const int reg = decode(addr);
        switch (addr & 0xF000) {
        case 0x8000: s_.prg[0] = v & 0x1F; break;
        case 0xA000: s_.prg[1] = v & 0x1F; break;
        case 0x9000:
            if (vrc2_) s_.mirroring = v & 1;
            else if (reg == 0 || reg == 1) s_.mirroring = v & 3;
            else if (reg == 2) s_.prg_mode = (v >> 1) & 1;
            break;
        case 0xF000:
            if (vrc2_) break;
            switch (reg) {
            case 0: s_.irq.write_latch_lo(v); break;
            case 1: s_.irq.write_latch_hi(v); break;
            case 2: s_.irq.write_control(v); break;
            case 3: s_.irq.ack(); break;
            }
            return;
        default: {
            // $B000-$E003: CHR, dois registros por banco (nibble baixo e alto).
            const int bank = ((addr - 0xB000) >> 11) | (reg >> 1);
            uint16_t& r = s_.chr[bank & 7];
            if (reg & 1) r = uint16_t((r & 0x0F) | ((v & (vrc2_ ? 0x0F : 0x1F)) << 4));
            else r = uint16_t((r & 0x1F0) | (v & 0x0F));
            break;
        }
        }
        update();
    }

private:
    int decode(uint16_t a) const {
        auto bit = [&](int n) { return (a >> n) & 1; };
        // NES 2.0: o submapper diz quais linhas a placa usa.
        const int sub = info_.nes2 ? info_.submapper : 0;
        switch (info_.mapper) {
        case 21:
            if (sub == 1) return bit(1) | (bit(2) << 1);                 // VRC4a
            if (sub == 2) return bit(6) | (bit(7) << 1);                 // VRC4c
            return (bit(1) | bit(6)) | ((bit(2) | bit(7)) << 1);
        case 22: return bit(1) | (bit(0) << 1);
        case 23:
            if (sub == 1 || sub == 3) return bit(0) | (bit(1) << 1);     // VRC4f, VRC2b
            if (sub == 2) return bit(2) | (bit(3) << 1);                 // VRC4e
            return (bit(0) | bit(2)) | ((bit(1) | bit(3)) << 1);
        default:  // 25
            if (sub == 1 || sub == 3) return bit(1) | (bit(0) << 1);     // VRC4b, VRC2c
            if (sub == 2) return bit(3) | (bit(2) << 1);                 // VRC4d
            return (bit(1) | bit(3)) | ((bit(0) | bit(2)) << 1);
        }
    }
    void update() {
        if (s_.prg_mode) {
            set_prg8(0, -2);
            set_prg8(2, s_.prg[0]);
        } else {
            set_prg8(0, s_.prg[0]);
            set_prg8(2, -2);
        }
        set_prg8(1, s_.prg[1]);
        set_prg8(3, -1);
        const int shift = info_.mapper == 22 ? 1 : 0;  // VRC2a ignora o bit 0
        for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i] >> shift);
        if (vrc2_) set_mirroring(s_.mirroring ? Mirroring::Horizontal : Mirroring::Vertical);
        else set_mirroring(kMirVHAB[s_.mirroring & 3]);
    }
    bool vrc2_ = false;
};

// 24 e 26: VRC6 (bancos, IRQ e som).
struct Vrc6State {
    uint8_t prg16 = 0, prg8 = 0, ctrl = 0, chr[8] = {};
    uint8_t pad_[1] = {};
    VrcIrq irq;
    Vrc6Audio audio;
};
class Vrc6 final : public MapperWith<Vrc6State> {
public:
    Vrc6(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_cycle() override {
        s_.irq.cpu_cycle();
        s_.audio.cpu_cycle();
    }
    bool irq() const override { return s_.irq.flag; }
    double audio_out() const override { return s_.audio.output(); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (s_.ctrl & 0x80) Mapper::cpu_write(addr, v);
            return;
        }
        int reg = addr & 3;
        if (info_.mapper == 26) reg = ((reg & 1) << 1) | ((reg >> 1) & 1);
        switch (addr & 0xF000) {
        case 0x8000: s_.prg16 = v & 0x0F; break;
        case 0x9000: case 0xA000: s_.audio.write(uint16_t(addr & 0xF000), reg, v); return;
        case 0xB000:
            if (reg == 3) s_.ctrl = v;
            else s_.audio.write(0xB000, reg, v);
            break;
        case 0xC000: s_.prg8 = v & 0x1F; break;
        case 0xD000: s_.chr[reg] = v; break;
        case 0xE000: s_.chr[4 + reg] = v; break;
        case 0xF000:
            if (reg == 0) s_.irq.latch = v;
            else if (reg == 1) s_.irq.write_control(v);
            else if (reg == 2) s_.irq.ack();
            return;
        default: return;
        }
        update();
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000 && !(s_.ctrl & 0x80)) return open_bus;
        return Mapper::cpu_read(addr, open_bus);
    }

private:
    void update() {
        set_prg16(0, s_.prg16);
        set_prg8(2, s_.prg8);
        set_prg8(3, -1);
        const uint8_t* r = s_.chr;
        switch (s_.ctrl & 3) {
        case 0: for (int i = 0; i < 8; ++i) set_chr1(i, r[i]); break;
        case 1: for (int i = 0; i < 4; ++i) set_chr2(i, r[i]); break;
        default:
            for (int i = 0; i < 4; ++i) set_chr1(i, r[i]);
            set_chr2(2, r[4]);
            set_chr2(3, r[5]);
            break;
        }
        set_mirroring(kMirVHAB[(s_.ctrl >> 2) & 3]);
    }
};

// 85: VRC7. Cada par de registros e separado por A4 (VRC7a) ou A3 (VRC7b);
// aceitamos os dois. $9010/$9030 (A5) sao a selecao e o dado da sintese FM.
// $E000: bit 7 liga a WRAM, bit 6 reseta e cala o som, bits 1-0 espelhamento
// (Lagrange Point escreve $C0 na partida e $80 depois).
struct Vrc7State {
    uint8_t prg[3] = {}, chr[8] = {}, ctrl = 0;
    uint8_t pad_[4] = {};
    VrcIrq irq;
    Vrc7Audio audio;
};
class Vrc7 final : public MapperWith<Vrc7State> {
public:
    Vrc7(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_cycle() override {
        s_.irq.cpu_cycle();
        s_.audio.cpu_cycle();
    }
    bool irq() const override { return s_.irq.flag; }
    double audio_out() const override { return s_.audio.output(); }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000 && !(s_.ctrl & 0x80)) return open_bus;
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (s_.ctrl & 0x80) Mapper::cpu_write(addr, v);
            return;
        }
        const bool second = (addr & 0x18) != 0;
        switch (addr & 0xF000) {
        case 0x8000: s_.prg[second ? 1 : 0] = v & 0x3F; break;
        case 0x9000:
            if (!second) { s_.prg[2] = v & 0x3F; break; }
            if (addr & 0x20) s_.audio.write_data(v);
            else s_.audio.write_select(v);
            return;
        case 0xA000: case 0xB000: case 0xC000: case 0xD000:
            s_.chr[((addr - 0xA000) >> 11) | (second ? 1 : 0)] = v;
            break;
        case 0xE000:
            if (second) { s_.irq.latch = v; return; }
            s_.ctrl = v;
            s_.audio.set_reset(v & 0x40);
            break;
        default:  // $F000
            if (second) s_.irq.ack();
            else s_.irq.write_control(v);
            return;
        }
        update();
    }

private:
    void update() {
        for (int i = 0; i < 3; ++i) set_prg8(i, s_.prg[i]);
        set_prg8(3, -1);
        for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i]);
        set_mirroring(kMirVHAB[s_.ctrl & 3]);
    }
};

// ======================================================================
// Bandai
// ======================================================================

// 16, 153, 159: FCG-1/2 e LZ93D50. Registros em $6000 (FCG) e/ou $8000 (LZ93D50).
struct BandaiState {
    uint8_t chr[8] = {}, prg = 0, mirroring = 0, irq_enabled = 0, irq_flag = 0;
    uint16_t counter = 0, latch = 0;
    uint8_t ram_enabled = 0;
    uint8_t pad_[3] = {};
};
class BandaiFcg final : public MapperWith<BandaiState> {
public:
    BandaiFcg(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        const int sub = info_.submapper;
        regs_6000_ = info_.mapper == 16 && sub != 5;
        regs_8000_ = info_.mapper != 16 || sub != 4;
        lz93_ = !(info_.mapper == 16 && sub == 4);
        update();
    }
    void cpu_cycle() override {
        if (!s_.irq_enabled) return;
        s_.counter--;
        if (s_.counter == 0) s_.irq_flag = 1;
    }
    bool irq() const override { return s_.irq_flag; }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000) {
            if (info_.mapper == 153) return s_.ram_enabled ? Mapper::cpu_read(addr, open_bus) : open_bus;
            return open_bus & 0xEF;  // EEPROM ausente: linha de dados baixa
        }
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        const bool in6 = addr >= 0x6000 && addr < 0x8000, in8 = addr >= 0x8000;
        if (info_.mapper == 153 && in6) {
            if (s_.ram_enabled) Mapper::cpu_write(addr, v);
            return;
        }
        if (!((in6 && regs_6000_) || (in8 && regs_8000_))) return Mapper::cpu_write(addr, v);
        const int reg = addr & 0x0F;
        // No 153 qualquer um dos registros de CHR leva o bit alto da PRG.
        if (reg < 8) s_.chr[info_.mapper == 153 ? 0 : reg] = v;
        else switch (reg) {
        case 8: s_.prg = v; break;
        case 9: s_.mirroring = v & 3; break;
        case 0xA:
            s_.irq_enabled = v & 1;
            if (lz93_) s_.counter = s_.latch;
            s_.irq_flag = 0;
            break;
        case 0xB:
            if (lz93_) s_.latch = uint16_t((s_.latch & 0xFF00) | v);
            else s_.counter = uint16_t((s_.counter & 0xFF00) | v);
            break;
        case 0xC:
            if (lz93_) s_.latch = uint16_t((s_.latch & 0x00FF) | (v << 8));
            else s_.counter = uint16_t((s_.counter & 0x00FF) | (v << 8));
            break;
        case 0xD: s_.ram_enabled = (v >> 5) & 1; break;
        }
        update();
    }

private:
    void update() {
        if (info_.mapper == 153) {
            // PRG de 512 KB: o bit 0 dos registros de CHR escolhe a metade.
            const int outer = (s_.chr[0] & 1) << 4;
            set_prg16(0, outer | (s_.prg & 15));
            set_prg16(1, outer | 15);
            set_chr8(0);
        } else {
            set_prg16(0, s_.prg & 15);
            set_prg16(1, -1);
            for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i]);
        }
        set_mirroring(kMirVHAB[s_.mirroring]);
    }
    bool regs_6000_ = true, regs_8000_ = true, lz93_ = true;
};

// ======================================================================
// Namco
// ======================================================================

// 19 e 210: Namco 163 / 175 / 340.
struct N163State {
    uint8_t chr[8] = {}, nt[4] = {}, prg[3] = {}, chr_ram_off = 0;
    uint8_t sound_addr = 0, mirroring340 = 0;
    uint8_t nt_written = 0;  // algum registro de nametable ja foi escrito
    uint8_t pad_[1] = {};
    uint16_t counter = 0;
    uint8_t irq_flag = 0;
    uint8_t pad2_[1] = {};
    uint8_t sound_ram[128] = {};
    N163Audio audio;
};
class Namco163 final : public MapperWith<N163State> {
public:
    Namco163(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        n163_ = info_.mapper == 19;
        update();
    }
    double audio_out() const override { return n163_ ? s_.audio.output(s_.sound_ram) : 0.0; }
    void cpu_cycle() override {
        if (!n163_) return;
        s_.audio.cpu_cycle(s_.sound_ram);
        if (!(s_.counter & 0x8000) || (s_.counter & 0x7FFF) == 0x7FFF) return;
        s_.counter++;
        if ((s_.counter & 0x7FFF) == 0x7FFF) s_.irq_flag = 1;
    }
    bool irq() const override { return s_.irq_flag; }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (n163_ && addr >= 0x4800 && addr < 0x6000) {
            switch (addr & 0xF800) {
            case 0x4800: {
                const uint8_t v = s_.sound_ram[s_.sound_addr & 0x7F];
                if (s_.sound_addr & 0x80) s_.sound_addr = uint8_t(0x80 | ((s_.sound_addr + 1) & 0x7F));
                return v;
            }
            case 0x5000: return uint8_t(s_.counter);
            case 0x5800: return uint8_t(s_.counter >> 8);
            }
        }
        return Mapper::cpu_read(addr, open_bus);
    }
    uint8_t peek(uint16_t addr) override {
        if (n163_ && addr >= 0x4800 && addr < 0x5000) return s_.sound_ram[s_.sound_addr & 0x7F];
        return cpu_read(addr, 0);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (n163_ && addr >= 0x4800 && addr < 0x6000) {
                switch (addr & 0xF800) {
                case 0x4800:
                    s_.sound_ram[s_.sound_addr & 0x7F] = v;
                    if (s_.sound_addr & 0x80) s_.sound_addr = uint8_t(0x80 | ((s_.sound_addr + 1) & 0x7F));
                    break;
                case 0x5000: s_.counter = uint16_t((s_.counter & 0xFF00) | v); s_.irq_flag = 0; break;
                case 0x5800: s_.counter = uint16_t((s_.counter & 0x00FF) | (v << 8)); s_.irq_flag = 0; break;
                }
                return;
            }
            return Mapper::cpu_write(addr, v);
        }
        const int idx = (addr - 0x8000) >> 11;  // 0-15
        if (idx < 8) s_.chr[idx] = v;
        else if (idx < 12) { s_.nt[idx - 8] = v; s_.nt_written = 1; }
        else if (idx == 12) {
            s_.prg[0] = v & 0x3F;
            s_.mirroring340 = v >> 6;
            s_.audio.disabled = (v >> 6) & 1;  // N163: bit 6 desliga o som
        }
        else if (idx == 13) { s_.prg[1] = v & 0x3F; s_.chr_ram_off = v >> 6; }
        else if (idx == 14) s_.prg[2] = v & 0x3F;
        else s_.sound_addr = v;
        update();
    }
    uint8_t ppu_read(uint16_t addr) override {
        if (addr < 0x2000 && ciram_page_[addr >> 10] >= 0)
            return ciram_[ciram_page_[addr >> 10] * 1024 + (addr & 0x3FF)];
        return Mapper::ppu_read(addr);
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x2000) {
            if (ciram_page_[addr >> 10] >= 0) ciram_[ciram_page_[addr >> 10] * 1024 + (addr & 0x3FF)] = v;
            return;
        }
        Mapper::ppu_write(addr, v);
    }

protected:
    void load_extra(const uint8_t* in) override {
        MapperWith::load_extra(in);
        update();
    }

private:
    void update() {
        for (int i = 0; i < 3; ++i) set_prg8(i, s_.prg[i]);
        set_prg8(3, -1);
        for (int i = 0; i < 8; ++i) {
            const bool ram_off = (s_.chr_ram_off >> (i < 4 ? 0 : 1)) & 1;
            if (n163_ && s_.chr[i] >= 0xE0 && !ram_off) {
                ciram_page_[i] = int8_t(s_.chr[i] & 1);
            } else {
                ciram_page_[i] = -1;
                set_chr1(i, s_.chr[i]);
            }
        }
        // Dumps de Namco 340 marcados como 19 (Chibi Maruko-chan) nunca escrevem
        // os registros de nametable: ate a primeira escrita, vale o espelhamento
        // do 340 em $E000.
        if (n163_ && s_.nt_written) {
            for (int i = 0; i < 4; ++i) {
                if (s_.nt[i] >= 0xE0) base_.nt_page[i] = uint16_t(s_.nt[i] & 1);
                else set_nt_chr(i, s_.nt[i]);
            }
        } else if (n163_ || info_.submapper != 1) {  // 340: espelhamento em $E000
            static constexpr Mirroring kMir[4] = {Mirroring::SingleA, Mirroring::Vertical, Mirroring::SingleB,
                                                  Mirroring::Horizontal};
            set_mirroring(kMir[s_.mirroring340]);
        }
    }
    bool n163_ = true;
    int8_t ciram_page_[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
};

// 76, 88, 95, 154, 206: Namco 108 (DxROM) e derivados.
struct N108State { uint8_t select = 0, regs[8] = {0, 2, 4, 5, 6, 7, 0, 1}, nt = 0; };
class Namco108 final : public MapperWith<N108State> {
public:
    Namco108(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        if (info_.mapper == 154) s_.nt = (v >> 6) & 1;
        if (addr < 0xA000) {
            if (addr & 1) s_.regs[s_.select & 7] = v;
            else s_.select = v;
        }
        update();
    }

private:
    void update() {
        const uint8_t* r = s_.regs;
        set_prg8(0, r[6] & 0x0F);
        set_prg8(1, r[7] & 0x0F);
        set_prg8(2, -2);
        set_prg8(3, -1);
        switch (info_.mapper) {
        case 76:
            for (int i = 0; i < 4; ++i) set_chr2(i, r[2 + i] & 0x3F);
            break;
        case 88:
        case 154:
            set_chr2(0, (r[0] & 0x3F) >> 1);
            set_chr2(1, (r[1] & 0x3F) >> 1);
            for (int i = 0; i < 4; ++i) set_chr1(4 + i, r[2 + i] | 0x40);
            break;
        default:
            set_chr2(0, (r[0] & 0x3F) >> 1);
            set_chr2(1, (r[1] & 0x3F) >> 1);
            for (int i = 0; i < 4; ++i) set_chr1(4 + i, r[2 + i] & 0x3F);
            break;
        }
        if (info_.mapper == 154) {
            set_mirroring(s_.nt ? Mirroring::SingleB : Mirroring::SingleA);
        } else if (info_.mapper == 95) {
            // Bit 5 dos bancos de 2 KB escolhe a pagina de nametable.
            base_.nt_page[0] = base_.nt_page[1] = (r[0] >> 5) & 1;
            base_.nt_page[2] = base_.nt_page[3] = (r[1] >> 5) & 1;
        }
    }
};

// ======================================================================
// Jaleco
// ======================================================================

// 18: Jaleco SS88006.
struct Ss88006State {
    uint8_t prg[3] = {}, chr[8] = {}, mirroring = 0, ram_ctrl = 0, irq_ctrl = 0, irq_flag = 0;
    uint8_t pad_[1] = {};
    uint16_t latch = 0, counter = 0;
};
class Ss88006 final : public MapperWith<Ss88006State> {
public:
    Ss88006(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_cycle() override {
        if (!(s_.irq_ctrl & 1)) return;
        uint16_t mask = 0xFFFF;
        if (s_.irq_ctrl & 8) mask = 0x000F;
        else if (s_.irq_ctrl & 4) mask = 0x00FF;
        else if (s_.irq_ctrl & 2) mask = 0x0FFF;
        const uint16_t low = uint16_t(s_.counter & mask);
        if (low == 0) s_.irq_flag = 1;
        s_.counter = uint16_t((s_.counter & ~mask) | ((low - 1) & mask));
    }
    bool irq() const override { return s_.irq_flag; }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000 && !(s_.ram_ctrl & 1)) return open_bus;
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if ((s_.ram_ctrl & 3) == 3) Mapper::cpu_write(addr, v);
            return;
        }
        const int reg = addr & 3, n = v & 0x0F;
        auto nib = [&](uint8_t& r, bool hi) { r = hi ? uint8_t((r & 0x0F) | (n << 4)) : uint8_t((r & 0xF0) | n); };
        switch (addr & 0xF000) {
        case 0x8000:
            if (reg < 2) nib(s_.prg[0], reg & 1);
            else nib(s_.prg[1], reg & 1);
            break;
        case 0x9000:
            if (reg < 2) nib(s_.prg[2], reg & 1);
            else if (reg == 2) s_.ram_ctrl = v & 3;
            break;
        case 0xA000: case 0xB000: case 0xC000: case 0xD000: {
            const int bank = ((addr - 0xA000) >> 11) | (reg >> 1);
            nib(s_.chr[bank], reg & 1);
            break;
        }
        case 0xE000:
            s_.latch = uint16_t((s_.latch & ~(0xF << (reg * 4))) | (n << (reg * 4)));
            return;
        case 0xF000:
            switch (reg) {
            case 0: s_.counter = s_.latch; s_.irq_flag = 0; break;
            case 1: s_.irq_ctrl = v & 0x0F; s_.irq_flag = 0; break;
            case 2: s_.mirroring = v & 3; break;
            case 3: break;  // voz por amostras (uPD7756), nao emulada
            }
            break;
        }
        update();
    }

private:
    void update() {
        for (int i = 0; i < 3; ++i) set_prg8(i, s_.prg[i]);
        set_prg8(3, -1);
        for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i]);
        set_mirroring(kMirHVAB[s_.mirroring]);
    }
};

// ======================================================================
// Taito
// ======================================================================

// 33: TC0190. 48: TC0690 (mesmos bancos, IRQ por scanline e espelhamento em $E000).
struct TaitoTcState {
    uint8_t prg[2] = {}, chr[6] = {}, mirroring = 0;
    uint8_t irq_latch = 0, irq_counter = 0, irq_reload = 0, irq_enabled = 0, irq_flag = 0;
    uint8_t delay = 0;
    uint8_t pad_[1] = {};
    uint64_t cycle = 0;
    A12Watch a12;
};
class TaitoTc final : public MapperWith<TaitoTcState> {
public:
    TaitoTc(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        tc0690_ = info_.mapper == 48;
        update();
    }
    void cpu_cycle() override {
        s_.cycle++;
        // A IRQ do TC0690 sai alguns ciclos depois da do MMC3.
        if (s_.delay && --s_.delay == 0) s_.irq_flag = 1;
    }
    bool irq() const override { return s_.irq_flag; }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        const int reg = addr & 3;
        switch (addr & 0xE000) {
        case 0x8000:
            if (reg == 0) {
                s_.prg[0] = v & 0x3F;
                if (!tc0690_) s_.mirroring = (v >> 6) & 1;
            } else if (reg == 1) {
                s_.prg[1] = v & 0x3F;
            } else {
                s_.chr[reg - 2] = v;
            }
            break;
        case 0xA000: s_.chr[2 + reg] = v; break;
        case 0xC000:
            if (!tc0690_) return;
            switch (reg) {
            case 0: s_.irq_latch = uint8_t(v ^ 0xFF); break;
            case 1: s_.irq_counter = 0; s_.irq_reload = 1; break;
            case 2: s_.irq_enabled = 1; break;
            case 3: s_.irq_enabled = 0; s_.irq_flag = 0; s_.delay = 0; break;
            }
            return;
        case 0xE000:
            if (tc0690_ && reg == 0) s_.mirroring = (v >> 6) & 1;
            break;
        }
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
        if (!tc0690_ || !s_.a12.rise(addr, s_.cycle)) return;
        if (s_.irq_counter == 0 || s_.irq_reload) {
            s_.irq_counter = s_.irq_latch;
            s_.irq_reload = 0;
        } else {
            s_.irq_counter--;
        }
        if (s_.irq_counter == 0 && s_.irq_enabled) s_.delay = 4;
    }
    void update() {
        set_prg8(0, s_.prg[0]);
        set_prg8(1, s_.prg[1]);
        set_prg8(2, -2);
        set_prg8(3, -1);
        set_chr2(0, s_.chr[0]);
        set_chr2(1, s_.chr[1]);
        for (int i = 0; i < 4; ++i) set_chr1(4 + i, s_.chr[2 + i]);
        set_mirroring(s_.mirroring ? Mirroring::Horizontal : Mirroring::Vertical);
    }
    bool tc0690_ = false;
};

// 80: Taito X1-005 (registros e 128 bytes de RAM em $7EF0-$7FFF). 207: a mesma
// placa com as nametables ligadas ao bit 7 dos bancos de 2 KB (Fudou Myouou Den).
// 82: Taito X1-017 (RAM de 5 KB em $6000-$73FF, inversao de A12 da CHR).
struct TaitoXState {
    uint8_t chr[6] = {}, prg[3] = {}, mirroring = 0, ram_enable[3] = {}, chr_invert = 0;
    uint8_t ram[128] = {};
};
class TaitoX final : public MapperWith<TaitoXState> {
public:
    TaitoX(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        x1017_ = info_.mapper == 82;
        x1005b_ = info_.mapper == 207;
        update();
    }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x8000) return Mapper::cpu_read(addr, open_bus);
        if (!x1017_) {
            if (addr >= 0x7F00) return s_.ram_enable[0] == 0xA3 ? s_.ram[addr & 0x7F] : open_bus;
            return open_bus;
        }
        if (addr >= 0x6000 && addr < 0x7400 && !prg_ram_.empty()) {
            const int block = addr < 0x6800 ? 0 : addr < 0x7000 ? 1 : 2;
            if (s_.ram_enable[block] == kX1017Key[block]) return prg_ram_[(addr - 0x6000) % prg_ram_.size()];
        }
        return open_bus;
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x6000 || addr >= 0x8000) return;
        if (!x1017_) {
            if (addr >= 0x7F00) {
                if (s_.ram_enable[0] == 0xA3) s_.ram[addr & 0x7F] = v;
                return;
            }
            if (addr < 0x7EF0) return;
            switch (addr & 0x0F) {
            case 0: case 1: s_.chr[addr & 1] = v; break;
            case 2: case 3: case 4: case 5: s_.chr[addr & 7] = v; break;
            case 6: case 7: s_.mirroring = v & 1; break;
            case 8: case 9: s_.ram_enable[0] = v; break;
            case 0xA: case 0xB: s_.prg[0] = v; break;
            case 0xC: case 0xD: s_.prg[1] = v; break;
            default: s_.prg[2] = v; break;
            }
            update();
            return;
        }
        if (addr < 0x7400) {
            const int block = addr < 0x6800 ? 0 : addr < 0x7000 ? 1 : 2;
            if (s_.ram_enable[block] == kX1017Key[block] && !prg_ram_.empty())
                prg_ram_[(addr - 0x6000) % prg_ram_.size()] = v;
            return;
        }
        if (addr < 0x7EF0 || addr > 0x7EFC) return;
        const int r = addr - 0x7EF0;
        if (r < 6) s_.chr[r] = v;
        else if (r == 6) { s_.mirroring = v & 1; s_.chr_invert = (v >> 1) & 1; }
        else if (r < 10) s_.ram_enable[r - 7] = v;
        else s_.prg[r - 10] = uint8_t(v >> 2);
        update();
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }

private:
    static constexpr uint8_t kX1017Key[3] = {0xCA, 0x69, 0x84};
    void update() {
        for (int i = 0; i < 3; ++i) set_prg8(i, s_.prg[i]);
        set_prg8(3, -1);
        const int inv = s_.chr_invert ? 4 : 0;
        set_chr1(0 ^ inv, s_.chr[0] & 0xFE);
        set_chr1(1 ^ inv, s_.chr[0] | 1);
        set_chr1(2 ^ inv, s_.chr[1] & 0xFE);
        set_chr1(3 ^ inv, s_.chr[1] | 1);
        for (int i = 0; i < 4; ++i) set_chr1((4 + i) ^ inv, s_.chr[2 + i]);
        set_mirroring(s_.mirroring ? Mirroring::Vertical : Mirroring::Horizontal);
        if (x1005b_) {
            // 207: o bit 7 dos bancos de 2 KB escolhe a pagina de CIRAM de
            // $2000-$27FF ($7EF0) e de $2800-$2FFF ($7EF1); $7EF6 nao conta.
            base_.nt_page[0] = base_.nt_page[1] = uint16_t(s_.chr[0] >> 7);
            base_.nt_page[2] = base_.nt_page[3] = uint16_t(s_.chr[1] >> 7);
        }
    }
    bool x1017_ = false, x1005b_ = false;
};

// ======================================================================
// Irem
// ======================================================================

// 32: Irem G-101.
struct G101State { uint8_t prg[2] = {}, chr[8] = {}, ctrl = 0; };
class IremG101 final : public MapperWith<G101State> {
public:
    IremG101(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        switch (addr & 0xF000) {
        case 0x8000: s_.prg[0] = v & 0x1F; break;
        case 0x9000: s_.ctrl = v; break;
        case 0xA000: s_.prg[1] = v & 0x1F; break;
        case 0xB000: s_.chr[addr & 7] = v; break;
        default: return Mapper::cpu_write(addr, v);
        }
        update();
    }

private:
    void update() {
        const bool major_league = info_.submapper == 1;
        if ((s_.ctrl & 2) && !major_league) {
            set_prg8(0, -2);
            set_prg8(2, s_.prg[0]);
        } else {
            set_prg8(0, s_.prg[0]);
            set_prg8(2, -2);
        }
        set_prg8(1, s_.prg[1]);
        set_prg8(3, -1);
        for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i]);
        if (major_league) set_mirroring(Mirroring::SingleA);
        else set_mirroring((s_.ctrl & 1) ? Mirroring::Horizontal : Mirroring::Vertical);
    }
};

// 65: Irem H3001.
struct H3001State {
    uint8_t prg[3] = {0, 1, 0xFE}, chr[8] = {}, prg_mode = 0, mirroring = 0, irq_enabled = 0, irq_flag = 0;
    uint8_t pad_[3] = {};
    uint16_t latch = 0, counter = 0;
};
class IremH3001 final : public MapperWith<H3001State> {
public:
    IremH3001(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_cycle() override {
        if (!s_.irq_enabled || s_.counter == 0) return;
        if (--s_.counter == 0) s_.irq_flag = 1;
    }
    bool irq() const override { return s_.irq_flag; }
    void cpu_write(uint16_t addr, uint8_t v) override {
        switch (addr & 0xF000) {
        case 0x8000: s_.prg[0] = v; break;
        case 0xA000: s_.prg[1] = v; break;
        case 0xC000: s_.prg[2] = v; break;
        case 0xB000: s_.chr[addr & 7] = v; break;
        case 0x9000:
            switch (addr & 7) {
            case 0: s_.prg_mode = v >> 7; break;
            case 1: s_.mirroring = v >> 7; break;
            case 3: s_.irq_enabled = v >> 7; s_.irq_flag = 0; return;
            case 4: s_.counter = s_.latch; s_.irq_flag = 0; return;
            case 5: s_.latch = uint16_t((s_.latch & 0x00FF) | (v << 8)); return;
            case 6: s_.latch = uint16_t((s_.latch & 0xFF00) | v); return;
            default: return;
            }
            break;
        default: return Mapper::cpu_write(addr, v);
        }
        update();
    }

private:
    void update() {
        if (s_.prg_mode) {
            set_prg8(0, s_.prg[2]);
            set_prg8(2, s_.prg[0]);
        } else {
            set_prg8(0, s_.prg[0]);
            set_prg8(2, s_.prg[2]);
        }
        set_prg8(1, s_.prg[1]);
        set_prg8(3, -1);
        for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i]);
        set_mirroring(s_.mirroring ? Mirroring::Horizontal : Mirroring::Vertical);
    }
};

// ======================================================================
// Sunsoft
// ======================================================================

// 68: Sunsoft-4 (nametables podem vir da CHR ROM).
struct Sunsoft4State { uint8_t chr[4] = {}, nt[2] = {}, ctrl = 0, prg = 0; };
class Sunsoft4 final : public MapperWith<Sunsoft4State> {
public:
    Sunsoft4(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000 && !(s_.prg & 0x10)) return open_bus;
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (s_.prg & 0x10) Mapper::cpu_write(addr, v);
            return;
        }
        const int r = (addr >> 12) & 7;
        if (r < 4) s_.chr[r] = v;
        else if (r < 6) s_.nt[r - 4] = v | 0x80;
        else if (r == 6) s_.ctrl = v;
        else s_.prg = v;
        update();
    }

private:
    void update() {
        set_prg16(0, s_.prg & 0x0F);
        set_prg16(1, -1);
        for (int i = 0; i < 4; ++i) set_chr2(i, s_.chr[i]);
        const int m = s_.ctrl & 3;
        set_mirroring(kMirVHAB[m]);
        if (s_.ctrl & 0x10) {
            static constexpr uint8_t kSel[4][4] = {{0, 1, 0, 1}, {0, 0, 1, 1}, {0, 0, 0, 0}, {1, 1, 1, 1}};
            for (int i = 0; i < 4; ++i) set_nt_chr(i, s_.nt[kSel[m][i]]);
        }
    }
};

// 69: Sunsoft FME-7 / 5A / 5B (com o som do 5B).
struct Fme7State {
    uint8_t command = 0, chr[8] = {}, prg[4] = {}, mirroring = 0, irq_ctrl = 0, irq_flag = 0;
    uint16_t counter = 0;
    uint16_t pad_ = 0;
    Sunsoft5bAudio audio;
};
class Fme7 final : public MapperWith<Fme7State> {
public:
    Fme7(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_cycle() override {
        s_.audio.cpu_cycle();
        if (!(s_.irq_ctrl & 0x80)) return;
        if (s_.counter == 0 && (s_.irq_ctrl & 1)) s_.irq_flag = 1;
        s_.counter--;
    }
    double audio_out() const override { return s_.audio.output(); }
    bool irq() const override { return s_.irq_flag; }
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000 && addr < 0x8000) {
            const uint8_t r = s_.prg[0];
            if (!(r & 0x40)) return prg_rom_[rom6000_ + (addr & 0x1FFF)];
            if (!(r & 0x80) || prg_ram_.empty()) return open_bus;
            return prg_ram_[(addr & 0x1FFF) % prg_ram_.size()];
        }
        return Mapper::cpu_read(addr, open_bus);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            if (addr >= 0x6000 && (s_.prg[0] & 0xC0) == 0xC0 && !prg_ram_.empty())
                prg_ram_[(addr & 0x1FFF) % prg_ram_.size()] = v;
            return;
        }
        switch (addr & 0xE000) {
        case 0x8000: s_.command = v & 0x0F; return;
        case 0xA000: break;
        case 0xC000: s_.audio.write_select(v); return;
        default: s_.audio.write_data(v); return;
        }
        const int c = s_.command;
        if (c < 8) s_.chr[c] = v;
        else if (c < 12) s_.prg[c - 8] = v;
        else if (c == 12) s_.mirroring = v & 3;
        else if (c == 13) { s_.irq_ctrl = v; s_.irq_flag = 0; }
        else if (c == 14) s_.counter = uint16_t((s_.counter & 0xFF00) | v);
        else s_.counter = uint16_t((s_.counter & 0x00FF) | (v << 8));
        update();
    }

protected:
    void load_extra(const uint8_t* in) override {
        MapperWith::load_extra(in);
        update();
    }

private:
    void update() {
        const int count = int(prg_rom_.size() / 8192);
        rom6000_ = count ? uint32_t((unsigned(s_.prg[0] & 0x3F) % unsigned(count)) * 8192u) : 0;
        for (int i = 0; i < 3; ++i) set_prg8(i, s_.prg[i + 1] & 0x3F);
        set_prg8(3, -1);
        for (int i = 0; i < 8; ++i) set_chr1(i, s_.chr[i]);
        set_mirroring(kMirVHAB[s_.mirroring]);
    }
    uint32_t rom6000_ = 0;
};

// ======================================================================
// Tengen
// ======================================================================

// 64: RAMBO-1 (parecido com o MMC3, com mais registros e IRQ por ciclos).
struct Rambo1State {
    uint8_t select = 0, regs[16] = {}, mirroring = 0;
    uint8_t irq_latch = 0, irq_counter = 0, irq_reload = 0, irq_enabled = 0, irq_flag = 0, irq_cycle_mode = 0;
    uint8_t prescaler = 0, delay = 0;
    uint8_t pad_[6] = {};
    uint64_t cycle = 0;
    A12Watch a12;
};
class Rambo1 final : public MapperWith<Rambo1State> {
public:
    Rambo1(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void cpu_cycle() override {
        s_.cycle++;
        if (s_.delay && --s_.delay == 0) s_.irq_flag = 1;
        if (s_.irq_cycle_mode && ++s_.prescaler == 4) {
            s_.prescaler = 0;
            clock_irq();
        }
    }
    bool irq() const override { return s_.irq_flag; }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        const bool odd = addr & 1;
        switch (addr & 0xE000) {
        case 0x8000:
            if (odd) s_.regs[s_.select & 0x0F] = v;
            else s_.select = v;
            break;
        case 0xA000:
            if (!odd) s_.mirroring = v & 1;
            break;
        case 0xC000:
            if (odd) {
                s_.irq_cycle_mode = v & 1;
                s_.prescaler = 0;
                s_.irq_reload = 1;
            } else {
                s_.irq_latch = v;
            }
            return;
        case 0xE000:
            if (odd) {
                s_.irq_enabled = 1;
            } else {
                s_.irq_enabled = 0;
                s_.irq_flag = 0;
                s_.delay = 0;
            }
            return;
        }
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
        if (s_.a12.rise(addr, s_.cycle) && !s_.irq_cycle_mode) clock_irq();
    }
    void clock_irq() {
        if (s_.irq_reload) {
            // Recarga com latch diferente de zero conta um a mais.
            s_.irq_counter = uint8_t(s_.irq_latch ? s_.irq_latch + 1 : 0);
            s_.irq_reload = 0;
        } else if (s_.irq_counter == 0) {
            s_.irq_counter = s_.irq_latch;
        } else {
            s_.irq_counter--;
        }
        if (s_.irq_counter == 0 && s_.irq_enabled) s_.delay = s_.irq_cycle_mode ? 1 : 2;
    }
    void update() {
        const uint8_t* r = s_.regs;
        if (s_.select & 0x40) {
            set_prg8(0, r[15]);
            set_prg8(1, r[6]);
            set_prg8(2, r[7]);
        } else {
            set_prg8(0, r[6]);
            set_prg8(1, r[7]);
            set_prg8(2, r[15]);
        }
        set_prg8(3, -1);
        const int inv = (s_.select & 0x80) ? 4 : 0;
        int bank[8];
        if (s_.select & 0x20) {
            bank[0 ^ inv] = r[0];
            bank[1 ^ inv] = r[8];
            bank[2 ^ inv] = r[1];
            bank[3 ^ inv] = r[9];
        } else {
            bank[0 ^ inv] = r[0] & 0xFE;
            bank[1 ^ inv] = r[0] | 1;
            bank[2 ^ inv] = r[1] & 0xFE;
            bank[3 ^ inv] = r[1] | 1;
        }
        for (int i = 0; i < 4; ++i) bank[(4 + i) ^ inv] = r[2 + i];
        for (int i = 0; i < 8; ++i) set_chr1(i, bank[i]);
        if (info_.mapper == 158) {
            // 800037: CHR A17 vai ao A10 da CIRAM, como no TxSROM. Cada
            // nametable usa o bit 7 do banco da janela correspondente em
            // $0000-$0FFF e o registro $A000 nao existe.
            for (int n = 0; n < 4; ++n) base_.nt_page[n] = uint16_t((bank[n] >> 7) & 1);
        } else {
            set_mirroring(s_.mirroring ? Mirroring::Horizontal : Mirroring::Vertical);
        }
    }
};

} // namespace

std::unique_ptr<Mapper> create_mapper_extra(const CartInfo& info, std::span<const uint8_t> prg,
                                            std::span<const uint8_t> chr) {
    switch (info.mapper) {
    case 5: return create_mmc5(info, prg, chr);
    case 15: return std::make_unique<M15>(info, prg, chr);
    case 16:
    case 153:
    case 159:
        // Dumps antigos do 153 (512 KB de PRG, CHR RAM) vieram marcados como 16.
        if (info.mapper == 16 && !info.nes2 && info.prg_rom_size == 524288 && info.chr_rom_size == 0) {
            CartInfo fixed = info;
            fixed.mapper = 153;
            return std::make_unique<BandaiFcg>(fixed, prg, chr);
        }
        return std::make_unique<BandaiFcg>(info, prg, chr);
    case 18: return std::make_unique<Ss88006>(info, prg, chr);
    case 19: case 210: return std::make_unique<Namco163>(info, prg, chr);
    case 21: case 22: case 23: case 25: return std::make_unique<Vrc24>(info, prg, chr);
    case 24: case 26: return std::make_unique<Vrc6>(info, prg, chr);
    case 32: return std::make_unique<IremG101>(info, prg, chr);
    case 85: return std::make_unique<Vrc7>(info, prg, chr);
    case 33: case 48: return std::make_unique<TaitoTc>(info, prg, chr);
    case 64: case 158: return std::make_unique<Rambo1>(info, prg, chr);
    case 65: return std::make_unique<IremH3001>(info, prg, chr);
    case 68: return std::make_unique<Sunsoft4>(info, prg, chr);
    case 69: return std::make_unique<Fme7>(info, prg, chr);
    case 70: return std::make_unique<Bandai74161>(info, prg, chr, false);
    case 152: return std::make_unique<Bandai74161>(info, prg, chr, true);
    case 72: return std::make_unique<Jf17>(info, prg, chr, false);
    case 92: return std::make_unique<Jf17>(info, prg, chr, true);
    case 75: return std::make_unique<Vrc1>(info, prg, chr);
    case 76: case 88: case 95: case 154: case 206: return std::make_unique<Namco108>(info, prg, chr);
    case 78: return std::make_unique<M78>(info, prg, chr);
    case 79: case 146: return std::make_unique<Nina06>(info, prg, chr, false);
    case 113: return std::make_unique<Nina06>(info, prg, chr, true);
    case 80: case 82: case 207: return std::make_unique<TaitoX>(info, prg, chr);
    case 86: return std::make_unique<M86>(info, prg, chr);
    case 87: return std::make_unique<M87>(info, prg, chr);
    case 89: return std::make_unique<M89>(info, prg, chr);
    case 93: return std::make_unique<SimpleLatch>(info, prg, chr, SimpleLatch::K93);
    case 94: return std::make_unique<SimpleLatch>(info, prg, chr, SimpleLatch::K94);
    case 97: return std::make_unique<SimpleLatch>(info, prg, chr, SimpleLatch::K97);
    case 107: return std::make_unique<SimpleLatch>(info, prg, chr, SimpleLatch::K107);
    case 140: return std::make_unique<SimpleLatch>(info, prg, chr, SimpleLatch::K140);
    case 180: return std::make_unique<SimpleLatch>(info, prg, chr, SimpleLatch::K180);
    case 184: return std::make_unique<Sunsoft1>(info, prg, chr);
    case 185: return std::make_unique<M185>(info, prg, chr);
    case 232: return std::make_unique<M232>(info, prg, chr);
    default: return create_mapper_more(info, prg, chr);
    }
}

} // namespace playtendo::vega
