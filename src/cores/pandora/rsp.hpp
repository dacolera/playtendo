#pragma once
// RSP: processador de sinais do RCP (62,5 MHz). Unidade escalar MIPS de 32
// bits sem excecoes, multiplicacao nem divisao, mais a unidade vetorial (COP2)
// com 32 registros de 8 elementos de 16 bits e acumulador de 48 bits por
// elemento. Base: notas de hardware do n64brew ("RSP", "RSP CPU",
// "RSP vector instructions") e os testes RSPTest do PeterLemon.
#include <cstdint>
#include <cstdio>
#include <cstring>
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
    // SP_STATUS para o JIT ler direto (MFC0 de 4, 5 e 6), ou nullptr. So vale
    // se o valor esta sempre em dia durante uma rodada do RSP.
    virtual const uint32_t* rsp_sp_status() { return nullptr; }
    virtual void rsp_cop0_write(int reg, uint32_t value) = 0;
    virtual void rsp_break() = 0;  // BREAK: para o RSP e talvez gere interrupcao
};

// Pipeline do RSP, so para o tempo: o que as tres ultimas emissoes ainda vao
// escrever (GPRs que nao tem atalho, como o resultado de loads e MFC, e
// registros vetoriais), quais delas eram loads e se a proxima emissao tem
// que ser simples. Base: n64brew ("RSP pipeline") e o comportamento do ares.
struct RspPipe {
    uint32_t r[3] = {};   // [0] = emissao anterior; [2] fica sempre zero
    uint32_t v[3] = {};
    uint8_t load = 0;     // bit k (k < 2): a emissao k era load
    uint8_t single = 0;   // a emissao anterior tinha desvio: a proxima sai sozinha
    uint8_t pad_[6] = {};
    // Os 32 bytes de uma vez (sem preenchimento implicito: o mesmo que
    // comparar campo a campo).
    bool operator==(const RspPipe& o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
};
static_assert(sizeof(RspPipe) == 32);

// O que uma instrucao le e escreve, para as paradas e a emissao dupla.
struct RspOpInfo {
    enum : uint32_t { kLoad = 1, kStore = 2, kBranch = 4, kVector = 8, kVnopGroup = 16, kBypass = 32 };
    uint32_t flags = 0;
    uint32_t vfake = 0;  // campos que a emissao dupla le por engano (VNOP depois de MTC2/LTV)
    uint32_t r_use = 0, r_def = 0, v_use = 0, v_def = 0, vc_use = 0, vc_def = 0;
};
RspOpInfo rsp_op_info(uint32_t op);
bool rsp_can_pair(const RspOpInfo& a, const RspOpInfo& b);
// Fecha uma emissao (1 ou 2 instrucoes) e devolve os ciclos dela, paradas incluidas.
uint32_t rsp_pipe_issue(RspPipe& p, const RspOpInfo* ops, int n);
// Delay slot de desvio tomado: um ciclo a mais; destino com pc & 4 sai sozinho.
uint32_t rsp_pipe_taken(RspPipe& p, uint32_t target);

struct RspState {
    uint32_t gpr[32] = {};
    uint16_t vr[32][8] = {};       // elemento 0 = bytes 0-1 (big-endian)
    // Acumulador de 48 bits por elemento, em tres planos de 16 bits (formato
    // direto para SIMD): baixo (15-0), medio (31-16) e alto (47-32).
    uint16_t acc_l[8] = {}, acc_m[8] = {}, acc_h[8] = {};
    uint16_t vco = 0, vcc = 0;     // bit i = elemento i; alto (8-15) = segunda flag
    uint16_t divin = 0, divout = 0;
    uint8_t vce = 0, dph = 0;      // dph: VRCPH/VRSQH deixou a metade alta pronta
    uint8_t branch = 0, taken = 0;  // proxima instrucao e delay slot; o desvio foi tomado
    uint32_t pc = 0, npc = 4;
    uint32_t cop0_at = 0;  // ciclos do RSP ja gastos nesta rodada quando o COP0 executa (o JIT grava)
    RspPipe pipe;
};
static_assert(std::has_unique_object_representations_v<RspState>);

class Rsp {
public:
    explicit Rsp(RspBus& bus);
    ~Rsp();

    void power_on();
    // Executa uma emissao (uma instrucao, ou duas quando uma escalar e uma
    // vetorial saem juntas) e devolve os ciclos gastos. O chamador so chama
    // quando o RSP nao esta parado.
    uint32_t step();
    void set_pc(uint32_t pc) { s.pc = pc & 0xFFC; s.npc = (s.pc + 4) & 0xFFC; s.branch = 0; s.taken = 0; }

    void set_trace(std::FILE* out) { trace_ = out; }

    // Recompilador: executa emissoes em codigo nativo enquanto sobrar limite
    // (em ciclos; a ultima pode passar) e devolve os ciclos gastos (0: o
    // chamador usa step()). Desligado com trace.
    uint32_t run_jit(uint32_t max_cycles);
    void set_jit_enabled(bool on) { jit_on_ = on; }
    // Avisar sempre que a IMEM for escrita por fora (DMA, CPU, save state),
    // depois da escrita.
    void invalidate_imem(uint32_t offset, uint32_t size);

    RspState s;

private:
    friend class RspJit;
    friend struct RspJitHelpers;
    friend struct RspTestAccess;

    void execute(uint32_t op);
    void exec_one(uint32_t op);
    uint32_t imem_word(uint32_t pc) const;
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
