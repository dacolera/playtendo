#pragma once
// Partes comuns dos players de desktop e do Steam Deck: a ABI do SDL2 que eles
// usam (a biblioteca e carregada em tempo de execucao, sem headers no build)
// e a leitura de arquivos, de .zip/.7z e de pastas.
#include <dlfcn.h>
#include <fcntl.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace playtendo::tools {

// Pedacos da ABI do SDL2 usados aqui.
struct SdlRect { int x, y, w, h; };
struct SdlDisplayMode { uint32_t format; int w, h, refresh_rate; void* driverdata; };
struct SdlAudioSpec { int freq; uint16_t format; uint8_t channels, silence; uint16_t samples, padding; uint32_t size; void* cb; void* ud; };
constexpr uint32_t kInitVideo = 0x20, kInitAudio = 0x10, kInitController = 0x2000, kInitEvents = 0x4000;
constexpr uint32_t kEvQuit = 0x100, kEvKeyDown = 0x300, kEvPadAdded = 0x653, kEvPadRemoved = 0x654;
constexpr uint32_t kWinShown = 0x4, kWinResizable = 0x20, kWinFullDesktop = 0x1001;
constexpr uint32_t kFmtRgb888 = 0x16161804, kAudioS16 = 0x8010;
constexpr int kAxLX = 0, kAxLY = 1, kAxRX = 2, kAxRY = 3, kAxTL = 4, kAxTR = 5;
constexpr int kBtA = 0, kBtB = 1, kBtX = 2, kBtY = 3, kBtBack = 4, kBtStart = 6, kBtLB = 9, kBtRB = 10;
constexpr int kBtUp = 11, kBtDown = 12, kBtLeft = 13, kBtRight = 14;

struct Sdl {
    void* so = nullptr;
#define SDL_FN(name, ret, ...) ret (*name)(__VA_ARGS__) = nullptr;
#define SDL_LIST(X)                                                                         \
    X(SDL_Init, int, uint32_t)                                                              \
    X(SDL_Quit, void)                                                                       \
    X(SDL_GetError, const char*)                                                            \
    X(SDL_SetHint, int, const char*, const char*)                                           \
    X(SDL_GetDisplayBounds, int, int, SdlRect*)                                             \
    X(SDL_CreateWindow, void*, const char*, int, int, int, int, uint32_t)                   \
    X(SDL_GetWindowBordersSize, int, void*, int*, int*, int*, int*)                         \
    X(SDL_SetWindowPosition, void, void*, int, int)                                         \
    X(SDL_SetWindowFullscreen, int, void*, uint32_t)                                        \
    X(SDL_CreateRenderer, void*, void*, int, uint32_t)                                      \
    X(SDL_RenderSetLogicalSize, int, void*, int, int)                                       \
    X(SDL_CreateTexture, void*, void*, uint32_t, int, int, int)                             \
    X(SDL_DestroyTexture, void, void*)                                                      \
    X(SDL_UpdateTexture, int, void*, const void*, const void*, int)                         \
    X(SDL_RenderClear, int, void*)                                                          \
    X(SDL_RenderCopy, int, void*, void*, const void*, const void*)                          \
    X(SDL_RenderPresent, void, void*)                                                       \
    X(SDL_PollEvent, int, void*)                                                            \
    X(SDL_GetKeyboardState, const uint8_t*, int*)                                           \
    X(SDL_NumJoysticks, int)                                                                \
    X(SDL_IsGameController, int, int)                                                       \
    X(SDL_GameControllerOpen, void*, int)                                                   \
    X(SDL_GameControllerClose, void, void*)                                                 \
    X(SDL_GameControllerName, const char*, void*)                                           \
    X(SDL_GameControllerGetAttached, int, void*)                                            \
    X(SDL_GameControllerGetAxis, int16_t, void*, int)                                       \
    X(SDL_GameControllerGetButton, uint8_t, void*, int)                                     \
    X(SDL_OpenAudioDevice, uint32_t, const char*, int, const SdlAudioSpec*, SdlAudioSpec*, int) \
    X(SDL_QueueAudio, int, uint32_t, const void*, uint32_t)                                 \
    X(SDL_GetQueuedAudioSize, uint32_t, uint32_t)                                           \
    X(SDL_PauseAudioDevice, void, uint32_t, int)                                            \
    X(SDL_GetWindowDisplayMode, int, void*, SdlDisplayMode*)                                \
    X(SDL_Delay, void, uint32_t)                                                            \
    X(SDL_GetRendererInfo, int, void*, void*)
    SDL_LIST(SDL_FN)
#undef SDL_FN

    bool load() {
        so = dlopen("libSDL2-2.0.so.0", RTLD_NOW);
        if (!so) return false;
        bool ok = true;
#define SDL_SYM(name, ret, ...)                                              \
    name = reinterpret_cast<ret (*)(__VA_ARGS__)>(dlsym(so, #name));     \
    if (!name) { std::fprintf(stderr, "SDL2 sem %s\n", #name); ok = false; }
        SDL_LIST(SDL_SYM)
#undef SDL_SYM
        return ok;
    }
};

inline std::vector<uint8_t> read_file(const std::string& path) {
    std::vector<uint8_t> d;
    if (std::FILE* f = std::fopen(path.c_str(), "rb")) {
        uint8_t buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
        std::fclose(f);
    }
    return d;
}

inline bool write_file(const std::string& path, std::span<const uint8_t> d) {
    const std::string tmp = path + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(d.data(), 1, d.size(), f) == d.size();
    if (std::fclose(f) != 0 || !ok) return false;
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

// Saida padrao de um programa do sistema (sem shell: o nome do arquivo vai
// direto como argumento). O codigo de saida nao conta: o unzip sai com 11
// quando um dos padroes nao casa. A ROM e validada depois, no load_rom.
inline std::vector<uint8_t> read_cmd(const std::vector<const char*>& args) {
    std::vector<uint8_t> d;
    int fd[2];
    if (pipe(fd) != 0) return d;
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(fd[1], 1);
        if (const int nul = open("/dev/null", O_WRONLY); nul >= 0) dup2(nul, 2);
        close(fd[0]);
        close(fd[1]);
        std::vector<char*> argv;
        for (const char* a : args) argv.push_back(const_cast<char*>(a));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(fd[1]);
    uint8_t buf[65536];
    for (;;) {
        const ssize_t n = read(fd[0], buf, sizeof buf);
        if (n > 0) d.insert(d.end(), buf, buf + n);
        else if (n < 0 && errno == EINTR) continue;
        else break;
    }
    close(fd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return d;
}

inline bool ends_with_ci(const std::string& s, const char* suf) {
    const size_t n = std::strlen(suf);
    return s.size() >= n && strncasecmp(s.c_str() + s.size() - n, suf, n) == 0;
}

inline std::string stem_of(const std::string& path) {
    const auto slash = path.find_last_of('/');
    std::string s = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto dot = s.find_last_of('.');
    return dot == std::string::npos ? s : s.substr(0, dot);
}

inline void make_dirs(const std::string& dir) {
    for (size_t i = 1; i <= dir.size(); ++i)
        if (i == dir.size() || dir[i] == '/') mkdir(dir.substr(0, i).c_str(), 0755);
}

inline int16_t dead(int16_t v) { return int16_t(std::abs(v) < 4000 ? 0 : v); }


// ROM de dentro de um .zip (unzip, ou 7z se faltar o unzip) ou de um .7z
// (7z ou 7za): o primeiro arquivo com uma das extensoes (".nes", sem
// diferenciar maiusculas).
inline std::vector<uint8_t> read_archive(const std::string& path, const std::vector<std::string>& exts) {
    const char* p = path.c_str();
    std::vector<uint8_t> d;
    std::vector<std::string> zpat, spat;
    for (const auto& e : exts) { zpat.push_back("*" + e); spat.push_back("-i!*" + e); }
    if (ends_with_ci(path, ".zip")) {
        std::vector<const char*> a{"unzip", "-p", "-C", p};
        for (const auto& z : zpat) a.push_back(z.c_str());
        d = read_cmd(a);
    }
    for (const char* sz : {"7z", "7za"}) {
        if (!d.empty()) break;
        std::vector<const char*> a{sz, "e", "-so", "-ssc-", "-r"};
        for (const auto& z : spat) a.push_back(z.c_str());
        a.push_back("--");
        a.push_back(p);
        d = read_cmd(a);
    }
    return d;
}

} // namespace playtendo::tools
