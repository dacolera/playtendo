#pragma once
// Tabela de placas de NES para dumps sem header (assets/db/nes_carts.tsv,
// embutida no build). Consulta por SHA-1 do arquivo cru.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace playtendo::db {

struct NesCart {
    std::string title;
    uint16_t mapper = 0;
    uint8_t submapper = 0;
    uint32_t prg_kb = 0, chr_kb = 0, prg_ram_kb = 0;
    char mirroring = 'H';  // H, V ou 4
    bool battery = false;
    int vs = -1;           // Vs. System: byte 13 do NES 2.0 (PPU e hardware); -1 = nao e Vs.
    int timing = -1;       // regiao (byte 12 do NES 2.0): 0 NTSC, 1 PAL, 3 Dendy; -1 = sem dado
};

std::optional<NesCart> find_nes_cart(std::string_view sha1_hex);

} // namespace playtendo::db
