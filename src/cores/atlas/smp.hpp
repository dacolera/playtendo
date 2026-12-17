#pragma once
// Atlas: processador de som (S-SMP = nucleo SPC700, 64 KB de ARAM, tres
// timers e as quatro portas de comunicacao com a CPU). Um acesso ao
// barramento por ciclo de 1,024 MHz; o S-DSP avanca junto (dsp.hpp).
#include <cstdint>
#include <type_traits>

namespace playtendo::atlas {

struct SmpState {
    uint16_t pc = 0xFFC0, ya_pad_ = 0;
    uint8_t a = 0, x = 0, y = 0, sp = 0xEF, psw = 0x02;
    uint8_t control = 0xB0, test = 0x0A, dsp_addr = 0;
    uint8_t timer_target[3] = {}, timer_stage2[3] = {}, timer_out[3] = {};
    uint8_t port_in[4] = {};    // escritos pela CPU ($2140-$2143), lidos em $F4-$F7
    uint8_t port_out[4] = {};   // escritos pelo SMP, lidos pela CPU
    uint8_t port_old[4] = {};   // valor anterior de cada porta de saida
    uint8_t port_in_old[4] = {};  // valor anterior de cada porta de entrada
    uint8_t aux[2] = {};        // $F8/$F9
    uint8_t halted = 0, pad8_[4] = {};
    uint32_t divider = 0;       // divisor dos timers (8 kHz e 64 kHz)
    uint32_t port_time[4] = {}; // ciclo (32 bits baixos) em que cada porta de saida mudou
    uint32_t port_in_time[4] = {};  // ciclo do SMP em que a CPU escreveu cada porta de entrada
    uint64_t cycles = 0;
};
static_assert(std::has_unique_object_representations_v<SmpState>);

class SmpBus {
public:
    virtual uint8_t dsp_read(uint8_t addr) = 0;
    virtual void dsp_write(uint8_t addr, uint8_t value) = 0;
    virtual void dsp_clock() = 0;   // um ciclo do SMP (o DSP gera uma amostra a cada 32)

protected:
    ~SmpBus() = default;
};

class Smp {
public:
    explicit Smp(SmpBus& bus) : bus_(bus) {}
    void power();
    void reset();
    unsigned step();   // uma instrucao; devolve os ciclos gastos
    // Maximo de ciclos que a proxima instrucao pode gastar (desvio tomado).
    unsigned max_cycles() const;
    // Escrita da CPU numa porta de entrada no ciclo `now` do SMP. O SMP anda
    // atras da CPU: uma leitura dele anterior a `now` ainda ve o valor antigo.
    void cpu_write_port(unsigned i, uint8_t v, uint32_t now);

    SmpState s;
    uint8_t ram[0x10000];

    uint8_t peek(uint16_t addr) const;

private:
    enum : uint8_t { C = 0x01, Z = 0x02, I = 0x04, H = 0x08, B = 0x10, P = 0x20, V = 0x40, N = 0x80 };

    void tick();
    uint8_t rd(uint16_t addr);
    void wr(uint16_t addr, uint8_t value);
    void io() { tick(); }
    uint8_t fetch() { return rd(s.pc++); }
    uint16_t dp(uint8_t off) const { return uint16_t(((s.psw & P) ? 0x100 : 0) | off); }
    void push(uint8_t v) { wr(uint16_t(0x100 | s.sp--), v); }
    uint8_t pull() { return rd(uint16_t(0x100 | ++s.sp)); }
    void nz(uint8_t v) { s.psw = uint8_t((s.psw & ~(N | Z)) | (v & N) | (v ? 0 : Z)); }

    uint8_t op_or(uint8_t a, uint8_t b) { a |= b; nz(a); return a; }
    uint8_t op_and(uint8_t a, uint8_t b) { a &= b; nz(a); return a; }
    uint8_t op_eor(uint8_t a, uint8_t b) { a ^= b; nz(a); return a; }
    uint8_t op_cmp(uint8_t a, uint8_t b);
    uint8_t op_adc(uint8_t a, uint8_t b);
    uint8_t op_sbc(uint8_t a, uint8_t b) { return op_adc(a, uint8_t(~b)); }
    uint8_t alu(int op, uint8_t a, uint8_t b);
    uint8_t shift(int op, uint8_t v);
    void branch(bool cond);
    void exec(uint8_t op);

    uint8_t io_read(uint16_t addr);
    void io_write(uint16_t addr, uint8_t value);

    SmpBus& bus_;
    unsigned step_cycles_ = 0;
};

} // namespace playtendo::atlas
