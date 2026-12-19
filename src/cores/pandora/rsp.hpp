#pragma once
// RSP: processador de sinais do RCP (62,5 MHz). Unidade escalar MIPS de 32
// bits sem excecoes, multiplicacao nem divisao, mais a unidade vetorial (COP2)
// com 32 registros de 8 elementos de 16 bits e acumulador de 48 bits por
// elemento. Base: notas de hardware do n64brew ("RSP", "RSP CPU",
// "RSP vector instructions") e os testes RSPTest do PeterLemon.
#include <cstdint>
#include <cstdio>
#include <memory>
#include <type_traits>

namespace playtendo::pandora {

class RspJit;
struct RspJitHelpers;

// O que o RSP enxerga fora dele: DMEM/IMEM e os registros do COP0 (0-7 SP, 8-15 DP).
class RspBus {
public:
    virtual ~RspBus() = default;
    virtual uint8_t* sp_mem() = 0;  // 8 KB: DMEM em 0x0000, IMEM em 0x1000
    virtual uint32_t rsp_cop0_read(int reg) = 0;
    virtual void rsp_cop0_write(int reg, uint32_t value) = 0;
    virtual void rsp_break() = 0;  // BREAK: para o RSP e talvez gere interrupcao
};

struct RspState {
    uint32_t gpr[32] = {};
    uint16_t vr[32][8] = {};       // elemento 0 = bytes 0-1 (big-endian)
    // Acumulador de 48 bits por elemento, em tres planos de 16 bits (formato
    // direto para SIMD): baixo (15-0), medio (31-16) e alto (47-32).
    uint16_t acc_l[8] = {}, acc_m[8] = {}, acc_h[8] = {};
    uint16_t vco = 0, vcc = 0;     // bit i = elemento i; alto (8-15) = segunda flag
    uint16_t divin = 0, divout = 0;
    uint8_t vce = 0, dph = 0;      // dph: VRCPH/VRSQH deixou a metade alta pronta
    uint8_t branch = 0, pad_ = 0;
    uint32_t pc = 0, npc = 4;
    uint32_t pad2_ = 0;
};
static_assert(std::has_unique_object_representations_v<RspState>);

class Rsp {
public:
    explicit Rsp(RspBus& bus);
    ~Rsp();

    void power_on();
    // Executa uma instrucao. O chamador so chama quando o RSP nao esta parado.
    void step();
    void set_pc(uint32_t pc) { s.pc = pc & 0xFFC; s.npc = (s.pc + 4) & 0xFFC; s.branch = 0; }

    void set_trace(std::FILE* out) { trace_ = out; }

    // Recompilador: executa ate max_steps instrucoes em codigo nativo e
    // devolve quantas rodou (0: o chamador usa step()). Desligado com trace.
    uint32_t run_jit(uint32_t max_steps);
    void set_jit_enabled(bool on) { jit_on_ = on; }
    // Avisar sempre que a IMEM for escrita por fora (DMA, CPU, save state).
    void invalidate_imem(uint32_t offset, uint32_t size);

    RspState s;

private:
    friend class RspJit;
    friend struct RspJitHelpers;
    friend struct RspTestAccess;

    void execute(uint32_t op);
    void cop2(uint32_t op);
    void vector_op(uint32_t op);
    // Uma variante por funcao (0 a 63), para o JIT chamar direto.
    template <uint32_t Fn> void vector_op_fn(uint32_t op);
    using VecFn = void (*)(Rsp*, uint32_t);
    static VecFn vector_fn(uint32_t fn);
    template <uint32_t Fn> static void vec_entry(Rsp* r, uint32_t op) { r->vector_op_fn<Fn>(op); }
    // Implementacao escalar de referencia (tambem usada nas operacoes raras).
    void vector_op_scalar(uint32_t op);
    void vector_op_core(uint32_t op, int64_t* acc);
    void lwc2(uint32_t op);
    void swc2(uint32_t op);
    void branch(bool taken, uint32_t target);

    uint8_t dmem(uint32_t a) const { return mem_[a & 0xFFF]; }
    void set_dmem(uint32_t a, uint8_t v) { mem_[a & 0xFFF] = v; }
    uint8_t vbyte(int r, int i) const;
    void set_vbyte(int r, int i, uint8_t v);

    RspBus& bus_;
    uint8_t* mem_;
    std::FILE* trace_ = nullptr;
    std::unique_ptr<RspJit> jit_;
    bool jit_on_ = true;
    uint16_t rcp_rom_[512];
    uint16_t rsq_rom_[512];
};

} // namespace playtendo::pandora
