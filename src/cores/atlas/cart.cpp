#include "cart.hpp"

namespace playtendo::atlas {

namespace {

// Campos relativos ao inicio do bloco do header interno ($xxFFB0).
constexpr uint32_t kTitle = 0x10, kMap = 0x25, kChipset = 0x26, kRomSize = 0x27, kSramSize = 0x28,
                   kRegion = 0x29, kComplement = 0x2C, kChecksum = 0x2E, kReset = 0x4C;

uint16_t le16(const std::vector<uint8_t>& r, uint32_t at) { return uint16_t(r[at] | (r[at + 1] << 8)); }

// Pontua um candidato a header: quanto maior, mais provavel. Criterios: soma
// de verificacao coerente com o complemento, byte de modo compativel com a
// posicao, vetor de reset dentro da ROM, primeira instrucao plausivel e
// titulo em ASCII.
int score_header(const std::vector<uint8_t>& rom, uint32_t base, MapMode mode) {
    if (base + 0x50 > rom.size()) return -1000;
    int score = 0;
    const uint16_t reset = le16(rom, base + kReset);
    if (reset < 0x8000) score -= 8;
    const uint16_t cpl = le16(rom, base + kComplement), sum = le16(rom, base + kChecksum);
    if (uint16_t(cpl + sum) == 0xFFFF && sum != 0 && cpl != 0) score += 8;
    const uint8_t mb = rom[base + kMap];
    if ((mb & 0xE0) == 0x20) score += 2;
    const uint8_t low = mb & 0x0F;
    switch (mode) {
    case MapMode::LoRom: if (low == 0 || low == 3) score += 4; break;  // 3: SA-1
    case MapMode::HiRom: if (low == 1 || low == 5 || low == 0x0A) score += 4; break;
    case MapMode::ExLoRom: if (low == 2) score += 4; break;
    case MapMode::ExHiRom: if (low == 5) score += 4; break;
    }
    int printable = 0;
    for (uint32_t i = 0; i < 21; ++i) {
        const uint8_t c = rom[base + kTitle + i];
        if (c >= 0x20 && c < 0x7F) ++printable;
    }
    if (printable >= 18) score += 2;
    if (rom[base + kRomSize] >= 0x07 && rom[base + kRomSize] <= 0x0D) score += 1;
    if (rom[base + kSramSize] <= 0x08) score += 1;
    // Primeira instrucao do vetor de reset, dentro do mesmo bloco de 32/64 KB.
    if (reset >= 0x8000) {
        const uint32_t bank_base = base & ~uint32_t(mode == MapMode::LoRom || mode == MapMode::ExLoRom ? 0x7FFF : 0xFFFF);
        const uint32_t at = bank_base + (mode == MapMode::LoRom || mode == MapMode::ExLoRom ? (reset & 0x7FFF) : reset);
        if (at < rom.size()) {
            switch (rom[at]) {
            case 0x78: case 0x18: case 0x38: case 0x9C: case 0x4C: case 0x5C: case 0xC2: case 0xE2:
            case 0xA2: case 0xA9: case 0x20: case 0x22: case 0xAD: case 0x8D:
                score += 4;
                break;
            case 0x00: case 0x02: case 0xDB: case 0x42: case 0xFF: case 0xCB:
                score -= 4;
                break;
            default: break;
            }
        }
    }
    return score;
}

} // namespace

uint32_t mirror_address(uint32_t addr, uint32_t size) {
    if (size == 0) return 0;
    uint32_t base = 0, mask = 1u << 23;
    while (addr >= size) {
        while (!(addr & mask)) mask >>= 1;
        addr -= mask;
        if (size > mask) {
            size -= mask;
            base += mask;
        }
        mask >>= 1;
    }
    return base + addr;
}

bool parse_cart(std::span<const uint8_t> file, CartInfo& info, std::vector<uint8_t>& rom) {
    size_t skip = (file.size() % 1024 == 512) ? 512 : 0;  // header de copiadora
    if (file.size() < skip + 0x8000) return false;
    rom.assign(file.begin() + long(skip), file.end());

    struct Cand { uint32_t base; MapMode mode; };
    Cand cands[4] = {{0x7FB0, MapMode::LoRom}, {0xFFB0, MapMode::HiRom}, {0x40FFB0, MapMode::ExHiRom},
                     {0x407FB0, MapMode::ExLoRom}};
    int best = -10000;
    Cand pick = cands[0];
    for (const Cand& c : cands) {
        if ((c.mode == MapMode::ExHiRom || c.mode == MapMode::ExLoRom) && rom.size() <= 0x400000) continue;
        const int s = score_header(rom, c.base, c.mode);
        if (s > best) {
            best = s;
            pick = c;
        }
    }
    const uint32_t b = pick.base;
    info = {};
    info.map = pick.mode;
    info.header_offset = b;
    info.rom_size = uint32_t(rom.size());
    if (b + 0x50 <= rom.size()) {
        info.map_byte = rom[b + kMap];
        info.fast_rom = info.map_byte & 0x10;
        info.chipset = rom[b + kChipset];
        const uint8_t sz = rom[b + kSramSize];
        const uint8_t low = info.chipset & 0x0F;
        const bool has_ram = low == 1 || low == 2 || low == 4 || low == 5;
        info.sram_size = (has_ram && sz > 0 && sz <= 8) ? (1024u << sz) : 0;
        info.battery = info.sram_size && (low == 2 || low == 5);
        // Coprocessador pelo byte de chipset. Familias que nenhum cartucho
        // usa (prototipos com header ruim, como $FF, $AA e $A8) ficam sem
        // coprocessador.
        if (low >= 3) {
            switch (info.chipset >> 4) {
            case 0x0: if (low <= 5) info.coproc = Coproc::Dsp; break;
            case 0x1: info.coproc = Coproc::Gsu; break;
            case 0x2: if (info.chipset == 0x25) info.coproc = Coproc::Obc1; break;
            case 0x3: info.coproc = Coproc::Sa1; break;
            case 0x4: info.coproc = (low == 3 || low == 5) ? Coproc::Sdd1 : Coproc::Unsupported; break;
            case 0x5: case 0xE: info.coproc = Coproc::Unsupported; break;  // S-RTC, SGB/BS-X
            case 0xF:
                // $FFBF identifica o chip customizado quando $FFD6 e $F3; $10 e o CX4.
                if (info.chipset == 0xF3 && rom[b + 0x0F] == 0x10) info.coproc = Coproc::Cx4;
                // $F6 com subtipo $01: ST010/ST011, um uPD96050 cuja RAM de
                // dados (4 KB com bateria) faz o papel de SRAM.
                else if (info.chipset == 0xF6 && rom[b + 0x0F] == 0x01) {
                    info.coproc = Coproc::Dsp;
                    info.sram_size = 0x1000;
                    info.battery = true;
                }
                // Subtipo $02: ST018 (ARM).
                else if (rom[b + 0x0F] == 0x02 && (low == 5 || low == 6 || low == 9)) info.coproc = Coproc::St018;
                else if (low == 3 || low == 5 || low == 6 || low == 9) info.coproc = Coproc::Unsupported;
                break;
            default: break;
            }
        }
        if (info.coproc == Coproc::Gsu) {
            // A RAM da GSU vem do header estendido ($FFBD); Star Fox nao tem
            // header estendido e usa 32 KB.
            const uint8_t ext = rom[b + 0x0D];
            info.sram_size = (ext >= 1 && ext <= 7) ? (1024u << ext) : 0x8000;
            info.battery = low == 5 || low == 0x0A;
        }
        const uint8_t region = rom[b + kRegion];
        info.pal = (region >= 0x02 && region <= 0x0C) || region == 0x11;
        for (uint32_t i = 0; i < 21; ++i) {
            const char c = char(rom[b + kTitle + i]);
            info.title.push_back((c >= 0x20 && c < 0x7F) ? c : ' ');
        }
        while (!info.title.empty() && info.title.back() == ' ') info.title.pop_back();
    }
    return true;
}

CartTarget map_cart(const CartInfo& info, uint32_t addr, uint32_t& offset) {
    const uint32_t bank = (addr >> 16) & 0xFF, a = addr & 0xFFFF;
    switch (info.map) {
    case MapMode::LoRom:
    case MapMode::ExLoRom: {
        // SRAM em $70-$7D e $F0-$FF, $0000-$7FFF.
        if ((bank & 0x7F) >= 0x70 && (bank & 0x7F) <= 0x7F && a < 0x8000) {
            if (!info.sram_size || (bank & 0x7F) >= 0x7E) return CartTarget::None;
            offset = mirror_address(((bank & 0x0F) << 15) | a, info.sram_size);
            return CartTarget::Sram;
        }
        if (a < 0x8000 && ((bank & 0x7F) < 0x40)) return CartTarget::None;
        if ((bank & 0xFE) == 0x7E) return CartTarget::None;
        uint32_t off = ((bank & 0x7F) << 15) | (a & 0x7FFF);
        if (info.map == MapMode::ExLoRom && !(bank & 0x80)) off += 0x400000;
        offset = mirror_address(off, info.rom_size);
        return CartTarget::Rom;
    }
    case MapMode::HiRom:
    case MapMode::ExHiRom: {
        // SRAM em $20-$3F e $A0-$BF, $6000-$7FFF (paginas de 8 KB).
        if ((bank & 0x7F) >= 0x20 && (bank & 0x7F) < 0x40 && a >= 0x6000 && a < 0x8000) {
            if (!info.sram_size) return CartTarget::None;
            offset = mirror_address(((bank & 0x1F) << 13) | (a - 0x6000), info.sram_size);
            return CartTarget::Sram;
        }
        if ((bank & 0xFE) == 0x7E) return CartTarget::None;
        if ((bank & 0x7F) < 0x40 && a < 0x8000) return CartTarget::None;
        uint32_t off = ((bank & 0x3F) << 16) | a;
        if (info.map == MapMode::ExHiRom && !(bank & 0x80)) off += 0x400000;
        offset = mirror_address(off, info.rom_size);
        return CartTarget::Rom;
    }
    }
    return CartTarget::None;
}

} // namespace playtendo::atlas
