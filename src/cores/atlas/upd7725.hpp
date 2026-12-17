#pragma once
// Atlas: NEC uPD77C25, o processador dos cartuchos DSP-1, DSP-2, DSP-3 e
// DSP-4. Execucao LLE do firmware do chip (programa de 2048 palavras de 24
// bits e ROM de dados de 1024 palavras de 16 bits), que o frontend fornece:
// o firmware nao pode ser distribuido.
//
// Cada instrucao gasta um ciclo do relogio do chip; o tempo e contado contra
// o relogio mestre por uma divida em unidades de 1/(mestre * chip) segundo.
#include <cstdint>
#include <span>
#include <type_traits>

namespace playtendo::atlas {

struct Upd7725State {
    int64_t debt = 0;              // tempo a executar, em unidades de 1/(mestre*chip)
    uint16_t a = 0, b = 0, tr = 0, trb = 0, k = 0, l = 0, m = 0, n = 0;
    uint16_t dr = 0, sr = 0, dp = 0, rp = 0x3FF, pc = 0, si = 0, so = 0;
    uint16_t stack[4] = {};
    uint8_t flaga = 0, flagb = 0, sp = 0, pad_[7] = {};
    uint16_t ram[256] = {};
};
static_assert(std::is_trivially_copyable_v<Upd7725State> && std::has_unique_object_representations_v<Upd7725State>);

class Upd7725 {
public:
    // Firmware no formato de 8 KB (programa e dados, little ou big endian:
    // a ordem e detectada pela instrucao "JRQM $" do inicio).
    bool load(std::span<const uint8_t> fw);
    bool loaded() const { return loaded_; }

    void power();
    // Avanca ate o relogio mestre: master_delta clocks mestre desde a ultima chamada.
    void run(uint32_t master_delta, int64_t master_hz);

    // Porta do lado SNES: sr_sel escolhe o registrador de status.
    uint8_t read(bool sr_sel);
    void write(bool sr_sel, uint8_t v);

    Upd7725State s;

private:
    enum : uint8_t { kOv0 = 0x01, kOv1 = 0x02, kZ = 0x04, kC = 0x08, kS0 = 0x10, kS1 = 0x20 };
    enum : uint16_t { kRqm = 0x8000, kDrs = 0x1000, kDrc = 0x0400 };

    void step();
    void exec_alu(uint32_t op);
    void exec_jp(uint32_t op);
    void store(unsigned dst, uint16_t v);
    void multiply();

    uint32_t prog_[2048] = {};
    uint16_t data_[1024] = {};
    bool loaded_ = false;
};

} // namespace playtendo::atlas
