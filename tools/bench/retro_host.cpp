// Banco de comparacao: host libretro minimo para rodar os concorrentes nas
// mesmas condicoes que o Vega e o Atlas. Carrega um core (.so), roda N
// quadros com entrada programada e grava a ultima tela em PNG e, se pedido,
// um bloco de memoria do core.
//
// Uso: retro_host CORE.so ROM --frames N --png ARQ [--hold BOTOES@INI-FIM]...
//                 [--opt chave=valor]... [--mem save|system:ARQ]
//
// As declaracoes da API libretro abaixo foram escritas a partir da
// especificacao publica da interface (numeros e assinaturas), sem copiar o
// cabecalho oficial.
#include <dlfcn.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

#include "common/png.hpp"

namespace {

struct GameInfo {
    const char* path;
    const void* data;
    size_t size;
    const char* meta;
};
struct SystemInfo {
    const char* library_name;
    const char* library_version;
    const char* valid_extensions;
    bool need_fullpath;
    bool block_extract;
};
struct Variable {
    const char* key;
    const char* value;
};

using EnvFn = bool (*)(unsigned, void*);
using VideoFn = void (*)(const void*, unsigned, unsigned, size_t);
using AudioFn = void (*)(int16_t, int16_t);
using AudioBatchFn = size_t (*)(const int16_t*, size_t);
using PollFn = void (*)();
using StateFn = int16_t (*)(unsigned, unsigned, unsigned, unsigned);

// Comandos de ambiente usados (os demais respondem "nao suportado").
constexpr unsigned kGetCanDupe = 3, kGetSystemDir = 9, kSetPixelFormat = 10, kGetVariable = 15,
                   kGetVariableUpdate = 17, kGetSaveDir = 31, kGetCoreOptionsVersion = 52;
constexpr unsigned kMemSave = 0, kMemSystem = 2;
constexpr unsigned kDeviceJoypad = 1;

std::string g_dir;
std::map<std::string, std::string> g_opts;
unsigned g_format = 0;  // 0 = 0RGB1555, 1 = XRGB8888, 2 = RGB565
std::vector<uint32_t> g_fb;
unsigned g_w = 0, g_h = 0;
uint16_t g_pad = 0;

bool env(unsigned cmd, void* data) {
    switch (cmd & 0xFFFF) {
    case kGetCanDupe: *static_cast<bool*>(data) = true; return true;
    case kGetSystemDir:
    case kGetSaveDir: *static_cast<const char**>(data) = g_dir.c_str(); return true;
    case kSetPixelFormat: g_format = *static_cast<unsigned*>(data); return g_format <= 2;
    case kGetVariable: {
        auto* v = static_cast<Variable*>(data);
        auto it = g_opts.find(v->key ? v->key : "");
        v->value = it == g_opts.end() ? nullptr : it->second.c_str();
        return it != g_opts.end();
    }
    case kGetVariableUpdate: *static_cast<bool*>(data) = false; return true;
    case kGetCoreOptionsVersion: *static_cast<unsigned*>(data) = 0; return true;
    default: return false;
    }
}

void video(const void* data, unsigned w, unsigned h, size_t pitch) {
    if (!data) return;  // quadro repetido
    g_w = w;
    g_h = h;
    g_fb.assign(size_t(w) * h, 0);
    for (unsigned y = 0; y < h; ++y) {
        const auto* row = static_cast<const uint8_t*>(data) + y * pitch;
        for (unsigned x = 0; x < w; ++x) {
            uint32_t rgb;
            if (g_format == 1) {
                rgb = reinterpret_cast<const uint32_t*>(row)[x] & 0xFFFFFF;
            } else {
                const uint16_t p = reinterpret_cast<const uint16_t*>(row)[x];
                unsigned r, g, b;
                if (g_format == 2) {
                    r = (p >> 11) & 31; g = (p >> 5) & 63; b = p & 31;
                    g = (g << 2) | (g >> 4);
                } else {
                    r = (p >> 10) & 31; g = (p >> 5) & 31; b = p & 31;
                    g = (g << 3) | (g >> 2);
                }
                r = (r << 3) | (r >> 2);
                b = (b << 3) | (b >> 2);
                rgb = (r << 16) | (g << 8) | b;
            }
            g_fb[size_t(y) * w + x] = rgb;
        }
    }
}

void audio(int16_t, int16_t) {}
size_t audio_batch(const int16_t*, size_t frames) { return frames; }
void poll() {}
int16_t state(unsigned port, unsigned device, unsigned, unsigned id) {
    if (port != 0 || device != kDeviceJoypad || id > 11) return 0;
    return (g_pad >> id) & 1;
}

// Botoes na numeracao do joypad libretro.
uint16_t parse_buttons(const std::string& s) {
    static const std::map<std::string, unsigned> ids = {{"B", 0},    {"Y", 1},     {"SELECT", 2}, {"START", 3},
                                                        {"UP", 4},   {"DOWN", 5},  {"LEFT", 6},   {"RIGHT", 7},
                                                        {"A", 8},    {"X", 9},     {"L", 10},     {"R", 11}};
    uint16_t m = 0;
    size_t i = 0;
    while (i <= s.size()) {
        const size_t j = s.find(',', i);
        const std::string b = s.substr(i, j == std::string::npos ? std::string::npos : j - i);
        if (auto it = ids.find(b); it != ids.end()) m |= uint16_t(1u << it->second);
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return m;
}

struct Hold {
    uint16_t mask;
    unsigned from, to;
};

template <typename T>
T sym(void* lib, const char* name) {
    void* p = dlsym(lib, name);
    if (!p) {
        std::fprintf(stderr, "simbolo ausente: %s\n", name);
        std::exit(2);
    }
    return reinterpret_cast<T>(p);
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "uso: %s CORE.so ROM --frames N --png ARQ [--hold B@I-F] [--opt k=v] [--mem save:ARQ]\n", argv[0]);
        return 2;
    }
    unsigned frames = 600;
    std::string png, mem_kind, mem_file;
    std::vector<Hold> holds;
    g_dir = "/tmp";
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--frames" && i + 1 < argc) frames = unsigned(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--png" && i + 1 < argc) png = argv[++i];
        else if (a == "--dir" && i + 1 < argc) g_dir = argv[++i];
        else if (a == "--opt" && i + 1 < argc) {
            const std::string kv = argv[++i];
            const size_t eq = kv.find('=');
            if (eq != std::string::npos) g_opts[kv.substr(0, eq)] = kv.substr(eq + 1);
        } else if (a == "--mem" && i + 1 < argc) {
            const std::string kv = argv[++i];
            const size_t c = kv.find(':');
            mem_kind = kv.substr(0, c);
            mem_file = kv.substr(c + 1);
        } else if (a == "--hold" && i + 1 < argc) {
            const std::string h = argv[++i];
            const size_t at = h.find('@'), dash = h.find('-', at);
            holds.push_back({parse_buttons(h.substr(0, at)), unsigned(std::strtoul(h.c_str() + at + 1, nullptr, 10)),
                             unsigned(std::strtoul(h.c_str() + dash + 1, nullptr, 10))});
        }
    }

    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        std::fprintf(stderr, "dlopen: %s\n", dlerror());
        return 2;
    }
    sym<void (*)(EnvFn)>(lib, "retro_set_environment")(env);
    sym<void (*)(VideoFn)>(lib, "retro_set_video_refresh")(video);
    sym<void (*)(AudioFn)>(lib, "retro_set_audio_sample")(audio);
    sym<void (*)(AudioBatchFn)>(lib, "retro_set_audio_sample_batch")(audio_batch);
    sym<void (*)(PollFn)>(lib, "retro_set_input_poll")(poll);
    sym<void (*)(StateFn)>(lib, "retro_set_input_state")(state);
    sym<void (*)()>(lib, "retro_init")();

    SystemInfo si{};
    sym<void (*)(SystemInfo*)>(lib, "retro_get_system_info")(&si);
    std::ifstream f(argv[2], std::ios::binary);
    std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), {});
    GameInfo gi{argv[2], si.need_fullpath ? nullptr : rom.data(), si.need_fullpath ? 0 : rom.size(), nullptr};
    if (!sym<bool (*)(const GameInfo*)>(lib, "retro_load_game")(&gi)) {
        std::fprintf(stderr, "o core recusou a ROM\n");
        return 3;
    }
    auto run = sym<void (*)()>(lib, "retro_run");
    for (unsigned fr = 0; fr < frames; ++fr) {
        g_pad = 0;
        for (const auto& h : holds)
            if (fr >= h.from && fr <= h.to) g_pad |= h.mask;
        run();
    }
    if (!png.empty() && g_w) {
        playtendo::tools::write_png(png, g_fb.data(), g_w, g_h);
    }
    if (!mem_kind.empty()) {
        const unsigned id = mem_kind == "system" ? kMemSystem : kMemSave;
        auto* p = static_cast<const uint8_t*>(sym<void* (*)(unsigned)>(lib, "retro_get_memory_data")(id));
        const size_t n = sym<size_t (*)(unsigned)>(lib, "retro_get_memory_size")(id);
        if (p && n) std::ofstream(mem_file, std::ios::binary).write(reinterpret_cast<const char*>(p), std::streamsize(n));
    }
    std::printf("RETRO %ux%u frames=%u core=%s\n", g_w, g_h, frames, si.library_name ? si.library_name : "?");
    // Alguns cores travam no retro_deinit sem frontend completo; o processo termina aqui.
    std::fflush(stdout);
    std::_Exit(0);
}
