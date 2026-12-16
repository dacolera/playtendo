#pragma once
// Extensao opcional dos cores: mapa de memoria logico para ferramentas
// (conquistas, desafios, trapacas, depuracao).
//
// Nao faz parte do ICore: um core implementa as duas interfaces e quem precisa
// descobre a extensao com dynamic_cast<IMemoryMap*>(core). Um core sem ela
// continua valido.
//
// Regras:
//  - Enderecos logicos, no mapa canonico de cada console (o mesmo que o
//    RetroAchievements usa depois de dobrar espelhos). Vega: RAM interna em
//    0x0000-0x07FF e RAM do cartucho em 0x6000.
//  - mem_read nao tem efeito colateral: nao toca registro, barramento nem
//    estado do core. Fora das regioes devolve 0.
//  - mem_write muda so a memoria (como um cheat); fora das regioes nao faz
//    nada. O resultado continua deterministico: a escrita faz parte da entrada.
//  - Sem alocacao em mem_read e mem_write (rodam a cada quadro, junto do
//    Run-Ahead). memory_regions so muda em load_rom.
#include <cstdint>
#include <span>

namespace playtendo {

enum class MemEndian : uint8_t { Little, Big };

struct MemoryRegion {
    const char* name = "";   // ex.: "WRAM", "PRG-RAM", "RDRAM"
    uint32_t base = 0;       // endereco logico do primeiro byte
    uint32_t size = 0;       // em bytes
    MemEndian endian = MemEndian::Little;  // ordem nativa das leituras largas
};

class IMemoryMap {
public:
    virtual ~IMemoryMap() = default;

    virtual std::span<const MemoryRegion> memory_regions() const = 0;
    virtual uint8_t mem_read(uint32_t address) const = 0;
    virtual void mem_write(uint32_t address, uint8_t value) = 0;
};

} // namespace playtendo
