// Ferramenta de desenvolvimento: imprime sistema, CRC32 e SHA-1 da ROM normalizada.
// Uso: romhash <arquivo> [arquivo...]
// Serve para montar as linhas do games.db a partir de dumps verificados.
#include "database/hash_scanner.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

static const char* system_name(retro::db::System s) {
    switch (s) {
    case retro::db::System::NES: return "NES";
    case retro::db::System::SNES: return "SNES";
    case retro::db::System::N64: return "N64";
    default: return "UNKNOWN";
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s <rom> [rom...]\n", argv[0]);
        return 2;
    }
    int rc = 0;
    for (int i = 1; i < argc; ++i) {
        std::ifstream f(argv[i], std::ios::binary);
        if (!f) {
            std::fprintf(stderr, "%s: nao foi possivel abrir\n", argv[i]);
            rc = 1;
            continue;
        }
        std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        const auto h = retro::db::hash_rom(data.data(), data.size(), retro::db::System::Unknown, argv[i]);
        if (h.system == retro::db::System::Unknown) {
            std::fprintf(stderr, "%s: sistema nao identificado ou ROM invalida\n", argv[i]);
            rc = 1;
            continue;
        }
        std::printf("%-5s %s %s  %s\n", system_name(h.system), h.crc32_hex().c_str(), h.sha1_hex().c_str(), argv[i]);
    }
    return rc;
}
