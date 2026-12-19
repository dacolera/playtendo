// Memoria de save de cada cartucho do N64.
//
// O cabecalho das ROMs comerciais nao diz que memoria de save o cartucho tem,
// e o jogo recusa a EEPROM do tamanho errado. A tabela foi gerada pela
// medicao do proprio Pandora (tools/pandora_savetype.py): cada jogo roda com
// a EEPROM de 4 Kbit e com a de 16 Kbit, e fica o tamanho com que ele passa
// a ler a EEPROM.

#pragma once

#include <cstdint>

namespace playtendo::pandora {

// Kbit da EEPROM (0, 4 ou 16) do jogo com este codigo (bytes 0x3B..0x3E do
// cabecalho: tipo, id de dois caracteres e regiao). Desconhecido: 4.
int eeprom_kbit_for(const uint8_t code[4]);

} // namespace playtendo::pandora
