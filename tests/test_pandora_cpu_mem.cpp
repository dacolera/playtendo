// JIT da CPU contra o interpretador nos loads e stores: um programa MIPS
// sorteado (codigo corrido, em blocos) le e escreve com todos os tamanhos em
// quatro paginas que disputam as mesmas linhas do cache de dados, por kseg0
// (com cache: acertos, falhas, linhas sujas que voltam para a RDRAM) e por
// kseg1 (sem cache, lendo e escrevendo a RDRAM por baixo do cache). A RAM,
// os registros, os ciclos e o cache de dados inteiro (etiquetas, sujas e
// dados) tem de sair iguais.
//
// Uso: test_pandora_cpu_mem [instrucoes] [semente]
#include "cores/pandora/cpu.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace playtendo::pandora;

namespace {

constexpr uint32_t kRam = 8u << 20;
constexpr uint32_t kCode = 0x1000, kData = 0x200000;

struct Bus : CpuBus {
    std::vector<uint8_t> ram = std::vector<uint8_t>(kRam, 0);
    uint64_t phys_read(uint32_t a, int size) override {
        uint64_t v = 0;
        for (int i = 0; i < size; ++i) v = (v << 8) | (a + uint32_t(i) < kRam ? ram[a + uint32_t(i)] : 0);
        return v;
    }
    void phys_write(uint32_t a, uint64_t v, int size) override {
        for (int i = size - 1; i >= 0; --i, v >>= 8)
            if (a + uint32_t(i) < kRam) ram[a + uint32_t(i)] = uint8_t(v);
    }
    bool rcp_irq() const override { return false; }
    void put32(uint32_t a, uint32_t v) {
        for (int i = 3; i >= 0; --i, v >>= 8) ram[a + uint32_t(i)] = uint8_t(v);
    }
};

struct Rng {
    uint64_t x;
    uint64_t next() {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        return x;
    }
    uint32_t below(uint32_t n) { return uint32_t(next() % n); }
};

std::vector<uint32_t> program(uint32_t count, Rng& rng) {
    auto I = [](uint32_t op, uint32_t rs, uint32_t rt, uint32_t imm) { return (op << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF); };
    std::vector<uint32_t> p;
    // r4 = kseg0 dos dados, r5 = kseg1 dos mesmos dados.
    p.push_back(I(0x0F, 0, 4, 0x8000 | (kData >> 16)));
    p.push_back(I(0x0F, 0, 5, 0xA000 | (kData >> 16)));
    // Valores para os stores (r8 a r15).
    for (uint32_t r = 8; r < 16; ++r) {
        p.push_back(I(0x0F, 0, r, rng.below(0x10000)));
        p.push_back(I(0x0D, r, r, rng.below(0x10000)));
        if (rng.below(2)) p.push_back((r << 16) | (r << 11) | (uint32_t(rng.below(32)) << 6) | 0x3C);  // DSLL32
    }
    static constexpr uint32_t loads[] = {0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x37};
    static constexpr uint32_t stores[] = {0x28, 0x29, 0x2B, 0x3F};
    for (uint32_t n = 0; n < count; ++n) {
        const bool store = rng.below(5) < 2;
        const uint32_t kind = store ? stores[rng.below(4)] : loads[rng.below(7)];
        const uint32_t size = kind == 0x20 || kind == 0x24 || kind == 0x28 ? 1
                              : kind == 0x21 || kind == 0x25 || kind == 0x29 ? 2
                              : kind == 0x37 || kind == 0x3F ? 8 : 4;
        // Quatro paginas de 8 KB (o tamanho do cache): mesma linha, etiquetas
        // diferentes. Um pedaco pequeno de cada uma concentra as colisoes.
        const uint32_t page = rng.below(4), line = rng.below(rng.below(4) ? 24 : 512);
        const uint32_t off = (page << 13) + (line << 4) + (rng.below(16) & ~(size - 1));
        const uint32_t base = rng.below(6) ? 4 : 5;
        const uint32_t rt = store ? 8 + rng.below(8) : 16 + rng.below(8);
        p.push_back(I(kind, base, rt, off));
        if (rng.below(8) == 0) p.push_back((16u + rng.below(8)) << 11 | (16u + rng.below(8)) << 16 | (16u + rng.below(8)) << 21 | 0x21);  // ADDU
        if (rng.below(64) == 0) {  // desvio curto para quebrar os blocos
            p.push_back(I(0x04, 0, 0, 1));  // beq zero, zero, +1
            p.push_back(0);
        }
    }
    const uint32_t end = kCode + 4 * uint32_t(p.size());
    p.push_back(0x08000000u | ((0x80000000u | end) >> 2 & 0x3FFFFFF));  // j end
    p.push_back(0);
    return p;
}

struct Side {
    Bus bus;
    std::unique_ptr<Cpu> cpu;
    uint32_t intr = 0, mask = 0;
    uint64_t cycles = 0;
};

} // namespace

int main(int argc, char** argv) {
    const uint32_t count = argc > 1 ? uint32_t(std::atoi(argv[1])) : 60000;
    const uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0xCAC4Eull;
    Rng rng{seed};
    const auto prog = program(count, rng);
    if (kCode + 4 * prog.size() > kData) {
        std::printf("instrucoes demais\n");
        return 2;
    }
    Side sides[2];
    std::vector<uint8_t> data(4 << 13);
    for (auto& b : data) b = uint8_t(rng.next());
    for (Side& sd : sides) {
        for (size_t i = 0; i < prog.size(); ++i) sd.bus.put32(kCode + 4 * uint32_t(i), prog[i]);
        std::memcpy(sd.bus.ram.data() + kData, data.data(), data.size());
    }
    const uint64_t end = 0xFFFFFFFF80000000ull | (kCode + 4 * uint64_t(prog.size() - 2));
    for (int k = 0; k < 2; ++k) {
        Side& sd = sides[k];
        sd.cpu = std::make_unique<Cpu>(sd.bus);
        sd.cpu->set_irq_regs(&sd.intr, &sd.mask);
        sd.cpu->set_fast_ram(sd.bus.ram.data(), kRam);
        sd.cpu->power_on();
        sd.cpu->set_jit_enabled(k == 0);
        CpuState& s = sd.cpu->s;
        s.status = 0x24000000;  // CU1, FR, kernel, sem BEV/ERL/EXL
        s.pc = 0xFFFFFFFF80000000ull | kCode;
        s.npc = s.pc + 4;
        // O cache de dados comeca com lixo valido e sujo em parte das
        // linhas, apontando para as paginas do teste.
        Rng cr{seed ^ 0xD47Aull};
        for (uint32_t i = 0; i < 512; ++i) {
            if (cr.below(2)) {
                s.dtag[i] = ((kData + (cr.below(4) << 13)) & ~0xFFFu) | 1;
                s.ddirty[i] = cr.below(2);
            }
            for (uint32_t b = 0; b < 16; ++b) s.ddata[i * 16 + b] = uint8_t(cr.next());
        }
    }
    Rng br{seed ^ 0xB0D6E7ull};
    for (uint64_t guard = 0; sides[0].cpu->s.pc != end || sides[1].cpu->s.pc != end; ++guard) {
        if (guard > 50000000) {
            std::printf("nao terminou\n");
            return 1;
        }
        const uint32_t budget = 1 + br.below(600);
        for (Side& sd : sides) {
            if (sd.cpu->s.pc != end) {
                sd.cpu->new_frame();
                sd.cycles += sd.cpu->run(budget);
            }
        }
    }
    const CpuState &a = sides[0].cpu->s, &b = sides[1].cpu->s;
    const bool ram_ok = sides[0].bus.ram == sides[1].bus.ram;
    const bool regs_ok = std::memcmp(a.gpr, b.gpr, sizeof a.gpr) == 0;
    const bool cache_ok = std::memcmp(a.dtag, b.dtag, sizeof a.dtag) == 0 && std::memcmp(a.ddirty, b.ddirty, sizeof a.ddirty) == 0 &&
                          std::memcmp(a.ddata, b.ddata, sizeof a.ddata) == 0;
    const bool cyc_ok = sides[0].cycles == sides[1].cycles && a.count == b.count;
    uint32_t dirty = 0;
    for (uint32_t i = 0; i < 512; ++i) dirty += (b.dtag[i] & 1) && b.ddirty[i];
    if (!ram_ok || !regs_ok || !cache_ok || !cyc_ok) {
        uint32_t at = 0;
        while (at < kRam && sides[0].bus.ram[at] == sides[1].bus.ram[at]) ++at;
        std::printf("diferente: ram %s (0x%X), registros %s, cache %s, ciclos %s (%llu x %llu)\n", ram_ok ? "ok" : "DIF", at,
                    regs_ok ? "ok" : "DIF", cache_ok ? "ok" : "DIF", cyc_ok ? "ok" : "DIF", (unsigned long long)sides[0].cycles,
                    (unsigned long long)sides[1].cycles);
        return 1;
    }
    std::printf("%u acessos iguais (%llu ciclos, %u linhas sujas no fim)\n", count, (unsigned long long)sides[0].cycles, dirty);
    return 0;
}
