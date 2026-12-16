// UNIF para NES 2.0 e tabela de cartuchos sem header.
#include <cstdio>
#include <cstring>
#include <vector>

#include "cores/vega/unif.hpp"
#include "database/nes_carts.hpp"

using namespace playtendo;

static int failures = 0;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "%s:%d: falhou: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static void chunk(std::vector<uint8_t>& f, const char* id, const std::vector<uint8_t>& data) {
    f.insert(f.end(), id, id + 4);
    const uint32_t n = uint32_t(data.size());
    for (int i = 0; i < 4; ++i) f.push_back(uint8_t(n >> (8 * i)));
    f.insert(f.end(), data.begin(), data.end());
}

int main() {
    // NROM-256 com espelhamento vertical: PRG 32 KB, CHR 8 KB.
    std::vector<uint8_t> f(32, 0);
    std::memcpy(f.data(), "UNIF", 4);
    f[4] = 7;
    const char board[] = "NES-NROM-256";
    chunk(f, "MAPR", std::vector<uint8_t>(board, board + sizeof board));
    std::vector<uint8_t> prg(32768, 0xEA), chr(8192, 0x55);
    chunk(f, "PRG0", prg);
    chunk(f, "CHR0", chr);
    chunk(f, "MIRR", {1});
    CHECK(vega::is_unif(f));
    std::vector<uint8_t> img;
    CHECK(vega::unif_to_ines(f, img));
    CHECK(img.size() == 16 + prg.size() + chr.size());
    CHECK(img[0] == 'N' && img[3] == 0x1A);
    CHECK(img[4] == 2 && img[5] == 1);       // 2 x 16 KB, 1 x 8 KB
    CHECK((img[6] & 0xF1) == 0x01);          // mapper 0, vertical
    CHECK((img[7] & 0x0C) == 0x08);          // NES 2.0
    CHECK(img[16] == 0xEA && img[16 + 32768] == 0x55);

    // Placa desconhecida: recusa.
    std::vector<uint8_t> g(32, 0);
    std::memcpy(g.data(), "UNIF", 4);
    const char unknown[] = "UNL-NAO-EXISTE";
    chunk(g, "MAPR", std::vector<uint8_t>(unknown, unknown + sizeof unknown));
    chunk(g, "PRG0", prg);
    CHECK(!vega::unif_to_ines(g, img));

    // Tabela de cartuchos.
    const auto lolo = db::find_nes_cart("adfe24b8cfb6411ddea238058d027ec0458fa3c4");
    CHECK(lolo.has_value());
    if (lolo) CHECK(lolo->mapper == 1 && lolo->prg_kb == 32 && lolo->chr_kb == 32);
    CHECK(!db::find_nes_cart("0000000000000000000000000000000000000000").has_value());

    if (failures == 0) std::printf("OK\n");
    return failures ? 1 : 0;
}
