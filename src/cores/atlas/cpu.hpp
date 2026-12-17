#pragma once
// Atlas: CPU 65C816 (nucleo da 5A22). Cada acesso ao barramento e cada ciclo
// interno passam pelo CpuBus, que conta o tempo de acordo com a regiao do
// endereco; a CPU nao conhece relogio.
#include <cstdint>
#include <cstdio>
#include <type_traits>

namespace playtendo::atlas {

class CpuBus {
public:
    virtual uint8_t read(uint32_t addr) = 0;
    virtual void write(uint32_t addr, uint8_t value) = 0;
    virtual void idle() = 0;                   // ciclo interno (sem acesso)
    virtual uint8_t peek(uint32_t addr) = 0;   // sem efeito colateral (trace)
    // Pedidos de interrupcao como estavam no inicio do ultimo ciclo da
    // instrucao que acabou de executar.
    virtual bool nmi_sampled() const = 0;
    virtual bool irq_sampled() const = 0;
    virtual void nmi_taken() = 0;
    // Algum pedido ativo agora (o WAI acorda com IRQ mesmo com I = 1).
    virtual bool wake_line() const = 0;
    // Posicao do feixe para o trace: V nos 16 bits altos, H (dots) nos baixos.
    virtual uint32_t beam() const { return 0; }

protected:
    ~CpuBus() = default;
};

struct CpuState {
    uint16_t a = 0, x = 0, y = 0, s = 0x01FF, d = 0, pc = 0;
    uint8_t pbr = 0, dbr = 0, p = 0x34, e = 1;
    uint8_t wai = 0, stp = 0, int_pending = 0, pad_ = 0;
};
static_assert(std::is_trivially_copyable_v<CpuState> && std::has_unique_object_representations_v<CpuState>);

class Cpu {
public:
    explicit Cpu(CpuBus& bus) : bus_(bus) {}

    void power();
    void reset();   // sequencia de reset: modo de emulacao e vetor $FFFC
    void step();    // uma instrucao, ou o atendimento de uma interrupcao

    CpuState s;

    void set_trace(std::FILE* out, uint64_t from, uint64_t count) {
        trace_out_ = out;
        trace_from_ = from;
        trace_count_ = count;
    }
    uint64_t instructions() const { return instr_count_; }

private:
    enum : uint8_t { C = 0x01, Z = 0x02, I = 0x04, D = 0x08, XF = 0x10, MF = 0x20, V = 0x40, N = 0x80 };
    struct Ea {
        uint32_t addr;
        bool bank0;   // o segundo byte da palavra da a volta no banco 0
    };

    bool m8() const { return s.p & MF; }
    bool x8() const { return s.p & XF; }

    uint8_t rd(uint32_t a) { return bus_.read(a & 0xFFFFFF); }
    void wr(uint32_t a, uint8_t v) { bus_.write(a & 0xFFFFFF, v); }
    void io() { bus_.idle(); }

    uint8_t fetch8();
    uint16_t fetch16();
    uint32_t fetch24();

    uint32_t dp_addr(uint32_t off) const;
    uint32_t dpn_addr(uint32_t off) const { return (s.d + off) & 0xFFFF; }
    void dp_penalty() { if (s.d & 0xFF) io(); }

    void push8(uint8_t v);
    uint8_t pull8();
    void push_n(uint8_t v);   // instrucoes novas: S de 16 bits mesmo em emulacao
    uint8_t pull_n();
    void fix_stack() { if (s.e) s.s = uint16_t(0x0100 | (s.s & 0xFF)); }

    static uint32_t next(const Ea& ea) { return ea.bank0 ? ((ea.addr + 1) & 0xFFFF) : ((ea.addr + 1) & 0xFFFFFF); }
    uint16_t read_data(const Ea& ea, bool wide);
    void write_data(const Ea& ea, uint16_t v, bool wide);

    // Modos de enderecamento. write = escrita ou leitura-modificacao-escrita
    // (o ciclo extra do indice e sempre gasto).
    Ea ea_abs();
    Ea ea_absx(bool write);
    Ea ea_absy(bool write);
    Ea ea_long();
    Ea ea_longx();
    Ea ea_dp();
    Ea ea_dpx();
    Ea ea_dpy();
    Ea ea_dpind();
    Ea ea_dpindx();
    Ea ea_dpindy(bool write);
    Ea ea_dplong();
    Ea ea_dplongy();
    Ea ea_sr();
    Ea ea_sriy();

    void set_p(uint8_t v);
    void nz8(uint8_t v) { s.p = uint8_t((s.p & ~(N | Z)) | (v & 0x80) | (v ? 0 : Z)); }
    void nz16(uint16_t v) { s.p = uint8_t((s.p & ~(N | Z)) | ((v >> 8) & 0x80) | (v ? 0 : Z)); }
    void nz(uint16_t v, bool wide) { wide ? nz16(v) : nz8(uint8_t(v)); }

    void alu(int group, uint16_t v);
    void adc(uint16_t v);
    void sbc(uint16_t v);
    void compare(uint16_t reg, uint16_t v, bool wide);
    void bit(uint16_t v, bool imm);
    uint16_t rmw_op(int op, uint16_t v, bool wide);
    void rmw_mem(int op, const Ea& ea);
    void set_a(uint16_t v);
    void set_index(uint16_t& r, uint16_t v);

    void branch(bool cond);
    void interrupt(uint16_t native_vec, uint16_t emu_vec, bool software);
    void exec(uint8_t op);
    void trace();

    CpuBus& bus_;
    std::FILE* trace_out_ = nullptr;
    uint64_t trace_from_ = 0, trace_count_ = 0;
    uint64_t instr_count_ = 0;
};

} // namespace playtendo::atlas
