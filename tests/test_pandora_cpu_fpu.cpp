// JIT da CPU contra o interpretador nas contas da FPU (ADD.S, SUB.S e
// MUL.S): um programa MIPS percorre uma tabela de pares de floats, cada um
// com um FCR31 sorteado (modo de arredondamento, excecao de inexato, FS), e
// grava o resultado e o FCR31 depois de cada conta. As entradas puxam para os
// casos de borda do caminho rapido: expoentes perto de 24 de distancia,
// expoentes muito distantes, resultados perto do menor normal e do estouro, zeros, cancelamento, NaN,
// infinito e denormais (com o tratador de excecao pulando a instrucao). A
// RAM, os registros, o FCR31 e os ciclos tem de sair iguais.
//
// Uso: test_pandora_cpu_fpu [pares] [semente]
#include "cores/pandora/cpu.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace playtendo::pandora;

namespace {

constexpr uint32_t kRam = 8u << 20;
constexpr uint32_t kCode = 0x1000, kTable = 0x100000, kOut = 0x400000, kTraps = 0x7F0000;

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

uint32_t fbits(uint32_t sign, uint32_t exp, uint32_t mant) { return (sign << 31) | ((exp & 0xFF) << 23) | (mant & 0x7FFFFF); }

// Programa: para cada par, FCR31 <- tabela; conta; grava resultado e FCR31.
std::vector<uint32_t> program(uint32_t pairs) {
    auto I = [](uint32_t op, uint32_t rs, uint32_t rt, uint32_t imm) { return (op << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF); };
    auto ctc1 = [](uint32_t rt) { return 0x44C00000u | (rt << 16) | (31u << 11); };
    auto cfc1 = [](uint32_t rt) { return 0x44400000u | (rt << 16) | (31u << 11); };
    auto fop = [](uint32_t fn, uint32_t fd, uint32_t fs, uint32_t ft) { return 0x46000000u | (ft << 16) | (fs << 11) | (fd << 6) | fn; };
    std::vector<uint32_t> p;
    p.push_back(I(0x0F, 0, 4, 0x8000 | (kTable >> 16)));  // lui r4, tabela
    p.push_back(I(0x0F, 0, 5, 0x8000 | (kOut >> 16)));    // lui r5, saida
    p.push_back(I(0x0F, 0, 6, pairs >> 16));
    p.push_back(I(0x0D, 6, 6, pairs & 0xFFFF));            // r6 = pares
    const uint32_t loop = uint32_t(p.size());
    p.push_back(I(0x23, 4, 7, 8));  // lw r7, 8(r4)
    p.push_back(I(0x31, 4, 0, 0));  // lwc1 f0, 0(r4)
    p.push_back(I(0x31, 4, 2, 4));  // lwc1 f2, 4(r4)
    for (uint32_t fn = 0; fn < 3; ++fn) {
        const uint32_t fd = 4 + 2 * fn;
        p.push_back(ctc1(7));
        p.push_back(fop(fn, fd, 0, 2));
        p.push_back(cfc1(8));
        p.push_back(I(0x39, 5, fd, 8 * fn));      // swc1 fd
        p.push_back(I(0x2B, 5, 8, 8 * fn + 4));   // sw r8
    }
    p.push_back(I(0x09, 4, 4, 12));             // addiu r4, r4, 12
    p.push_back(I(0x09, 6, 6, 0xFFFF));         // addiu r6, r6, -1
    p.push_back(I(0x05, 6, 0, loop - uint32_t(p.size()) - 1));  // bne r6, zero, loop
    p.push_back(I(0x09, 5, 5, 24));             // addiu r5, r5, 24 (delay slot)
    const uint32_t end = kCode + 4 * uint32_t(p.size());
    p.push_back(0x08000000u | ((0x80000000u | end) >> 2 & 0x3FFFFFF));  // j end
    p.push_back(0);
    return p;
}

// Tratador geral (0x80000180): conta a excecao e pula a instrucao.
std::vector<uint32_t> handler() {
    return {
        0x401A7000u,                         // mfc0 k0, EPC
        0x275A0004u,                         // addiu k0, k0, 4
        0x409A7000u,                         // mtc0 k0, EPC
        0x3C1B0000u | (0x8000 | (kTraps >> 16)),  // lui k1, contador
        0x8F790000u,                         // lw t9, 0(k1)
        0x27390001u,                         // addiu t9, t9, 1
        0xAF790000u,                         // sw t9, 0(k1)
        0x00000000u,
        0x42000018u,                         // eret
    };
}

uint32_t pick(Rng& rng, uint32_t& b) {
    const uint32_t sa = rng.below(2), sb = rng.below(2);
    const uint32_t ma = uint32_t(rng.next()), mb = uint32_t(rng.next());
    uint32_t ea = 1 + rng.below(254), eb;
    switch (rng.below(13)) {
    case 0: b = uint32_t(rng.next()); return uint32_t(rng.next());  // qualquer coisa
    case 1: b = fbits(sb, 0, 0); return fbits(sa, ea, ma);          // zero
    case 2: b = fbits(sb, ea, mb); return fbits(sa, 0, rng.below(4) ? 0 : ma);  // zero ou denormal
    case 3:  // cancelamento e quase cancelamento
        b = fbits(sa ^ 1, ea, ma ^ rng.below(4));
        return fbits(sa, ea, ma);
    case 4: case 5: {  // produto perto do menor normal (expoente 0 a 4)
        const uint32_t target = rng.below(6);
        ea = 20 + rng.below(200);
        eb = uint32_t(int32_t(target) + 127 - int32_t(ea));
        b = fbits(sb, eb, mb);
        return fbits(sa, ea, ma);
    }
    case 6: {  // produto perto do estouro
        const uint32_t target = 250 + rng.below(6);
        ea = 128 + rng.below(126);
        eb = target + 127 - ea;
        b = fbits(sb, eb, mb);
        return fbits(sa, ea, ma);
    }
    case 7:  // somas perto do menor normal
        ea = 1 + rng.below(4);
        b = fbits(sb, 1 + rng.below(4), mb);
        return fbits(sa, ea, ma);
    case 8:  // somas perto do estouro
        b = fbits(sb, 252 + rng.below(3), mb);
        return fbits(sa, 252 + rng.below(3), ma);
    case 10: {  // expoentes muito distantes (o menor some da soma em double)
        const uint32_t d = 25 + rng.below(80);
        ea = 120 + rng.below(130);
        b = fbits(sb, ea > d ? ea - d : 1, mb);
        return fbits(sa, ea, ma);
    }
    case 9:  // mantissas curtas (somas e produtos exatos)
        b = fbits(sb, 100 + rng.below(56), mb & 0x7F0000);
        return fbits(sa, 100 + rng.below(56), ma & 0x7F0000);
    default: {  // expoentes a ate 30 de distancia
        const int32_t d = int32_t(rng.below(61)) - 30;
        eb = uint32_t(std::min(254, std::max(1, int32_t(ea) + d)));
        b = fbits(sb, eb, rng.below(3) ? mb : mb & 0x7FFF00);
        return fbits(sa, ea, ma);
    }
    }
}

struct Side {
    Bus bus;
    std::unique_ptr<Cpu> cpu;
    uint32_t intr = 0, mask = 0;
    uint64_t cycles = 0;
};

} // namespace

int main(int argc, char** argv) {
    const uint32_t pairs = argc > 1 ? uint32_t(std::atoi(argv[1])) : 40000;
    const uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0xF10A7ull;
    if (12ull * pairs > kOut - kTable || 24ull * pairs > kTraps - kOut) {
        std::printf("pares demais\n");
        return 2;
    }
    Side sides[2];
    Rng rng{seed};
    const auto prog = program(pairs), hnd = handler();
    for (Side& sd : sides) {
        for (size_t i = 0; i < prog.size(); ++i) sd.bus.put32(kCode + 4 * uint32_t(i), prog[i]);
        for (size_t i = 0; i < hnd.size(); ++i) sd.bus.put32(0x180 + 4 * uint32_t(i), hnd[i]);
    }
    for (uint32_t i = 0; i < pairs; ++i) {
        uint32_t b;
        const uint32_t a = pick(rng, b);
        uint32_t fcr = rng.below(10) < 6 ? 0 : rng.below(4);
        if (rng.below(5) == 0) fcr |= 0x80;        // excecao de inexato
        if (rng.below(10) == 0) fcr |= 0x1000000;  // FS
        for (Side& sd : sides) {
            sd.bus.put32(kTable + 12 * i, a);
            sd.bus.put32(kTable + 12 * i + 4, b);
            sd.bus.put32(kTable + 12 * i + 8, fcr);
        }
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
    }
    // Mesmas fatias nos dois lados.
    Rng br{seed ^ 0xB0D6E7ull};
    for (uint64_t guard = 0; sides[0].cpu->s.pc != end || sides[1].cpu->s.pc != end; ++guard) {
        if (guard > 50000000) {
            std::printf("nao terminou (pc %llX x %llX)\n", (unsigned long long)sides[0].cpu->s.pc, (unsigned long long)sides[1].cpu->s.pc);
            return 1;
        }
        const uint32_t budget = 1 + br.below(400);
        for (Side& sd : sides) {
            if (sd.cpu->s.pc != end) {
                sd.cpu->new_frame();
                sd.cycles += sd.cpu->run(budget);
            }
        }
    }
    const CpuState &a = sides[0].cpu->s, &b = sides[1].cpu->s;
    const bool ram_ok = sides[0].bus.ram == sides[1].bus.ram;
    const bool regs_ok = std::memcmp(a.gpr, b.gpr, sizeof a.gpr) == 0 && std::memcmp(a.fpr, b.fpr, sizeof a.fpr) == 0 &&
                         a.fcr31 == b.fcr31 && a.hi == b.hi && a.lo == b.lo;
    const bool cyc_ok = sides[0].cycles == sides[1].cycles && a.count == b.count;
    uint32_t traps = 0;
    for (int i = 0; i < 4; ++i) traps = (traps << 8) | sides[1].bus.ram[kTraps + uint32_t(i)];
    if (!ram_ok || !regs_ok || !cyc_ok) {
        uint32_t at = 0;
        while (at < kRam && sides[0].bus.ram[at] == sides[1].bus.ram[at]) ++at;
        std::printf("diferente: ram %s (0x%X), registros %s, ciclos %s (%llu x %llu)\n", ram_ok ? "ok" : "DIF", at, regs_ok ? "ok" : "DIF",
                    cyc_ok ? "ok" : "DIF", (unsigned long long)sides[0].cycles, (unsigned long long)sides[1].cycles);
        if (!ram_ok && at >= kOut && at < kTraps) {
            const uint32_t i = (at - kOut) / 24;
            std::printf("par %u: a %08X b %08X fcr31 %08X\n", i, uint32_t(sides[1].bus.phys_read(kTable + 12 * i, 4)),
                        uint32_t(sides[1].bus.phys_read(kTable + 12 * i + 4, 4)), uint32_t(sides[1].bus.phys_read(kTable + 12 * i + 8, 4)));
        }
        return 1;
    }
    std::printf("%u pares iguais (%u excecoes, %llu ciclos)\n", pairs, traps, (unsigned long long)sides[0].cycles);
    return 0;
}
