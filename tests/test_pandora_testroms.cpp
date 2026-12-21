// Pandora: ROMs de teste do PeterLemon (N64) contra o baseline conferido com
// as capturas de console, mais o determinismo do save state. Cada ROM roda
// tambem com o VI em outra thread (set_vi_async), que tem de dar a mesma
// imagem em todos os quadros. ROMs de teste
// nao ficam no repositorio: PLAYTENDO_TESTROMS aponta para a pasta. Sem ela,
// o teste e pulado (codigo 77).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "cores/pandora/pandora_core.hpp"
#include "database/hash_scanner.hpp"

using playtendo::pandora::PandoraCore;

namespace {

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

uint32_t frame_crc(const PandoraCore& core) {
    uint32_t w = 0, h = 0;
    const uint32_t* px = core.get_framebuffer(w, h);
    return px ? playtendo::db::crc32(reinterpret_cast<const uint8_t*>(px), size_t(w) * h * 4) : 0;
}

} // namespace

int main() {
    const char* root = std::getenv("PLAYTENDO_TESTROMS");
    if (!root) {
        std::printf("PLAYTENDO_TESTROMS sem valor: pulando\n");
        return 77;
    }
    std::ifstream list(std::string(PANDORA_BASELINE));
    if (!list) {
        std::printf("sem baseline\n");
        return 1;
    }
    struct Job { std::string rom, want; };
    std::vector<Job> jobs;
    std::string line;
    while (std::getline(list, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        Job j;
        std::getline(ss, j.rom, '\t');
        std::getline(ss, j.want, '\t');
        jobs.push_back(j);
    }
    std::atomic<int> fails{0}, runs{0};
    std::atomic<size_t> next{0};
    std::mutex out;
    const playtendo::InputFrame in{};
    auto worker = [&] {
        for (size_t k; (k = next++) < jobs.size();) {
            const Job& j = jobs[k];
            const auto rom = read_file(std::string(root) + "/" + j.rom);
            if (rom.empty()) {
                std::lock_guard<std::mutex> g(out);
                std::printf("SKIP %s (nao achei)\n", j.rom.c_str());
                continue;
            }
            PandoraCore core, async;
            async.set_vi_async(true);
            if (!core.load_rom(rom) || !async.load_rom(rom)) {
                std::lock_guard<std::mutex> g(out);
                std::printf("FAIL %s (nao carregou)\n", j.rom.c_str());
                ++fails;
                continue;
            }
            int diff_at = -1;
            for (int i = 0; i < 120; ++i) {
                core.run_frame(in, true);
                async.run_frame(in, true);
                if (diff_at < 0 && frame_crc(core) != frame_crc(async)) diff_at = i;
            }
            if (diff_at >= 0) {
                std::lock_guard<std::mutex> g(out);
                std::printf("FAIL %s: VI em outra thread difere no quadro %d\n", j.rom.c_str(), diff_at);
                ++fails;
            }
            char got[9];
            std::snprintf(got, sizeof got, "%08X", frame_crc(core));
            ++runs;
            if (j.want != got) {
                std::lock_guard<std::mutex> g(out);
                std::printf("FAIL %s: %s, esperado %s\n", j.rom.c_str(), got, j.want.c_str());
                ++fails;
            }
        }
    };
    const unsigned n = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::thread> pool;
    for (unsigned i = 0; i < n; ++i) pool.emplace_back(worker);
    for (auto& t : pool) t.join();

    // Save state: salvar no quadro 60, rodar ate 120, voltar e refazer tem de
    // dar a mesma imagem e o mesmo estado, byte a byte.
    const auto rom = read_file(std::string(root) + "/n64/N64/CPUTest/CPU/ADD/CPUADD.N64");
    if (!rom.empty()) {
        PandoraCore core;
        core.load_rom(rom);
        for (int i = 0; i < 60; ++i) core.run_frame(in, true);
        std::vector<uint8_t> mid(core.state_size()), end1(core.state_size()), end2(core.state_size());
        core.serialize(mid);
        for (int i = 0; i < 60; ++i) core.run_frame(in, true);
        const uint32_t crc1 = frame_crc(core);
        core.serialize(end1);
        core.unserialize(mid);
        for (int i = 0; i < 60; ++i) core.run_frame(in, true);
        core.serialize(end2);
        if (crc1 != frame_crc(core) || end1 != end2) {
            std::printf("FAIL save state nao deterministico\n");
            ++fails;
        }
    }
    std::printf("%d ROMs, %d falhas\n", runs.load(), fails.load());
    return fails ? 1 : 0;
}
