// Atlas: CPU ARM do ST018 rodando o firmware do proprio chip. O firmware
// fica fora do repositorio: PLAYTENDO_FIRMWARE aponta para a pasta com
// st018.rom (sem ela o teste e pulado). Os comandos de depuracao do
// firmware despejam a ROM de programa (F3) e devolvem a soma de 32 bits de
// cada ROM (F5 e F6); as respostas sao conferidas contra o proprio arquivo.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "cores/atlas/st018.hpp"

using playtendo::atlas::St018;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FALHOU", what);
    if (!ok) ++failures;
}

// Envia um comando e recolhe n bytes de resposta, confirmando cada um.
std::vector<uint8_t> command(St018& st, uint8_t cmd, int n) {
    std::vector<uint8_t> out;
    st.write(0x3802, cmd);
    for (int k = 0; k < n; ++k) {
        int t = 0;
        while (!(st.peek(0x3804) & St018::kToSnes) && t < 4000000) {
            st.cpu.step();
            ++t;
        }
        if (t >= 4000000) break;
        out.push_back(st.read(0x3800));
        if (k + 1 < n) st.write(0x3802, 0x00);
    }
    return out;
}

uint32_t sum32(const std::vector<uint8_t>& fw, size_t from, size_t len) {
    uint32_t s = 0;
    for (size_t i = from; i < from + len; i += 4)
        s += fw[i] | (fw[i + 1] << 8) | (fw[i + 2] << 16) | (uint32_t(fw[i + 3]) << 24);
    return s;
}

uint32_t le32(const std::vector<uint8_t>& v) {
    return v.size() < 4 ? 0 : v[0] | (v[1] << 8) | (v[2] << 16) | (uint32_t(v[3]) << 24);
}

} // namespace

int main() {
    const char* dir = std::getenv("PLAYTENDO_FIRMWARE");
    if (!dir) {
        std::printf("PLAYTENDO_FIRMWARE nao definido\n");
        return 77;
    }
    std::ifstream f(std::string(dir) + "/st018.rom", std::ios::binary);
    std::vector<uint8_t> fw((std::istreambuf_iterator<char>(f)), {});
    St018 st;
    if (!st.load(fw)) {
        std::printf("st018.rom ausente ou curto\n");
        return 77;
    }
    auto boot = [&]() {
        st.power();
        for (int i = 0; i < 200000; ++i) st.cpu.step();
    };

    boot();
    check(st.peek(0x3804) & St018::kReady, "ARM pronto depois do reset");

    boot();
    const auto dump = command(st, 0xF3, 64);
    check(dump.size() == 64 && std::equal(dump.begin(), dump.end(), fw.begin()), "F3 despeja o inicio da ROM de programa");

    boot();
    char what[96];
    const uint32_t prog = le32(command(st, 0xF5, 4)), want_prog = sum32(fw, 0, 0x20000);
    std::snprintf(what, sizeof what, "F5 soma da ROM de programa %08X (esperado %08X)", prog, want_prog);
    check(prog == want_prog, what);

    boot();
    const uint32_t data = le32(command(st, 0xF6, 4)), want_data = sum32(fw, 0x20000, 0x8000);
    std::snprintf(what, sizeof what, "F6 soma da ROM de dados %08X (esperado %08X)", data, want_data);
    check(data == want_data, what);

    return failures ? 1 : 0;
}
