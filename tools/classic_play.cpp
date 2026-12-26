// classic_play: roda o Vega (NES/Famicom/FDS) ou o Atlas (SNES) numa janela,
// com som, teclado e ate dois controles. Mesmo esquema do pandora_play: SDL2
// carregado em tempo de execucao, um relogio so (o do audio) e video sem
// vsync.
//
// Uso: classic_play ROM [opcoes]
//   ROM              .nes, .fds, .unf/.unif, .sfc, .smc, .swc, .fig, .bs, ou
//                    .zip/.7z com uma delas dentro (unzip/7z do sistema)
//   --system S       nes ou snes (padrao: pela extensao da ROM)
//   --scale P        janela com P% da tela (padrao 50), centralizada
//   --display N      tela onde abrir (padrao 0)
//   --fullscreen     abre em tela cheia (F11 alterna)
//   --saves DIR      pasta dos saves (padrao ~/.local/share/playtendo/saves)
//   --firmware DIR   BIOS do FDS (disksys.rom) e firmwares dos coprocessadores
//                    do SNES (dsp1.rom, cx4.rom...) (padrao
//                    ~/.local/share/playtendo/firmware)
//   --power-save     sempre dorme na espera do audio
//
// A memoria com bateria (e o disco do FDS) fica em DIR/<nome>.srm, lida ao
// abrir e gravada a cada poucos segundos quando muda e ao sair. MSU-1: os
// arquivos .msu e -N.pcm ao lado da ROM (so com a ROM fora de .zip/.7z).
//
// Controle (layout do SDL, estilo Xbox, botoes pela posicao do controle da
// Nintendo): B (direita) = A, A (baixo) = B, Y (cima) = X, X (esquerda) = Y,
// LB/RB = L/R (moeda e servico nos jogos do Vs. System), Back = Select,
// Start = Start, direcional ou analogico esquerdo = direcional.
// Teclado: setas = direcional, X = A, Z = B, S = X, A = Y, Q/W = L/R,
// Enter = Start, Shift direito = Select, F11 = tela cheia, Esc = sair.
// Select + Start segurados por um segundo saem gravando os saves (apertados
// rapido, vao para o jogo: Super Mario World usa os dois para sair da fase).
#include <time.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "play_stats.hpp"
#include "common/sdl_host.hpp"
#include "cores/atlas/atlas_core.hpp"
#include "cores/vega/vega_core.hpp"
#include "database/nes_fixup.hpp"
#include "file_media.hpp"

using namespace playtendo;
using namespace playtendo::tools;

namespace {

const std::vector<std::string> kNesExts{".nes", ".fds", ".unf", ".unif"};
const std::vector<std::string> kSnesExts{".sfc", ".smc", ".swc", ".fig", ".bs"};

bool has_ext(const std::string& path, const std::vector<std::string>& exts) {
    for (const auto& e : exts)
        if (ends_with_ci(path, e.c_str())) return true;
    return false;
}

bool contains(const std::string& s, const char* t) { return s.find(t) != std::string::npos; }

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s ROM [--system nes|snes] [--scale P] [--display N] [--fullscreen] [--saves DIR] [--firmware DIR] [--power-save]\n", argv[0]);
        return 2;
    }
    const std::string rom_path = argv[1];
    std::string system;
    int scale = 50, display = 0;
    bool fullscreen = false, power_save = false;
    const char* home = std::getenv("HOME");
    const std::string data = std::string(home ? home : ".") + "/.local/share/playtendo";
    std::string saves = data + "/saves", firmware = data + "/firmware";
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--system" && i + 1 < argc) system = argv[++i];
        else if (a == "--scale" && i + 1 < argc) scale = std::clamp(std::atoi(argv[++i]), 10, 100);
        else if (a == "--display" && i + 1 < argc) display = std::atoi(argv[++i]);
        else if (a == "--fullscreen") fullscreen = true;
        else if (a == "--saves" && i + 1 < argc) saves = argv[++i];
        else if (a == "--firmware" && i + 1 < argc) firmware = argv[++i];
        else if (a == "--power-save") power_save = true;
        else { std::fprintf(stderr, "opcao desconhecida: %s\n", a.c_str()); return 2; }
    }

    // ROM: arquivo solto ou de dentro de um .zip/.7z; o sistema sai da
    // extensao (no pacote, tenta NES e depois SNES).
    std::vector<uint8_t> rom;
    const bool archive = ends_with_ci(rom_path, ".zip") || ends_with_ci(rom_path, ".7z");
    if (archive) {
        if (system != "snes") {
            rom = read_archive(rom_path, kNesExts);
            if (!rom.empty()) system = "nes";
        }
        if (rom.empty() && system != "nes") {
            rom = read_archive(rom_path, kSnesExts);
            if (!rom.empty()) system = "snes";
        }
    } else {
        rom = read_file(rom_path);
        if (system.empty()) system = has_ext(rom_path, kSnesExts) ? "snes" : has_ext(rom_path, kNesExts) ? "nes" : "";
    }
    if (rom.empty() || (system != "nes" && system != "snes")) {
        std::fprintf(stderr, "nao consegui ler a ROM %s (sistema %s)\n", rom_path.c_str(), system.empty() ? "?" : system.c_str());
        return 3;
    }

    std::unique_ptr<ICore> core;
    SiblingFiles media(rom_path);
    if (system == "nes") {
        auto v = std::make_unique<vega::VegaCore>();
        db::fixup_nes_image(rom);  // dump sem header ou com header errado
        if (const auto bios = read_file(firmware + "/disksys.rom"); !bios.empty()) v->set_firmware(Firmware::FdsBios, bios);
        const bool pal = contains(rom_path, "(E)") || contains(rom_path, "(Europe") || contains(rom_path, "(PAL)");
        v->set_region(pal ? Region::PAL : Region::NTSC);  // o header NES 2.0 tem prioridade
        v->set_disk_auto(true);  // FDS: o lado que a BIOS pede entra sozinho
        core = std::move(v);
    } else {
        auto a = std::make_unique<atlas::AtlasCore>();
        if (!archive) a->set_media(&media);
        const std::pair<Firmware, const char*> names[] = {
            {Firmware::SnesDsp1, "dsp1.rom"}, {Firmware::SnesDsp1B, "dsp1b.rom"}, {Firmware::SnesDsp2, "dsp2.rom"},
            {Firmware::SnesDsp3, "dsp3.rom"}, {Firmware::SnesDsp4, "dsp4.rom"},   {Firmware::SnesSt010, "st010.rom"},
            {Firmware::SnesSt011, "st011.rom"}, {Firmware::SnesSt018, "st018.rom"}, {Firmware::SnesCx4, "cx4.rom"}};
        for (const auto& [id, name] : names)
            if (const auto fw = read_file(firmware + "/" + name); !fw.empty()) a->set_firmware(id, fw);
        core = std::move(a);
    }
    if (!core->load_rom(rom)) {
        std::fprintf(stderr, "ROM invalida ou sem suporte: %s\n", rom_path.c_str());
        return 3;
    }
    const AvInfo av = core->av_info();
    std::fprintf(stderr, "%s: %s, %.3f quadros/s, audio %u Hz\n", system.c_str(), stem_of(rom_path).c_str(), av.fps, av.sample_rate);

    make_dirs(saves);
    const std::string srm_path = saves + "/" + stem_of(rom_path) + ".srm";
    {
        const auto d = read_file(srm_path);
        auto e = core->battery_ram();
        if (!e.empty() && d.size() == e.size()) std::copy(d.begin(), d.end(), e.begin());
    }
    std::vector<uint8_t> srm_saved(core->battery_ram().begin(), core->battery_ram().end());
    auto save = [&] {
        auto e = core->battery_ram();
        if (e.empty()) return;
        if (srm_saved.size() == e.size() && std::equal(e.begin(), e.end(), srm_saved.begin())) return;
        if (write_file(srm_path, e)) srm_saved.assign(e.begin(), e.end());
        else std::fprintf(stderr, "nao gravei %s\n", srm_path.c_str());
    };

    Sdl sdl;
    if (!sdl.load()) { std::fprintf(stderr, "preciso da libSDL2-2.0.so.0\n"); return 1; }
    if (sdl.SDL_Init(kInitVideo | kInitAudio | kInitController | kInitEvents) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", sdl.SDL_GetError());
        return 1;
    }
    sdl.SDL_SetHint("SDL_RENDER_SCALE_QUALITY", "nearest");
    sdl.SDL_SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    SdlRect b{0, 0, 1920, 1080};
    sdl.SDL_GetDisplayBounds(display, &b);
    const int w = b.w * scale / 100, h = b.h * scale / 100;
    void* win = sdl.SDL_CreateWindow("playtendo", b.x + (b.w - w) / 2, b.y + (b.h - h) / 2, w, h, kWinShown | kWinResizable);
    if (!win) { std::fprintf(stderr, "SDL_CreateWindow: %s\n", sdl.SDL_GetError()); return 1; }
    void* ren = sdl.SDL_CreateRenderer(win, -1, 0x2);  // acelerado, sem vsync
    if (!ren) { std::fprintf(stderr, "SDL_CreateRenderer: %s\n", sdl.SDL_GetError()); return 1; }
    if (fullscreen) sdl.SDL_SetWindowFullscreen(win, kWinFullDesktop);

    const uint32_t rate = av.sample_rate ? av.sample_rate : 48000;
    SdlAudioSpec want{int(rate), kAudioS16, 2, 0, 1024, 0, 0, nullptr, nullptr}, have{};
    const uint32_t dev = sdl.SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev) sdl.SDL_PauseAudioDevice(dev, 0);
    else std::fprintf(stderr, "sem audio: %s\n", sdl.SDL_GetError());
    constexpr double kAudioLatency = 0.064, kAudioPrime = 0.040;
    const double bytes_per_sec = double(rate) * 4;
    auto now_s = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    const bool stats = std::getenv("PLAYTENDO_STATS") != nullptr;
    // Espera acordada depois de quadro pesado (ver o pandora_play); aqui o
    // jogo comeca dormindo: NES e SNES sao leves.
    constexpr double kBusyBelow = 0.30, kSleepAbove = 0.55;
    constexpr int kLightToSleep = 30;
    bool busy_wait = false, audio_primed = false;
    int light_frames = 0, st_busy = 0, st_empty = 0;
    double t_work0 = now_s(), st_emu = 0, st_wait = 0;
    playtendo::tools::FpsStats fps;

    void* pads[2] = {nullptr, nullptr};
    auto open_pads = [&] {
        for (int i = 0; i < sdl.SDL_NumJoysticks(); ++i) {
            if (!sdl.SDL_IsGameController(i)) continue;
            int slot = !pads[0] ? 0 : !pads[1] ? 1 : -1;
            if (slot < 0) break;
            void* p = sdl.SDL_GameControllerOpen(i);
            if (!p || p == pads[0] || p == pads[1]) continue;
            pads[slot] = p;
            std::fprintf(stderr, "controle %d: %s\n", slot + 1, sdl.SDL_GameControllerName(p));
        }
    };
    open_pads();

    void* tex = nullptr;
    uint32_t tw = 0, th = 0;
    uint8_t ev[64];
    uint64_t frame = 0;
    int exit_hold = 0;
    for (;;) {
        bool quit = false;
        while (sdl.SDL_PollEvent(ev)) {
            uint32_t type;
            std::memcpy(&type, ev, 4);
            if (type == kEvQuit) { quit = true; std::fprintf(stderr, "saindo: pedido do sistema (SDL_QUIT)\n"); }
            else if (type == kEvKeyDown) {
                int32_t sc;
                std::memcpy(&sc, ev + 16, 4);
                if (sc == 68) { fullscreen = !fullscreen; sdl.SDL_SetWindowFullscreen(win, fullscreen ? kWinFullDesktop : 0); }
            } else if (type == kEvPadAdded) open_pads();
            else if (type == kEvPadRemoved) {
                for (auto& p : pads)
                    if (p && !sdl.SDL_GameControllerGetAttached(p)) { sdl.SDL_GameControllerClose(p); p = nullptr; }
                open_pads();
            }
        }
        const uint8_t* k = sdl.SDL_GetKeyboardState(nullptr);
        if (quit || k[41]) break;

        InputFrame in{};
        auto& p0 = in.port[0];
        auto key = [&](int sc, uint32_t btn) { if (k[sc]) p0.buttons |= btn; };
        key(27, BTN_A); key(29, BTN_B); key(22, BTN_X); key(4, BTN_Y); key(20, BTN_L); key(26, BTN_R);
        key(40, BTN_START); key(229, BTN_SELECT);
        key(82, BTN_UP); key(81, BTN_DOWN); key(80, BTN_LEFT); key(79, BTN_RIGHT);
        bool exit_combo = false;
        for (int i = 0; i < 2; ++i) {
            void* pad = pads[i];
            if (!pad) continue;
            auto& p = in.port[i];
            auto btn = [&](int bt, uint32_t v) { if (sdl.SDL_GameControllerGetButton(pad, bt)) p.buttons |= v; };
            btn(kBtB, BTN_A); btn(kBtA, BTN_B); btn(kBtY, BTN_X); btn(kBtX, BTN_Y);
            btn(kBtLB, BTN_L); btn(kBtRB, BTN_R); btn(kBtBack, BTN_SELECT); btn(kBtStart, BTN_START);
            btn(kBtUp, BTN_UP); btn(kBtDown, BTN_DOWN); btn(kBtLeft, BTN_LEFT); btn(kBtRight, BTN_RIGHT);
            const int lx = dead(sdl.SDL_GameControllerGetAxis(pad, kAxLX)), ly = dead(sdl.SDL_GameControllerGetAxis(pad, kAxLY));
            if (lx > 16000) p.buttons |= BTN_RIGHT;
            if (lx < -16000) p.buttons |= BTN_LEFT;
            if (ly > 16000) p.buttons |= BTN_DOWN;
            if (ly < -16000) p.buttons |= BTN_UP;
            if (sdl.SDL_GameControllerGetButton(pad, kBtBack) && sdl.SDL_GameControllerGetButton(pad, kBtStart)) exit_combo = true;
        }
        exit_hold = exit_combo ? exit_hold + 1 : 0;
        if (exit_hold >= int(av.fps)) { std::fprintf(stderr, "saindo: Select + Start\n"); break; }

        const double t_emu0 = now_s();
        core->run_frame(in, true);
        const double emu_s = now_s() - t_emu0;
        st_emu += emu_s;
        const auto a = core->get_audio_samples();
        if (dev && !a.empty()) {
            const double t_w0 = now_s();
            const double chunk = double(a.size() * sizeof(int16_t)) / bytes_per_sec;
            const double left = chunk - (t_w0 - t_work0);
            if (power_save) busy_wait = false;
            else if (left < chunk * kBusyBelow) { busy_wait = true; light_frames = 0; }
            else if (left > chunk * kSleepAbove) { if (busy_wait && ++light_frames >= kLightToSleep) busy_wait = false; }
            else light_frames = 0;
            st_busy += busy_wait;
            if (!audio_primed) {
                audio_primed = true;
                const std::vector<int16_t> silence(size_t(kAudioPrime * rate) * 2, 0);
                sdl.SDL_QueueAudio(dev, silence.data(), uint32_t(silence.size() * sizeof(int16_t)));
            }
            for (;;) {
                const double fill = double(sdl.SDL_GetQueuedAudioSize(dev)) / bytes_per_sec;
                if (fill + chunk <= kAudioLatency) break;
                if (busy_wait) {
                    for (int n = 0; n < 64; ++n) __builtin_ia32_pause();
                    continue;
                }
                struct timespec ts{0, long(std::clamp(fill + chunk - kAudioLatency, 0.0002, 0.01) * 1e9)};
                nanosleep(&ts, nullptr);
            }
            if (sdl.SDL_GetQueuedAudioSize(dev) == 0 && frame > 60) ++st_empty;
            st_wait += now_s() - t_w0;
            sdl.SDL_QueueAudio(dev, a.data(), uint32_t(a.size() * sizeof(int16_t)));
            t_work0 = now_s();
        }
        uint32_t fw = 0, fh = 0;
        const uint32_t* fb = core->get_framebuffer(fw, fh);
        if (fb && fw && fh) {
            if (fw != tw || fh != th) {
                if (tex) sdl.SDL_DestroyTexture(tex);
                tex = sdl.SDL_CreateTexture(ren, kFmtRgb888, 1, int(fw), int(fh));
                sdl.SDL_RenderSetLogicalSize(ren, 4, 3);  // tela de TV 4:3
                tw = fw;
                th = fh;
            }
            sdl.SDL_UpdateTexture(tex, nullptr, fb, int(fw * 4));
        }
        sdl.SDL_RenderClear(ren);
        if (tex) sdl.SDL_RenderCopy(ren, tex, nullptr, nullptr);
        sdl.SDL_RenderPresent(ren);
        if (stats) fps.frame(now_s(), emu_s);
        if (stats && frame % 300 == 299) {
            std::fprintf(stderr, "quadro %llu: emulacao %.2f ms, espera do audio %.2f ms, fila vazia %d, acordado %d%s\n",
                         static_cast<unsigned long long>(frame + 1), st_emu / 300 * 1000, st_wait / 300 * 1000, st_empty, st_busy, fps.window().c_str());
            st_emu = st_wait = 0;
            st_empty = st_busy = 0;
        }
        if (++frame % 300 == 0) save();
    }
    save();
    if (stats) std::fprintf(stderr, "sessao: %llu quadros%s\n", static_cast<unsigned long long>(frame), fps.total().c_str());
    for (auto* p : pads)
        if (p) sdl.SDL_GameControllerClose(p);
    sdl.SDL_Quit();
    std::fprintf(stderr, "fim, saves gravados\n");
    return 0;
}
