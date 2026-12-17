#pragma once
// Atlas: CPU ARM de 32 bits (conjunto ARMv3, sem Thumb), usada pelo ST018.
// Interpretador com os modos e bancos de registradores do ARM (usuario, FIQ,
// IRQ, supervisor, abort e indefinido). O barramento e fornecido por quem
// usa a CPU.
#include <cstdint>
#include <type_traits>

namespace playtendo::atlas {

class ArmBus {
public:
    virtual uint32_t arm_read(uint32_t addr, bool byte) = 0;
    virtual void arm_write(uint32_t addr, uint32_t v, bool byte) = 0;

protected:
    ~ArmBus() = default;
};

struct ArmState {
    int64_t cycles = 0;
    uint32_t r[16] = {};           // r[15]: endereco da proxima instrucao
    uint32_t cpsr = 0xD3;          // supervisor, IRQ e FIQ mascarados
    uint32_t spsr[6] = {};         // por banco: fiq, irq, svc, abt, und (indice 0 sem uso)
    uint32_t bank_r13[6] = {}, bank_r14[6] = {};
    uint32_t fiq_r8_12[5] = {}, usr_r8_12[5] = {};
    uint8_t irq_line = 0, fiq_line = 0, branched = 0, pad_ = 0;
};
static_assert(std::is_trivially_copyable_v<ArmState> && std::has_unique_object_representations_v<ArmState>);

class Arm {
public:
    explicit Arm(ArmBus& bus) : bus_(bus) {}

    void reset();
    // Executa uma instrucao; devolve os ciclos gastos.
    unsigned step();

    ArmState s;

private:
    enum Mode : uint32_t { Usr = 0x10, Fiq = 0x11, Irq = 0x12, Svc = 0x13, Abt = 0x17, Und = 0x1B, Sys = 0x1F };

    static int bank_of(uint32_t mode);
    void set_mode(uint32_t mode);
    void write_cpsr(uint32_t v, uint32_t mask);
    void exception(uint32_t mode, uint32_t vector, uint32_t ret);
    bool cond(uint32_t c) const;
    uint32_t shifter(uint32_t op, bool& carry);
    void jump(uint32_t addr) { s.r[15] = addr & ~3u; s.branched = 1; }

    void data_proc(uint32_t op);
    void multiply(uint32_t op);
    void swap(uint32_t op);
    void psr_transfer(uint32_t op);
    unsigned single_transfer(uint32_t op);
    unsigned block_transfer(uint32_t op);
    void set_nz(uint32_t v) {
        s.cpsr = (s.cpsr & 0x3FFFFFFF) | (v & 0x80000000) | (v == 0 ? 0x40000000 : 0);
    }
    uint32_t& reg_user(unsigned n);

    ArmBus& bus_;
};

} // namespace playtendo::atlas
