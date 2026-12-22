// Imagem de cor de 4 e 8 bits nos modos de 1 e 2 ciclos (desenho em
// textura, como o Conker faz na abertura): 1 byte por pixel. Em 8 bits o
// byte par recebe o vermelho e o impar o verde; em 4 bits grava zero. Um
// retangulo com a cor da primitiva tem de mudar so os bytes dele, nos
// valores certos, e o resultado tem de ser o mesmo no RDP serial, com
// threads e na GPU (quando houver Vulkan).
//
// Uso: test_pandora_rdp_small_ci
#include "cores/pandora/page_alloc.hpp"
#include "cores/pandora/pandora_core.hpp"
#include "cores/pandora/rdp.hpp"

#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace playtendo::pandora;

namespace {

constexpr uint32_t kRdramSize = 4u << 20;
constexpr uint32_t kColor = 0x100000, kList = 0x380000, kArea = 0x8000;
constexpr uint32_t kWidth = 64, kRectW = 32, kRectH = 16;
constexpr uint8_t kFill = 0x5A, kRed = 0x40, kGreen = 0xC0;

uint64_t op(uint32_t o) { return uint64_t(o) << 56; }

std::vector<uint64_t> make_list(uint32_t size, uint32_t cycle) {
    std::vector<uint64_t> c;
    c.push_back(op(0x3F) | uint64_t(size) << 51 | uint64_t(kWidth - 1) << 32 | kColor);  // SET_COLOR_IMAGE
    c.push_back(op(0x2D) | uint64_t(kWidth * 4) << 12 | uint64_t(64 * 4));               // SET_SCISSOR
    // SET_OTHER_MODES: ciclo, sem dither (3 nos dois seletores), sem Z, sem
    // leitura da imagem, blender passando a cor do pixel.
    c.push_back(op(0x2F) | uint64_t(cycle) << 52 | 3ull << 38 | 3ull << 36);
    // SET_COMBINE: (0 - 0) * 0 + primitiva, na cor e no alfa, nos dois ciclos.
    const uint64_t comb = 15ull << 52 | 31ull << 47 | 7ull << 44 | 7ull << 41 | 15ull << 37 | 31ull << 32 | 15ull << 28 |
                          15ull << 24 | 7ull << 21 | 7ull << 18 | 3ull << 15 | 7ull << 12 | 3ull << 9 | 3ull << 6 | 7ull << 3 | 3ull;
    c.push_back(op(0x3C) | comb);
    c.push_back(op(0x3A) | (uint64_t(kRed) << 24 | uint64_t(kGreen) << 16 | 0xE0FFull));  // SET_PRIM_COLOR
    // FILL_RECTANGLE de (0,0) a (kRectW, kRectH) em 10.2.
    c.push_back(op(0x36) | uint64_t(kRectW * 4) << 44 | uint64_t(kRectH * 4) << 32);
    c.push_back(op(0x29));  // SYNC_FULL
    return c;
}

struct Side {
    std::vector<uint8_t, PageAlloc<uint8_t>> mem;
    uint8_t dmem[4096] = {};
    Rdp rdp;
    DpRegs regs;
    Side() {
        mem.assign(kRdramSize, 0);
        rdp.bind(mem.data(), kRdramSize, dmem, PageAlloc<uint8_t>::capacity_bytes(kRdramSize));
    }
    void run(const std::vector<uint64_t>& list) {
        std::memset(&mem[kColor], kFill, kArea);
        for (size_t i = 0; i < list.size(); ++i)
            for (int b = 0; b < 8; ++b) mem[kList + i * 8 + size_t(b)] = uint8_t(list[i] >> (56 - 8 * b));
        rdp.write_start(regs, kList);
        rdp.write_end(regs, kList + uint32_t(list.size() * 8));
        rdp.sync();
    }
};

// Confere a area da imagem de cor depois do retangulo.
bool check(const Side& sd, uint32_t size, uint32_t cycle) {
    uint32_t changed = 0;
    for (uint32_t o = 0; o < kArea; ++o) {
        const uint8_t v = sd.mem[kColor + o];
        const uint32_t x = o % kWidth, y = o / kWidth;
        const bool inside = x <= kRectW && y <= kRectH;
        if (v == kFill) continue;
        ++changed;
        const uint8_t want = size == 1 ? ((o & 1) ? kGreen : kRed) : 0;
        if (!inside || v != want) {
            std::printf("tamanho %u ciclo %u: byte %u (x %u y %u) = %02X, esperado %s\n", size, cycle, o, x, y, v,
                        inside ? (want ? (want == kRed ? "40" : "C0") : "00") : "sem mudanca");
            return false;
        }
    }
    // O retangulo cobre ao menos kRectW x kRectH - 1 pixels (a ultima linha
    // e a ultima coluna dependem do modo).
    if (changed < kRectW * (kRectH - 1)) {
        std::printf("tamanho %u ciclo %u: so %u bytes gravados\n", size, cycle, changed);
        return false;
    }
    return true;
}

} // namespace

int main() {
    auto serial = std::make_unique<Side>();
    auto threads = std::make_unique<Side>();
    threads->rdp.set_threads(5);
    auto gpu = std::make_unique<Side>();
    std::string info;
    const bool has_gpu = gpu->rdp.set_gpu(true, &info);
    std::printf("GPU: %s\n", has_gpu ? info.c_str() : "nao (so serial e threads)");
    int bad = 0;
    for (uint32_t size : {1u, 0u}) {
        for (uint32_t cycle : {0u, 1u}) {
            const auto list = make_list(size, cycle);
            serial->run(list);
            threads->run(list);
            if (!check(*serial, size, cycle)) ++bad;
            if (std::memcmp(&serial->mem[kColor], &threads->mem[kColor], kArea) != 0) {
                std::printf("tamanho %u ciclo %u: threads diferente do serial\n", size, cycle);
                ++bad;
            }
            if (has_gpu) {
                gpu->run(list);
                if (std::memcmp(&serial->mem[kColor], &gpu->mem[kColor], kArea) != 0) {
                    std::printf("tamanho %u ciclo %u: GPU diferente do serial\n", size, cycle);
                    ++bad;
                }
            }
        }
    }
    if (bad) {
        std::printf("%d falhas\n", bad);
        return 1;
    }
    std::printf("imagens de 4 e 8 bits em 1 e 2 ciclos: ok\n");
    return 0;
}
