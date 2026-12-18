// Vega: Famicom Disk System sem BIOS. Confere o CRC do RP2C33 (CRC-16/KERMIT:
// "123456789" da 0x2189), a montagem do fluxo fisico de um lado (gap de
// zeros, bit 1 de inicio, bloco e CRC que zera o calculo), a afinacao do canal
// de som pela formula da NESdev (f = clock x pitch / 16 / 2^12 / 64) e o
// envelope de volume.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "cores/vega/fds.hpp"

using namespace playtendo::vega;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FALHOU", what);
    if (!ok) ++failures;
}

} // namespace

int main() {
    const uint8_t s[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    check(fds_crc(s) == 0x2189, "CRC-16/KERMIT de \"123456789\" = 0x2189");

    // Lado minimo: bloco 1 (56 bytes) e bloco 2 (2 bytes).
    std::vector<uint8_t> side(65500, 0);
    side[0] = 1;
    std::memcpy(&side[1], "*NINTENDO-HVC*", 14);
    side[56] = 2;
    side[57] = 0;
    const auto st = fds_side_stream(side);
    size_t i = 0;
    while (i < st.size() && st[i] == 0) ++i;
    check(i == 28300 / 8 - 1, "gap inicial de ~28300 bits de zeros");
    check(st[i] == 0x80, "gap termina com o bit 1 (byte $80)");
    check(st[i + 1] == 1 && std::memcmp(&st[i + 2], "*NINTENDO-HVC*", 14) == 0, "bloco 1 logo depois do gap");
    // CRC sobre o bit de inicio, o bloco e os dois bytes de CRC = 0.
    check(fds_crc(std::span<const uint8_t>(&st[i], 1 + 56 + 2)) == 0, "CRC gravado no fim do bloco 1 confere");
    size_t j = i + 1 + 56 + 2, gap = 0;
    while (st[j] == 0) ++j, ++gap;
    check(gap == 976 / 8 - 1 && st[j] == 0x80 && st[j + 1] == 2, "gap de 976 bits entre blocos e bloco 2");
    check(fds_crc(std::span<const uint8_t>(&st[j], 1 + 2 + 2)) == 0, "CRC do bloco 2 confere");

    std::vector<uint8_t> image(side);
    check(is_fds_image(image), "imagem sem header reconhecida pela assinatura");
    image[1] = 'X';
    check(!is_fds_image(image), "sem assinatura nem header: recusada");

    // Afinacao: onda quadrada, pitch 0x200, sem modulacao.
    FdsAudio a;
    a.set_enabled(true);
    a.write(0x4089, 0x80);
    for (int k = 0; k < 64; ++k) a.write(uint16_t(0x4040 + k), k < 32 ? 63 : 0);
    a.write(0x4089, 0x00);
    a.write(0x4080, 0x80 | 32);   // ganho fixo 32
    a.write(0x4087, 0x80);        // modulador parado
    a.write(0x4084, 0x80);        // ganho de modulacao 0
    a.write(0x4082, 0x00);
    a.write(0x4083, 0x02);
    const int cycles = 1789773;   // 1 s
    int edges = 0;
    bool high = false;
    for (int c = 0; c < cycles; ++c) {
        a.cpu_cycle();
        const bool h = a.out > 1000;
        if (h && !high) ++edges;
        high = h;
    }
    const double expect = 1789773.0 * 0x200 / 16.0 / 4096.0 / 64.0;
    char msg[96];
    std::snprintf(msg, sizeof msg, "frequencia da onda %.1f Hz (formula %.1f Hz)", double(edges), expect);
    check(std::fabs(edges - expect) <= 2.0, msg);

    // Envelope de volume decrescente com $408A padrao ($E8): ganho cai ate 0.
    a.write(0x4080, 0x00 | 0);    // envelope ligado, descendo, velocidade 0
    for (int c = 0; c < cycles; ++c) a.cpu_cycle();
    check(a.vol_gain == 0, "envelope de volume desce ate 0");
    a.write(0x4080, 0x40 | 0);    // subindo
    for (int c = 0; c < cycles; ++c) a.cpu_cycle();
    check(a.vol_gain == 32, "envelope de volume sobe e para em 32");
    return failures ? 1 : 0;
}
