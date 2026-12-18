// Executa o Atlas sem janela.
//
// Uso: atlas_run ROM [opcoes]
//   --frames N        quadros a executar (padrao 600)
//   --png ARQ         grava a imagem final
//   --wav ARQ         grava o audio (estereo, 16 bits, 32 kHz)
//   --aram ADDR:LEN   despeja a RAM do SMP (hex)
//   --dsp             imprime os 128 registradores do DSP no fim
//   --ppu             imprime os registradores da PPU no fim
//   --vram            imprime a VRAM (64 KB em hexa) no fim
//   --sweep           aperta Start/A em ciclos e classifica: ok, black, frozen,
//                     copro (cartucho com coprocessador ainda sem suporte)
//                     nofw (coprocessador que precisa de firmware ausente)
//   --hold BOTOES@INI-FIM  ex.: --hold START@60-70 --hold P2:A,RIGHT@100-400
//   --regs            imprime registradores da CPU e contadores no fim
//   --dump ADDR:LEN   imprime memoria da CPU (hex, enderecos de 24 bits) sem efeito colateral
//   --trace FROM:COUNT imprime COUNT instrucoes a partir da numero FROM (stderr)
//   --sa1-trace FROM:COUNT o mesmo para a CPU do SA-1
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
#include "file_media.hpp"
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
    bool sweep = false, ppu_regs = false, dsp_regs = false, vram_dump = false;
    std::vector<int16_t> audio;
    bool text = false, regs = false, info = false, state_check = false;
    int ram_init = -1;
    uint64_t trace_from = 0, trace_count = 0, sa1_trace_from = 0, sa1_trace_count = 0;
    std::vector<std::pair<unsigned, unsigned>> dumps, aram_dumps;
    std::vector<Hold> holds;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--png" && i + 1 < argc) png = argv[++i];
        else if (a == "--wav" && i + 1 < argc) wav = argv[++i];
        else if (a == "--sweep") sweep = true;
        else if (a == "--ppu") ppu_regs = true;
        else if (a == "--vram") vram_dump = true;
        else if (a == "--dsp") dsp_regs = true;
        else if (a == "--text") text = true;
        else if (a == "--regs") regs = true;
        else if (a == "--info") info = true;
        else if (a == "--state-check") state_check = true;
        else if (a == "--ram" && i + 1 < argc) ram_init = int(std::strtoul(argv[++i], nullptr, 16));
        else if ((a == "--trace" || a == "--sa1-trace") && i + 1 < argc) {
            const std::string t = argv[++i];
            const auto colon = t.find(':');
            const uint64_t from = std::strtoull(t.c_str(), nullptr, 10);
            const uint64_t count = colon == std::string::npos ? 1000 : std::strtoull(t.c_str() + colon + 1, nullptr, 10);
            if (a == "--trace") {
                trace_from = from;
                trace_count = count;
            } else {
                sa1_trace_from = from;
                sa1_trace_count = count;
            }
        } else if (a == "--dump" && i + 1 < argc) {
            const std::string d = argv[++i];
            const auto colon = d.find(':');
            dumps.push_back({unsigned(std::strtoul(d.c_str(), nullptr, 16)),
                             colon == std::string::npos ? 16u : unsigned(std::strtoul(d.c_str() + colon + 1, nullptr, 16))});
        } else if (a == "--aram" && i + 1 < argc) {
            const std::string d = argv[++i];
            const auto colon = d.find(':');
            aram_dumps.push_back({unsigned(std::strtoul(d.c_str(), nullptr, 16)),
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
    tools::SiblingFiles media(argv[1]);  // MSU-1: ROM.msu e ROM-N.pcm ao lado da ROM
    core.set_media(&media);
    if (ram_init >= 0) core.set_ram_init(uint8_t(ram_init));
    // Firmwares dos coprocessadores (nao distribuiveis): lidos da pasta em
    // PLAYTENDO_FIRMWARE, com nomes fixos.
    if (const char* dir = std::getenv("PLAYTENDO_FIRMWARE")) {
        const std::pair<Firmware, const char*> names[] = {
            {Firmware::SnesDsp1, "dsp1.rom"}, {Firmware::SnesDsp1B, "dsp1b.rom"}, {Firmware::SnesDsp2, "dsp2.rom"},
            {Firmware::SnesDsp3, "dsp3.rom"}, {Firmware::SnesDsp4, "dsp4.rom"},   {Firmware::SnesSt010, "st010.rom"},
            {Firmware::SnesSt011, "st011.rom"}, {Firmware::SnesSt018, "st018.rom"}, {Firmware::SnesCx4, "cx4.rom"}};
        for (const auto& [id, name] : names) {
            std::ifstream ff(std::string(dir) + "/" + name, std::ios::binary);
            if (!ff) continue;
            std::vector<uint8_t> fw((std::istreambuf_iterator<char>(ff)), std::istreambuf_iterator<char>());
            core.set_firmware(id, fw);
        }
    }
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
    if (sa1_trace_count && core.sa1()) core.sa1()->cpu().set_trace(stderr, sa1_trace_from, sa1_trace_count);

    auto input_for = [&](uint64_t fr) {
        InputFrame in;
        for (const auto& h : holds)
            if (fr >= h.from && fr <= h.to) in.port[size_t(h.port)].buttons |= h.buttons;
        if (sweep && fr >= 300 && fr % 300 < 6) in.port[0].buttons |= ((fr / 300) & 1) ? BTN_START : BTN_A;
        return in;
    };
    std::vector<uint8_t> mid(state_check ? core.state_size() : 0), end_a, end_b;
    uint64_t still = 0;
    uint32_t last_crc = 0;
    const uint64_t mid_frame = frames / 2;
    for (uint64_t fr = 0; fr < frames; ++fr) {
        if (state_check && fr == mid_frame) core.serialize(mid);
        core.run_frame(input_for(fr), true);
        if (sweep) {
            uint32_t w, h;
            const uint32_t* fb = core.get_framebuffer(w, h);
            uint32_t crc = 2166136261u;
            for (size_t i = 0; i < size_t(w) * h; ++i) crc = (crc ^ fb[i]) * 16777619u;
            still = (crc == last_crc) ? still + 1 : 0;
            last_crc = crc;
        }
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
    if (sweep) {
        uint32_t w, h;
        const uint32_t* fb = core.get_framebuffer(w, h);
        uint32_t colors[3] = {fb[0], 0, 0};
        int ncolors = 1;
        for (size_t i = 0; i < size_t(w) * h && ncolors < 3; ++i) {
            bool seen = false;
            for (int k = 0; k < ncolors; ++k) seen |= colors[k] == fb[i];
            if (!seen) colors[ncolors++] = fb[i];
        }
        const uint8_t chip = core.cart().chipset;
        const char* status = "ok";
        if (core.cart().coproc == atlas::Coproc::Unsupported) status = "copro";
        else if (!core.coproc_ready()) status = "nofw";
        else if (ncolors == 1 && still >= 600) status = "black";
        else if (still >= 1800) status = "frozen";
        static constexpr const char* kCoproc[] = {"none", "SA-1", "Super-FX", "OBC1", "DSP", "Cx4", "S-DD1", "ST018", "unsupported"};
        std::printf("SWEEP status=%s still=%llu colors=%d chip=%02X copro=%s\n", status, (unsigned long long)still, ncolors,
                    chip, kCoproc[int(core.cart().coproc)]);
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

    if (dsp_regs) {
        for (int row = 0; row < 8; ++row) {
            std::printf("DSP %X0:", row);
            for (int k = 0; k < 16; ++k) std::printf(" %02X", core.dsp().read(uint8_t(row * 16 + k)));
            std::printf("\n");
        }
    }
    if (vram_dump) {  // 64 KB em hexa, 64 bytes por linha, byte baixo primeiro
        const auto& vram = core.ppu().m.vram;
        for (size_t i = 0; i < 0x10000; ++i) {
            const uint16_t w = vram[i >> 1];
            std::printf("%02X", (i & 1) ? (w >> 8) : (w & 0xFF));
            if ((i & 63) == 63) std::printf("\n");
        }
    }
    if (ppu_regs) {
        const auto& r = core.ppu().r;
        std::printf("INIDISP:%02X BGMODE:%02X MOSAIC:%02X TM:%02X TS:%02X TMW:%02X TSW:%02X SETINI:%02X OBSEL:%02X\n",
                    r.inidisp, r.bgmode, r.mosaic, r.tm, r.ts, r.tmw, r.tsw, r.setini, r.obsel);
        std::printf("BGSC:%02X %02X %02X %02X NBA:%02X %02X CGWSEL:%02X CGADSUB:%02X COLDATA:%04X\n", r.bgsc[0],
                    r.bgsc[1], r.bgsc[2], r.bgsc[3], r.bgnba[0], r.bgnba[1], r.cgwsel, r.cgadsub, r.coldata);
        std::printf("W12SEL:%02X W34SEL:%02X WOBJSEL:%02X WH:%02X %02X %02X %02X WBGLOG:%02X WOBJLOG:%02X\n", r.w12sel,
                    r.w34sel, r.wobjsel, r.wh[0], r.wh[1], r.wh[2], r.wh[3], r.wbglog, r.wobjlog);
        std::printf("HOFS:%03X %03X %03X %03X VOFS:%03X %03X %03X %03X CGRAM0:%04X\n", r.bghofs[0], r.bghofs[1],
                    r.bghofs[2], r.bghofs[3], r.bgvofs[0], r.bgvofs[1], r.bgvofs[2], r.bgvofs[3], core.ppu().m.cgram[0]);
    }
    if (regs) {
        const auto& s = core.cpu_state();
        const auto& y = core.sys_state();
        std::printf("PC:%02X:%04X A:%04X X:%04X Y:%04X S:%04X D:%04X DB:%02X P:%02X E:%d | V:%u H:%u ciclos:%llu instrucoes:%llu\n",
                    s.pbr, s.pc, s.a, s.x, s.y, s.s, s.d, s.dbr, s.p, s.e, y.vcounter, y.hclock,
                    static_cast<unsigned long long>(y.cpu_cycles),
                    static_cast<unsigned long long>(core.instructions()));
        const auto& m = core.smp().s;
        std::printf("SMP PC:%04X A:%02X X:%02X Y:%02X SP:%02X PSW:%02X in:%02X %02X %02X %02X out:%02X %02X %02X %02X ctrl:%02X\n",
                    m.pc, m.a, m.x, m.y, m.sp, m.psw, m.port_in[0], m.port_in[1], m.port_in[2], m.port_in[3],
                    m.port_out[0], m.port_out[1], m.port_out[2], m.port_out[3], m.control);
        if (auto* sa = core.sa1()) {
            const auto& c = sa->cpu().s;
            const auto& r = sa->s;
            std::printf("SA1 PC:%02X:%04X A:%04X X:%04X Y:%04X S:%04X D:%04X DB:%02X P:%02X E:%d wai:%d instrucoes:%llu\n",
                        c.pbr, c.pc, c.a, c.x, c.y, c.s, c.d, c.dbr, c.p, c.e, c.wai,
                        static_cast<unsigned long long>(sa->cpu().instructions()));
            std::printf("SA1 CCNT:%02X SIE:%02X SCNT:%02X CIE:%02X SFR:%02X CFR:%02X TMC:%02X XB:%02X %02X %02X %02X "
                        "BMAPS:%02X BMAP:%02X SBWE:%02X CBWE:%02X BWPA:%02X SIWP:%02X CIWP:%02X DCNT:%02X CDMA:%02X BBF:%02X\n",
                        r.ccnt, r.sie, r.scnt, r.cie, r.snes_flags, r.sa1_flags, r.tmc, r.xb[0], r.xb[1], r.xb[2],
                        r.xb[3], r.bmaps, r.bmap, r.sbwe, r.cbwe, r.bwpa, r.siwp, r.ciwp, r.dcnt, r.cdma, r.bbf);
        }
    }
    for (const auto& d : aram_dumps) {
        for (unsigned off = 0; off < d.second; off += 16) {
            std::printf("A%04X:", (d.first + off) & 0xFFFF);
            for (unsigned k = off; k < d.second && k < off + 16; ++k) std::printf(" %02X", core.smp().ram[(d.first + k) & 0xFFFF]);
            std::printf("\n");
        }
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
