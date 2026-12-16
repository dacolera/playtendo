#pragma once
// Vega: arquivos UNIF (cartuchos descritos por nome de placa em vez de numero
// de mapper). Converte para uma imagem NES 2.0 que o resto do core entende.
#include <cstdint>
#include <span>
#include <vector>

namespace playtendo::vega {

bool is_unif(std::span<const uint8_t> file);

// Devolve false se o formato estiver quebrado ou a placa nao tiver mapper conhecido.
bool unif_to_ines(std::span<const uint8_t> file, std::vector<uint8_t>& out);

} // namespace playtendo::vega
