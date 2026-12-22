// JIT da CPU contra o interpretador no COP0 que o bloco faz sozinho (MFC0 e
// MTC0 de Status e EPC) e no ERET que fecha o bloco: um programa MIPS
// sorteado liga e desliga IE, EXL e a mascara com interrupcoes de software
// pendentes (IP0 e IP1 no Cause), le Status e EPC e salta com "MTC0 EPC;
// ERET". O tratador conta as interrupcoes, limpa o pedido e volta por ERET.
// Entre as fatias o laco grava um relogio na RAM, que o programa le e
// anota: a instrucao em que cada fatia termina tambem tem de ser a mesma.
// Registros, Status, Cause, EPC, o latch do COP0, a RAM e os ciclos tem de
// sair iguais.
//
// Uso: test_pandora_cpu_cop0 [passos] [semente]
#include "cores/pandora/cpu.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

using namespace playtendo::pandora;

namespace {

constexpr uint32_t kRam = 8u << 20;
constexpr uint32_t kCode = 0x1000, kLog = 0x400000, kClock = 0x7E0000, kCounter = 0x7F0000;
constexpr uint32_t kBaseStatus = 0x24000000;  // CU1, FR, kernel, sem BEV e ERL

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

uint32_t I(uint32_t op, uint32_t rs, uint32_t rt, uint32_t imm) { return (op << 26) | (rs << 21) | (rt << 16) | (imm & 0xFFFF); }
uint32_t mfc0(uint32_t rt, uint32_t rd) { return 0x40000000u | (rt << 16) | (rd << 11); }
uint32_t mtc0(uint32_t rt, uint32_t rd) { return 0x40800000u | (rt << 16) | (rd << 11); }
constexpr uint32_t kEret = 0x42000018u;

std::vector<uint32_t> program(uint32_t steps, Rng& rng) {
    std::vector<uint32_t> p;
    auto li = [&](uint32_t r, uint32_t v) {
        p.push_back(I(0x0F, 0, r, v >> 16));
        p.push_back(I(0x0D, r, r, v & 0xFFFF));
    };
    // Toda leitura do COP0 vai para um log na RAM (r12, por kseg1): os
    // registros do fim so guardam as ultimas.
    li(12, 0xA0000000u | kLog);
    // Relogio que o laco de fora grava entre as fatias (por kseg1): lido e
    // anotado no log, mostra em que instrucao cada fatia terminou.
    li(14, 0xA0000000u | kClock);
    auto log = [&](uint32_t rt) {
        p.push_back(I(0x3F, 12, rt, 0));      // sd rt, 0(r12)
        p.push_back(I(0x09, 12, 12, 8));      // addiu r12, r12, 8
    };
    for (uint32_t n = 0; n < steps; ++n) {
        switch (rng.below(9)) {
        case 0: case 1: {  // Status: IE, EXL e mascara sorteados
            uint32_t st = kBaseStatus | (rng.below(2) ? 1 : 0) | (rng.below(4) == 0 ? 2 : 0);
            st |= (rng.below(4) ? 0x300u : 0u) & (rng.below(2) ? 0x100u : 0x300u);
            st |= rng.below(0x40) << 10;  // IM2 a IM7 (sem pedido nelas)
            if (rng.below(16) == 0) st |= 0x8000000;  // bit sem uso, fora de IE e da mascara: a entrada termina
            if (rng.below(8) == 0) st |= 0x00A80000u & uint32_t(rng.next());  // bits que a escrita zera
            li(8, st);
            p.push_back(mtc0(8, 12));
            break;
        }
        case 2: li(9, rng.below(4) << 8); p.push_back(mtc0(9, 13)); break;  // pedido de software
        case 3: {  // Status, latch (registro sem uso) ou Cause
            const uint32_t rt = 16 + rng.below(8);
            if (rng.below(6) == 0) p.push_back(mfc0(rt, 7) | 0x00200000u);  // DMFC0 do latch (64 bits)
            else p.push_back(mfc0(rt, rng.below(4) ? 12 : rng.below(2) ? 7 : 13));
            log(rt);
            break;
        }
        case 4: {
            const uint32_t rt = 16 + rng.below(8);
            p.push_back(mfc0(rt, 14));
            log(rt);
            break;
        }
        case 5: li(10, uint32_t(rng.next())); p.push_back(mtc0(10, 14)); break;
        case 6: {  // MTC0 EPC; ERET para a instrucao seguinte
            const uint32_t next = 0x80000000u | (kCode + 4 * uint32_t(p.size() + 4));
            li(11, next);
            p.push_back(mtc0(11, 14));
            p.push_back(kEret);
            break;
        }
        case 7:
            if (rng.below(3) == 0) {
                p.push_back(I(0x23, 14, 15, 0));  // lw r15, relogio
                log(15);
            } else {
                p.push_back(I(0x09, 16 + rng.below(8), 16 + rng.below(8), rng.below(0x10000)));  // ADDIU
            }
            break;
        default:
            if (rng.below(4) == 0) {  // desvio curto
                p.push_back(I(0x04, 0, 0, 1));
                p.push_back(0);
            } else {
                p.push_back(mtc0(0, 12 + 2 * rng.below(2)) & ~0x001F0000u);  // MTC0 de zero: Status ou EPC
                // Volta ao estado de base, para o programa continuar em kernel.
                li(8, kBaseStatus);
                p.push_back(mtc0(8, 12));
            }
            break;
        }
    }
    li(8, kBaseStatus);
    p.push_back(mtc0(8, 12));
    const uint32_t end = kCode + 4 * uint32_t(p.size());
    p.push_back(0x08000000u | ((0x80000000u | end) >> 2 & 0x3FFFFFF));  // j end
    p.push_back(0);
    return p;
}

// Tratador geral (0x80000180): conta, limpa o pedido de software e volta.
std::vector<uint32_t> handler() {
    return {
        0x3C1B0000u | (0xA000 | (kCounter >> 16)),  // lui k1, contador (kseg1: direto na RAM)
        0x8F790000u,                                // lw t9, 0(k1)
        0x27390001u,                                // addiu t9, t9, 1
        0xAF790000u,                                // sw t9, 0(k1)
        mtc0(0, 13),                                // Cause: sem pedido
        0x00000000u,
        kEret,
    };
}

struct Side {
    Bus bus;
    std::unique_ptr<Cpu> cpu;
    uint32_t intr = 0, mask = 0;
    uint64_t cycles = 0;
};

} // namespace

int main(int argc, char** argv) {
    const uint32_t steps = argc > 1 ? uint32_t(std::atoi(argv[1])) : 40000;
    const uint64_t seed = argc > 2 ? std::strtoull(argv[2], nullptr, 0) : 0xC0F0ull;
    Rng rng{seed};
    const auto prog = program(steps, rng), hnd = handler();
    if (kCode + 4 * prog.size() > kLog || 8ull * steps > kCounter - kLog) {
        std::printf("passos demais\n");
        return 2;
    }
    Side sides[2];
    for (Side& sd : sides) {
        for (size_t i = 0; i < prog.size(); ++i) sd.bus.put32(kCode + 4 * uint32_t(i), prog[i]);
        for (size_t i = 0; i < hnd.size(); ++i) sd.bus.put32(0x180 + 4 * uint32_t(i), hnd[i]);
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
        s.status = kBaseStatus;
        s.cause = 0;
        s.compare = 0xFFFFFFFF;
        s.pc = 0xFFFFFFFF80000000ull | kCode;
        s.npc = s.pc + 4;
    }
    // As duas CPUs andam ate as mesmas metas de ciclos, ate as duas estarem
    // no laco do fim (no desvio ou no delay slot dele). Cpu::run pode voltar
    // antes do orcamento (o bloco pede saida depois de mudar Status), e entao
    // e chamado de novo com o que falta, como no nucleo.
    auto at_end = [&](const Side& sd) { return sd.cpu->s.pc == end || sd.cpu->s.pc == end + 4; };
    Rng br{seed ^ 0xB0D6E7ull};
    uint64_t target = 0;
    for (uint64_t guard = 0; !at_end(sides[0]) || !at_end(sides[1]); ++guard) {
        if (guard > 50000000) {
            std::printf("nao terminou (pc %llX x %llX)\n", (unsigned long long)sides[0].cpu->s.pc, (unsigned long long)sides[1].cpu->s.pc);
            return 1;
        }
        target += 1 + br.below(300);
        for (Side& sd : sides) sd.bus.put32(kClock, uint32_t(guard));
        for (Side& sd : sides) {
            sd.cpu->new_frame();
            while (sd.cycles < target) sd.cycles += sd.cpu->run(uint32_t(target - sd.cycles));
        }
    }
    const CpuState &a = sides[0].cpu->s, &b = sides[1].cpu->s;
    const bool ram_ok = sides[0].bus.ram == sides[1].bus.ram;
    const bool regs_ok = std::memcmp(a.gpr, b.gpr, sizeof a.gpr) == 0;
    const bool cop0_ok = a.pc == b.pc && a.status == b.status && a.cause == b.cause && a.epc == b.epc && a.latch == b.latch;
    const bool cyc_ok = sides[0].cycles == sides[1].cycles && a.count == b.count;
    const uint32_t irqs = uint32_t(sides[1].bus.phys_read(kCounter, 4));
    if (!ram_ok || !regs_ok || !cop0_ok || !cyc_ok) {
        std::printf("diferente: ram %s, registros %s, cop0 %s, ciclos %s (%llu x %llu), interrupcoes %u x %u\n", ram_ok ? "ok" : "DIF",
                    regs_ok ? "ok" : "DIF", cop0_ok ? "ok" : "DIF", cyc_ok ? "ok" : "DIF", (unsigned long long)sides[0].cycles,
                    (unsigned long long)sides[1].cycles, uint32_t(sides[0].bus.phys_read(kCounter, 4)), irqs);
        return 1;
    }
    std::printf("%u passos iguais (%u interrupcoes, %llu ciclos)\n", steps, irqs, (unsigned long long)sides[0].cycles);
    return 0;
}
