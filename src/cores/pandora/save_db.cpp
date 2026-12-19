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
    {"NEPE", 16},
    {"NEVJ", 16},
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

} // namespace

int eeprom_kbit_for(const uint8_t code[4]) {
    for (const Entry& e : kEeprom)
        if (e.code[0] && std::memcmp(e.code, code, 4) == 0) return e.kbit;
    return 4;
}

} // namespace playtendo::pandora
