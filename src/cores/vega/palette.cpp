#include "palette.hpp"

#include <algorithm>
#include <cmath>

namespace playtendo::vega {

std::array<uint32_t, 512> generate_ntsc_palette() {
    // Tensoes medidas do sinal composto da 2C02 (volts), por nivel de luma.
    constexpr double kLow[4] = {0.350, 0.518, 0.962, 1.550};
    constexpr double kHigh[4] = {1.094, 1.506, 1.962, 1.962};
    constexpr double kBlack = 0.518, kWhite = 1.962;
    constexpr double kAttenuation = 0.746; // efeito de cada bit de enfase
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kHueShift = 4.0;      // referencia de fase da subportadora (passos de 30 graus)

    std::array<uint32_t, 512> out{};
    for (int entry = 0; entry < 512; ++entry) {
        const int color = entry & 0x3F;
        const int emphasis = entry >> 6;
        const int hue = color & 0x0F;
        const int luma = (color >> 4) & 3;

        double y = 0, i = 0, q = 0;
        for (int phase = 0; phase < 12; ++phase) {
            auto in_phase = [&](int c) { return (c + phase) % 12 < 6; };
            double level;
            if (hue >= 0x0E) level = kBlack;
            else if (hue == 0x00) level = kHigh[luma];
            else if (hue == 0x0D) level = kLow[luma];
            else level = in_phase(hue) ? kHigh[luma] : kLow[luma];

            if (hue < 0x0E &&
                (((emphasis & 1) && in_phase(0)) || ((emphasis & 2) && in_phase(4)) || ((emphasis & 4) && in_phase(8))))
                level *= kAttenuation;

            const double v = (level - kBlack) / (kWhite - kBlack);
            const double angle = kPi * (phase + kHueShift) / 6.0;
            y += v;
            i += v * std::cos(angle);
            q += v * std::sin(angle);
        }
        y /= 12.0;
        i /= 12.0;
        q /= 12.0;

        auto to8 = [](double c) {
            c = std::clamp(c, 0.0, 1.0);
            return uint32_t(std::lround(std::pow(c, 1.0 / 1.1) * 255.0)); // leve correcao de gama
        };
        const double r = y + 0.946882 * i + 0.623557 * q;
        const double g = y - 0.274788 * i - 0.635691 * q;
        const double b = y - 1.108545 * i + 1.709007 * q;
        out[entry] = (to8(r) << 16) | (to8(g) << 8) | to8(b);
    }
    return out;
}

} // namespace playtendo::vega
