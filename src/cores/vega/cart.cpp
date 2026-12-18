#include "cart.hpp"

#include <cstring>

namespace playtendo::vega {

bool parse_ines(std::span<const uint8_t> rom, CartInfo& info, size_t& prg_offset) {
    if (rom.size() < 16 || rom[0] != 'N' || rom[1] != 'E' || rom[2] != 'S' || rom[3] != 0x1A) return false;
    const uint8_t f6 = rom[6], f7 = rom[7];
    info = CartInfo{};
    info.nes2 = (f7 & 0x0C) == 0x08;
    info.mapper = uint16_t((f6 >> 4) | (f7 & 0xF0));
    info.battery = f6 & 0x02;
    info.mirroring = (f6 & 0x08) ? Mirroring::FourScreen : ((f6 & 0x01) ? Mirroring::Vertical : Mirroring::Horizontal);

    size_t prg_units = rom[4], chr_units = rom[5];
    if (info.nes2) {
        info.mapper |= uint16_t((rom[8] & 0x0F) << 8);
        info.submapper = rom[8] >> 4;
        prg_units |= size_t(rom[9] & 0x0F) << 8;
        chr_units |= size_t(rom[9] & 0xF0) << 4;
        const int pram = rom[10] & 0x0F, pnv = rom[10] >> 4;
        const int cram = rom[11] & 0x0F;
        info.prg_ram_size = (pram ? (64u << pram) : 0) + (pnv ? (64u << pnv) : 0);
        info.chr_ram_size = cram ? (64u << (rom[11] & 0x0F)) : 0;
        info.timing = rom[12] & 3;
        if ((f7 & 3) == 1) {
            info.vs = 1;
            info.vs_ppu = rom[13] & 0x0F;
            info.vs_hw = rom[13] >> 4;
        }
    } else {
        // iNES 1.0: sem informacao confiavel de RAM; 8 KB cobre quase todos.
        info.prg_ram_size = 8192;
        if (rom.size() > 15 && (rom[12] | rom[13] | rom[14] | rom[15]) != 0) info.mapper &= 0x0F; // lixo "DiskDude!"
        else if (f7 & 1) info.vs = 1;  // bit Vs. Unisystem do iNES 1.0 (PPU desconhecida: 2C03)
    }
    info.prg_rom_size = prg_units * 16384;
    info.chr_rom_size = chr_units * 8192;
    if (info.chr_rom_size == 0 && info.chr_ram_size == 0) info.chr_ram_size = 8192;
    if (info.prg_ram_size == 0) info.prg_ram_size = 8192;

    prg_offset = 16 + ((f6 & 0x04) ? 512 : 0);
    // Dumps com header inconsistente: bit de trainer sem os 512 bytes, ou
    // CHR declarada maior que o arquivo. Vale o que o arquivo tem.
    if (rom.size() < prg_offset + info.prg_rom_size + info.chr_rom_size && prg_offset > 16 &&
        rom.size() >= 16 + info.prg_rom_size + info.chr_rom_size)
        prg_offset = 16;
    if (rom.size() < prg_offset + info.prg_rom_size + info.chr_rom_size && rom.size() >= prg_offset + info.prg_rom_size) {
        info.chr_rom_size = (rom.size() - prg_offset - info.prg_rom_size) / 8192 * 8192;
        if (info.chr_rom_size == 0 && info.chr_ram_size == 0) info.chr_ram_size = 8192;
    }
    if (rom.size() < prg_offset + info.prg_rom_size + info.chr_rom_size) return false;
    return info.prg_rom_size > 0;
}

Mapper::Mapper(const CartInfo& info, std::span<const uint8_t> prg, std::span<const uint8_t> chr)
    : info_(info), prg_rom_(prg.begin(), prg.end()) {
    if (chr.empty()) {
        chr_.assign(info.chr_ram_size ? info.chr_ram_size : 8192, 0);
        chr_is_ram_ = true;
    } else {
        chr_.assign(chr.begin(), chr.end());
    }
    prg_ram_.assign(info.prg_ram_size, 0);
    set_prg32(0);
    if (prg_rom_.size() <= 16384) {
        set_prg16(0, 0);
        set_prg16(1, 0);
    }
    set_chr8(0);
    set_mirroring(info.mirroring);
}

void Mapper::set_prg8(int slot, int bank) {
    const int count = int(prg_rom_.size() / 8192);
    if (count == 0) return;
    if (bank < 0) bank += count;
    base_.prg_off[slot & 3] = uint32_t((unsigned(bank) % unsigned(count)) * 8192u);
}
void Mapper::set_prg16(int slot, int bank) {
    const int count = int(prg_rom_.size() / 16384);
    if (count == 0) return;
    if (bank < 0) bank += count;
    const uint32_t off = uint32_t((unsigned(bank) % unsigned(count)) * 16384u);
    base_.prg_off[slot * 2] = off;
    base_.prg_off[slot * 2 + 1] = off + 8192;
}
void Mapper::set_prg32(int bank) {
    const int count = int(prg_rom_.size() / 32768);
    if (count == 0) {
        set_prg16(0, 0);
        set_prg16(1, 0);
        return;
    }
    if (bank < 0) bank += count;
    const uint32_t off = uint32_t((unsigned(bank) % unsigned(count)) * 32768u);
    for (int i = 0; i < 4; ++i) base_.prg_off[i] = off + uint32_t(i) * 8192u;
}
void Mapper::set_chr1(int slot, int bank) {
    const int count = int(chr_.size() / 1024);
    if (count == 0) return;
    if (bank < 0) bank += count;
    base_.chr_off[slot & 7] = uint32_t((unsigned(bank) % unsigned(count)) * 1024u);
}
void Mapper::set_chr2(int slot, int bank) {
    set_chr1(slot * 2, bank * 2);
    set_chr1(slot * 2 + 1, bank * 2 + 1);
}
void Mapper::set_chr4(int slot, int bank) {
    for (int i = 0; i < 4; ++i) set_chr1(slot * 4 + i, bank * 4 + i);
}
void Mapper::set_chr8(int bank) {
    for (int i = 0; i < 8; ++i) set_chr1(i, bank * 8 + i);
}
void Mapper::set_mirroring(Mirroring m) {
    static constexpr uint16_t kPages[5][4] = {
        {0, 0, 1, 1}, // horizontal
        {0, 1, 0, 1}, // vertical
        {0, 0, 0, 0}, // tela unica A
        {1, 1, 1, 1}, // tela unica B
        {0, 1, 2, 3}, // quatro telas
    };
    std::memcpy(base_.nt_page, kPages[int(m)], sizeof(base_.nt_page));
}
void Mapper::set_nt_chr(int slot, int bank) {
    const int count = int(chr_.size() / 1024);
    if (count == 0) return;
    base_.nt_page[slot & 3] = uint16_t(kNtChr + (unsigned(bank) % unsigned(count)));
}

uint8_t Mapper::prg_ram_read(uint16_t addr, uint8_t open_bus) const {
    if (!base_.prg_ram_enabled || prg_ram_.empty()) return open_bus;
    return prg_ram_[(addr - 0x6000) % prg_ram_.size()];
}
void Mapper::prg_ram_write(uint16_t addr, uint8_t v) {
    if (!base_.prg_ram_enabled || !base_.prg_ram_writable || prg_ram_.empty()) return;
    prg_ram_[(addr - 0x6000) % prg_ram_.size()] = v;
}

uint8_t Mapper::cpu_read(uint16_t addr, uint8_t open_bus) {
    if (addr >= 0x8000) return prg_rom_[base_.prg_off[(addr >> 13) & 3] + (addr & 0x1FFF)];
    if (addr >= 0x6000) return prg_ram_read(addr, open_bus);
    return open_bus;
}
void Mapper::cpu_write(uint16_t addr, uint8_t value) {
    if (addr >= 0x6000 && addr < 0x8000) prg_ram_write(addr, value);
}

uint8_t Mapper::ppu_read(uint16_t addr) {
    if (addr < 0x2000) return chr_[base_.chr_off[addr >> 10] + (addr & 0x3FF)];
    const uint16_t page = base_.nt_page[(addr >> 10) & 3];
    if (page >= kNtChr) return chr_[size_t(page - kNtChr) * 1024 + (addr & 0x3FF)];
    return ciram_[page * 1024 + (addr & 0x3FF)];
}
void Mapper::ppu_write(uint16_t addr, uint8_t value) {
    if (addr < 0x2000) {
        if (chr_is_ram_) chr_[base_.chr_off[addr >> 10] + (addr & 0x3FF)] = value;
        return;
    }
    const uint16_t page = base_.nt_page[(addr >> 10) & 3];
    if (page >= kNtChr) return;
    ciram_[page * 1024 + (addr & 0x3FF)] = value;
}

std::span<uint8_t> Mapper::battery_ram() {
    if (!info_.battery) return {};
    return {prg_ram_.data(), prg_ram_.size()};
}

size_t Mapper::state_size() const {
    return sizeof(base_) + sizeof(ciram_) + prg_ram_.size() + (chr_is_ram_ ? chr_.size() : 0) + extra_size();
}
void Mapper::save(uint8_t* out) const {
    std::memcpy(out, &base_, sizeof(base_)); out += sizeof(base_);
    std::memcpy(out, ciram_, sizeof(ciram_)); out += sizeof(ciram_);
    std::memcpy(out, prg_ram_.data(), prg_ram_.size()); out += prg_ram_.size();
    if (chr_is_ram_) { std::memcpy(out, chr_.data(), chr_.size()); out += chr_.size(); }
    save_extra(out);
}
void Mapper::load(const uint8_t* in) {
    std::memcpy(&base_, in, sizeof(base_)); in += sizeof(base_);
    std::memcpy(ciram_, in, sizeof(ciram_)); in += sizeof(ciram_);
    std::memcpy(prg_ram_.data(), in, prg_ram_.size()); in += prg_ram_.size();
    if (chr_is_ram_) { std::memcpy(chr_.data(), in, chr_.size()); in += chr_.size(); }
    load_extra(in);
}

std::unique_ptr<Mapper> create_mapper_for(const CartInfo& info, std::span<const uint8_t> prg,
                                          std::span<const uint8_t> chr); // mappers.cpp

std::vector<uint8_t> build_ines(std::span<const uint8_t> raw, const CartInfo& info) {
    std::vector<uint8_t> out(16 + raw.size());
    const size_t prg_units = info.prg_rom_size / 16384, chr_units = info.chr_rom_size / 8192;
    // Tamanho de RAM em NES 2.0: 64 << n bytes.
    auto shift_of = [](size_t bytes) {
        uint8_t n = 0;
        while (n < 15 && (size_t(64) << n) < bytes) ++n;
        return bytes ? n : uint8_t(0);
    };
    out[0] = 'N'; out[1] = 'E'; out[2] = 'S'; out[3] = 0x1A;
    out[4] = uint8_t(prg_units);
    out[5] = uint8_t(chr_units);
    uint8_t f6 = uint8_t((info.mapper & 0x0F) << 4);
    if (info.mirroring == Mirroring::Vertical) f6 |= 0x01;
    if (info.mirroring == Mirroring::FourScreen) f6 |= 0x08;
    if (info.battery) f6 |= 0x02;
    out[6] = f6;
    out[7] = uint8_t((info.mapper & 0xF0) | 0x08);
    out[8] = uint8_t(((info.mapper >> 8) & 0x0F) | (info.submapper << 4));
    out[9] = uint8_t(((prg_units >> 8) & 0x0F) | ((chr_units >> 8) << 4));
    const uint8_t ram = shift_of(info.prg_ram_size);
    out[10] = info.battery ? uint8_t(ram << 4) : ram;
    out[11] = chr_units ? 0 : shift_of(info.chr_ram_size ? info.chr_ram_size : 8192);
    out[12] = info.timing;
    if (info.vs) {
        out[7] |= 0x01;
        out[13] = uint8_t((info.vs_ppu & 0x0F) | (info.vs_hw << 4));
    }
    std::memcpy(out.data() + 16, raw.data(), raw.size());
    return out;
}

std::unique_ptr<Mapper> create_mapper(std::span<const uint8_t> rom_file) {
    CartInfo info;
    size_t off = 0;
    if (!parse_ines(rom_file, info, off)) return nullptr;
    auto prg = rom_file.subspan(off, info.prg_rom_size);
    auto chr = rom_file.subspan(off + info.prg_rom_size, info.chr_rom_size);
    return create_mapper_for(info, prg, chr);
}

} // namespace playtendo::vega
