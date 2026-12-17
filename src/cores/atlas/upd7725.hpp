#pragma once
// Atlas: NEC uPD77C25, o processador dos cartuchos DSP-1, DSP-2, DSP-3 e
// DSP-4, e o uPD96050 dos cartuchos ST010/ST011, a mesma arquitetura com
// mais memoria. Execucao LLE do firmware do chip, que o frontend fornece: o
// firmware nao pode ser distribuido.
//   uPD77C25: programa 2048 x 24 bits, dados 1024 x 16, RAM 256 x 16, pilha 4.
//   uPD96050: programa 16384 x 24 bits, dados 2048 x 16, RAM 2048 x 16 (com
//   bateria e visivel pela CPU principal), pilha 8, PC de 14 bits.
//
// Cada instrucao gasta um ciclo do relogio do chip; o tempo e contado contra
// o relogio mestre por uma divida em unidades de 1/(mestre * chip) segundo.
#include <cstdint>
#include <span>
#include <vector>
#include <type_traits>

namespace playtendo::atlas {

struct Upd7725State {
    int64_t debt = 0;              // tempo a executar, em unidades de 1/(mestre*chip)
    uint16_t a = 0, b = 0, tr = 0, trb = 0, k = 0, l = 0, m = 0, n = 0;
    uint16_t dr = 0, sr = 0, dp = 0, rp = 0x3FF, pc = 0, si = 0, so = 0;
    uint16_t stack[8] = {};
    uint8_t flaga = 0, flagb = 0, sp = 0, pad_[7] = {};
    uint16_t ram[256] = {};
};
static_assert(std::is_trivially_copyable_v<Upd7725State> && std::has_unique_object_representations_v<Upd7725State>);

class Upd7725 {
public:
    // Firmware com programa e dados, little ou big endian (a ordem e
    // detectada pela instrucao "JRQM $" do inicio): 8 KB para o uPD77C25,
    // 52 KB para o uPD96050.
    bool load(std::span<const uint8_t> fw);
    bool is_96050() const { return big_; }
    bool loaded() const { return loaded_; }

    void power();
    // Avanca ate o relogio mestre: master_delta clocks mestre desde a ultima chamada.
    void run(uint32_t master_delta, int64_t master_hz);

    // Porta do lado SNES: sr_sel escolhe o registrador de status.
    uint8_t read(bool sr_sel);
    void write(bool sr_sel, uint8_t v);
    // O uPD96050 guarda a RAM de dados (2048 x 16, com bateria) fora do
    // estado: na SRAM do cartucho, 4 KB little endian, que a CPU principal
    // tambem enxerga.
    void attach_ram(std::vector<uint8_t>* ram) { ext_ = ram; }

    Upd7725State s;

private:
    enum : uint8_t { kOv0 = 0x01, kOv1 = 0x02, kZ = 0x04, kC = 0x08, kS0 = 0x10, kS1 = 0x20 };
    enum : uint16_t { kRqm = 0x8000, kDrs = 0x1000, kDrc = 0x0400 };

    void step();
    void exec_alu(uint32_t op);
    void exec_jp(uint32_t op);
    void store(unsigned dst, uint16_t v);
    void multiply();

    uint16_t rd(unsigned i) const {
        if (!big_) return s.ram[i & 0xFF];
        const unsigned o = (i & 0x7FF) * 2;
        return uint16_t((*ext_)[o] | ((*ext_)[o + 1] << 8));
    }
    void wr(unsigned i, uint16_t v) {
        if (!big_) { s.ram[i & 0xFF] = v; return; }
        const unsigned o = (i & 0x7FF) * 2;
        (*ext_)[o] = uint8_t(v);
        (*ext_)[o + 1] = uint8_t(v >> 8);
    }
    uint16_t pc_mask() const { return big_ ? 0x3FFF : 0x07FF; }
    uint16_t rp_mask() const { return big_ ? 0x07FF : 0x03FF; }
    uint16_t dp_mask() const { return big_ ? 0x07FF : 0x00FF; }

    uint32_t prog_[16384] = {};
    uint16_t data_[2048] = {};
    bool loaded_ = false, big_ = false;
    std::vector<uint8_t>* ext_ = nullptr;
};

} // namespace playtendo::atlas
