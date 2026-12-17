#pragma once
// Corrige a imagem de um cartucho de NES pela tabela de cartuchos
// (assets/db/nes_carts.tsv): dumps sem header ganham um header NES 2.0 e
// dumps com header errado (mapper trocado) sao refeitos. A chave e o SHA-1
// do PRG + CHR, sem header nem trainer.
#include <cstdint>
#include <vector>

namespace playtendo::db {

// Devolve true se a imagem foi trocada.
bool fixup_nes_image(std::vector<uint8_t>& rom);

} // namespace playtendo::db
