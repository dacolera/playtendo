// Vega: sintese FM do VRC7 com sinais controlados. Uma senoide pura no
// instrumento customizado confere a afinacao pela formula do chip
// (49716 Hz * freq / 2^(19 - oitava)), a sustentacao, a liberacao e o reset.
#include <cmath>
#include <cstdio>
#include <vector>

#include "cores/vega/expansion_audio.hpp"

using playtendo::vega::Vrc7Audio;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FALHOU", what);
    if (!ok) ++failures;
}

struct Rig {
    Vrc7Audio chip;
    void w(int reg, int v) {
        chip.write_select(uint8_t(reg));
        chip.write_data(uint8_t(v));
    }
    // Uma amostra por atualizacao do chip (36 ciclos de CPU).
    std::vector<double> run(int samples) {
        std::vector<double> s;
        for (int i = 0; i < samples * 36; ++i) {
            chip.cpu_cycle();
            if (i % 36 == 35) s.push_back(chip.output());
        }
        return s;
    }
};

double peak(const std::vector<double>& s, size_t from, size_t to) {
    double p = 0;
    for (size_t i = from; i < to && i < s.size(); ++i) p = std::fmax(p, std::fabs(s[i]));
    return p;
}

} // namespace

int main() {
    Rig r;
    // Modulador mudo (TL 63), portadora MULT 1, ataque instantaneo, sem decay.
    const int patch[8] = {0x21, 0x21, 0x3F, 0x00, 0xF0, 0xF0, 0x0F, 0x0F};
    for (int i = 0; i < 8; ++i) r.w(i, patch[i]);
    const int fn = 290, oct = 4;  // 49716 * 290 / 2^15 = 440,0 Hz
    r.w(0x10, fn & 0xFF);
    r.w(0x30, 0x00);
    r.w(0x20, 0x10 | oct << 1 | fn >> 8);
    std::vector<double> s = r.run(49716);
    int rising = 0;
    for (size_t i = 4972; i < 44744; ++i)
        if (s[i - 1] < 0 && s[i] >= 0) ++rising;
    const double hz = rising / ((44744 - 4972) / 49716.0);
    std::printf("frequencia medida: %.1f Hz\n", hz);
    check(std::fabs(hz - 440.0) < 2.0, "afinacao de 440 Hz");
    check(peak(s, 40000, 49716) > 0.9 * peak(s, 0, 5000), "nota sustentada sem decay");

    r.w(0x30, 0x08);  // volume 8: 24 dB abaixo
    s = r.run(4000);
    check(peak(s, 2000, 4000) < 0.1 * 0.1490 && peak(s, 2000, 4000) > 0.03 * 0.1490, "volume 8 atenua ~24 dB");

    r.w(0x20, oct << 1);  // key off com RR 15
    s = r.run(4000);
    check(peak(s, 3000, 4000) < 1e-4, "liberacao rapida silencia");

    r.w(0x20, 0x10 | oct << 1 | fn >> 8);
    r.chip.set_reset(true);
    s = r.run(1000);
    check(peak(s, 0, 1000) == 0.0, "reset cala o chip");
    return failures ? 1 : 0;
}
