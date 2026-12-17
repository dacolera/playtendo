// Vega: o save state e funcao so do que aconteceu no console.
//  - reset(true) e um power cycle: ligar depois de jogar da o mesmo estado
//    de ligar do zero (inclusive registradores do mapper), so a RAM com
//    bateria sobrevive;
//  - bytes de padding nao vazam para o save state (lixo na pilha antes de um
//    reset nao muda nada).
// Usa um cartucho MMC1 montado aqui mesmo, sem arquivo externo.
#include <cstdio>
#include <cstring>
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

// MMC1 (mapper 1), 32 KB de PRG, 8 KB de CHR-ROM, 8 KB de PRG-RAM com bateria.
// Ao ligar o MMC1 fixa o ultimo banco em $C000; o programa fica la:
//   LDA #$42 / STA $6000              (RAM com bateria)
//   LDA #$01 / STA $E000 x5           (registrador de PRG do MMC1 = $1F)
//   loop: INC $0011 / JMP loop
std::vector<uint8_t> make_mmc1_rom() {
    std::vector<uint8_t> rom(16 + 32768 + 8192, 0);
    const uint8_t header[16] = {'N', 'E', 'S', 0x1A, 2, 1, 0x12, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    std::copy(header, header + 16, rom.begin());
    const uint8_t code[] = {0xA9, 0x42, 0x8D, 0x00, 0x60, 0xA9, 0x01, 0x8D, 0x00, 0xE0, 0x8D, 0x00, 0xE0,
                            0x8D, 0x00, 0xE0, 0x8D, 0x00, 0xE0, 0x8D, 0x00, 0xE0, 0xEE, 0x11, 0x00, 0x4C,
                            0x16, 0xC0};
    uint8_t* last_bank = rom.data() + 16 + 0x4000;
    std::copy(code, code + sizeof code, last_bank);
    uint8_t* vectors = last_bank + 0x3FFA;  // NMI, RESET, IRQ
    const uint16_t targets[3] = {0xC016, 0xC000, 0xC016};
    for (int i = 0; i < 3; ++i) {
        vectors[2 * i] = uint8_t(targets[i] & 0xFF);
        vectors[2 * i + 1] = uint8_t(targets[i] >> 8);
    }
    return rom;
}

std::vector<uint8_t> state_of(vega::VegaCore& core) {
    std::vector<uint8_t> s(core.state_size());
    CHECK(core.serialize(s));
    return s;
}

// Enche a pilha de lixo: um byte de padding atribuido a partir de um
// temporario (x = T{}) herdaria isto.
[[gnu::noinline]] void dirty_stack() {
    volatile uint8_t junk[64 * 1024];
    for (size_t i = 0; i < sizeof junk; ++i) junk[i] = uint8_t(0xA5 ^ i);
}

size_t diff_count(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.size() != b.size()) return ~size_t(0);
    size_t n = 0;
    for (size_t i = 0; i < a.size(); ++i) n += a[i] != b[i];
    return n;
}
} // namespace

int main() {
    const auto rom = make_mmc1_rom();
    vega::VegaCore fresh;
    CHECK(fresh.load_rom(rom));
    const auto power_on = state_of(fresh);

    // Dois reset(true) seguidos, com lixo na pilha entre eles.
    dirty_stack();
    fresh.reset(true);
    CHECK(diff_count(state_of(fresh), power_on) == 0);

    // Joga: o programa grava na bateria e muda o registrador de PRG do MMC1.
    vega::VegaCore played;
    CHECK(played.load_rom(rom));
    for (int i = 0; i < 5; ++i) played.run_frame({}, false);
    CHECK(played.mem_read(0x6000) == 0x42);
    CHECK(diff_count(state_of(played), power_on) > 0);

    // Power cycle: a bateria sobrevive...
    dirty_stack();
    played.reset(true);
    CHECK(played.mem_read(0x6000) == 0x42);
    CHECK(played.mem_read(0x0011) == 0xFF);  // RAM interna volta ao padrao de ligar
    // ...e, tirando ela, o estado e o mesmo de ligar do zero.
    played.mem_write(0x6000, 0xFF);  // valor da RAM do cartucho ao ligar
    const size_t diff = diff_count(state_of(played), power_on);
    if (diff) std::fprintf(stderr, "power cycle: %zu bytes diferentes de ligar do zero\n", diff);
    CHECK(diff == 0);

    // E o mesmo replay a partir dai da o mesmo estado nos dois.
    for (int i = 0; i < 3; ++i) {
        fresh.run_frame({}, false);
        played.run_frame({}, false);
    }
    CHECK(diff_count(state_of(fresh), state_of(played)) == 0);

    if (failures) return 1;
    std::printf("vega_power_cycle: ok\n");
    return 0;
}
