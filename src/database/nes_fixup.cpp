#include "nes_fixup.hpp"

#include <cstdio>
#include <span>
#include <string>

#include "cores/vega/cart.hpp"
#include "cores/vega/unif.hpp"
#include "hash_scanner.hpp"
#include "nes_carts.hpp"

namespace playtendo::db {

bool fixup_nes_image(std::vector<uint8_t>& rom) {
    if (vega::is_unif(rom)) return false;
    const bool ines = rom.size() >= 16 && rom[0] == 'N' && rom[1] == 'E' && rom[2] == 'S' && rom[3] == 0x1A;
    const size_t skip = ines ? 16 + ((rom[6] & 0x04) ? 512 : 0) : 0;
    if (rom.size() <= skip) return false;
    const std::span<const uint8_t> raw(rom.data() + skip, rom.size() - skip);
    const auto digest = sha1(raw.data(), raw.size());
    std::string hex;
    for (uint8_t b : digest) {
        char hx[3];
        std::snprintf(hx, sizeof hx, "%02x", b);
        hex += hx;
    }
    const auto cart = find_nes_cart(hex);
    if (!cart) return false;
    vega::CartInfo info;
    info.mapper = cart->mapper;
    info.submapper = cart->submapper;
    info.prg_rom_size = size_t(cart->prg_kb) * 1024;
    info.chr_rom_size = size_t(cart->chr_kb) * 1024;
    if (info.prg_rom_size + info.chr_rom_size != raw.size()) return false;
    info.chr_ram_size = info.chr_rom_size ? 0 : 8192;
    info.prg_ram_size = cart->prg_ram_kb ? size_t(cart->prg_ram_kb) * 1024 : 8192;
    info.battery = cart->battery;
    info.mirroring = cart->mirroring == 'V'   ? vega::Mirroring::Vertical
                     : cart->mirroring == '4' ? vega::Mirroring::FourScreen
                                              : vega::Mirroring::Horizontal;
    info.nes2 = true;
    if (cart->timing >= 0) info.timing = uint8_t(cart->timing);
    if (cart->vs >= 0) {
        info.vs = 1;
        info.vs_ppu = uint8_t(cart->vs & 0x0F);
        info.vs_hw = uint8_t(cart->vs >> 4);
    }
    rom = vega::build_ines(raw, info);
    return true;
}

} // namespace playtendo::db
