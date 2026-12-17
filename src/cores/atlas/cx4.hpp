#pragma once
// Atlas: Capcom CX4 (Hitachi HG51B169), Mega Man X2 e X3. CPU de 24 bits
// que executa codigo da ROM do jogo em paginas de 256 instrucoes de 16
// bits, com 3 KB de RAM de dados (vista pela CPU principal em
// $6000-$6BFF) e uma ROM de dados interna de 1024 palavras de 24 bits
// (tabelas de divisao, raiz e trigonometria) que vem do frontend: ela nao
// pode ser distribuida.
#include <cstdint>
#include <span>
#include <type_traits>
#include <vector>

namespace playtendo::atlas {

struct Cx4State {
    int64_t debt = 0;              // tempo a executar, em unidades de 1/(mestre*chip)
    uint32_t a = 0, mh = 0, ml = 0, ext_dta = 0, ext_ptr = 0, rom_dta = 0, ram_dta = 0, ram_ptr = 0;
    uint32_t r[16] = {};
    uint16_t stack[8] = {};
    uint16_t page = 0, prg_page = 0;
    uint8_t pc = 0, sp = 0, busy = 0, fn = 0, fz = 0, fc = 0, fv = 0;
    uint8_t regs[0x30] = {};       // portas $7F40-$7F6F como a CPU principal escreveu
    uint8_t ram[0xC00] = {};
    uint8_t pad_[5] = {};
};
static_assert(std::is_trivially_copyable_v<Cx4State> && std::has_unique_object_representations_v<Cx4State>);

class Cx4 {
public:
    explicit Cx4(const std::vector<uint8_t>& rom) : rom_(rom) {}

    bool load(std::span<const uint8_t> data_rom);
    bool loaded() const { return loaded_; }
    void power() { s = Cx4State{}; }
    void run(uint32_t master_delta, int64_t master_hz);

    // a: endereco dentro de $6000-$7FFF.
    uint8_t read(uint16_t a) const;
    void write(uint16_t a, uint8_t v);

    Cx4State s;

private:
    uint8_t bus_read(uint32_t addr) const;   // ROM do jogo em LoROM
    uint32_t reg_read(uint8_t code);
    void reg_write(uint8_t code, uint32_t v);
    uint32_t base() const { return s.regs[0x09] | (s.regs[0x0A] << 8) | (uint32_t(s.regs[0x0B]) << 16); }
    void step();
    void jump(bool far, uint8_t target, bool call);
    void set_nz(uint32_t v);

    const std::vector<uint8_t>& rom_;
    uint32_t data_[1024] = {};
    bool loaded_ = false;
};

} // namespace playtendo::atlas
