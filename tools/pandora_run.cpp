// pandora_run: roda o Pandora (N64) sem interface, para testes.
//   --frames N   quadros a rodar (padrao 60)
//   --png ARQ    grava a imagem do VI no fim
//   --dump DIR INI FIM  grava a imagem do VI de cada quadro de INI a FIM em
//                DIR/NNNNNN.png e os registradores do VI em DIR/vi.txt
//   --fb WxH ARQ grava o framebuffer cru (a partir de VI_ORIGIN, 16 ou 32 bits)
//   --trace FROM:COUNT imprime COUNT instrucoes a partir da numero FROM (stderr)
//   --rdp-trace imprime cada comando do RDP (stderr)
//   --no-rsp-jit RSP so no interpretador
//   --no-cpu-jit CPU so no interpretador
//   --rdp-gpu    RDP em Vulkan compute (sem GPU adequada, avisa e segue no software)
//   --vi-async   VI em outra thread (cada quadro termina meio campo depois do vblank)
//   --emux       mostra o texto das extensoes de emulador (XLOG) do homebrew
//   --regs       imprime registradores da CPU e do VI no fim
//   --rdram MB   tamanho da RDRAM (4 ou 8, padrao 8)
//   --wav ARQ    grava o audio (48 kHz, estereo, 16 bits)
//   --save ARQ   carrega a EEPROM/SRAM do cartucho (como o player)
//   --hash       imprime o CRC32 da imagem do VI no fim
//   --time       imprime o tempo de CPU da thread da emulacao e o de relogio,
//                fps e o tempo de cada quadro (media, p50, p99, maximo)
//   --frametimes ARQ grava o tempo de cada quadro (ms, um por linha)
//   --vi-origins ARQ grava o VI_ORIGIN no fim de cada quadro (hex, um por
//                linha) e imprime GAMEFPS: as trocas por segundo sao a taxa de
//                quadros do proprio jogo (59,94 campos por segundo no NTSC)
//   --pak        liga o Controller Pak (formatado) no controle 1
//   --sweep      aperta Start e A em ciclos e classifica a imagem do VI no fim:
//                ok, black (uma cor so e parada por 10 s) ou frozen (parada
//                por 30 s); imprime uma linha SWEEP
//   --input ARQ  roteiro do controle 1, uma linha por trecho:
//                QUADRO_INICIAL QUADRO_FINAL [botoes] [X=n] [Y=n]
//                botoes: A B Z START L R UP DOWN LEFT RIGHT CU CD CL CR;
//                X e Y do analogico de -80 a 80 (Y positivo para cima)
#include <algorithm>
#include <sstream>
#include <string>
#include <vector>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "common/png.hpp"
#include "cores/pandora/pandora_core.hpp"
#include "database/hash_scanner.hpp"

using playtendo::pandora::PandoraCore;

namespace {

const char* cic_name(playtendo::pandora::Cic c) {
    using playtendo::pandora::Cic;
    switch (c) {
    case Cic::C6101: return "6101";
    case Cic::C6102: return "6102";
    case Cic::C6103: return "6103";
    case Cic::C6105: return "6105";
    case Cic::C6106: return "6106";
    default: return "?";
    }
}

} // namespace

// --rdp-capture DE ATE ARQ: listas de comandos do RDP dos quadros DE a ATE
// (registro 'L' com o quadro no comeco de cada lista, 'C' com as palavras de
// cada comando) e, em ARQ.rdram, a RDRAM no comeco da primeira lista.
struct RdpCapture {
    std::FILE* f = nullptr;
    std::string rdram_path;
    uint64_t frame = 0, from = 0, to = 0;
    bool snapped = false;
};

static void rdp_capture_hook(void* ctx, int phase, const uint64_t* cmd, unsigned words, const uint8_t* rdram, const uint8_t*, uint32_t size) {
    auto& c = *static_cast<RdpCapture*>(ctx);
    if (c.frame < c.from || c.frame > c.to) return;
    if (phase == 0) {
        if (!c.snapped) {
            c.snapped = true;
            if (std::FILE* r = std::fopen(c.rdram_path.c_str(), "wb")) {
                std::fwrite(rdram, 1, size, r);  // ordem do host (palavras de 32 bits)
                std::fclose(r);
            }
        }
        const uint32_t rec[2] = {'L', uint32_t(c.frame)};
        std::fwrite(rec, sizeof rec, 1, c.f);
        return;
    }
    const uint32_t rec[2] = {'C', words};
    std::fwrite(rec, sizeof rec, 1, c.f);
    std::fwrite(cmd, 8, words, c.f);
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s ROM [--frames N] [--png ARQ] [--fb WxH ARQ] [--trace FROM:COUNT] [--rdp-trace] [--no-rsp-jit] [--no-cpu-jit] [--regs] [--time] [--frametimes ARQ] [--pif ARQ] [--eeprom 0|4|16] [--emux] [--rdram-dump ARQ] [--rdp-capture DE ATE ARQ]\n", argv[0]);
        return 2;
    }
    uint64_t frames = 60, trace_from = 0, trace_count = 0;
    std::string frametimes_path, vi_origins_path;
    bool rdp_trace = false, rsp_jit = true, cpu_jit = true, emux = false, rdp_gpu = false;
    int rdp_threads = -1;
    std::string png, fb_path, pif_path, dump_dir, wav_path, save_path, rdram_path;
    std::vector<int16_t> wav;
    uint64_t dump_from = 0, dump_to = 0;
    uint32_t fb_w = 0, fb_h = 0, rdram_mb = 8;
    int eeprom = -1;
    bool vi_async = false;
    bool regs = false, hash = false, timing = false, sweep = false, pak = false;
    const char* input_path = nullptr;
    RdpCapture capture;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--png" && i + 1 < argc) png = argv[++i];
        else if (a == "--dump" && i + 3 < argc) {
            dump_dir = argv[++i];
            dump_from = std::strtoull(argv[++i], nullptr, 10);
            dump_to = std::strtoull(argv[++i], nullptr, 10);
        }
        else if (a == "--fb" && i + 2 < argc) {
            const std::string d = argv[++i];
            fb_w = uint32_t(std::strtoul(d.c_str(), nullptr, 10));
            const size_t x = d.find('x');
            fb_h = x == std::string::npos ? 0 : uint32_t(std::strtoul(d.c_str() + x + 1, nullptr, 10));
            fb_path = argv[++i];
        } else if (a == "--trace" && i + 1 < argc) {
            const std::string d = argv[++i];
            trace_from = std::strtoull(d.c_str(), nullptr, 10);
            const size_t c = d.find(':');
            trace_count = c == std::string::npos ? 1000 : std::strtoull(d.c_str() + c + 1, nullptr, 10);
        } else if (a == "--regs") regs = true;
        else if (a == "--hash") hash = true;
        else if (a == "--rdram-dump" && i + 1 < argc) rdram_path = argv[++i];
        else if (a == "--rdp-capture" && i + 3 < argc) {
            capture.from = std::strtoull(argv[++i], nullptr, 10);
            capture.to = std::strtoull(argv[++i], nullptr, 10);
            capture.f = std::fopen(argv[++i], "wb");
            capture.rdram_path = std::string(argv[i]) + ".rdram";
        }
        else if (a == "--time") timing = true;
        else if (a == "--frametimes" && i + 1 < argc) { frametimes_path = argv[++i]; timing = true; }
        else if (a == "--vi-origins" && i + 1 < argc) vi_origins_path = argv[++i];
        else if (a == "--rdp-trace") rdp_trace = true;
        else if (a == "--sweep") sweep = true;
        else if (a == "--pak") pak = true;
        else if (a == "--input" && i + 1 < argc) input_path = argv[++i];
        else if (a == "--no-rsp-jit") rsp_jit = false;
        else if (a == "--rdp-gpu") rdp_gpu = true;
        else if (a == "--vi-async") vi_async = true;
        else if (a == "--wav" && i + 1 < argc) wav_path = argv[++i];
        else if (a == "--save" && i + 1 < argc) save_path = argv[++i];
        else if (a == "--no-cpu-jit") cpu_jit = false;
        else if (a == "--emux") emux = true;
        else if (a == "--rdp-threads" && i + 1 < argc) rdp_threads = int(std::strtol(argv[++i], nullptr, 10));
        else if (a == "--pif" && i + 1 < argc) pif_path = argv[++i];
        else if (a == "--eeprom" && i + 1 < argc) eeprom = int(std::strtol(argv[++i], nullptr, 10));
        else if (a == "--rdram" && i + 1 < argc) rdram_mb = uint32_t(std::strtoul(argv[++i], nullptr, 10));
    }
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (rom.empty()) {
        std::fprintf(stderr, "nao li a ROM\n");
        return 2;
    }
    PandoraCore core;
    core.set_rdram_size(rdram_mb << 20);
    if (trace_count) core.set_trace(stderr, trace_from, trace_count);
    if (rdp_trace) core.set_rdp_trace(stderr);
    if (capture.f) core.set_rdp_cmd_hook(rdp_capture_hook, &capture);
    core.set_rsp_jit(rsp_jit);
    if (rdp_gpu) {
        std::string info;
        if (core.set_rdp_gpu(true, &info, true)) std::fprintf(stderr, "RDP GPU: %s\n", info.c_str());
        else std::fprintf(stderr, "RDP GPU indisponivel (%s): segue no software\n", info.c_str());
    }
    core.set_cpu_jit(cpu_jit);
    core.set_vi_async(vi_async);
    // Texto que o homebrew manda pelas extensoes de emulador (XLOG) vai para a saida.
    if (emux) core.set_debug_log([](void*, const char* t, size_t n) { std::fwrite(t, 1, n, stdout); }, nullptr);
    if (rdp_threads >= 0) core.set_rdp_threads(unsigned(rdp_threads));
    if (eeprom >= 0) core.set_eeprom_kbit(eeprom);
    if (pak) core.set_controller_pak(0, true);
    if (!save_path.empty()) {
        if (FILE* f = std::fopen(save_path.c_str(), "rb")) {
            auto e = core.battery_ram();
            const size_t n = std::fread(e.data(), 1, e.size(), f);
            std::fclose(f);
            std::fprintf(stderr, "save: %zu de %zu bytes\n", n, e.size());
        }
    }
    if (!pif_path.empty()) {
        std::ifstream pf(pif_path, std::ios::binary);
        const std::vector<uint8_t> pif((std::istreambuf_iterator<char>(pf)), std::istreambuf_iterator<char>());
        if (pif.empty()) { std::fprintf(stderr, "nao li o PIF %s\n", pif_path.c_str()); return 1; }
        core.set_firmware(playtendo::Firmware::N64Pif, pif);
    }
    if (!core.load_rom(rom)) {
        std::fprintf(stderr, "ROM invalida\n");
        return 3;
    }
    playtendo::InputFrame in{};
    struct Span { uint64_t from, to; uint32_t buttons; int x, y; };
    std::vector<Span> script;
    if (input_path) {
        std::ifstream sf(input_path);
        if (!sf) { std::fprintf(stderr, "nao abriu %s\n", input_path); return 1; }
        const std::pair<const char*, uint32_t> names[] = {
            {"A", playtendo::BTN_A}, {"B", playtendo::BTN_B}, {"Z", playtendo::BTN_Z}, {"START", playtendo::BTN_START},
            {"L", playtendo::BTN_L}, {"R", playtendo::BTN_R}, {"UP", playtendo::BTN_UP}, {"DOWN", playtendo::BTN_DOWN},
            {"LEFT", playtendo::BTN_LEFT}, {"RIGHT", playtendo::BTN_RIGHT}, {"CU", playtendo::BTN_C_UP},
            {"CD", playtendo::BTN_C_DOWN}, {"CL", playtendo::BTN_C_LEFT}, {"CR", playtendo::BTN_C_RIGHT}};
        for (std::string line; std::getline(sf, line);) {
            std::istringstream ls(line);
            Span sp{};
            if (!(ls >> sp.from >> sp.to)) continue;
            for (std::string tok; ls >> tok;) {
                if (tok.rfind("X=", 0) == 0) sp.x = std::atoi(tok.c_str() + 2);
                else if (tok.rfind("Y=", 0) == 0) sp.y = std::atoi(tok.c_str() + 2);
                else {
                    bool found = false;
                    for (const auto& [n, b] : names) if (tok == n) { sp.buttons |= b; found = true; }
                    if (!found) { std::fprintf(stderr, "botao desconhecido: %s\n", tok.c_str()); return 1; }
                }
            }
            script.push_back(sp);
        }
    }
    uint64_t still = 0;
    uint32_t last_crc = 0;
    // Tempo de CPU desta thread (a da emulacao) e de relogio nos quadros: as
    // threads do RDP ficam de fora do primeiro, que e o que limita a velocidade.
    timespec c0{}, w0{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c0);
    clock_gettime(CLOCK_MONOTONIC, &w0);
    auto secs = [](const timespec& a, const timespec& b) { return double(b.tv_sec - a.tv_sec) + 1e-9 * double(b.tv_nsec - a.tv_nsec); };
    std::vector<double> ft;  // ms por quadro (relogio)
    if (timing) ft.reserve(frames);
    timespec prev = w0;
    std::vector<uint32_t> origins;
    for (uint64_t i = 0; i < frames; ++i) {
        // Varredura: Start e A alternados a cada 5 s, apertados por 6 quadros,
        // para passar das telas de titulo.
        if (input_path) {
            in.port[0] = {};
            for (const Span& sp : script) {
                if (i < sp.from || i > sp.to) continue;
                in.port[0].buttons |= sp.buttons;
                // O core divide por 400 e inverte Y (convencao do SDL: positivo para baixo).
                if (sp.x) in.port[0].analog_x = int16_t(std::clamp(sp.x * 400, -32767, 32767));
                if (sp.y) in.port[0].analog_y = int16_t(std::clamp(-sp.y * 400, -32767, 32767));
            }
        }
        if (sweep) in.port[0].buttons = (i >= 300 && i % 300 < 6) ? (((i / 300) & 1) ? playtendo::BTN_START : playtendo::BTN_A) : 0;
        capture.frame = i;
        core.run_frame(in, true);
        if (!vi_origins_path.empty()) origins.push_back(core.vi().origin);
        if (!wav_path.empty()) {
            const auto a = core.get_audio_samples();
            wav.insert(wav.end(), a.begin(), a.end());
        }
        if (!dump_dir.empty() && i >= dump_from && i <= dump_to) {
            uint32_t w = 0, h = 0;
            if (const uint32_t* px = core.get_framebuffer(w, h)) {
                char name[32];
                std::snprintf(name, sizeof name, "/%06llu.png", static_cast<unsigned long long>(i));
                playtendo::tools::write_png(dump_dir + name, px, w, h);
            }
            const auto& v = core.vi();
            if (FILE* vf = std::fopen((dump_dir + "/vi.txt").c_str(), i == dump_from ? "w" : "a")) {
                std::fprintf(vf, "%llu ctrl=%08X origin=%06X width=%u h_video=%08X v_video=%08X xs=%08X ys=%08X field=%u\n",
                             static_cast<unsigned long long>(i), v.ctrl, v.origin, v.width, v.h_video, v.v_video, v.x_scale, v.y_scale, v.field);
                std::fclose(vf);
            }
        }
        if (sweep) {
            uint32_t w = 0, h = 0;
            const uint32_t* fb = core.get_framebuffer(w, h);
            uint32_t crc = 2166136261u;
            for (size_t k = 0; fb && k < size_t(w) * h; ++k) crc = (crc ^ fb[k]) * 16777619u;
            still = (crc == last_crc) ? still + 1 : 0;
            last_crc = crc;
        }
        if (timing) {
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            ft.push_back(1000.0 * secs(prev, now));
            prev = now;
        }
    }
    if (!vi_origins_path.empty()) {
        uint64_t flips = 0;
        for (size_t k = 1; k < origins.size(); ++k) flips += origins[k] != origins[k - 1];
        if (FILE* f = std::fopen(vi_origins_path.c_str(), "w")) {
            for (const uint32_t o : origins) std::fprintf(f, "%06X\n", o);
            std::fclose(f);
        }
        if (origins.size() > 1)
            std::printf("GAMEFPS %.2f\n", double(flips) * 59.94 / double(origins.size() - 1));
    }
    if (timing) {
        timespec c1{}, w1{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &c1);
        clock_gettime(CLOCK_MONOTONIC, &w1);
        std::printf("TIME main_cpu=%.3f wall=%.3f\n", secs(c0, c1), secs(w0, w1));
        if (!ft.empty()) {
            double sum = 0;
            for (double v : ft) sum += v;
            std::vector<double> sorted = ft;
            std::sort(sorted.begin(), sorted.end());
            auto pct = [&](double p) { return sorted[std::min(sorted.size() - 1, size_t(p * double(sorted.size())))]; };
            std::printf("FPS %.2f\n", double(ft.size()) / secs(w0, w1));
            std::printf("FRAMETIME avg %.3f p50 %.3f p99 %.3f max %.3f ms\n", sum / double(ft.size()), pct(0.5), pct(0.99), sorted.back());
        }
        if (!frametimes_path.empty()) {
            if (FILE* f = std::fopen(frametimes_path.c_str(), "w")) {
                for (double v : ft) std::fprintf(f, "%.4f\n", v);
                std::fclose(f);
            }
        }
    }

    if (sweep) {
        uint32_t w = 0, h = 0;
        const uint32_t* fb = core.get_framebuffer(w, h);
        uint32_t colors[3] = {fb && w && h ? fb[0] : 0u, 0, 0};
        int ncolors = 1;
        for (size_t k = 0; fb && k < size_t(w) * h && ncolors < 3; ++k) {
            bool seen = false;
            for (int c = 0; c < ncolors; ++c) seen |= colors[c] == fb[k];
            if (!seen) colors[ncolors++] = fb[k];
        }
        const char* status = "ok";
        if (ncolors == 1 && still >= 600) status = "black";
        else if (still >= 1800) status = "frozen";
        std::printf("SWEEP status=%s still=%llu colors=%d\n", status, (unsigned long long)still, ncolors);
    }
    std::printf("PANDORA cic=%s instr=%llu pc=%08X sp_running=%d\n", cic_name(core.cic()),
                (unsigned long long)core.instructions(), unsigned(core.cpu_state().pc), int(core.sp_running()));
    {
        const auto& e = core.eeprom_stats();
        std::printf("EEPROM kbit=%d ident=%u reads=%u writes=%u\n", core.eeprom_kbit(), e.ident, e.reads, e.writes);
        const auto& c = core.cart_stats();
        if (const auto* g = core.rdp_gpu())
            std::printf("RDPGPU %s itens=%llu envios=%llu gpu=%.3fs\n", g->device_name().c_str(), (unsigned long long)g->items_total(),
                        (unsigned long long)g->submits_total(), g->gpu_seconds());
        else if (!core.rdp_gpu_error().empty())
            std::fprintf(stderr, "RDP GPU indisponivel (%s): rodou no software\n", core.rdp_gpu_error().c_str());
        std::printf("CARTSAVE sram_reads=%u sram_writes=%u flash_cmds=%u\n", c.sram_reads, c.sram_writes, c.flash_cmds);
    }
    if (capture.f) std::fclose(capture.f);
    // A RDRAM inteira no fim, em ordem de bytes do console (big endian).
    if (!rdram_path.empty()) {
        if (FILE* f = std::fopen(rdram_path.c_str(), "wb")) {
            std::vector<uint8_t> buf(size_t(rdram_mb) << 20);
            for (size_t a = 0; a < buf.size(); a += 4) {
                const uint32_t w = core.rdram_word(uint32_t(a));
                buf[a] = uint8_t(w >> 24);
                buf[a + 1] = uint8_t(w >> 16);
                buf[a + 2] = uint8_t(w >> 8);
                buf[a + 3] = uint8_t(w);
            }
            std::fwrite(buf.data(), 1, buf.size(), f);
            std::fclose(f);
        }
    }
    if (regs) {
        const auto& s = core.cpu_state();
        for (int r = 0; r < 32; ++r) std::printf("r%-2d=%016llX%s", r, (unsigned long long)s.gpr[r], (r % 4 == 3) ? "\n" : " ");
        std::printf("status=%08X cause=%08X epc=%016llX count=%08X\n", s.status, s.cause, (unsigned long long)s.epc, s.count);
        const auto& v = core.vi();
        std::printf("VI ctrl=%08X origin=%06X width=%u h_video=%08X v_video=%08X xs=%08X ys=%08X\n", v.ctrl, v.origin,
                    v.width, v.h_video, v.v_video, v.x_scale, v.y_scale);
        const auto& m = core.mi();
        std::printf("VI v_intr=%03X v_current=%03X line=%u  MI intr=%02X mask=%02X\n", v.v_intr, v.v_current, v.line, m.intr, m.mask);
    }
    if (hash) {
        uint32_t w = 0, h = 0;
        const uint32_t* px = core.get_framebuffer(w, h);
        std::printf("HASH %08X\n", px ? playtendo::db::crc32(reinterpret_cast<const uint8_t*>(px), size_t(w) * h * 4) : 0u);
    }
    if (!png.empty()) {
        uint32_t w = 0, h = 0;
        const uint32_t* px = core.get_framebuffer(w, h);
        if (px) playtendo::tools::write_png(png, px, w, h);
    }
    if (!wav_path.empty()) {
        // WAV PCM 16 bits estereo a 48 kHz (a saida do core).
        if (FILE* f = std::fopen(wav_path.c_str(), "wb")) {
            const uint32_t data = uint32_t(wav.size() * 2);
            auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
            auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
            std::fwrite("RIFF", 1, 4, f); u32(36 + data); std::fwrite("WAVEfmt ", 1, 8, f);
            u32(16); u16(1); u16(2); u32(48000); u32(48000 * 4); u16(4); u16(16);
            std::fwrite("data", 1, 4, f); u32(data);
            std::fwrite(wav.data(), 2, wav.size(), f);
            std::fclose(f);
        }
    }
    if (!fb_path.empty() && fb_w && fb_h) {
        const auto& v = core.vi();
        const bool b32 = (v.ctrl & 3) == 3;
        std::vector<uint32_t> img(size_t(fb_w) * fb_h);
        for (uint32_t y = 0; y < fb_h; ++y)
            for (uint32_t x = 0; x < fb_w; ++x) {
                const uint32_t idx = y * (v.width ? v.width : fb_w) + x;
                uint32_t c;
                if (b32) {
                    c = core.rdram_word(v.origin + idx * 4) >> 8;
                } else {
                    const uint32_t a = v.origin + idx * 2;
                    const uint32_t w = core.rdram_word(a & ~3u);
                    const uint32_t p = (a & 2) ? (w & 0xFFFF) : (w >> 16);
                    const uint32_t r = (p >> 11) & 31, g = (p >> 6) & 31, b = (p >> 1) & 31;
                    c = (((r << 3) | (r >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((b << 3) | (b >> 2));
                }
                img[size_t(y) * fb_w + x] = c;
            }
        playtendo::tools::write_png(fb_path, img.data(), fb_w, fb_h);
    }
    return 0;
}
