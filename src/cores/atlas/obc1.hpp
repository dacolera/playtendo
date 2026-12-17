#pragma once
// Atlas: OBC1 (OBJ Controller, Metal Combat). Fica sobre a SRAM de 8 KB em
// $6000-$7FFF e monta tabelas de OAM em duas areas de $220 bytes ($7C00 e
// $7800): as portas $7FF0-$7FF3 acessam os 4 bytes do objeto escolhido por
// $7FF6, e $7FF4 grava os 2 bits extras do objeto na tabela alta.
// Base e indice ficam na propria SRAM (as portas sao enderecos dela), entao
// o chip nao tem estado proprio.
#include <cstdint>
#include <vector>

namespace playtendo::atlas {

class Obc1 {
public:
    explicit Obc1(std::vector<uint8_t>& sram) : sram_(sram) {}

    // a: endereco dentro de $6000-$7FFF.
    uint8_t read(uint16_t a) const;
    void write(uint16_t a, uint8_t v);

private:
    uint8_t& at(uint32_t off) const { return sram_[off % sram_.size()]; }
    uint32_t base() const { return (at(0x1FF5) & 1) ? 0x1800 : 0x1C00; }
    uint32_t index() const { return at(0x1FF6) & 0x7F; }

    std::vector<uint8_t>& sram_;
};

} // namespace playtendo::atlas
