// pandora_play: roda o Pandora (N64) numa janela, com som, teclado e controle.
//
// Ferramenta de desenvolvimento para o desktop (Linux): o SDL2 e carregado em
// tempo de execucao (libSDL2-2.0.so.0), entao o build nao precisa dos headers
// dele. O frontend do PS5 e outro.
//
// Uso: pandora_play ROM [opcoes]
//   ROM            .z64, .n64, .v64, ou .zip/.7z com a ROM dentro (lidos com o
//                  unzip ou o 7z do sistema)
//   --scale P      janela com P% da tela (padrao 50), centralizada
//   --display N    tela onde abrir (padrao 0, a principal)
//   --fullscreen   abre em tela cheia (F11 alterna)
//   --no-pak       sem Controller Pak no controle 1
//   --saves DIR    pasta dos saves (padrao ~/.local/share/playtendo/saves)
//   --rdp-gpu      RDP em Vulkan compute (sem GPU adequada, segue no software)
//   --power-save   sempre dorme na espera do audio (menos bateria, clock menor)
//
// O Controller Pak (DIR/<nome>.mpk) e a EEPROM (DIR/<nome>.eep) sao lidos ao
// abrir e gravados a cada poucos segundos quando mudam e ao sair.
//
// Controle (layout do SDL, estilo Xbox): analogico esquerdo = analogico,
// direcional = direcional, A = A, X = B, B = C-baixo, Y = C-cima, analogico
// direito = botoes C, LB/RB = L/R, gatilhos = Z, Start = Start.
// Teclado: setas = analogico, Enter = Start, Z = A, X = B, A = Z, Q/W = L/R,
// I/K/J/L = botoes C, T/F/G/H = direcional, F11 = tela cheia, Esc = sair.
// Sem teclado (Steam Deck): Select (Back) + Start juntos tambem saem, gravando
// os saves. O SIGTERM do "Sair do jogo" da Steam chega como SDL_QUIT e grava.
// F12 grava os proximos 120 quadros exibidos (PNG) e os registradores do VI
// de cada um em ~/.local/share/playtendo/dumps/<nome>-<hora>/, para analisar
// um defeito visual quadro a quadro.
//
// Um relogio so, o do audio: cada quadro emulado entra na fila de som, que
// fica com cerca de kAudioLatency segundos no maximo, e a emulacao espera a
// hora do quadro (tools/play_pacer.hpp: hora marcada, corrigida pela fila).
// O video nao bloqueia (sem vsync): o quadro vai para a tela assim que fica
// pronto, uma vez. Dois relogios (vsync e fila de som) brigam
// e fazem quadros atrasarem, repetirem e o som falhar.
// Espera acordada depois de quadro pesado: num Steam Deck (amd-pstate-epp,
// balance_performance) o nucleo fica em 2,4 GHz dos 3,5 enquanto a thread
// dorme um ou dois milissegundos por quadro, e um trecho que cabe no quadro
// com o clock cheio passa a nao caber. Um quadro que deixa menos de 30% do
// seu tempo livre faz a espera seguinte girar em vez de dormir (o clock
// sobe); depois de 30 quadros seguidos com mais de 55% livres, volta a
// dormir, e cenas leves nao gastam bateria a mais. O jogo ja comeca
// acordado: o boot (JIT compilando tudo pela primeira vez) e pesado.
// PANDORA_STATS=1 imprime, a cada 300 quadros, os tempos medios de emulacao,
// de espera do audio e de apresentacao, o minimo da fila de som, quantos
// quadros esperaram acordados e, de tools/play_stats.hpp, o quadro mais
// lento, a cadencia e os fps da tela e do jogo com minimo e maximo; no fim,
// o resumo da sessao. PANDORA_MUTE=1 poe silencio na fila de som.
#include <dlfcn.h>
#include <pthread.h>
#include <sched.h>
#include <strings.h>
#include <ctime>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "play_pacer.hpp"
#include "play_stats.hpp"
#include "common/png.hpp"
#include "common/sdl_host.hpp"
#include "cores/pandora/pandora_core.hpp"

using namespace playtendo;

namespace {

using namespace playtendo::tools;

// ROM de dentro de um .zip (unzip, ou 7z se faltar o unzip) ou de um .7z
// (7z ou 7za). So os arquivos .z64, .n64 e .v64, sem diferenciar maiusculas.
std::vector<uint8_t> read_archive(const std::string& path) { return tools::read_archive(path, {".z64", ".n64", ".v64"}); }

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "uso: %s ROM [--scale P] [--display N] [--fullscreen] [--no-pak] [--saves DIR] [--rdp-gpu] [--power-save]\n", argv[0]);
        return 2;
    }
    std::string rom_path = argv[1];
    int scale = 50, display = 0;
    bool fullscreen = false, pak = true, rdp_gpu = false, power_save = false;
    const char* home = std::getenv("HOME");
    std::string saves = std::string(home ? home : ".") + "/.local/share/playtendo/saves";
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--scale" && i + 1 < argc) scale = std::clamp(std::atoi(argv[++i]), 10, 100);
        else if (a == "--display" && i + 1 < argc) display = std::atoi(argv[++i]);
        else if (a == "--fullscreen") fullscreen = true;
        else if (a == "--no-pak") pak = false;
        else if (a == "--saves" && i + 1 < argc) saves = argv[++i];
        else if (a == "--rdp-gpu") rdp_gpu = true;
        else if (a == "--power-save") power_save = true;
        else { std::fprintf(stderr, "opcao desconhecida: %s\n", a.c_str()); return 2; }
    }

    const bool archive = ends_with_ci(rom_path, ".zip") || ends_with_ci(rom_path, ".7z");
    const std::vector<uint8_t> rom = archive ? read_archive(rom_path) : read_file(rom_path);
    pandora::PandoraCore core;
    if (rom.empty() || !core.load_rom(rom)) {
        std::fprintf(stderr, "nao consegui carregar a ROM %s\n", rom_path.c_str());
        return 3;
    }
    // VI em outra thread: a montagem do quadro sai da thread da emulacao e
    // corre junto com a primeira metade do campo seguinte (a tela recebe o
    // quadro meio campo depois do vblank, como a varredura de uma TV).
    core.set_vi_async(true);
    if (rdp_gpu) {
        // O dispositivo Vulkan e criado em segundo plano; ate ficar pronto o
        // RDP segue no software.
        std::string info;
        if (!core.set_rdp_gpu(true, &info, true)) std::fprintf(stderr, "RDP GPU indisponivel: %s\n", info.c_str());
    }

    make_dirs(saves);
    const std::string base = saves + "/" + stem_of(rom_path);
    const std::string pak_path = base + ".mpk", eep_path = base + ".eep";
    if (pak) {
        core.set_controller_pak(0, true);
        const auto d = read_file(pak_path);
        auto p = core.controller_pak(0);
        if (d.size() == p.size()) std::copy(d.begin(), d.end(), p.begin());
    }
    {
        const auto d = read_file(eep_path);
        auto e = core.battery_ram();
        if (!e.empty() && d.size() == e.size()) std::copy(d.begin(), d.end(), e.begin());
    }
    std::vector<uint8_t> pak_saved(core.controller_pak(0).begin(), core.controller_pak(0).end());
    std::vector<uint8_t> eep_saved(core.battery_ram().begin(), core.battery_ram().end());
    auto save = [&] {
        auto p = core.controller_pak(0);
        if (pak && !std::equal(p.begin(), p.end(), pak_saved.begin())) {
            if (write_file(pak_path, p)) pak_saved.assign(p.begin(), p.end());
            else std::fprintf(stderr, "nao gravei %s\n", pak_path.c_str());
        }
        auto e = core.battery_ram();
        if (!e.empty() && !std::equal(e.begin(), e.end(), eep_saved.begin())) {
            if (write_file(eep_path, e)) eep_saved.assign(e.begin(), e.end());
            else std::fprintf(stderr, "nao gravei %s\n", eep_path.c_str());
        }
    };

    Sdl sdl;
    if (!sdl.load()) { std::fprintf(stderr, "preciso da libSDL2-2.0.so.0\n"); return 1; }
    if (sdl.SDL_Init(kInitVideo | kInitAudio | kInitController | kInitEvents) != 0) {
        std::fprintf(stderr, "SDL_Init: %s\n", sdl.SDL_GetError());
        return 1;
    }
    sdl.SDL_SetHint("SDL_RENDER_SCALE_QUALITY", "linear");
    sdl.SDL_SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");

    // Janela com scale% da tela, centralizada contando a barra de titulo.
    SdlRect b{0, 0, 1920, 1080};
    sdl.SDL_GetDisplayBounds(display, &b);
    const int w = b.w * scale / 100, h = b.h * scale / 100;
    void* win = sdl.SDL_CreateWindow("playtendo", b.x + (b.w - w) / 2, b.y + (b.h - h) / 2, w, h, kWinShown | kWinResizable);
    if (!win) { std::fprintf(stderr, "SDL_CreateWindow: %s\n", sdl.SDL_GetError()); return 1; }
    void* ren = sdl.SDL_CreateRenderer(win, -1, 0x2);  // acelerado, sem vsync
    if (!ren) { std::fprintf(stderr, "SDL_CreateRenderer: %s\n", sdl.SDL_GetError()); return 1; }
    {
        struct { const char* name; uint32_t flags, ntex, tex[16]; int mw, mh; } info{};
        if (sdl.SDL_GetRendererInfo(ren, &info) == 0)
            std::fprintf(stderr, "renderer %s, vsync %s\n", info.name ? info.name : "?", (info.flags & 0x4) ? "sim" : "nao");
    }
    int top = 0, left = 0, bottom = 0, right = 0;
    for (int i = 0; i < 20 && sdl.SDL_GetWindowBordersSize(win, &top, &left, &bottom, &right) == 0 && top == 0; ++i) {
        void* ev = std::calloc(1, 64);
        while (sdl.SDL_PollEvent(ev)) {}
        std::free(ev);
        sdl.SDL_Delay(10);
    }
    sdl.SDL_SetWindowPosition(win, b.x + (b.w - w) / 2, b.y + (b.h - (h + top + bottom)) / 2 + top);
    if (fullscreen) sdl.SDL_SetWindowFullscreen(win, kWinFullDesktop);

    SdlAudioSpec want{48000, kAudioS16, 2, 0, 1024, 0, 0, nullptr, nullptr}, have{};
    const uint32_t dev = sdl.SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (dev) sdl.SDL_PauseAudioDevice(dev, 0);
    else std::fprintf(stderr, "sem audio: %s\n", sdl.SDL_GetError());
    // PANDORA_MUTE=1: a fila de som recebe silencio (medir a cadencia numa
    // maquina sem fazer barulho; o ritmo e o mesmo).
    const bool mute = std::getenv("PANDORA_MUTE") != nullptr;
    // Fila de som maxima, em segundos: o que segura a emulacao no ritmo. Em
    // regime a fila fica com ~40 ms no ponto mais baixo: cobre trechos com
    // dezenas de quadros pesados seguidos (demo do Indiana Jones no Steam
    // Deck, 13 a 16 ms por quadro), em que 26 ms de folga chegavam perto do fim.
    constexpr double kAudioLatency = 0.078;
    constexpr double kBytesPerSec = 48000.0 * 4;
    auto now_s = [] { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
    // PANDORA_STATS=1: a cada 300 quadros, tempos medios e fila de audio.
    const bool stats = std::getenv("PANDORA_STATS") != nullptr;
    // Espera acordada (ver o comeco do arquivo).
    constexpr double kBusyBelow = 0.30, kSleepAbove = 0.55;
    constexpr int kLightToSleep = 30;
    bool busy_wait = !power_save;
    int light_frames = 0, st_busy = 0;
    constexpr double kAudioPrime = 0.040;  // silencio na fila ao comecar
    bool audio_primed = false;
    double t_work0 = now_s();  // fim da ultima espera: comeco do trabalho do quadro
    playtendo::tools::FramePacer pacer(kAudioLatency, (have.samples ? have.samples : 1024) / 48000.0);
    if (dev && stats) std::fprintf(stderr, "audio: %d Hz, blocos de %u amostras, ritmo %s\n", have.freq, unsigned(have.samples), pacer.by_clock() ? "pelo relogio" : "pela fila");
    double st_emu = 0, st_wait = 0, st_present = 0, st_fill_min = 1e9;
    double st_heavy = 0, st_heavy_cpu = 0, st_heavy_gpu = 0;
    int st_heavy_mhz = 0;
    int st_heavy_core = -1, st_cpu_last = -1, st_cpu_moves = 0;
    const bool pin = std::getenv("PLAYTENDO_PIN") != nullptr;
    // PLAYTENDO_AWAKE=1: a espera nunca dorme (medir quanto dos picos nas
    // trocas de cena vem do clock baixo de quem estava dormindo).
    const bool awake = std::getenv("PLAYTENDO_AWAKE") != nullptr;
    // Clock do nucleo da thread, lido a cada quadro: media e minimo da janela.
    double st_mhz_sum = 0;
    int st_mhz_min = 1 << 30, st_mhz_n = 0;
    auto core_mhz = [](int cpu) {
        char path[80];
        std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", cpu);
        long khz = 0;
        if (FILE* ff = std::fopen(path, "r")) {
            if (std::fscanf(ff, "%ld", &khz) != 1) khz = 0;
            std::fclose(ff);
        }
        return int(khz / 1000);
    };
    auto thread_cpu_s = [] {
        struct timespec ts{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        return double(ts.tv_sec) + double(ts.tv_nsec) * 1e-9;
    };
    playtendo::tools::FpsStats fps;
    int st_empty = 0;

    void* pad = nullptr;
    auto open_pad = [&] {
        for (int i = 0; !pad && i < sdl.SDL_NumJoysticks(); ++i)
            if (sdl.SDL_IsGameController(i) && (pad = sdl.SDL_GameControllerOpen(i)))
                std::fprintf(stderr, "controle: %s\n", sdl.SDL_GameControllerName(pad));
    };
    open_pad();

    void* tex = nullptr;
    uint32_t tw = 0, th = 0;
    uint8_t ev[64];
    uint64_t frame = 0;
    const std::string dumps = std::string(home ? home : ".") + "/.local/share/playtendo/dumps";
    std::string dump_dir;
    int dump_left = 0;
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
                if (sc == 69 && !dump_left) {
                    char stamp[32];
                    const std::time_t now = std::time(nullptr);
                    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", std::localtime(&now));
                    dump_dir = dumps + "/" + stem_of(rom_path) + "-" + stamp;
                    make_dirs(dump_dir);
                    dump_left = 120;
                    std::fprintf(stderr, "gravando 120 quadros em %s\n", dump_dir.c_str());
                }
            } else if (type == kEvPadAdded) open_pad();
            else if (type == kEvPadRemoved && pad && !sdl.SDL_GameControllerGetAttached(pad)) {
                sdl.SDL_GameControllerClose(pad);
                pad = nullptr;
                open_pad();
            }
        }
        const uint8_t* k = sdl.SDL_GetKeyboardState(nullptr);
        if (quit || k[41]) break;

        InputFrame in{};
        auto& p = in.port[0];
        auto key = [&](int sc, uint32_t btn) { if (k[sc]) p.buttons |= btn; };
        key(40, BTN_START); key(29, BTN_A); key(27, BTN_B); key(4, BTN_Z); key(20, BTN_L); key(26, BTN_R);
        key(12, BTN_C_UP); key(14, BTN_C_DOWN); key(13, BTN_C_LEFT); key(15, BTN_C_RIGHT);
        key(23, BTN_UP); key(10, BTN_DOWN); key(9, BTN_LEFT); key(11, BTN_RIGHT);
        int ax = (k[79] ? 32000 : 0) - (k[80] ? 32000 : 0), ay = (k[81] ? 32000 : 0) - (k[82] ? 32000 : 0);
        if (pad) {
            auto btn = [&](int b, uint32_t n64) { if (sdl.SDL_GameControllerGetButton(pad, b)) p.buttons |= n64; };
            btn(kBtA, BTN_A); btn(kBtX, BTN_B); btn(kBtB, BTN_C_DOWN); btn(kBtY, BTN_C_UP);
            if (sdl.SDL_GameControllerGetButton(pad, kBtBack) && sdl.SDL_GameControllerGetButton(pad, kBtStart)) {
                std::fprintf(stderr, "saindo: Select + Start\n");
                break;
            }
            btn(kBtStart, BTN_START); btn(kBtLB, BTN_L); btn(kBtRB, BTN_R);
            btn(kBtUp, BTN_UP); btn(kBtDown, BTN_DOWN); btn(kBtLeft, BTN_LEFT); btn(kBtRight, BTN_RIGHT);
            if (sdl.SDL_GameControllerGetAxis(pad, kAxTL) > 12000 || sdl.SDL_GameControllerGetAxis(pad, kAxTR) > 12000) p.buttons |= BTN_Z;
            const int rx = sdl.SDL_GameControllerGetAxis(pad, kAxRX), ry = sdl.SDL_GameControllerGetAxis(pad, kAxRY);
            if (rx > 16000) p.buttons |= BTN_C_RIGHT;
            if (rx < -16000) p.buttons |= BTN_C_LEFT;
            if (ry > 16000) p.buttons |= BTN_C_DOWN;
            if (ry < -16000) p.buttons |= BTN_C_UP;
            const int lx = dead(sdl.SDL_GameControllerGetAxis(pad, kAxLX)), ly = dead(sdl.SDL_GameControllerGetAxis(pad, kAxLY));
            if (lx || ly) { ax = lx; ay = ly; }
        }
        p.analog_x = int16_t(std::clamp(ax, -32767, 32767));
        p.analog_y = int16_t(std::clamp(ay, -32767, 32767));

        const double t_emu0 = now_s(), c_emu0 = thread_cpu_s();
        const double g_emu0 = core.rdp_gpu() ? core.rdp_gpu()->gpu_seconds() : 0;
        core.run_frame(in, true);
        const double emu_s = now_s() - t_emu0;
        st_emu += emu_s;
        // O quadro mais pesado da janela, decomposto: tempo de CPU desta
        // thread, tempo de GPU do RDP e o clock do nucleo na hora. Diz se um
        // pico e trabalho, espera por outra thread ou clock baixo.
        // Troca de nucleo: a thread que chega num nucleo frio roda no clock
        // baixo dele. PLAYTENDO_PIN=1 prende a thread de emulacao no nucleo
        // em que ela esta depois de 600 quadros (as outras threads ja
        // existem), para medir se os picos vem da troca.
        const int cpu_now = sched_getcpu();
        if (cpu_now != st_cpu_last) {
            if (st_cpu_last >= 0) ++st_cpu_moves;
            st_cpu_last = cpu_now;
        }
        if (pin && frame == 600) {
            cpu_set_t set;
            CPU_ZERO(&set);
            CPU_SET(cpu_now, &set);
            const int rc = pthread_setaffinity_np(pthread_self(), sizeof set, &set);
            std::fprintf(stderr, "thread de emulacao presa no nucleo %d%s\n", cpu_now, rc ? " (falhou)" : "");
        }
        const int mhz_now = stats ? core_mhz(cpu_now) : 0;
        if (mhz_now > 0) {
            st_mhz_sum += mhz_now;
            st_mhz_min = std::min(st_mhz_min, mhz_now);
            ++st_mhz_n;
        }
        if (stats && emu_s > st_heavy) {
            st_heavy = emu_s;
            st_heavy_core = cpu_now;
            st_heavy_cpu = thread_cpu_s() - c_emu0;
            st_heavy_gpu = (core.rdp_gpu() ? core.rdp_gpu()->gpu_seconds() : 0) - g_emu0;
            st_heavy_mhz = mhz_now;
        }
        const auto a = core.get_audio_samples();
        if (dev && !a.empty()) {
            // Audio bloqueante: com a fila cheia, dorme o tempo que falta
            // para caber este trecho (o som sai como o core gerou).
            const double t_w0 = now_s();
            const double chunk = double(a.size() * sizeof(int16_t)) / kBytesPerSec;
            // Quanto do tempo deste quadro (o do trecho de som dele) sobrou.
            const double left = chunk - (t_w0 - t_work0);
            if (power_save) {
                busy_wait = false;
            } else if (awake) {
                busy_wait = true;
            } else if (left < chunk * kBusyBelow) {
                busy_wait = true;
                light_frames = 0;
            } else if (left > chunk * kSleepAbove) {
                if (busy_wait && ++light_frames >= kLightToSleep) busy_wait = false;
            } else {
                light_frames = 0;
            }
            st_busy += busy_wait;
            // Primeiro trecho de som: a fila comeca com silencio, para os
            // solucos do boot nao virarem cortes.
            if (!audio_primed) {
                audio_primed = true;
                const std::vector<int16_t> silence(size_t(kAudioPrime * 48000) * 2, 0);
                sdl.SDL_QueueAudio(dev, silence.data(), uint32_t(silence.size() * sizeof(int16_t)));
            }
            const double fill = pacer.wait(chunk, busy_wait, [&] { return double(sdl.SDL_GetQueuedAudioSize(dev)) / kBytesPerSec; }, now_s);
            if (fill == 0.0 && frame > 60) ++st_empty;
            st_fill_min = std::min(st_fill_min, fill);
            st_wait += now_s() - t_w0;
            if (mute) {
                const std::vector<int16_t> silence(a.size(), 0);
                sdl.SDL_QueueAudio(dev, silence.data(), uint32_t(silence.size() * sizeof(int16_t)));
            } else {
                sdl.SDL_QueueAudio(dev, a.data(), uint32_t(a.size() * sizeof(int16_t)));
            }
            t_work0 = now_s();
        }
        uint32_t fw = 0, fh = 0;
        const uint32_t* fb = core.get_framebuffer(fw, fh);
        if (fb && fw && fh) {
            if (fw != tw || fh != th) {
                if (tex) sdl.SDL_DestroyTexture(tex);
                tex = sdl.SDL_CreateTexture(ren, kFmtRgb888, 1, int(fw), int(fh));
                sdl.SDL_RenderSetLogicalSize(ren, 4, 3);  // mantem 4:3
                tw = fw;
                th = fh;
            }
            sdl.SDL_UpdateTexture(tex, nullptr, fb, int(fw * 4));
            if (dump_left > 0) {
                char name[32];
                std::snprintf(name, sizeof name, "/%06llu.png", static_cast<unsigned long long>(frame));
                playtendo::tools::write_png(dump_dir + name, fb, fw, fh);
                const auto& v = core.vi();
                if (FILE* vf = std::fopen((dump_dir + "/vi.txt").c_str(), "a")) {
                    std::fprintf(vf, "%llu ctrl=%08X origin=%06X width=%u h_video=%08X v_video=%08X xs=%08X ys=%08X field=%u size=%ux%u\n",
                                 static_cast<unsigned long long>(frame), v.ctrl, v.origin, v.width, v.h_video, v.v_video, v.x_scale, v.y_scale, v.field, fw, fh);
                    std::fclose(vf);
                }
                if (--dump_left == 0) std::fprintf(stderr, "gravacao pronta: %s\n", dump_dir.c_str());
            }
        }
        // Video nao bloqueante: o quadro vai para a tela uma vez, ja.
        const double t_p0 = now_s();
        sdl.SDL_RenderClear(ren);
        if (tex) sdl.SDL_RenderCopy(ren, tex, nullptr, nullptr);
        sdl.SDL_RenderPresent(ren);
        st_present += now_s() - t_p0;
        if (stats) fps.frame(now_s(), emu_s, core.vi().origin, true);
        if (stats && frame % 300 == 299) {
            std::fprintf(stderr, "quadro %llu: emulacao %.2f ms, espera do audio %.2f ms, present %.2f ms, fila min %.1f ms, fila vazia %d, acordado %d%s, quadro pesado: cpu %.2f ms, gpu %.2f ms, clock %d MHz, nucleo %d, trocas de nucleo %d, clock da janela %d MHz (min %d)\n",
                         static_cast<unsigned long long>(frame + 1), st_emu / 300 * 1000, st_wait / 300 * 1000,
                         st_present / 300 * 1000, st_fill_min * 1000, st_empty, st_busy, fps.window().c_str(),
                         st_heavy_cpu * 1000, st_heavy_gpu * 1000, st_heavy_mhz, st_heavy_core, st_cpu_moves,
                         st_mhz_n ? int(st_mhz_sum / st_mhz_n) : 0, st_mhz_n ? st_mhz_min : 0);
            st_mhz_sum = 0;
            st_mhz_n = 0;
            st_mhz_min = 1 << 30;
            st_heavy = 0;
            st_cpu_moves = 0;
            st_emu = st_wait = st_present = 0;
            st_empty = 0;
            st_busy = 0;
            st_fill_min = 1e9;
        }
        if (++frame % 300 == 0) save();
    }
    save();
    if (stats) std::fprintf(stderr, "sessao: %llu quadros%s\n", static_cast<unsigned long long>(frame), fps.total().c_str());
    if (const auto* g = core.rdp_gpu())
        std::fprintf(stderr, "RDP GPU %s: %llu envios, %.2f s de GPU\n", g->device_name().c_str(),
                     static_cast<unsigned long long>(g->submits_total()), g->gpu_seconds());
    else if (rdp_gpu && !core.rdp_gpu_error().empty())
        std::fprintf(stderr, "RDP GPU indisponivel (%s): rodou no software\n", core.rdp_gpu_error().c_str());
    if (pad) sdl.SDL_GameControllerClose(pad);
    sdl.SDL_Quit();
    std::fprintf(stderr, "fim, saves gravados\n");
    return 0;
}
