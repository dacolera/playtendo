#include "unif.hpp"

#include <cstring>
#include <string>
#include <string_view>

#include "cart.hpp"

namespace playtendo::vega {
namespace {

struct BoardEntry {
    const char* name;
    uint16_t mapper;
};

// Nomes de placa sem o prefixo (NES-, HVC-, UNL-, BTL-, BMC-, IREM-...).
constexpr BoardEntry kBoards[] = {
    {"NROM", 0},     {"NROM-128", 0},  {"NROM-256", 0},  {"RROM", 0},      {"RROM-128", 0},
    {"SAROM", 1},    {"SBROM", 1},     {"SCROM", 1},     {"SEROM", 1},     {"SFROM", 1},
    {"SGROM", 1},    {"SHROM", 1},     {"SJROM", 1},     {"SKROM", 1},     {"SLROM", 1},
    {"SL1ROM", 1},   {"SNROM", 1},     {"SOROM", 1},     {"SUROM", 1},     {"SXROM", 1},
    {"UNROM", 2},    {"UOROM", 2},     {"CNROM", 3},
    {"TBROM", 4},    {"TEROM", 4},     {"TFROM", 4},     {"TGROM", 4},     {"TKROM", 4},
    {"TLROM", 4},    {"TL1ROM", 4},    {"TNROM", 4},     {"TR1ROM", 4},    {"TSROM", 4},
    {"TVROM", 4},    {"TLSROM", 118},  {"TKSROM", 118},  {"TQROM", 119},
    {"EKROM", 5},    {"ELROM", 5},     {"ETROM", 5},     {"EWROM", 5},
    {"AMROM", 7},    {"ANROM", 7},     {"AN1ROM", 7},    {"AOROM", 7},
    {"PNROM", 9},    {"PEEOROM", 9},   {"FJROM", 10},    {"FKROM", 10},
    {"BNROM", 34},   {"GNROM", 66},    {"MHROM", 66},
    {"SA-016-1M", 146}, {"Sachen-SA-016-1M", 146},
    {"Sachen-8259A", 141}, {"Sachen-8259B", 138}, {"Sachen-8259C", 139}, {"Sachen-8259D", 137},
    {"FS304", 162}, {"SHERO", 262}, {"H2288", 123}, {"KOF97", 263}, {"8237", 215}, {"DREAMTECH01", 521},
    {"Sachen-74LS374N", 150}, {"SA-NROM", 143}, {"SA-72007", 145}, {"SA-0037", 148},
};

std::string_view strip_prefix(std::string_view b) {
    for (std::string_view p : {"NES-", "HVC-", "UNL-", "BTL-", "BMC-", "IREM-", "KONAMI-", "TAITO-"})
        if (b.substr(0, p.size()) == p) return b.substr(p.size());
    return b;
}

uint32_t le32(const uint8_t* p) { return uint32_t(p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24)); }

} // namespace

bool is_unif(std::span<const uint8_t> file) {
    return file.size() >= 32 && std::memcmp(file.data(), "UNIF", 4) == 0;
}

bool unif_to_ines(std::span<const uint8_t> file, std::vector<uint8_t>& out) {
    if (!is_unif(file)) return false;
    std::span<const uint8_t> prg[16], chr[16];
    std::string board;
    int mirr = 5;
    bool battery = false;
    size_t p = 32;
    while (p + 8 <= file.size()) {
        const uint8_t* h = file.data() + p;
        const uint32_t len = le32(h + 4);
        if (len > file.size() - p - 8) return false;
        const std::span<const uint8_t> data = file.subspan(p + 8, len);
        const auto hexdigit = [](uint8_t c) { return c <= '9' ? c - '0' : (c & ~0x20) - 'A' + 10; };
        if (std::memcmp(h, "MAPR", 4) == 0) {
            board.assign(reinterpret_cast<const char*>(data.data()), strnlen(reinterpret_cast<const char*>(data.data()), len));
        } else if (std::memcmp(h, "PRG", 3) == 0) {
            prg[hexdigit(h[3]) & 15] = data;
        } else if (std::memcmp(h, "CHR", 3) == 0) {
            chr[hexdigit(h[3]) & 15] = data;
        } else if (std::memcmp(h, "MIRR", 4) == 0 && len) {
            mirr = data[0];
        } else if (std::memcmp(h, "BATR", 4) == 0) {
            battery = true;
        }
        p += 8 + len;
    }
    const std::string_view name = strip_prefix(board);
    int mapper = -1;
    for (const auto& e : kBoards)
        if (name == e.name) mapper = e.mapper;
    if (mapper < 0) return false;

    std::vector<uint8_t> raw;
    CartInfo info;
    for (const auto& s : prg) raw.insert(raw.end(), s.begin(), s.end());
    info.prg_rom_size = raw.size();
    for (const auto& s : chr) raw.insert(raw.end(), s.begin(), s.end());
    info.chr_rom_size = raw.size() - info.prg_rom_size;
    if (info.prg_rom_size == 0 || info.prg_rom_size % 16384 || info.chr_rom_size % 8192) return false;
    info.mapper = uint16_t(mapper);
    info.chr_ram_size = info.chr_rom_size ? 0 : 8192;
    info.prg_ram_size = 8192;
    info.battery = battery;
    info.nes2 = true;
    switch (mirr) {
    case 0: info.mirroring = Mirroring::Horizontal; break;
    case 1: info.mirroring = Mirroring::Vertical; break;
    case 4: info.mirroring = Mirroring::FourScreen; break;
    default: info.mirroring = Mirroring::Horizontal; break;  // 2, 3 e 5: o mapper decide
    }
    out = build_ines(raw, info);
    return true;
}

} // namespace playtendo::vega
