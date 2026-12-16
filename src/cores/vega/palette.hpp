#pragma once
// Vega: paleta gerada a partir do modelo do sinal de video NTSC da 2C02.
// Nenhuma tabela pronta: as 512 cores (64 x 8 combinacoes de enfase) saem da
// integracao da onda quadrada de cada cor ao longo dos 12 passos de fase.
#include <array>
#include <cstdint>

namespace playtendo::vega {

std::array<uint32_t, 512> generate_ntsc_palette();

} // namespace playtendo::vega
