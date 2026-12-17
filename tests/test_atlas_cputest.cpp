// Atlas: 65C816 e SPC700 contra as ROMs do snes-tests (gilyon), que testam
// todas as instrucoes em todos os modos de enderecamento, os casos de borda
// de flags e o comportamento de volta de pagina e de banco, com e sem modo de
// emulacao. O spctest sobe o codigo pelo protocolo da ROM de boot do SMP.
// A ROM escreve "Success" ou "Failed" no tilemap do BG1. As ROMs ficam fora
// do repositorio: PLAYTENDO_TESTROMS aponta para a pasta que contem
// snes-tests/rel. Sem ela, o teste e pulado (codigo 77).
#include "cores/atlas/atlas_core.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace playtendo;

namespace {

std::string bg1_text(const atlas::AtlasCore& core) {
    const auto& p = core.ppu();
    const unsigned base = unsigned(p.r.bgsc[0] & 0xFC) << 8;
    std::string s;
    for (unsigned i = 0; i < 32 * 32; ++i) {
        const uint8_t c = uint8_t(p.m.vram[(base + i) & 0x7FFF]);
        s.push_back((c >= 0x20 && c < 0x7F) ? char(c) : ' ');
    }
    return s;
}

int run(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        std::printf("sem %s\n", path.c_str());
        return 77;
    }
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    atlas::AtlasCore core;
    if (!core.load_rom(rom)) {
        std::printf("ROM invalida: %s\n", path.c_str());
        return 1;
    }
    for (int fr = 0; fr < 3000; ++fr) {
        core.run_frame({}, false);
        const std::string t = bg1_text(core);
        if (t.find("Success") != std::string::npos) {
            std::printf("ok %s\n", path.c_str());
            return 0;
        }
        if (t.find("Failed") != std::string::npos) {
            std::printf("FALHOU %s: teste %02X%02X\n", path.c_str(), core.debug_read(0x11), core.debug_read(0x10));
            return 1;
        }
    }
    std::printf("tempo esgotado: %s\n", path.c_str());
    return 1;
}

} // namespace

int main() {
    const char* dir = std::getenv("PLAYTENDO_TESTROMS");
    if (!dir) {
        std::printf("PLAYTENDO_TESTROMS nao definido\n");
        return 77;
    }
    const std::string base = std::string(dir) + "/snes-tests/rel/";
    int rc = 0;
    for (const char* name : {"cputest/cputest-basic.sfc", "cputest/cputest-full.sfc", "spctest/spctest.sfc"}) {
        const int r = run(base + name);
        if (r == 77) return 77;
        rc |= r;
    }
    return rc;
}
