// Executa o Vega sem janela (modo de controle basico).
//
// Uso: vega_run ROM [--frames N] [--png ARQ] [--blargg] [--hold BOTOES@QUADRO-QUADRO ...]
//   --blargg  segue o protocolo das ROMs de teste ($6000 status, $6004 texto).
//             Saida: 0 passou, 1 falhou, 2 tempo esgotado.
//   --hold    ex.: --hold START@60-70 --hold A,RIGHT@100-400 --hold P2:START@90-95
//   --reset-at N  aperta o Reset no quadro N (pode repetir)
//   --regs    imprime registradores da CPU e estado do DMC no fim
//   --wav ARQ grava o audio (estereo, 16 bits, 48 kHz)
//   --sweep   aperta Start/A em ciclos e classifica: ok, black, frozen, jam
//   --state-check salva o estado no meio, refaz o fim a partir dele e compara
//   --hash    imprime o CRC32 da imagem final (testes que mostram o resultado na tela)
//   --region  ntsc, pal, dendy ou auto (padrao: pela etiqueta do nome do arquivo,
//             (E), (Europe) ou (PAL); o header NES 2.0 tem prioridade)
//   --dump ADDR:LEN imprime a memoria da CPU no fim (hex), sem efeito colateral
//   --ram HH  valor da RAM interna ao ligar (padrao FF)
//   --ppu-warmup o PPU ignora $2000/$2001/$2005/$2006 ate o fim do primeiro
//             vblank, como num NES (o Famicom nao tem essa trava)
//   --trace FROM:COUNT imprime COUNT instrucoes a partir da numero FROM (stderr)
//   --mapper N[.S] troca o mapper (e submapper) do header antes de carregar
//   --text    imprime a nametable $2000 como texto (tile = codigo ASCII), linhas nao vazias
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "common/png.hpp"
#include "cores/vega/cart.hpp"
#include "cores/vega/unif.hpp"
#include "cores/vega/vega_core.hpp"
#include "database/nes_fixup.hpp"

using namespace playtendo;

namespace {
struct Hold { uint32_t buttons; uint64_t from, to; int port = 0; };
struct DiskSwap { int side; uint64_t frame; };

uint32_t parse_buttons(const std::string& s) {
    static const struct { const char* name; uint32_t bit; } kMap[] = {
        {"A", BTN_A}, {"B", BTN_B}, {"START", BTN_START}, {"SELECT", BTN_SELECT},
        {"UP", BTN_UP}, {"DOWN", BTN_DOWN}, {"LEFT", BTN_LEFT}, {"RIGHT", BTN_RIGHT},
        {"L", BTN_L}, {"R", BTN_R},  // Vs. System: moeda e servico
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

std::string blargg_text(vega::VegaCore& core) {
    std::string s;
    for (uint16_t a = 0x6004; a < 0x7000; ++a) {
        const char c = char(core.peek(a));
        if (!c) break;
        s.push_back(c);
    }
    return s;
}
} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s ROM [--frames N] [--png ARQ] [--blargg] [--hold BOTOES@INI-FIM]\n", argv[0]);
        return 64;
    }
    uint64_t frames = 600;
    std::string png, wav;
    std::vector<int16_t> audio;
    bool blargg = false;
    bool hash = false;
    bool text = false;
    int force_mapper = -1, force_sub = -1;
    uint64_t trace_from = 0, trace_count = 0;
    int ram_init = -1;
    bool ppu_warmup = false;
    std::vector<std::pair<unsigned, unsigned>> dumps;
    std::string region = "auto";
    bool regs = false;
    bool sweep = false;
    bool state_check = false;
    bool disk_auto = false;
    std::vector<DiskSwap> disks;
    std::vector<Hold> holds;
    std::vector<uint64_t> resets;  // --reset-at N: botao Reset no quadro N
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--png" && i + 1 < argc) png = argv[++i];
        else if (a == "--wav" && i + 1 < argc) wav = argv[++i];
        else if (a == "--blargg") blargg = true;
        else if (a == "--hash") hash = true;
        else if (a == "--text") text = true;
        else if (a == "--mapper" && i + 1 < argc) {
            const std::string m = argv[++i];
            force_mapper = int(std::strtoul(m.c_str(), nullptr, 10));
            const auto dot = m.find('.');
            if (dot != std::string::npos) force_sub = int(std::strtoul(m.c_str() + dot + 1, nullptr, 10));
        }
        else if (a == "--trace" && i + 1 < argc) {
            const std::string t = argv[++i];
            const auto colon = t.find(':');
            trace_from = std::strtoull(t.c_str(), nullptr, 10);
            trace_count = colon == std::string::npos ? 1000 : std::strtoull(t.c_str() + colon + 1, nullptr, 10);
        }
        else if (a == "--ram" && i + 1 < argc) ram_init = int(std::strtoul(argv[++i], nullptr, 16));
        else if (a == "--ppu-warmup") ppu_warmup = true;
        else if (a == "--dump" && i + 1 < argc) {
            const std::string d = argv[++i];
            const auto colon = d.find(':');
            dumps.push_back({unsigned(std::strtoul(d.c_str(), nullptr, 16)),
                             colon == std::string::npos ? 16u : unsigned(std::strtoul(d.c_str() + colon + 1, nullptr, 16))});
        }
        else if (a == "--region" && i + 1 < argc) region = argv[++i];
        else if (a == "--regs") regs = true;
        else if (a == "--sweep") sweep = true;
        else if (a == "--state-check") state_check = true;
        else if (a == "--reset-at" && i + 1 < argc) resets.push_back(std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--disk-auto") disk_auto = true;
        else if (a == "--disk" && i + 1 < argc) {
            // FDS: --disk LADO@QUADRO (LADO -1 ejeta), ex.: --disk -1@900 --disk 1@960
            const std::string d = argv[++i];
            disks.push_back({std::atoi(d.c_str()), std::strtoull(d.c_str() + d.find('@') + 1, nullptr, 10)});
        }
        else if (a == "--hold" && i + 1 < argc) {
            std::string h = argv[++i];
            int port = 0;
            if (h.rfind("P2:", 0) == 0) { port = 1; h = h.substr(3); }  // controle 2
            const auto at = h.find('@'), dash = h.find('-', at);
            holds.push_back({parse_buttons(h.substr(0, at)), std::strtoull(h.c_str() + at + 1, nullptr, 10),
                             std::strtoull(h.c_str() + dash + 1, nullptr, 10), port});
        }
    }

    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    // Dump sem header ou com header errado: a placa vem da tabela de cartuchos.
    db::fixup_nes_image(rom);
    vega::VegaCore core;
    // BIOS do FDS (nao distribuivel): PLAYTENDO_FIRMWARE/disksys.rom.
    if (const char* dir = std::getenv("PLAYTENDO_FIRMWARE")) {
        std::ifstream bf(std::string(dir) + "/disksys.rom", std::ios::binary);
        std::vector<uint8_t> bios((std::istreambuf_iterator<char>(bf)), std::istreambuf_iterator<char>());
        if (!bios.empty()) core.set_firmware(Firmware::FdsBios, bios);
    }
    if (force_mapper >= 0 && rom.size() >= 16 && rom[0] == 'N' && rom[1] == 'E' && rom[2] == 'S') {
        // Vira NES 2.0 para caber mapper acima de 255 e o submapper.
        rom[6] = uint8_t((rom[6] & 0x0F) | ((force_mapper & 0x0F) << 4));
        rom[7] = uint8_t((force_mapper & 0xF0) | 0x08);
        rom[8] = uint8_t(((force_sub < 0 ? 0 : force_sub) << 4) | ((force_mapper >> 8) & 0x0F));
        for (int k = 9; k < 16; ++k) rom[k] = 0;
        rom[10] = 0x07;  // 8 KB de PRG RAM
        if (rom[5] == 0) rom[11] = 0x07;  // 8 KB de CHR RAM
    }
    {
        const std::string name = argv[1];
        Region r = Region::NTSC;
        if (region == "pal") r = Region::PAL;
        else if (region == "dendy") r = Region::Dendy;
        else if (region == "auto" && (name.find("(E)") != std::string::npos || name.find("(Europe") != std::string::npos ||
                                      name.find("(PAL)") != std::string::npos))
            r = Region::PAL;
        core.set_region(r);
        if (ram_init >= 0) core.set_ram_init(uint8_t(ram_init));
        core.set_ppu_warmup(ppu_warmup);
        if (trace_count) core.set_trace(stderr, trace_from, trace_count);
    }
    core.set_disk_auto(sweep || disk_auto);  // FDS: lado certo quando a BIOS pede
    if (!core.load_rom(rom)) {
        if (sweep) std::printf("SWEEP status=unsupported\n");
        else std::fprintf(stderr, "ROM invalida ou mapper sem suporte\n");
        return 3;
    }

    int result = 2;
    uint64_t still = 0;
    uint32_t last_crc = 0;
    int reset_wait = -1;
    bool reset_armed = true;
    auto input_for = [&](uint64_t fr) {
        InputFrame in;
        for (const auto& h : holds)
            if (fr >= h.from && fr <= h.to) in.port[h.port].buttons |= h.buttons;
        if (sweep && fr >= 300 && fr % 300 < 6) in.port[0].buttons |= ((fr / 300) & 1) ? BTN_START : BTN_A;
        return in;
    };
    std::vector<uint8_t> mid_state(state_check ? core.state_size() : 0);
    const uint64_t mid_frame = frames / 2;
    for (uint64_t fr = 0; fr < frames; ++fr) {
        if (state_check && fr == mid_frame) core.serialize(mid_state);
        for (uint64_t r : resets)
            if (r == fr) core.reset(false);
        for (const auto& d : disks)
            if (d.frame == fr) core.insert_disk(d.side);
        core.run_frame(input_for(fr), true);
        if (sweep) {
            uint32_t sw, sh;
            const uint32_t* sfb = core.get_framebuffer(sw, sh);
            const uint32_t crc = db::crc32(reinterpret_cast<const uint8_t*>(sfb), size_t(sw) * sh * 4);
            still = (crc == last_crc) ? still + 1 : 0;
            last_crc = crc;
        }
        if (!wav.empty()) {
            const auto s2 = core.get_audio_samples();
            audio.insert(audio.end(), s2.begin(), s2.end());
        }

        if (blargg) {
            const bool sig = core.peek(0x6001) == 0xDE && core.peek(0x6002) == 0xB0 && core.peek(0x6003) == 0x61;
            if (!sig) continue;
            const uint8_t status = core.peek(0x6000);
            // 0x81 pede reset (depois de ~100 ms). Depois do reset o valor fica
            // em $6000 ate o teste regravar; so rearma quando ele mudar.
            if (status != 0x81) reset_armed = true;
            if (status == 0x81 && reset_armed && reset_wait < 0) reset_wait = 10;
            if (reset_wait > 0 && --reset_wait == 0) {
                core.reset(false);
                reset_wait = -1;
                reset_armed = false;
                continue;
            }
            if (status < 0x80) {
                result = status == 0 ? 0 : 1;
                std::printf("%s", blargg_text(core).c_str());
                std::printf("[status %u, quadro %llu]\n", status, (unsigned long long)fr);
                break;
            }
        }
    }
    if (state_check) {
        // Estado final da execucao continua contra o refeito a partir do meio.
        std::vector<uint8_t> end_a(core.state_size()), end_b(core.state_size());
        core.serialize(end_a);
        core.unserialize(mid_state);
        for (uint64_t fr = mid_frame; fr < frames; ++fr) core.run_frame(input_for(fr), true);
        core.serialize(end_b);
        size_t diff = 0;
        while (diff < end_a.size() && end_a[diff] == end_b[diff]) ++diff;
        if (diff == end_a.size()) std::printf("STATECHECK ok\n");
        else std::printf("STATECHECK diverge no byte %zu de %zu\n", diff, end_a.size());
    }
    if (blargg && result == 2) std::printf("tempo esgotado; texto: %s\n", blargg_text(core).c_str());

    if (regs) {
        const auto& c = core.cpu_state();
        const auto& d = core.apu_state().dmc;
        std::printf("PC:%04X A:%02X X:%02X Y:%02X P:%02X S:%02X CYC:%llu | DMC left:%u full:%u irq:%u pend:%u\n", c.pc, c.a, c.x,
                    c.y, c.p, c.s, (unsigned long long)c.cycles, d.bytes_left, d.buffer_full, d.irq_flag, d.dma_pending);
        const auto& p = core.ppu_state();
        std::printf("PPU ctrl:%02X mask:%02X status:%02X v:%04X t:%04X linha:%d dot:%d\n", p.ctrl, p.mask, p.status, p.v, p.t,
                    p.scanline, p.dot);
    }
    uint32_t w, h;
    const uint32_t* fb = core.get_framebuffer(w, h);
    if (sweep) {
        // Cores distintas na imagem final (ate 3 bastam para dizer "tem imagem").
        uint32_t colors[3] = {fb[0], 0, 0};
        int ncolors = 1;
        for (size_t i = 0; i < size_t(w) * h && ncolors < 3; ++i) {
            bool seen = false;
            for (int k = 0; k < ncolors; ++k) seen |= colors[k] == fb[i];
            if (!seen) colors[ncolors++] = fb[i];
        }
        const char* status = "ok";
        if (core.cpu_state().jammed) status = "jam";
        else if (ncolors == 1 && still >= 600) status = "black";
        else if (still >= 1800) status = "frozen";
        if (core.disk_sides())
            std::printf("SWEEP status=%s still=%llu colors=%d disk=%d/%d\n", status, (unsigned long long)still, ncolors,
                        core.disk_side(), core.disk_sides());
        else
            std::printf("SWEEP status=%s still=%llu colors=%d\n", status, (unsigned long long)still, ncolors);
    }
    if (!png.empty()) tools::write_png(png, fb, w, h);
    if (!wav.empty()) {
        FILE* wf = std::fopen(wav.c_str(), "wb");
        if (wf) {
            const uint32_t data = uint32_t(audio.size() * 2), rate = 48000;
            auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, wf); };
            auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, wf); };
            std::fwrite("RIFF", 1, 4, wf); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, wf);
            u32(16); u16(1); u16(2); u32(rate); u32(rate * 4); u16(4); u16(16);
            std::fwrite("data", 1, 4, wf); u32(data);
            std::fwrite(audio.data(), 2, audio.size(), wf);
            std::fclose(wf);
        }
    }
    for (const auto& [base, len] : dumps) {
        for (unsigned off = 0; off < len; off += 16) {
            std::printf("%04X:", (base + off) & 0xFFFF);
            for (unsigned k = off; k < off + 16 && k < len; ++k) std::printf(" %02X", core.peek(uint16_t(base + k)));
            std::printf("\n");
        }
    }
    if (text) {
        for (int row = 0; row < 30; ++row) {
            std::string line;
            for (int col = 0; col < 32; ++col) {
                const uint8_t t = core.nt_peek(uint16_t(0x2000 + row * 32 + col));
                line += (t >= 0x20 && t < 0x7F) ? char(t) : ' ';
            }
            while (!line.empty() && line.back() == ' ') line.pop_back();
            if (!line.empty()) std::printf("%s\n", line.c_str());
        }
    }
    if (hash) {
        const auto crc = db::crc32(reinterpret_cast<const uint8_t*>(fb), size_t(w) * h * 4);
        std::printf("%08X\n", crc);
    }
    return blargg ? result : 0;
}
