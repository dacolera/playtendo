// Executa o Atlas sem janela.
//
// Uso: atlas_run ROM [opcoes]
//   --frames N        quadros a executar (padrao 600)
//   --png ARQ         grava a imagem final
//   --wav ARQ         grava o audio (estereo, 16 bits, 32 kHz)
//   --hold BOTOES@INI-FIM  ex.: --hold START@60-70 --hold P2:A,RIGHT@100-400
//   --regs            imprime registradores da CPU e contadores no fim
//   --dump ADDR:LEN   imprime memoria da CPU (hex, enderecos de 24 bits) sem efeito colateral
//   --trace FROM:COUNT imprime COUNT instrucoes a partir da numero FROM (stderr)
//   --text            imprime o tilemap do BG1 como texto (byte baixo do tile = ASCII)
//   --info            imprime o que foi detectado no header do cartucho
//   --ram HH          valor da WRAM ao ligar (padrao 55)
//   --state-check     salva o estado no meio, refaz o fim a partir dele e compara
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "common/png.hpp"
#include "cores/atlas/atlas_core.hpp"

using namespace playtendo;

namespace {
struct Hold { uint32_t buttons; uint64_t from, to; int port = 0; };

uint32_t parse_buttons(const std::string& s) {
    static const struct { const char* name; uint32_t bit; } kMap[] = {
        {"A", BTN_A}, {"B", BTN_B}, {"X", BTN_X}, {"Y", BTN_Y}, {"L", BTN_L}, {"R", BTN_R},
        {"START", BTN_START}, {"SELECT", BTN_SELECT}, {"UP", BTN_UP}, {"DOWN", BTN_DOWN},
        {"LEFT", BTN_LEFT}, {"RIGHT", BTN_RIGHT},
    };
    uint32_t out = 0;
    size_t pos = 0;
    while (pos <= s.size()) {
        const size_t comma = s.find(',', pos);
        const std::string tok = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        for (const auto& m : kMap) if (tok == m.name) out |= m.bit;
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    return out;
}

const char* map_name(atlas::MapMode m) {
    switch (m) {
    case atlas::MapMode::LoRom: return "LoROM";
    case atlas::MapMode::HiRom: return "HiROM";
    case atlas::MapMode::ExLoRom: return "ExLoROM";
    case atlas::MapMode::ExHiRom: return "ExHiROM";
    }
    return "?";
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s ROM [--frames N] [--png ARQ] [--text] [--regs] [--dump ADDR:LEN]\n", argv[0]);
        return 64;
    }
    uint64_t frames = 600;
    std::string png, wav;
    std::vector<int16_t> audio;
    bool text = false, regs = false, info = false, state_check = false;
    int ram_init = -1;
    uint64_t trace_from = 0, trace_count = 0;
    std::vector<std::pair<unsigned, unsigned>> dumps;
    std::vector<Hold> holds;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--png" && i + 1 < argc) png = argv[++i];
        else if (a == "--wav" && i + 1 < argc) wav = argv[++i];
        else if (a == "--text") text = true;
        else if (a == "--regs") regs = true;
        else if (a == "--info") info = true;
        else if (a == "--state-check") state_check = true;
        else if (a == "--ram" && i + 1 < argc) ram_init = int(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--trace" && i + 1 < argc) {
            const std::string t = argv[++i];
            const auto colon = t.find(':');
            trace_from = std::strtoull(t.c_str(), nullptr, 10);
            trace_count = colon == std::string::npos ? 1000 : std::strtoull(t.c_str() + colon + 1, nullptr, 10);
        } else if (a == "--dump" && i + 1 < argc) {
            const std::string d = argv[++i];
            const auto colon = d.find(':');
            dumps.push_back({unsigned(std::strtoul(d.c_str(), nullptr, 16)),
                             colon == std::string::npos ? 16u : unsigned(std::strtoul(d.c_str() + colon + 1, nullptr, 16))});
        } else if (a == "--hold" && i + 1 < argc) {
            std::string h = argv[++i];
            int port = 0;
            if (h.rfind("P2:", 0) == 0) { port = 1; h = h.substr(3); }
            const auto at = h.find('@'), dash = h.find('-', at);
            holds.push_back({parse_buttons(h.substr(0, at)), std::strtoull(h.c_str() + at + 1, nullptr, 10),
                             std::strtoull(h.c_str() + dash + 1, nullptr, 10), port});
        }
    }

    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    atlas::AtlasCore core;
    if (ram_init >= 0) core.set_ram_init(uint8_t(ram_init));
    if (!core.load_rom(rom)) {
        std::fprintf(stderr, "ROM invalida\n");
        return 65;
    }
    if (info) {
        const auto& c = core.cart();
        std::printf("titulo \"%s\" mapa %s modo $%02X chipset $%02X ROM %u KB SRAM %u KB%s%s%s\n", c.title.c_str(),
                    map_name(c.map), c.map_byte, c.chipset, c.rom_size / 1024, c.sram_size / 1024,
                    c.fast_rom ? " FastROM" : "", c.battery ? " bateria" : "", c.pal ? " PAL" : "");
    }
    if (trace_count) core.set_trace(stderr, trace_from, trace_count);

    auto input_for = [&](uint64_t fr) {
        InputFrame in;
        for (const auto& h : holds)
            if (fr >= h.from && fr <= h.to) in.port[size_t(h.port)].buttons |= h.buttons;
        return in;
    };
    std::vector<uint8_t> mid(state_check ? core.state_size() : 0), end_a, end_b;
    const uint64_t mid_frame = frames / 2;
    for (uint64_t fr = 0; fr < frames; ++fr) {
        if (state_check && fr == mid_frame) core.serialize(mid);
        core.run_frame(input_for(fr), true);
        if (!wav.empty()) {
            const auto s2 = core.get_audio_samples();
            audio.insert(audio.end(), s2.begin(), s2.end());
        }
    }
    if (!wav.empty()) {
        if (FILE* wf = std::fopen(wav.c_str(), "wb")) {
            const uint32_t data = uint32_t(audio.size() * 2), rate = 32000;
            auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, wf); };
            auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, wf); };
            std::fwrite("RIFF", 1, 4, wf);
            u32(36 + data);
            std::fwrite("WAVEfmt ", 1, 8, wf);
            u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
            std::fwrite("data", 1, 4, wf);
            u32(data);
            std::fwrite(audio.data(), 2, audio.size(), wf);
            std::fclose(wf);
        }
    }
    if (state_check) {
        end_a.resize(core.state_size());
        core.serialize(end_a);
        core.unserialize(mid);
        for (uint64_t fr = mid_frame; fr < frames; ++fr) core.run_frame(input_for(fr), true);
        end_b.resize(core.state_size());
        core.serialize(end_b);
        std::printf("STATECHECK %s\n", end_a == end_b ? "ok" : "DIFERENTE");
    }

    if (regs) {
        const auto& s = core.cpu_state();
        const auto& y = core.sys_state();
        std::printf("PC:%02X:%04X A:%04X X:%04X Y:%04X S:%04X D:%04X DB:%02X P:%02X E:%d | V:%u H:%u ciclos:%llu\n",
                    s.pbr, s.pc, s.a, s.x, s.y, s.s, s.d, s.dbr, s.p, s.e, y.vcounter, y.hclock,
                    static_cast<unsigned long long>(y.cpu_cycles));
    }
    for (const auto& d : dumps) {
        for (unsigned off = 0; off < d.second; off += 16) {
            std::printf("%06X:", (d.first + off) & 0xFFFFFF);
            for (unsigned k = off; k < d.second && k < off + 16; ++k) std::printf(" %02X", core.debug_read((d.first + k) & 0xFFFFFF));
            std::printf("\n");
        }
    }
    if (text) {
        const auto& p = core.ppu();
        const unsigned base = unsigned(p.r.bgsc[0] & 0xFC) << 8;
        for (unsigned row = 0; row < 32; ++row) {
            std::string line;
            for (unsigned col = 0; col < 32; ++col) {
                const uint8_t c = uint8_t(p.m.vram[(base + row * 32 + col) & 0x7FFF]);
                line.push_back((c >= 0x20 && c < 0x7F) ? char(c) : ' ');
            }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            if (!line.empty()) std::printf("%2u|%s\n", row, line.c_str());
        }
    }
    if (!png.empty()) {
        uint32_t w = 0, h = 0;
        const uint32_t* fb = core.get_framebuffer(w, h);
        tools::write_png(png, fb, w, h);
    }
    return 0;
}
