// JIT da CPU contra o interpretador nas contas da FPU (ADD, SUB e MUL em
// precisao simples e dupla): um programa MIPS percorre uma tabela de pares,
// cada um com um FCR31 sorteado (modo de arredondamento, excecao de inexato,
// FS), e grava o resultado e o FCR31 depois de cada conta. As entradas puxam
// para os casos de borda dos caminhos nativos: expoentes perto de 24 de
// distancia, expoentes muito distantes, resultados perto do menor normal e
// do estouro, zeros, cancelamento, NaN, infinito e denormais (com o tratador
// de excecao pulando a instrucao). A dupla roda com FR ligado e desligado
// (com FR = 0 a origem fs ignora o bit baixo). A RAM, os registros, o FCR31
// e os ciclos (o Count e gravado depois de cada conta) tem de sair iguais.
//
// Uso: test_pandora_cpu_fpu [pares] [semente]
#include "cores/pandora/cpu.hpp"

#include <algorithm>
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
    void put64(uint32_t a, uint64_t v) {
        put32(a, uint32_t(v >> 32));
        put32(a + 4, uint32_t(v));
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

// Formato: bits do expoente e da mantissa (simples 8 e 23, dupla 11 e 52).
struct Fmt {
    bool dbl;
    uint32_t ebits() const { return dbl ? 11 : 8; }
    uint32_t mbits() const { return dbl ? 52 : 23; }
    int32_t bias() const { return dbl ? 1023 : 127; }
    uint32_t emax() const { return (1u << ebits()) - 2; }  // maior expoente normal
    uint64_t make(uint64_t sign, uint64_t exp, uint64_t mant) const {
        const uint64_t mmask = (1ull << mbits()) - 1, emask = (1ull << ebits()) - 1;
        return (sign << (ebits() + mbits())) | ((exp & emask) << mbits()) | (mant & mmask);
    }
};

// Programa: para cada par, FCR31 <- tabela; contas; grava resultados e FCR31.
// Entrada da tabela: a, b (4 ou 8 bytes cada) e o FCR31 (8 bytes com folga).
std::vector<uint32_t> program(uint32_t pairs, const Fmt& f) {
    auto I = [](uint32_t op, uint32_t rs, uint32_t rt, uint32_t imm) { return (op << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF); };
    auto ctc1 = [](uint32_t rt) { return 0x44C00000u | (rt << 16) | (31u << 11); };
    auto cfc1 = [](uint32_t rt) { return 0x44400000u | (rt << 16) | (31u << 11); };
    const uint32_t fmt = f.dbl ? 0x11 : 0x10;
    auto fop = [&](uint32_t fn, uint32_t fd, uint32_t fs, uint32_t ft) { return 0x44000000u | (fmt << 21) | (ft << 16) | (fs << 11) | (fd << 6) | fn; };
    const uint32_t w = f.dbl ? 8 : 4, entry = 2 * w + 8;
    const uint32_t ld = f.dbl ? 0x35 : 0x31, sd = f.dbl ? 0x3D : 0x39;
    // Contas: (fn, fd, fs, ft). A ultima usa fs impar (com FR = 0 le o par).
    const uint32_t ops[4][4] = {{0, 4, 0, 2}, {1, 6, 0, 2}, {2, 8, 0, 2}, {2, 10, 1, 2}};
    std::vector<uint32_t> p;
    p.push_back(I(0x0F, 0, 4, 0x8000 | (kTable >> 16)));  // lui r4, tabela
    p.push_back(I(0x0F, 0, 5, 0x8000 | (kOut >> 16)));    // lui r5, saida
    p.push_back(I(0x0F, 0, 6, pairs >> 16));
    p.push_back(I(0x0D, 6, 6, pairs & 0xFFFF));            // r6 = pares
    const uint32_t loop = uint32_t(p.size());
    p.push_back(I(0x23, 4, 7, 2 * w));  // lw r7, fcr31
    p.push_back(I(ld, 4, 0, 0));        // f0 = a
    p.push_back(I(ld, 4, 2, w));        // f2 = b
    for (uint32_t k = 0; k < 4; ++k) {
        p.push_back(ctc1(7));
        p.push_back(fop(ops[k][0], ops[k][1], ops[k][2], ops[k][3]));
        p.push_back(cfc1(8));
        p.push_back(I(sd, 5, ops[k][1], 16 * k));     // resultado
        p.push_back(I(0x2B, 5, 8, 16 * k + 8));       // sw r8 (FCR31)
        p.push_back(0x40094800u);                      // mfc0 r9, Count: o tempo de cada conta
        p.push_back(I(0x2B, 5, 9, 16 * k + 12));      // sw r9
    }
    p.push_back(I(0x09, 4, 4, entry));          // proxima entrada
    p.push_back(I(0x09, 6, 6, 0xFFFF));         // addiu r6, r6, -1
    p.push_back(I(0x05, 6, 0, loop - uint32_t(p.size()) - 1));  // bne r6, zero, loop
    p.push_back(I(0x09, 5, 5, 64));             // proxima saida (delay slot)
    const uint32_t end = kCode + 4 * uint32_t(p.size());
    p.push_back(0x08000000u | ((0x80000000u | end) >> 2 & 0x3FFFFFF));  // j end
    p.push_back(0);
    return p;
}

// Tratador geral (0x80000180): conta a excecao (por kseg1, direto na RAM) e
// pula a instrucao.
std::vector<uint32_t> handler() {
    return {
        0x401A7000u,                              // mfc0 k0, EPC
        0x275A0004u,                              // addiu k0, k0, 4
        0x409A7000u,                              // mtc0 k0, EPC
        0x3C1B0000u | (0xA000 | (kTraps >> 16)),  // lui k1, contador
        0x8F790000u,                              // lw t9, 0(k1)
        0x27390001u,                              // addiu t9, t9, 1
        0xAF790000u,                              // sw t9, 0(k1)
        0x00000000u,
        0x42000018u,                              // eret
    };
}

uint64_t pick(Rng& rng, const Fmt& f, uint64_t& b) {
    const uint64_t sa = rng.below(2), sb = rng.below(2);
    const uint64_t ma = rng.next(), mb = rng.next();
    const uint32_t emax = f.emax(), m = f.mbits();
    const uint64_t short_mask = ((1ull << m) - 1) & ~((1ull << (m - 7)) - 1);  // 7 bits de mantissa
    const uint64_t mid_mask = ((1ull << m) - 1) & ~0xFFull;
    uint32_t ea = 1 + rng.below(emax), eb;
    auto clamp = [&](int64_t e) { return uint32_t(std::min<int64_t>(emax, std::max<int64_t>(1, e))); };
    switch (rng.below(13)) {
    case 0: b = rng.next(); return rng.next();  // qualquer coisa
    case 1: b = f.make(sb, 0, 0); return f.make(sa, ea, ma);  // zero
    case 2: b = f.make(sb, ea, mb); return f.make(sa, 0, rng.below(4) ? 0 : ma);  // zero ou denormal
    case 3:  // cancelamento e quase cancelamento
        b = f.make(sa ^ 1, ea, ma ^ rng.below(4));
        return f.make(sa, ea, ma);
    case 4: case 5: {  // produto perto do menor normal (expoente 0 a 5)
        const int32_t target = int32_t(rng.below(6));
        ea = 20 + rng.below(emax - 40);
        eb = clamp(target + f.bias() - int32_t(ea));
        b = f.make(sb, eb, mb);
        return f.make(sa, ea, ma);
    }
    case 6: {  // produto perto do estouro
        const int32_t target = int32_t(emax) - 4 + int32_t(rng.below(6));
        ea = uint32_t(f.bias()) + 1 + rng.below(uint32_t(f.bias()) - 1);
        eb = clamp(target + f.bias() - int32_t(ea));
        b = f.make(sb, eb, mb);
        return f.make(sa, ea, ma);
    }
    case 7:  // somas perto do menor normal
        ea = 1 + rng.below(4);
        b = f.make(sb, 1 + rng.below(4), mb);
        return f.make(sa, ea, ma);
    case 8:  // somas perto do estouro
        b = f.make(sb, emax - 2 + rng.below(3), mb);
        return f.make(sa, emax - 2 + rng.below(3), ma);
    case 9:  // mantissas curtas (somas e produtos exatos)
        b = f.make(sb, uint32_t(f.bias()) - 27 + rng.below(56), mb & short_mask);
        return f.make(sa, uint32_t(f.bias()) - 27 + rng.below(56), ma & short_mask);
    case 10: {  // expoentes muito distantes (o menor some da soma)
        const uint32_t d = m + 2 + rng.below(3 * m);
        ea = uint32_t(f.bias()) - 7 + rng.below(uint32_t(f.bias()));
        b = f.make(sb, ea > d ? ea - d : 1, mb);
        return f.make(sa, ea, ma);
    }
    default: {  // expoentes a ate m + 7 de distancia
        const int32_t d = int32_t(rng.below(2 * m + 15)) - int32_t(m + 7);
        eb = clamp(int64_t(ea) + d);
        b = f.make(sb, eb, rng.below(3) ? mb : mb & mid_mask);
        return f.make(sa, ea, ma);
    }
    }
}

struct Side {
    Bus bus;
    std::unique_ptr<Cpu> cpu;
    uint32_t intr = 0, mask = 0;
    uint64_t cycles = 0;
};

bool run(const char* name, const Fmt& f, bool fr, uint32_t pairs, uint64_t seed) {
    const uint32_t w = f.dbl ? 8 : 4, entry = 2 * w + 8;
    if (uint64_t(entry) * pairs > kOut - kTable || 64ull * pairs > kTraps - kOut) {
        std::printf("pares demais\n");
        return false;
    }
    Side sides[2];
    Rng rng{seed};
    const auto prog = program(pairs, f), hnd = handler();
    for (Side& sd : sides) {
        for (size_t i = 0; i < prog.size(); ++i) sd.bus.put32(kCode + 4 * uint32_t(i), prog[i]);
        for (size_t i = 0; i < hnd.size(); ++i) sd.bus.put32(0x180 + 4 * uint32_t(i), hnd[i]);
    }
    for (uint32_t i = 0; i < pairs; ++i) {
        uint64_t b;
        const uint64_t a = pick(rng, f, b);
        uint32_t fcr = rng.below(10) < 6 ? 0 : rng.below(4);
        if (rng.below(5) == 0) fcr |= 0x80;        // excecao de inexato
        if (rng.below(10) == 0) fcr |= 0x1000000;  // FS
        for (Side& sd : sides) {
            const uint32_t at = kTable + entry * i;
            if (f.dbl) {
                sd.bus.put64(at, a);
                sd.bus.put64(at + 8, b);
            } else {
                sd.bus.put32(at, uint32_t(a));
                sd.bus.put32(at + 4, uint32_t(b));
            }
            sd.bus.put32(at + 2 * w, fcr);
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
        s.status = 0x20000000 | (fr ? 0x04000000 : 0);  // CU1, FR, kernel, sem BEV/ERL/EXL
        for (int r = 0; r < 32; ++r) s.fpr[r] = 0x3FF0000000000000ull + uint64_t(r);  // registros que so a conta com fs impar le
        s.pc = 0xFFFFFFFF80000000ull | kCode;
        s.npc = s.pc + 4;
    }
    // As duas CPUs andam ate as mesmas metas de ciclos (Cpu::run pode voltar
    // antes do orcamento; e chamado de novo com o que falta, como no nucleo),
    // ate as duas estarem no laco do fim (no desvio ou no delay slot dele).
    auto at_end = [&](const Side& sd) { return sd.cpu->s.pc == end || sd.cpu->s.pc == end + 4; };
    Rng br{seed ^ 0xB0D6E7ull};
    uint64_t target = 0;
    for (uint64_t guard = 0; !at_end(sides[0]) || !at_end(sides[1]); ++guard) {
        if (guard > 50000000) {
            std::printf("%s: nao terminou (pc %llX x %llX)\n", name, (unsigned long long)sides[0].cpu->s.pc,
                        (unsigned long long)sides[1].cpu->s.pc);
            return false;
        }
        target += 1 + br.below(400);
        for (Side& sd : sides) {
            sd.cpu->new_frame();
            while (sd.cycles < target) sd.cycles += sd.cpu->run(uint32_t(target - sd.cycles));
        }
    }
    const CpuState &a = sides[0].cpu->s, &b = sides[1].cpu->s;
    const bool ram_ok = sides[0].bus.ram == sides[1].bus.ram;
    const bool regs_ok = a.pc == b.pc && std::memcmp(a.gpr, b.gpr, sizeof a.gpr) == 0 && std::memcmp(a.fpr, b.fpr, sizeof a.fpr) == 0 &&
                         a.fcr31 == b.fcr31 && a.hi == b.hi && a.lo == b.lo;
    const bool cyc_ok = sides[0].cycles == sides[1].cycles && a.count == b.count;
    const uint32_t traps = uint32_t(sides[1].bus.phys_read(kTraps, 4));
    if (!ram_ok || !regs_ok || !cyc_ok) {
        uint32_t at = 0;
        while (at < kRam && sides[0].bus.ram[at] == sides[1].bus.ram[at]) ++at;
        std::printf("%s: diferente: ram %s (0x%X), registros %s, ciclos %s (%llu x %llu)\n", name, ram_ok ? "ok" : "DIF", at,
                    regs_ok ? "ok" : "DIF", cyc_ok ? "ok" : "DIF", (unsigned long long)sides[0].cycles, (unsigned long long)sides[1].cycles);
        if (!ram_ok && at >= kOut && at < kTraps) {
            const uint32_t i = (at - kOut) / 64, t = kTable + entry * i;
            std::printf("par %u: a %llX b %llX fcr31 %08X\n", i, (unsigned long long)sides[1].bus.phys_read(t, int(w)),
                        (unsigned long long)sides[1].bus.phys_read(t + w, int(w)), uint32_t(sides[1].bus.phys_read(t + 2 * w, 4)));
        }
        return false;
    }
    std::printf("%s: %u pares iguais (%u excecoes, %llu ciclos)\n", name, pairs, traps, (unsigned long long)sides[0].cycles);
    return true;
}

} // namespace

int main(int argc, char** argv) {
    const uint32_t pairs = argc > 1 ? uint32_t(std::atoi(argv[1])) : 40000;
    const uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0xF10A7ull;
    bool ok = run("simples", Fmt{false}, true, pairs, seed);
    ok = run("dupla FR=1", Fmt{true}, true, pairs, seed ^ 0xD0ull) && ok;
    ok = run("dupla FR=0", Fmt{true}, false, pairs, seed ^ 0xD1ull) && ok;
    return ok ? 0 : 1;
}
