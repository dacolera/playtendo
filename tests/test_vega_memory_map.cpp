// Vega: extensao IMemoryMap (mapa de memoria logico para ferramentas).
// Usa uma ROM NROM montada aqui mesmo, sem arquivo externo.
#include <cstdio>
#include <vector>

#include "cores/vega/vega_core.hpp"

using namespace playtendo;

namespace {
int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: falhou: %s\n", __FILE__, __LINE__, #cond); \
            ++failures;                                                   \
        }                                                                 \
    } while (0)

// NROM-128 com bateria (8 KB de RAM em $6000). Programa em $8000:
//   LDA #$42 / STA $0010 / STA $6000 / loop: INC $0011 / JMP loop
std::vector<uint8_t> make_rom() {
    std::vector<uint8_t> rom(16 + 16384 + 8192, 0);
    const uint8_t header[16] = {'N', 'E', 'S', 0x1A, 1, 1, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::copy(header, header + 16, rom.begin());
    const uint8_t code[] = {0xA9, 0x42, 0x8D, 0x10, 0x00, 0x8D, 0x00, 0x60,
                            0xEE, 0x11, 0x00, 0x4C, 0x08, 0x80};
    std::copy(code, code + sizeof code, rom.begin() + 16);
    uint8_t* vectors = rom.data() + 16 + 0x3FFA;  // NMI, RESET, IRQ
    for (int i = 0; i < 3; ++i) {
        vectors[2 * i] = (i == 1) ? 0x00 : 0x08;
        vectors[2 * i + 1] = 0x80;
    }
    return rom;
}
} // namespace

int main() {
    vega::VegaCore core;
    ICore* icore = &core;
    auto* map = dynamic_cast<IMemoryMap*>(icore);
    CHECK(map != nullptr);
    if (!map) return 1;
    CHECK(map->memory_regions().empty());  // nada antes de load_rom

    const auto rom = make_rom();
    CHECK(core.load_rom(rom));
    const auto regions = map->memory_regions();
    CHECK(regions.size() == 2);
    if (regions.size() == 2) {
        CHECK(regions[0].base == 0x0000 && regions[0].size == 0x800);
        CHECK(regions[1].base == 0x6000 && regions[1].size == 0x2000);
    }

    for (int i = 0; i < 2; ++i) core.run_frame({}, false);
    CHECK(map->mem_read(0x0010) == 0x42);
    CHECK(map->mem_read(0x6000) == 0x42);
    CHECK(map->mem_read(0x0810) == 0);  // espelho nao e regiao logica
    CHECK(map->mem_read(0x5000) == 0);
    const uint8_t counter = map->mem_read(0x0011);
    core.run_frame({}, false);
    CHECK(map->mem_read(0x0011) != counter);  // o laco esta rodando

    // Leitura nao muda o estado.
    std::vector<uint8_t> a(core.state_size()), b(core.state_size());
    core.serialize(a);
    for (uint32_t addr = 0; addr < 0x10000; ++addr) (void)map->mem_read(addr);
    core.serialize(b);
    CHECK(a == b);

    // Escrita muda so a memoria, entra no save state e o jogo enxerga.
    map->mem_write(0x0010, 0x07);
    map->mem_write(0x6001, 0x99);
    map->mem_write(0x9000, 0x55);  // ROM: ignorado
    core.run_frame({}, false);
    CHECK(map->mem_read(0x0010) == 0x07);  // o laco nao regrava $0010
    CHECK(map->mem_read(0x6001) == 0x99);
    std::vector<uint8_t> saved(core.state_size());
    core.serialize(saved);
    map->mem_write(0x0010, 0x00);
    core.unserialize(saved);
    CHECK(map->mem_read(0x0010) == 0x07);

    std::printf("vega_memory_map: %s\n", failures ? "FALHOU" : "ok");
    return failures ? 1 : 0;
}
