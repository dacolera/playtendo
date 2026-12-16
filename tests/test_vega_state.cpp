// Vega: determinismo e save state (base do Run-Ahead).
// Roda um trecho, salva, roda N quadros com entrada; restaura e roda de novo:
// imagem e estado precisam sair identicos, bit a bit.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "cores/vega/vega_core.hpp"
#include "database/hash_scanner.hpp"

using namespace playtendo;

namespace {
uint32_t frame_crc(vega::VegaCore& c) {
    uint32_t w, h;
    const uint32_t* fb = c.get_framebuffer(w, h);
    return db::crc32(reinterpret_cast<const uint8_t*>(fb), size_t(w) * h * 4);
}
InputFrame input_for(int f) {
    InputFrame in;
    in.port[0].buttons = uint32_t((f * 2654435761u) >> 20) & (BTN_A | BTN_B | BTN_START | BTN_RIGHT | BTN_DOWN);
    return in;
}
} // namespace

int main() {
    const char* dir = std::getenv("PLAYTENDO_TESTROMS");
    if (!dir) { std::puts("PLAYTENDO_TESTROMS nao definido: teste pulado"); return 77; }
    // Usa uma ROM com MMC3 (IRQ por scanline, estado de mapper nao trivial).
    std::ifstream f(std::string(dir) + "/nes-test-roms/mmc3_test_2/rom_singles/5-MMC3.nes", std::ios::binary);
    if (!f) { std::puts("ROM de teste nao encontrada: teste pulado"); return 77; }
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    vega::VegaCore core;
    if (!core.load_rom(rom)) return 1;
    for (int i = 0; i < 30; ++i) core.run_frame(input_for(i), true);

    std::vector<uint8_t> state(core.state_size());
    if (!core.serialize(state)) return 1;

    std::vector<uint32_t> first;
    for (int i = 30; i < 150; ++i) { core.run_frame(input_for(i), true); first.push_back(frame_crc(core)); }
    std::vector<uint8_t> end_a(core.state_size());
    core.serialize(end_a);

    if (!core.unserialize(state)) return 1;
    for (int i = 30; i < 150; ++i) {
        // Quadros especulativos (sem video) no meio nao podem mudar o resultado.
        core.run_frame(input_for(i), true);
        if (frame_crc(core) != first[size_t(i - 30)]) {
            std::fprintf(stderr, "imagem divergiu no quadro %d\n", i);
            return 1;
        }
    }
    std::vector<uint8_t> end_b(core.state_size());
    core.serialize(end_b);
    if (end_a != end_b) { std::fprintf(stderr, "estado final divergiu\n"); return 1; }

    // render_video=false precisa produzir o mesmo estado que true.
    core.unserialize(state);
    for (int i = 30; i < 150; ++i) core.run_frame(input_for(i), false);
    std::vector<uint8_t> end_c(core.state_size());
    core.serialize(end_c);
    if (end_a != end_c) { std::fprintf(stderr, "render_video=false mudou o estado\n"); return 1; }

    std::printf("test_vega_state: OK (estado de %zu bytes)\n", state.size());
    return 0;
}
