#include "nes_carts.hpp"

#include <cstdlib>
#include <string>

#include "nes_carts_data.inc"  // kNesCartsTsv: conteudo de assets/db/nes_carts.tsv

namespace playtendo::db {

std::optional<NesCart> find_nes_cart(std::string_view sha1_hex) {
    std::string_view text = kNesCartsTsv;
    while (!text.empty()) {
        const size_t eol = text.find('\n');
        const std::string_view line = text.substr(0, eol);
        text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
        if (line.empty() || line[0] == '#') continue;
        std::string_view f[12];
        std::string_view rest = line;
        for (int i = 0; i < 12; ++i) {
            const size_t tab = rest.find('\t');
            f[i] = rest.substr(0, tab);
            rest = tab == std::string_view::npos ? std::string_view{} : rest.substr(tab + 1);
        }
        if (f[0] != sha1_hex) continue;
        auto num = [](std::string_view s) { return uint32_t(std::strtoul(std::string(s).c_str(), nullptr, 10)); };
        NesCart c;
        c.title = std::string(f[1]);
        c.mapper = uint16_t(num(f[2]));
        c.submapper = uint8_t(num(f[3]));
        c.prg_kb = num(f[4]);
        c.chr_kb = num(f[5]);
        c.mirroring = f[6].empty() ? 'H' : f[6][0];
        c.battery = num(f[7]) != 0;
        c.prg_ram_kb = num(f[8]);
        if (!f[10].empty()) c.vs = int(std::strtoul(std::string(f[10]).c_str(), nullptr, 16));
        if (f[11] == "P") c.timing = 1;
        else if (f[11] == "D") c.timing = 3;
        else if (f[11] == "N") c.timing = 0;
        return c;
    }
    return std::nullopt;
}

} // namespace playtendo::db
