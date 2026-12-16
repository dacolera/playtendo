// Vega: CPU contra o log de referencia do nestest (instrucoes oficiais e nao
// oficiais, registradores, flags e contagem de ciclos a cada instrucao).
// ROMs de teste nao ficam no repositorio: PLAYTENDO_TESTROMS aponta para a
// pasta com nes-test-roms. Sem ela, o teste e pulado (codigo 77).
#include "cores/vega/cpu.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace playtendo::vega;

namespace {

class NromBus : public CpuBus {
public:
    std::vector<uint8_t> prg;
    uint8_t ram[0x800] = {};

    uint8_t cpu_read(uint16_t a) override {
        if (a < 0x2000) return ram[a & 0x7FF];
        if (a >= 0x8000) return prg[(a - 0x8000) % prg.size()];
        return 0xFF;
    }
    void cpu_write(uint16_t a, uint8_t v) override {
        if (a < 0x2000) ram[a & 0x7FF] = v;
    }
    bool nmi_line() const override { return false; }
    bool irq_line() const override { return false; }
};

unsigned hex_at(const std::string& line, const char* key) {
    const auto pos = line.find(key);
    if (pos == std::string::npos) return 0xFFFFFFFFu;
    return unsigned(std::strtoul(line.c_str() + pos + std::strlen(key), nullptr, 16));
}

} // namespace

int main() {
    const char* dir = std::getenv("PLAYTENDO_TESTROMS");
    if (!dir) {
        std::puts("PLAYTENDO_TESTROMS nao definido: teste pulado");
        return 77;
    }
    const std::string base = std::string(dir) + "/nes-test-roms/other/";
    std::ifstream rom(base + "nestest.nes", std::ios::binary);
    std::ifstream log(base + "nestest.log");
    if (!rom || !log) {
        std::puts("nestest nao encontrado: teste pulado");
        return 77;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(rom)), std::istreambuf_iterator<char>());

    NromBus bus;
    bus.prg.assign(data.begin() + 16, data.begin() + 16 + 0x4000);
    Cpu cpu(bus);
    auto& st = cpu.state();
    st.pc = 0xC000;
    st.p = 0x24;
    st.s = 0xFD;
    st.cycles = 7;

    std::string line;
    int n = 0;
    while (std::getline(log, line)) {
        ++n;
        const unsigned pc = unsigned(std::strtoul(line.substr(0, 4).c_str(), nullptr, 16));
        const unsigned a = hex_at(line, "A:"), x = hex_at(line, "X:"), y = hex_at(line, "Y:");
        const unsigned p = hex_at(line, "P:"), sp = hex_at(line, "SP:");
        const auto cpos = line.find("CYC:");
        const unsigned long long cyc = std::strtoull(line.c_str() + cpos + 4, nullptr, 10);
        if (st.pc != pc || st.a != a || st.x != x || st.y != y || st.p != p || st.s != sp || st.cycles != cyc) {
            std::fprintf(stderr,
                         "divergencia na linha %d\n  esperado: %s\n  obtido:   PC:%04X A:%02X X:%02X Y:%02X P:%02X SP:%02X CYC:%llu\n",
                         n, line.c_str(), st.pc, st.a, st.x, st.y, st.p, st.s, (unsigned long long)st.cycles);
            return 1;
        }
        cpu.step();
    }
    // Resultado gravado pelo proprio nestest: $02 e $03 = 0 quando tudo passa.
    if (bus.ram[2] || bus.ram[3]) {
        std::fprintf(stderr, "nestest reportou erro: $02=%02X $03=%02X\n", bus.ram[2], bus.ram[3]);
        return 1;
    }
    std::printf("test_vega_nestest: OK (%d instrucoes)\n", n);
    return 0;
}
