#pragma once
// Vega: paleta gerada a partir do modelo do sinal de video NTSC da 2C02.
// Nenhuma tabela pronta: as 512 cores (64 x 8 combinacoes de enfase) saem da
// integracao da onda quadrada de cada cor ao longo dos 12 passos de fase.
#include <array>
#include <cstdint>

namespace playtendo::vega {

std::array<uint32_t, 512> generate_ntsc_palette();

// PPUs RGB do Vs. System (2C03, 2C04-0001 a -0004, 2C05): cada cor sai de uma
// tabela de 64 x 9 bits (3 bits por canal) da documentacao do hardware; a
// enfase liga o canal no maximo. vs_ppu segue o byte 13 do NES 2.0.
std::array<uint32_t, 512> generate_rgb_palette(uint8_t vs_ppu);

} // namespace playtendo::vega
