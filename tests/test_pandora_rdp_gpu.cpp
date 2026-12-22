// RDP em GPU contra o RDP em software (docs/pandora_rdp_gpu.md): listas de
// comandos aleatorias, com modos, combiner e primitivas sorteados, rodam nos
// dois e a RDRAM, os bits ocultos, o gerador de ruido e o COMBINED tem de
// sair iguais depois de cada lista. Sem GPU com Vulkan o teste e pulado (77).
// Com "threads" o outro lado e o RDP em software com threads auxiliares (os
// caminhos paralelos dos triangulos e retangulos), sem GPU.
//
// Com "lotes" a GPU envia um lote a cada poucos itens: varios lotes ficam na
// GPU ao mesmo tempo dentro de uma lista (os dois slots do RdpGpu).
//
// Uso: test_pandora_rdp_gpu [threads|lotes] [listas] [semente]
#include "cores/pandora/page_alloc.hpp"
#include "cores/pandora/pandora_core.hpp"
#include "cores/pandora/rdp.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace playtendo::pandora;

namespace {

constexpr uint32_t kRdramSize = 4u << 20;
constexpr uint32_t kColor = 0x100000, kZ = 0x200000, kTexSrc = 0x300000, kList = 0x380000;

struct Rng {
    uint64_t x;
    uint64_t next() {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        return x;
    }
    uint32_t below(uint32_t n) { return uint32_t(next() % n); }
    bool chance(uint32_t pct) { return below(100) < pct; }
};

uint64_t op(uint32_t o) { return uint64_t(o) << 56; }

// Uma lista: estado sorteado e algumas primitivas.
std::vector<uint64_t> make_list(Rng& rng) {
    std::vector<uint64_t> c;
    const uint32_t width = rng.chance(80) ? 320 : 64 + rng.below(300);
    const uint32_t size = rng.chance(45) ? 2 : rng.chance(80) ? 3 : 1;
    c.push_back(op(0x3F) | uint64_t(size) << 51 | uint64_t(width - 1) << 32 | kColor);
    c.push_back(op(0x3E) | kZ);
    // Scissor: tela cheia ou um retangulo qualquer (10.2).
    if (rng.chance(75)) {
        c.push_back(op(0x2D) | uint64_t(width * 4) << 12 | uint64_t(240 * 4));
    } else {
        const uint32_t x0 = rng.below(width * 4), y0 = rng.below(200 * 4);
        c.push_back(op(0x2D) | uint64_t(x0) << 44 | uint64_t(y0) << 32 | uint64_t(x0 + rng.below(width * 4)) << 12 |
                    uint64_t(y0 + rng.below(240 * 4)));
    }
    // Textura na TMEM para a copia e as primitivas com textura (no software).
    if (rng.chance(30)) {
        c.push_back(op(0x3D) | uint64_t(rng.below(4)) << 51 | uint64_t(63) << 32 | (kTexSrc + rng.below(0x10000)));
        c.push_back(op(0x35) | uint64_t(rng.below(5)) << 53 | uint64_t(rng.below(4)) << 51 | uint64_t(rng.below(16)) << 41 |
                    (rng.next() & 0x3FFFFFull));
        c.push_back(op(0x33) | uint64_t(rng.below(512)) << 12 | 0x800);
    }
    // Tiles: formato, mascaras e tamanho de varios dos 8 (mipmap e detail
    // escolhem tiles vizinhos do da primitiva).
    if (rng.chance(60)) {
        const int n = 1 + int(rng.below(8));
        for (int i = 0; i < n; ++i) {
            const uint64_t t = rng.below(8);
            c.push_back(op(0x35) | uint64_t(rng.below(5)) << 53 | uint64_t(rng.below(4)) << 51 | uint64_t(rng.below(16)) << 41 |
                        uint64_t(rng.below(512)) << 32 | t << 24 | (rng.next() & 0xFFFFFFull));
            c.push_back(op(0x32) | uint64_t(rng.below(256)) << 44 | uint64_t(rng.below(256)) << 32 | t << 24 |
                        uint64_t(rng.below(1024)) << 12 | rng.below(1024));
        }
    }
    const int prims = 1 + int(rng.below(12));
    for (int p = 0; p < prims; ++p) {
        // Modos: 1 e 2 ciclos na maior parte, as vezes copia e preenchimento.
        if (p == 0 || rng.chance(40)) {
            uint64_t om = rng.next() & 0x00FFFFFFFFFFFFFFull;
            const uint32_t cyc = rng.chance(85) ? rng.below(2) : 2 + rng.below(2);
            om = (om & ~(3ull << 52)) | uint64_t(cyc) << 52;
            if (rng.chance(70)) om &= ~(1ull << 1);           // alpha compare com limite fixo
            if (rng.chance(70)) om &= ~(3ull << 38) | (uint64_t(rng.below(2) * 3) << 38);  // dither sem ruido
            if (rng.chance(60)) om &= ~(1ull << 47);          // sem TLUT
            c.push_back(op(0x2F) | om);
        }
        if (p == 0 || rng.chance(40)) c.push_back(op(0x3C) | (rng.next() & 0x00FFFFFFFFFFFFFFull));
        if (rng.chance(30)) c.push_back(op(0x3A) | (rng.next() & 0x1FFFFFFFFFFull));
        if (rng.chance(30)) c.push_back(op(0x3B) | uint32_t(rng.next()));
        if (rng.chance(30)) c.push_back(op(0x39) | uint32_t(rng.next()));
        if (rng.chance(30)) c.push_back(op(0x38) | uint32_t(rng.next()));
        if (rng.chance(20)) c.push_back(op(0x37) | uint32_t(rng.next()));
        if (rng.chance(20)) c.push_back(op(0x2E) | (rng.next() & 0xFFFFFFFFull));
        if (rng.chance(10)) c.push_back(op(0x2C) | (rng.next() & 0x3FFFFFFFFFFFFFull));
        if (rng.chance(10)) c.push_back(op(0x2A) | (rng.next() & 0xFFFFFFFFFFFFFFull));
        if (rng.chance(10)) c.push_back(op(0x2B) | (rng.next() & 0xFFFFFFFull));
        // Carga da TMEM entre primitivas, as vezes da imagem de cor ou de Z
        // (textura desenhada antes: a carga tem de esperar a GPU).
        if (rng.chance(25)) {
            const uint32_t src = rng.chance(50) ? kTexSrc + rng.below(0x10000)
                                                : (rng.chance(50) ? kColor : kZ) + rng.below(0x20000);
            c.push_back(op(0x3D) | uint64_t(rng.below(4)) << 51 | uint64_t(rng.below(320)) << 32 | src);
            const uint64_t t = rng.below(8);
            c.push_back(op(0x35) | uint64_t(rng.below(5)) << 53 | uint64_t(rng.below(4)) << 51 | uint64_t(rng.below(16)) << 41 |
                        uint64_t(rng.below(512)) << 32 | t << 24 | (rng.next() & 0xFFFFFFull));
            const uint32_t lk = rng.below(3);
            if (lk == 0) {
                c.push_back(op(0x33) | uint64_t(rng.below(64)) << 44 | uint64_t(rng.below(64)) << 32 | t << 24 |
                            uint64_t(rng.below(2048)) << 12 | rng.below(0x800));
            } else if (lk == 1) {
                const uint32_t sl = rng.below(256), tl = rng.below(256);
                c.push_back(op(0x34) | uint64_t(sl) << 44 | uint64_t(tl) << 32 | t << 24 | uint64_t(sl + rng.below(256)) << 12 |
                            (tl + rng.below(64)));
            } else {
                const uint32_t sl = rng.below(256), tl = rng.below(256) & ~3u;
                c.push_back(op(0x30) | uint64_t(sl) << 44 | uint64_t(tl) << 32 | t << 24 | uint64_t(sl + rng.below(1024)) << 12 | tl);
            }
        }
        const uint32_t kind = rng.below(10);
        if (kind < 7) {
            const bool shade = rng.chance(80), tex = rng.chance(25), zb = rng.chance(60);
            const uint32_t o = 0x08 | (shade ? 4 : 0) | (tex ? 2 : 0) | (zb ? 1 : 0);
            const int32_t yh = int32_t(rng.below(220 * 4)) - 8;
            const int32_t ym = yh + int32_t(rng.below(120 * 4));
            const int32_t yl = ym + int32_t(rng.below(120 * 4));
            auto xv = [&] { return int32_t((rng.below(width + 40) - 20) << 16) | int32_t(rng.below(65536)); };
            auto dxv = [&] { return int32_t(rng.below(8 << 16)) - (4 << 16); };
            c.push_back(op(o) | uint64_t(rng.below(2)) << 55 | uint64_t(rng.below(8)) << 51 | uint64_t(rng.below(8)) << 48 | uint64_t(uint32_t(yl) & 0x3FFF) << 32 |
                        uint64_t(uint32_t(ym) & 0x3FFF) << 16 | (uint32_t(yh) & 0x3FFF));
            for (int e = 0; e < 3; ++e) c.push_back(uint64_t(uint32_t(xv())) << 32 | uint32_t(dxv()));
            if (shade) {
                // Inteiros das cores, das derivadas, fracoes, depois DdE e DdY.
                auto ints = [&](uint32_t range, int32_t off) {
                    uint64_t w = 0;
                    for (int i = 0; i < 4; ++i) w = (w << 16) | (uint16_t(int32_t(rng.below(range)) + off));
                    return w;
                };
                c.push_back(ints(256, 0));
                c.push_back(ints(9, -4));
                c.push_back(rng.next());
                c.push_back(ints(9, -4));
                c.push_back(rng.next());
                c.push_back(ints(9, -4));
                c.push_back(rng.next());
                c.push_back(rng.next());
            }
            if (tex && rng.chance(50)) {
                for (int i = 0; i < 8; ++i) c.push_back(rng.next());
            } else if (tex) {
                // Coeficientes moderados (s, t e w inteiros pequenos, w
                // positivo, derivadas pequenas), para o LOD nao saturar.
                auto q = [](int32_t a, int32_t b, int32_t cc) {
                    return uint64_t(uint16_t(a)) << 48 | uint64_t(uint16_t(b)) << 32 | uint64_t(uint16_t(cc)) << 16;
                };
                auto sm = [&](int32_t r) { return int32_t(rng.below(uint32_t(2 * r + 1))) - r; };
                c.push_back(q(sm(512), sm(512), 0x100 + int32_t(rng.below(0x7000))));
                c.push_back(q(sm(16), sm(16), sm(64)));
                c.push_back(rng.next());
                c.push_back(rng.next());
                c.push_back(q(sm(16), sm(16), sm(64)));
                c.push_back(q(sm(16), sm(16), sm(64)));
                c.push_back(rng.next());
                c.push_back(rng.next());
            }
            if (zb) {
                c.push_back(uint64_t(rng.next() & 0x7FFFFFFF) << 32 | (uint32_t(rng.next()) & 0x0003FFFF));
                c.push_back(uint64_t(uint32_t(rng.next()) & 0x0003FFFF) << 32 | (uint32_t(rng.next()) & 0x0003FFFF));
            }
        } else {
            const uint32_t x0 = rng.below(width * 4), y0 = rng.below(240 * 4);
            const uint32_t x1 = x0 + rng.below(160 * 4), y1 = y0 + rng.below(100 * 4);
            const uint64_t xy = uint64_t(x1 & 0xFFF) << 44 | uint64_t(y1 & 0xFFF) << 32 | uint64_t(x0) << 12 | y0;
            if (kind < 9) {
                c.push_back(op(0x36) | xy);
            } else {
                c.push_back(op(rng.chance(50) ? 0x24 : 0x25) | xy | uint64_t(rng.below(8)) << 24);
                c.push_back(rng.next());
            }
        }
    }
    c.push_back(op(0x29));  // SYNC_FULL
    return c;
}

struct Side {
    std::vector<uint8_t, PageAlloc<uint8_t>> mem;
    uint8_t dmem[4096] = {};
    Rdp rdp;
    DpRegs regs;
    void run(const std::vector<uint64_t>& list) {
        for (size_t i = 0; i < list.size(); ++i)
            for (int b = 0; b < 8; ++b) mem[kList + i * 8 + size_t(b)] = uint8_t(list[i] >> (56 - 8 * b));
        rdp.write_start(regs, kList);
        rdp.write_end(regs, kList + uint32_t(list.size() * 8));
    }
};

} // namespace

int main(int argc, char** argv) {
    const bool threads = argc > 1 && std::strcmp(argv[1], "threads") == 0;
    const bool batches = argc > 1 && std::strcmp(argv[1], "lotes") == 0;
    if (threads || batches) {
        --argc;
        ++argv;
    }
    const int lists = argc > 1 ? std::atoi(argv[1]) : 3000;
    const uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0x5EED1234ull;
    auto sw = std::make_unique<Side>();
    auto gpu = std::make_unique<Side>();
    for (Side* sd : {sw.get(), gpu.get()}) {
        sd->mem.assign(kRdramSize, 0);
        sd->rdp.bind(sd->mem.data(), kRdramSize, sd->dmem, PageAlloc<uint8_t>::capacity_bytes(kRdramSize));
    }
    std::string info;
    if (threads) {
        gpu->rdp.set_threads(5);
    } else if (!gpu->rdp.set_gpu(true, &info)) {
        std::printf("sem GPU (%s): pulado\n", info.c_str());
        return 77;
    } else {
        std::printf("GPU: %s\n", info.c_str());
        if (batches) gpu->rdp.gpu()->set_flush_every(37);
    }
    Rng init{seed ^ 0x9E3779B97F4A7C15ull};
    for (uint32_t i = 0; i < kRdramSize; ++i) sw->mem[i] = gpu->mem[i] = uint8_t(init.next());

    Rng rng{seed};
    for (int n = 0; n < lists; ++n) {
        const auto list = make_list(rng);
        sw->run(list);
        gpu->run(list);
        const bool mem_ok = std::memcmp(sw->mem.data(), gpu->mem.data(), kList) == 0;
        const bool hid_ok = std::memcmp(sw->rdp.hidden(), gpu->rdp.hidden(), kRdramSize / 2) == 0;
        const bool noise_ok = sw->rdp.s.noise == gpu->rdp.s.noise;
        const bool comb_ok = std::memcmp(sw->rdp.s.comb, gpu->rdp.s.comb, sizeof sw->rdp.s.comb) == 0;
        const bool tmem_ok = std::memcmp(sw->rdp.s.tmem, gpu->rdp.s.tmem, sizeof sw->rdp.s.tmem) == 0;
        if (!mem_ok || !hid_ok || !noise_ok || !comb_ok || !tmem_ok) {
            uint32_t at = 0;
            while (at < kList && sw->mem[at] == gpu->mem[at]) ++at;
            std::printf("lista %d: diferente (rdram %s em 0x%X, ocultos %s, ruido %s, combined %s, tmem %s)\n", n, mem_ok ? "ok" : "DIF", at,
                        hid_ok ? "ok" : "DIF", noise_ok ? "ok" : "DIF", comb_ok ? "ok" : "DIF", tmem_ok ? "ok" : "DIF");
            if (std::getenv("RDPGPU_DUMP")) {
                std::printf("comb sw %d %d %d %d gpu %d %d %d %d\n", sw->rdp.s.comb[0], sw->rdp.s.comb[1], sw->rdp.s.comb[2],
                            sw->rdp.s.comb[3], gpu->rdp.s.comb[0], gpu->rdp.s.comb[1], gpu->rdp.s.comb[2], gpu->rdp.s.comb[3]);
                for (uint64_t w : list) std::printf("%016llX\n", (unsigned long long)w);
            }
            return 1;
        }
    }
    if (threads) {
        std::printf("%d listas iguais com %u threads auxiliares\n", lists, gpu->rdp.threads());
        return 0;
    }
    const RdpGpu* g = gpu->rdp.gpu();
    std::printf("%d listas iguais; itens na GPU %llu em %llu envios\n", lists, (unsigned long long)g->items_total(),
                (unsigned long long)g->submits_total());
    return 0;
}
