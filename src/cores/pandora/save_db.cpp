#include "save_db.hpp"

#include <cstring>

namespace playtendo::pandora {

namespace {

struct Entry {
    char code[5];
    uint8_t kbit;
};

// Ordenada pelo codigo. Gerada por tools/pandora_savetype.py.
constexpr Entry kEeprom[] = {
    {"N3DJ", 16},
    {"NB7E", 16},
    {"NB7J", 16},
    {"NCWE", 16},
    {"ND2J", 16},
    {"ND6J", 16},
    {"NDOE", 16},
    {"NEPE", 16},
    {"NEVJ", 16},
    {"NFUE", 16},
    {"NGCE", 16},
    {"NGTJ", 16},
    {"NIMJ", 16},
    {"NM8E", 16},
    {"NMVE", 16},
    {"NMXE", 16},
    {"NPDE", 16},
    {"NR7J", 16},
    {"NRZE", 16},
    {"NYSE", 16},
    {"", 0},  // fim
};

struct CartEntry {
    char code[5];
    CartSave kind;
};

// Ordenada pelo codigo. Gerada por tools/pandora_savetype.py.
constexpr CartEntry kCart[] = {
    {"CDZJ", CartSave::Sram},
    {"CFZE", CartSave::Sram},
    {"CZLE", CartSave::Sram},
    {"CZLJ", CartSave::Sram},
    {"NA2J", CartSave::Sram},
    {"NAFJ", CartSave::Flash},
    {"NALE", CartSave::Sram},
    {"NALJ", CartSave::Sram},
    {"NCCE", CartSave::Flash},
    {"NCKE", CartSave::Flash},
    {"NDAJ", CartSave::Flash},
    {"NGPJ", CartSave::Sram},
    {"NJ5J", CartSave::Sram},
    {"NJFE", CartSave::Flash},
    {"NJFJ", CartSave::Flash},
    {"NJGJ", CartSave::Sram},
    {"NK4J", CartSave::Sram},
    {"NM6E", CartSave::Flash},
    {"NMFE", CartSave::Sram},
    {"NMPJ", CartSave::Sram},
    {"NMQE", CartSave::Flash},
    {"NMQJ", CartSave::Flash},
    {"NOBE", CartSave::Sram},
    {"NP3E", CartSave::Flash},
    {"NP3J", CartSave::Flash},
    {"NP6J", CartSave::Sram},
    {"NPAJ", CartSave::Sram},
    {"NPEJ", CartSave::Sram},
    {"NPFE", CartSave::Flash},
    {"NPHE", CartSave::Flash},
    {"NPMP", CartSave::Sram},
    {"NPOE", CartSave::Flash},
    {"NPSJ", CartSave::Sram},
    {"NRHJ", CartSave::Flash},
    {"NRIE", CartSave::Sram},
    {"NS4J", CartSave::Sram},
    {"NSIJ", CartSave::Sram},
    {"NSQE", CartSave::Flash},
    {"NT3J", CartSave::Sram},
    {"NT9E", CartSave::Flash},
    {"NTEP", CartSave::Sram},
    {"NUTJ", CartSave::Sram},
    {"NVBJ", CartSave::Sram},
    {"NVPJ", CartSave::Sram},
    {"NW2E", CartSave::Sram},
    {"NW4E", CartSave::Flash},
    {"NWLE", CartSave::Sram},
    {"NWXE", CartSave::Sram},
    {"NZSE", CartSave::Flash},
    {"NZSJ", CartSave::Flash},
    {"", CartSave::None},  // fim
};

} // namespace

// As tabelas foram medidas com as ROMs que havia (quase so americanas e
// japonesas). O save e do cartucho do jogo, nao da regiao: sem o codigo
// exato, vale o de outra regiao do mesmo jogo (as tres primeiras letras).
// Sem isso a versao europeia de um jogo de EEPROM de 16 Kbit recebia a de
// 4 Kbit e recusava o controle ("NO CONTROLLER" na tela de titulo).
int eeprom_kbit_for(const uint8_t code[4]) {
    for (const Entry& e : kEeprom)
        if (e.code[0] && std::memcmp(e.code, code, 4) == 0) return e.kbit;
    for (const Entry& e : kEeprom)
        if (e.code[0] && std::memcmp(e.code, code, 3) == 0) return e.kbit;
    return 4;
}

CartSave cart_save_for(const uint8_t code[4]) {
    for (const CartEntry& e : kCart)
        if (e.code[0] && std::memcmp(e.code, code, 4) == 0) return e.kind;
    for (const CartEntry& e : kCart)
        if (e.code[0] && std::memcmp(e.code, code, 3) == 0) return e.kind;
    return CartSave::None;
}

} // namespace playtendo::pandora
