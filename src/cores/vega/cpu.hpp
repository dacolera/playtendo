#pragma once
// Vega: CPU do Ricoh 2A03 (nucleo 6502 sem modo decimal).
//
// Cada acesso ao barramento e exatamente 1 ciclo de CPU, inclusive as leituras
// e escritas "falsas" que o chip faz (dummy reads/writes). O barramento avanca
// PPU, APU e DMA dentro de cada acesso, o que da precisao de ciclo.
//
// Interrupcoes sao amostradas no fim de cada ciclo; a decisao no fim de uma
// instrucao usa a amostra do penultimo ciclo, como no chip.
#include <cstdint>

namespace playtendo::vega {

class CpuBus {
public:
    virtual ~CpuBus() = default;
    virtual uint8_t cpu_read(uint16_t addr) = 0;
    virtual void cpu_write(uint16_t addr, uint8_t value) = 0;
    virtual bool nmi_line() const = 0; // nivel ativo (true = pedindo NMI)
    virtual bool irq_line() const = 0; // nivel ativo (true = pedindo IRQ)
    // Conta as DMAs que pararam a CPU (SHA/SHX/SHY/TAS mudam quando ha uma).
    virtual uint32_t dma_count() const { return 0; }
};

enum : uint8_t {
    FLAG_C = 0x01, FLAG_Z = 0x02, FLAG_I = 0x04, FLAG_D = 0x08,
    FLAG_B = 0x10, FLAG_U = 0x20, FLAG_V = 0x40, FLAG_N = 0x80,
};

// Estado POD: serializado com memcpy.
struct CpuState {
    uint16_t pc = 0;
    uint8_t a = 0, x = 0, y = 0, s = 0xFD, p = FLAG_I | FLAG_U;
    uint8_t nmi_prev_line = 0;  // para detectar a borda do NMI
    uint8_t nmi_latched = 0;    // borda detectada, aguardando atendimento
    uint8_t poll_prev = 0;      // amostra do penultimo ciclo
    uint8_t poll_cur = 0;       // amostra do ultimo ciclo
    uint8_t jammed = 0;         // opcode KIL/JAM executado
    uint8_t pad_[12] = {};
    uint64_t cycles = 0;
};

class Cpu {
public:
    explicit Cpu(CpuBus& bus) : bus_(bus) {}

    void power_on();
    void reset();        // sequencia de reset (7 ciclos, sem escrita na pilha)
    void step();         // uma instrucao, ou uma entrada de interrupcao

    CpuState& state() { return st_; }
    const CpuState& state() const { return st_; }

private:
    uint8_t read(uint16_t addr);
    void write(uint16_t addr, uint8_t v);
    void poll();

    uint8_t fetch() { return read(st_.pc++); }
    uint16_t fetch16();
    void push(uint8_t v) { write(0x0100 | st_.s, v); st_.s--; }
    uint8_t pull() { st_.s++; return read(0x0100 | st_.s); }

    void interrupt(bool from_brk);
    void set_zn(uint8_t v) { st_.p = (st_.p & ~(FLAG_Z | FLAG_N)) | (v ? 0 : FLAG_Z) | (v & FLAG_N); }
    void set_flag(uint8_t f, bool on) { st_.p = on ? (st_.p | f) : (st_.p & ~f); }

    // Calculo de endereco com os acessos exatos de cada modo.
    uint16_t addr_zp();
    uint16_t addr_zpi(uint8_t idx);
    uint16_t addr_abs();
    uint16_t addr_absi_read(uint8_t idx);
    uint16_t addr_absi_write(uint8_t idx);
    uint16_t addr_indx();
    uint16_t addr_indy_read();
    uint16_t addr_indy_write();

    // Operacoes de ALU.
    void op_adc(uint8_t v);
    void op_sbc(uint8_t v) { op_adc(uint8_t(~v)); }
    void op_cmp(uint8_t reg, uint8_t v);
    uint8_t op_asl(uint8_t v);
    uint8_t op_lsr(uint8_t v);
    uint8_t op_rol(uint8_t v);
    uint8_t op_ror(uint8_t v);

    void branch(bool cond);
    void rmw(uint16_t addr, uint8_t (Cpu::*fn)(uint8_t));
    template <class F> void rmw_l(uint16_t addr, F fn);
    void store_unstable(uint16_t base, uint8_t idx, uint8_t value); // SHA/SHX/SHY/TAS

    CpuBus& bus_;
    CpuState st_;
};

} // namespace playtendo::vega
