// Deteccao da placa de um dump de NES sem header (PRG + CHR crus).
//
// Uso: vega_probe ROM [--frames N] [--top K] [--png-dir DIR]
//
// 1. Analise estatica: conta padroes de escrita de mapper no codigo
//    (MMC1: STA em $8000-$FFFF seguido de LSR; MMC3: pares par/impar em
//    $8000/$A000/$C000/$E000; latches discretos: STA indexado numa tabela).
// 2. Cada configuracao plausivel (mapper, divisao PRG/CHR) roda N quadros
//    com Start/A periodicos e recebe uma nota: travou, quantos quadros
//    diferentes, quantas cores, tela preta no fim.
// 3. O espelhamento sai das escritas por quadrante de nametable: quem
//    escreve em $2400 rola na horizontal (espelhamento vertical); quem
//    escreve em $2800 rola na vertical (espelhamento horizontal).
// Saida: as K melhores configuracoes, uma por linha, prontas para conferir.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "common/png.hpp"
#include "cores/vega/cart.hpp"
#include "cores/vega/vega_core.hpp"
#include "database/hash_scanner.hpp"

using namespace playtendo;
using namespace playtendo::vega;

namespace {

struct Hints {
    int mmc1 = 0, mmc3 = 0, latch = 0;
};

Hints scan_code(const std::vector<uint8_t>& d) {
    Hints h;
    for (size_t i = 0; i + 3 < d.size(); ++i) {
        const uint8_t op = d[i], lo = d[i + 1], hi = d[i + 2];
        if (op == 0x8D && hi >= 0x80) {  // STA absoluto
            if (d[i + 3] == 0x4A && (lo == 0x00 || lo == 0xFF)) h.mmc1++;
            const uint16_t a = uint16_t(lo | (hi << 8));
            if ((a & 0x9FFE) == 0x8000) h.mmc3++;
        }
        if ((op == 0x99 || op == 0x9D) && hi >= 0x80) h.latch++;  // STA abs,Y / abs,X
    }
    return h;
}

struct Candidate {
    uint16_t mapper;
    size_t prg, chr;
    Mirroring mir;
};

struct Result {
    Candidate c;
    bool loaded = false, jam = false;
    int distinct = 0, colors = 0;
    bool black_end = false;
    ProbeStats stats;
    double score = -1e9;
};

int count_colors(const uint32_t* fb, size_t n) {
    std::set<uint32_t> seen;
    for (size_t i = 0; i < n && seen.size() < 64; i += 7) seen.insert(fb[i]);
    return int(seen.size());
}

Result run(const std::vector<uint8_t>& raw, const Candidate& c, uint64_t frames, const std::string& png) {
    Result r;
    r.c = c;
    CartInfo info;
    info.mapper = c.mapper;
    info.prg_rom_size = c.prg;
    info.chr_rom_size = c.chr;
    info.chr_ram_size = c.chr ? 0 : 8192;
    info.prg_ram_size = 8192;
    info.mirroring = c.mir;
    info.nes2 = true;
    const auto img = build_ines(raw, info);
    VegaCore core;
    if (!core.load_rom(img)) return r;
    r.loaded = true;
    std::set<uint32_t> hashes;
    for (uint64_t fr = 0; fr < frames; ++fr) {
        InputFrame in;
        if (fr >= 300 && fr % 300 < 6) in.port[0].buttons = ((fr / 300) & 1) ? BTN_START : BTN_A;
        core.run_frame(in, true);
        if (core.cpu_state().jammed) {
            r.jam = true;
            break;
        }
        if (fr % 10 == 0) {
            uint32_t w, h;
            const uint32_t* fb = core.get_framebuffer(w, h);
            hashes.insert(db::crc32(reinterpret_cast<const uint8_t*>(fb), size_t(w) * h * 4));
            if (hashes.size() > 200) hashes.erase(hashes.begin());
            r.colors = std::max(r.colors, count_colors(fb, size_t(w) * h));
        }
    }
    uint32_t w, h;
    const uint32_t* fb = core.get_framebuffer(w, h);
    r.black_end = count_colors(fb, size_t(w) * h) <= 1;
    r.distinct = int(hashes.size());
    r.stats = core.probe_stats();
    if (!png.empty()) tools::write_png(png, fb, w, h);
    r.score = (r.jam ? -1000.0 : 0.0) + (r.black_end ? -200.0 : 0.0) + r.distinct * 2.0 + r.colors * 5.0;
    return r;
}

const char* mir_name(Mirroring m) {
    switch (m) {
    case Mirroring::Vertical: return "V";
    case Mirroring::Horizontal: return "H";
    default: return "-";
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s ROM [--frames N] [--top K] [--png-dir DIR]\n", argv[0]);
        return 2;
    }
    uint64_t frames = 1200;
    int top = 3;
    std::string png_dir;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--top" && i + 1 < argc) top = std::atoi(argv[++i]);
        else if (a == "--png-dir" && i + 1 < argc) png_dir = argv[++i];
    }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (raw.size() < 16384) {
        std::fprintf(stderr, "arquivo pequeno demais\n");
        return 2;
    }
    const Hints hints = scan_code(raw);

    // Divisoes PRG/CHR possiveis e mappers plausiveis para cada uma.
    std::vector<Candidate> cands;
    for (size_t prg = 16384; prg <= raw.size() && prg <= 1048576; prg *= 2) {
        const size_t chr = raw.size() - prg;
        if (chr % 8192) continue;
        auto add = [&](uint16_t m) {
            cands.push_back({m, prg, chr, Mirroring::Horizontal});
            cands.push_back({m, prg, chr, Mirroring::Vertical});
        };
        if (prg <= 32768 && chr <= 8192) add(0);
        if (prg <= 32768 && chr >= 16384 && chr <= 32768) add(3);
        if (prg >= 32768 && chr == 0) { add(2); cands.push_back({7, prg, chr, Mirroring::SingleA}); add(71); }
        if (prg >= 32768 && prg <= 524288 && chr <= 131072) add(1);
        if (prg >= 32768 && chr <= 262144) add(4);
        if (prg >= 32768 && prg <= 131072 && chr >= 16384 && chr <= 32768) add(66);
        if (prg >= 32768 && prg <= 131072 && chr >= 16384 && chr <= 131072) add(11);
        if (prg == 131072 && chr == 131072) { add(9); add(10); }
        if (prg >= 32768 && chr == 0) add(34);
    }
    // Mappers com espelhamento proprio: basta uma variante.
    std::vector<Candidate> uniq;
    for (const auto& c : cands) {
        const bool own_mirroring = c.mapper == 1 || c.mapper == 4 || c.mapper == 9 || c.mapper == 10 || c.mapper == 7;
        if (own_mirroring && c.mir == Mirroring::Vertical) continue;
        uniq.push_back(c);
    }

    std::vector<Result> results;
    for (const auto& c : uniq) {
        std::string png;
        if (!png_dir.empty()) {
            char name[96];
            std::snprintf(name, sizeof name, "/m%u_p%zu_c%zu_%s.png", c.mapper, c.prg / 1024, c.chr / 1024, mir_name(c.mir));
            png = png_dir + name;
        }
        results.push_back(run(raw, c, frames, png));
    }
    // Pistas do codigo desempatam.
    for (auto& r : results) {
        if (r.c.mapper == 1) r.score += std::min(hints.mmc1, 20) * 3.0;
        if (r.c.mapper == 4) r.score += std::min(hints.mmc3, 20) * 3.0;
        // Espelhamento coerente com as escritas nas nametables.
        const auto& nt = r.stats.nt_writes;
        if (r.c.mir == Mirroring::Vertical && nt[1] > nt[2] * 2) r.score += 15;
        if (r.c.mir == Mirroring::Horizontal && nt[2] > nt[1] * 2) r.score += 15;
    }
    std::sort(results.begin(), results.end(), [](const Result& a, const Result& b) { return a.score > b.score; });

    const auto digest = db::sha1(raw.data(), raw.size());
    std::string sha;
    for (uint8_t b : digest) {
        char hx[3];
        std::snprintf(hx, sizeof hx, "%02x", b);
        sha += hx;
    }
    std::printf("sha1=%s tamanho=%zu pistas: mmc1=%d mmc3=%d latch=%d\n", sha.c_str(), raw.size(), hints.mmc1, hints.mmc3,
                hints.latch);
    for (int i = 0; i < top && i < int(results.size()); ++i) {
        const auto& r = results[size_t(i)];
        const auto& nt = r.stats.nt_writes;
        std::printf("%2d. mapper=%u prg=%zuK chr=%zuK mir=%s nota=%.0f quadros=%d cores=%d%s%s nt=%u/%u/%u/%u wram=%u/%u\n",
                    i + 1, r.c.mapper, r.c.prg / 1024, r.c.chr / 1024, mir_name(r.c.mir), r.score, r.distinct, r.colors,
                    r.jam ? " TRAVOU" : "", r.black_end ? " PRETA" : "", nt[0], nt[1], nt[2], nt[3], r.stats.wram_writes,
                    r.stats.wram_reads);
    }
    return 0;
}
