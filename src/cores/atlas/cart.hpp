#pragma once
// Atlas: cartucho de SNES. Detecta o header interno, o tipo de mapeamento e
// traduz enderecos de 24 bits da CPU para ROM ou SRAM do cartucho.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace playtendo::atlas {

enum class MapMode : uint8_t { LoRom, HiRom, ExLoRom, ExHiRom };

// Coprocessador do cartucho, pelo byte de chipset ($FFD6).
enum class Coproc : uint8_t { None, Sa1, Gsu, Obc1, Dsp, Cx4, Sdd1, St018, Unsupported };

struct CartInfo {
    MapMode map = MapMode::LoRom;
    bool fast_rom = false;       // bit 4 do byte de modo ($FFD5)
    bool pal = false;            // pelo codigo de regiao ($FFD9)
    bool battery = false;
    uint8_t chipset = 0;         // $FFD6
    Coproc coproc = Coproc::None;
    uint8_t map_byte = 0;        // $FFD5
    uint32_t rom_size = 0;
    uint32_t sram_size = 0;
    uint32_t header_offset = 0;  // posicao do header interno na ROM ($xxFFB0)
    std::string title;
};

// Le a ROM (com ou sem o header de 512 bytes de copiadora) e escolhe o
// mapeamento pelo header interno de maior pontuacao.
bool parse_cart(std::span<const uint8_t> file, CartInfo& info, std::vector<uint8_t>& rom);

// Reduz um endereco ao tamanho do chip como o hardware faz com ROMs de
// tamanho que nao e potencia de dois: a parte que passa da maior potencia
// de dois e espelhada pelo restante, recursivamente.
uint32_t mirror_address(uint32_t addr, uint32_t size);

enum class CartTarget : uint8_t { None, Rom, Sram };

// Traduz o endereco da CPU. offset recebe a posicao dentro da ROM ou SRAM.
CartTarget map_cart(const CartInfo& info, uint32_t addr, uint32_t& offset);

} // namespace playtendo::atlas
