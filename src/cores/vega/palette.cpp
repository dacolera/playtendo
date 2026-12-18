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

// Tabelas RGB das PPUs do Vs. System (NESdev, "PPU palettes"): R G B de 0 a 7.
namespace {
constexpr const char* k2C03 =
    "333014006326403503510420320120031040022000000000555036027407507704700630430140040053044000000000777357447637707737740750660360070276077000000000777567657757747755764772773572473276467000000000";
constexpr const char* k2C04_0001 =
    "755637700447044120222704777333750503403660320777357653310360467657764027760276000200666444707014003567757070077022053507000420747510407006740000000140555031572326770630020036040111773737430473";
constexpr const char* k2C04_0002 =
    "000750430572473737044567700407773747777637467040020357510666053360200447222707003276657320000326403764740757036310555006507760333120027000660777653111070630022014704140000077420770755503031444";
constexpr const char* k2C04_0003 =
    "507737473555040777567120014000764320704666653467447044503027140430630053333326000006700510747755637020003770111750740777360403357707036444000310077200572757420070660222031000657773407276760022";
constexpr const char* k2C04_0004 =
    "430326044660000755014630555310070003764770040572737200027747000222510740653053447140403000473357503031420006407507333704022666036020111773444707757777320700760276777467000750637567360657077120";
} // namespace

std::array<uint32_t, 512> generate_rgb_palette(uint8_t vs_ppu) {
    const char* t = k2C03;
    switch (vs_ppu) {
    case 2: t = k2C04_0001; break;
    case 3: t = k2C04_0002; break;
    case 4: t = k2C04_0003; break;
    case 5: t = k2C04_0004; break;
    default: break;
    }
    std::array<uint32_t, 512> out{};
    for (int entry = 0; entry < 512; ++entry) {
        const int c = entry & 0x3F, e = entry >> 6;
        uint32_t ch[3];
        for (int k = 0; k < 3; ++k) {
            const int dac = (e >> k) & 1 ? 7 : t[c * 3 + k] - '0';
            ch[k] = uint32_t(std::lround(255.0 * dac / 7.0));
        }
        out[entry] = (ch[0] << 16) | (ch[1] << 8) | ch[2];
    }
    return out;
}

} // namespace playtendo::vega
