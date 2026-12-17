// Vega: ASIC da J.Y. Company (mappers 35, 90, 209 e 211).
//
// Bancos de PRG em quatro modos (32/16/8 KB e 8 KB com os bits do banco
// espelhados), CHR em 8/4/2/1 KB com latch opcional no estilo do MMC4,
// nametables vindas da CHR ROM, espelhamento por nametable, IRQ com
// prescaler e quatro fontes de clock, multiplicador e acumulador em $58xx.
// Escrito a partir da descricao de hardware do ASIC (registradores e bits).
#include "mapper_util.hpp"

namespace playtendo::vega {
namespace {

struct JyState {
    uint8_t prg[4] = {};
    uint8_t chr_lo[8] = {}, chr_hi[8] = {};
    uint8_t nt_lo[4] = {}, nt_hi[4] = {};
    uint8_t mode = 0, mirror = 0, ppu = 0, outer = 0;  // $D000-$D003
    uint8_t irq_enabled = 0, irq_mode = 0, irq_prescaler = 0, irq_counter = 0, irq_xor = 0, irq_flag = 0;
    uint8_t mul_a = 0, mul_b = 0;
    uint8_t acc = 0, test = 0;
    uint8_t latch[2] = {};
    uint8_t a12 = 0;
    uint8_t rom6000 = 0;  // banco de 8 KB em $6000 quando $D000 bit 7 = 1
    uint8_t pad_[2] = {};
};

class JyAsic final : public MapperWith<JyState> {
public:
    JyAsic(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        // A placa do 90 tem o jumper que desliga nametables em ROM e o
        // espelhamento estendido.
        rom_nt_allowed_ = info_.mapper != 90;
        update();
    }

    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x8000) return Mapper::cpu_read(addr, open_bus);
        if (addr >= 0x6000) {
            if (s_.mode & 0x80) return prg_rom_[(size_t(s_.rom6000) * 8192 + (addr & 0x1FFF)) % prg_rom_.size()];
            return prg_ram_read(addr, open_bus);
        }
        if (addr == 0x5000) return uint8_t(open_bus & 0x3F);  // jumpers JJ = 0
        if ((addr & 0xF800) == 0x5800) {
            const unsigned product = unsigned(s_.mul_a) * s_.mul_b;
            switch (addr & 3) {
            case 0: return uint8_t(product);
            case 1: return uint8_t(product >> 8);
            case 2: return s_.acc;
            default: return s_.test;
            }
        }
        return open_bus;
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }

    void cpu_write(uint16_t addr, uint8_t v) override {
        if ((s_.irq_mode & 3) == 3) clock_irq();  // fonte: escritas da CPU
        if (addr < 0x8000) {
            if (addr >= 0x6000) {
                if (!(s_.mode & 0x80)) prg_ram_write(addr, v);
                return;
            }
            if ((addr & 0xF800) == 0x5800) {
                switch (addr & 3) {
                case 0: s_.mul_a = v; break;
                case 1: s_.mul_b = v; break;
                case 2: s_.acc = uint8_t(s_.acc + v); break;
                default: s_.acc = 0; s_.test = v; break;
                }
            }
            return;
        }
        const uint16_t page = addr & 0xF000;
        if (page != 0xC000 && (addr & 0x0800)) return;  // A11 = 1 ignora a escrita
        switch (page) {
        case 0x8000: s_.prg[addr & 3] = v; break;
        case 0x9000: s_.chr_lo[addr & 7] = v; break;
        case 0xA000: s_.chr_hi[addr & 7] = v; break;
        case 0xB000:
            if (addr & 4) s_.nt_hi[addr & 3] = v;
            else s_.nt_lo[addr & 3] = v;
            break;
        case 0xC000:
            switch (addr & 7) {
            case 0: if (v & 1) irq_enable(); else irq_disable(); break;
            case 1: s_.irq_mode = v; break;
            case 2: irq_disable(); break;
            case 3: irq_enable(); break;
            case 4: s_.irq_prescaler = uint8_t(v ^ s_.irq_xor); break;
            case 5: s_.irq_counter = uint8_t(v ^ s_.irq_xor); break;
            case 6: s_.irq_xor = v; break;
            default: break;  // $C007: modo sem funcao conhecida
            }
            return;
        case 0xD000:
            switch (addr & 3) {
            case 0: s_.mode = v; break;
            case 1: s_.mirror = v; break;
            case 2: s_.ppu = v; break;
            default: s_.outer = v; break;
            }
            break;
        default: return;
        }
        update();
    }

    uint8_t ppu_read(uint16_t addr) override {
        const uint8_t v = Mapper::ppu_read(addr);
        if ((s_.irq_mode & 3) == 2) clock_irq();  // fonte: leituras da PPU
        if (addr < 0x2000 && (s_.outer & 0x80)) {
            const unsigned low = addr & 0x0FF8;
            const int half = (addr >> 12) & 1;
            if (low == 0x0FD8 && s_.latch[half] != 0) { s_.latch[half] = 0; update_chr(); }
            else if (low == 0x0FE8 && s_.latch[half] != 1) { s_.latch[half] = 1; update_chr(); }
        }
        return v;
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x2000 && chr_is_ram_ && !(s_.ppu & 0x40)) return;  // CHR protegida
        Mapper::ppu_write(addr, v);
    }
    void ppu_addr(uint16_t addr) override {
        const uint8_t a12 = (addr & 0x1000) ? 1 : 0;
        if (a12 && !s_.a12 && (s_.irq_mode & 3) == 1) clock_irq();  // A12 sem filtro
        s_.a12 = a12;
    }
    void cpu_cycle() override {
        if ((s_.irq_mode & 3) == 0) clock_irq();  // fonte: M2
    }
    bool irq() const override { return s_.irq_flag; }

private:
    void irq_enable() { s_.irq_enabled = 1; }
    void irq_disable() {
        s_.irq_enabled = 0;
        s_.irq_flag = 0;
        s_.irq_prescaler = 0;
    }
    // Prescaler (mascara $FF ou $07) e contador de 8 bits, subindo ou
    // descendo; a volta do contador gera a IRQ.
    void clock_irq() {
        if (!s_.irq_enabled) return;
        const int dir = s_.irq_mode >> 6;
        if (dir == 0 || dir == 3) return;
        const uint8_t mask = (s_.irq_mode & 4) ? 0x07 : 0xFF;
        bool carry;
        if (dir == 1) {
            s_.irq_prescaler++;
            carry = (s_.irq_prescaler & mask) == 0;
        } else {
            s_.irq_prescaler--;
            carry = (s_.irq_prescaler & mask) == mask;
        }
        if (!carry) return;
        if (dir == 1) {
            if (++s_.irq_counter == 0) s_.irq_flag = 1;
        } else {
            if (--s_.irq_counter == 0xFF) s_.irq_flag = 1;
        }
    }

    // Modo 3: os bits 0-6 do numero do banco entram espelhados.
    static int reverse7(int b) {
        int r = 0;
        for (int i = 0; i < 7; ++i)
            if (b & (1 << i)) r |= 1 << (6 - i);
        return (b & 0x80) | r;
    }
    // Banco de 8 KB dentro do bloco externo de 512 KB ($D003 bits 2-1).
    int prg8(int bank) const { return (bank & 0x3F) | (((s_.outer >> 1) & 3) << 6); }

    void update() {
        update_prg();
        update_chr();
        update_nt();
    }

    void update_prg() {
        const int mode = s_.mode & 3;
        const bool last_switchable = s_.mode & 4;
        auto reg = [&](int i) { return mode == 3 ? reverse7(s_.prg[i]) : int(s_.prg[i]); };
        const int last = last_switchable ? reg(3) : 0xFF;
        switch (mode) {
        case 0:
            for (int i = 0; i < 4; ++i) set_prg8(i, prg8(last * 4 + i));
            s_.rom6000 = uint8_t(prg8(reg(3) * 4 + 3));
            break;
        case 1:
            set_prg8(0, prg8(reg(1) * 2));
            set_prg8(1, prg8(reg(1) * 2 + 1));
            set_prg8(2, prg8(last * 2));
            set_prg8(3, prg8(last * 2 + 1));
            s_.rom6000 = uint8_t(prg8(reg(3) * 2 + 1));
            break;
        default:
            for (int i = 0; i < 3; ++i) set_prg8(i, prg8(reg(i)));
            set_prg8(3, prg8(last));
            s_.rom6000 = uint8_t(prg8(reg(3)));
            break;
        }
    }

    // Banco de 1 KB com o bloco externo: 256 KB com A18 do bit 0, ou 512 KB;
    // A19-A20 dos bits 4-3 de $D003.
    int chr1k(int bank) const {
        const bool big = s_.outer & 0x20;
        int b = big ? (bank & 0x1FF) : ((bank & 0xFF) | ((s_.outer & 1) << 8));
        return b | (((s_.outer >> 3) & 3) << 9);
    }
    int chr_reg(int i) const { return s_.chr_lo[i] | (s_.chr_hi[i] << 8); }

    void update_chr() {
        switch ((s_.mode >> 3) & 3) {
        case 0:
            for (int i = 0; i < 8; ++i) set_chr1(i, chr1k(chr_reg(0) * 8 + i));
            break;
        case 1: {
            const bool latch_mode = s_.outer & 0x80;
            const int r0 = latch_mode ? (s_.latch[0] ? 2 : 0) : 0;
            const int r1 = latch_mode ? (s_.latch[1] ? 6 : 4) : 4;
            for (int i = 0; i < 4; ++i) {
                set_chr1(i, chr1k(chr_reg(r0) * 4 + i));
                set_chr1(4 + i, chr1k(chr_reg(r1) * 4 + i));
            }
            break;
        }
        case 2:
            for (int w = 0; w < 4; ++w)
                for (int i = 0; i < 2; ++i) set_chr1(w * 2 + i, chr1k(chr_reg(w * 2) * 2 + i));
            break;
        default:
            for (int i = 0; i < 8; ++i) set_chr1(i, chr1k(chr_reg(i)));
            break;
        }
    }

    void update_nt() {
        const bool rom_nt = rom_nt_allowed_ && (s_.mode & 0x20) && !chr_.empty() && !chr_is_ram_;
        const bool extended = rom_nt_allowed_ && (s_.mirror & 0x08);
        if (!rom_nt && !extended) {
            static constexpr Mirroring kMm[4] = {Mirroring::Vertical, Mirroring::Horizontal, Mirroring::SingleA,
                                                 Mirroring::SingleB};
            // MM = 0 liga A10 da CIRAM em PPU A10 (paginas lado a lado:
            // espelhamento vertical); MM = 1 usa PPU A11 (horizontal).
            set_mirroring(kMm[s_.mirror & 3]);
            return;
        }
        for (int n = 0; n < 4; ++n) {
            bool from_rom = false;
            if (rom_nt) {
                if (s_.mode & 0x40) from_rom = true;
                else from_rom = ((s_.nt_lo[n] ^ s_.ppu) & 0x80) != 0;
            }
            if (from_rom) set_nt_chr(n, s_.nt_lo[n] | (s_.nt_hi[n] << 8));
            else base_.nt_page[n] = uint16_t(s_.nt_lo[n] & 1);
        }
    }

    bool rom_nt_allowed_ = true;
};

} // namespace

std::unique_ptr<Mapper> create_mapper_jy(const CartInfo& info, std::span<const uint8_t> prg,
                                         std::span<const uint8_t> chr) {
    switch (info.mapper) {
    case 35: case 90: case 209: case 211: return std::make_unique<JyAsic>(info, prg, chr);
    default: return create_mapper_sachen(info, prg, chr);
    }
}

} // namespace playtendo::vega
