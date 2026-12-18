#pragma once
// Vega: cartucho (formato iNES / NES 2.0) e base dos mappers.
//
// Bancos sao guardados como deslocamentos, nao ponteiros, para o estado ser
// copiado com memcpy (Run-Ahead e save states).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace playtendo::vega {

enum class Mirroring : uint8_t { Horizontal, Vertical, SingleA, SingleB, FourScreen };

struct CartInfo {
    uint16_t mapper = 0;
    uint8_t submapper = 0;
    size_t prg_rom_size = 0;
    size_t chr_rom_size = 0;
    size_t prg_ram_size = 0;   // RAM de trabalho em $6000 (com ou sem bateria)
    size_t chr_ram_size = 0;
    Mirroring mirroring = Mirroring::Horizontal;
    bool battery = false;
    bool nes2 = false;
    uint8_t timing = 0;        // NES 2.0: 0 NTSC, 1 PAL, 2 multi, 3 Dendy
    // Vs. System: placa de fliperama. vs_ppu e vs_hw seguem o byte 13 do NES 2.0
    // (tipo de PPU RGB e tipo de hardware/protecao).
    uint8_t vs = 0, vs_ppu = 0, vs_hw = 0;
};

// Le o header; devolve false se o arquivo nao for iNES valido.
bool parse_ines(std::span<const uint8_t> rom, CartInfo& info, size_t& prg_offset);

struct MapperBaseState {
    uint32_t prg_off[4] = {};   // janelas de 8 KB em $8000, $A000, $C000, $E000
    uint32_t chr_off[8] = {};   // janelas de 1 KB em $0000-$1FFF
    // Pagina de 1 KB por nametable: 0-1 CIRAM, 2-3 RAM extra (quatro telas),
    // kNtChr + n = banco n de 1 KB da CHR ROM (Sunsoft-4).
    uint16_t nt_page[4] = {};
    uint8_t prg_ram_enabled = 1;
    uint8_t prg_ram_writable = 1;
    uint8_t pad_[2] = {};
};

constexpr uint16_t kNtChr = 0x100;

class Mapper {
public:
    Mapper(const CartInfo& info, std::span<const uint8_t> prg, std::span<const uint8_t> chr);
    virtual ~Mapper() = default;

    // $4020-$FFFF
    virtual uint8_t cpu_read(uint16_t addr, uint8_t open_bus);
    virtual void cpu_write(uint16_t addr, uint8_t value);
    // Leitura sem efeito colateral (ferramentas e testes).
    virtual uint8_t peek(uint16_t addr) { return cpu_read(addr, 0); }
    // $0000-$2FFF da PPU
    virtual uint8_t ppu_read(uint16_t addr);
    // Leitura de nametable sem efeito colateral (ferramentas de depuracao).
    uint8_t nt_peek(uint16_t addr) const {
        const uint16_t page = base_.nt_page[(addr >> 10) & 3];
        if (page >= kNtChr) return chr_[size_t(page - kNtChr) * 1024 + (addr & 0x3FF)];
        return ciram_[page * 1024 + (addr & 0x3FF)];
    }
    virtual void ppu_write(uint16_t addr, uint8_t value);
    virtual void ppu_addr(uint16_t /*addr*/) {}
    // Escrita da CPU num registro do PPU ($2000-$2007): o MMC5 espia $2000 e $2001.
    virtual void ppu_reg_write(uint16_t /*reg*/, uint8_t /*value*/) {}
    virtual void cpu_cycle() {}
    // Escrita em $4016 (saidas OUT0-OUT2 do 2A03): o Vs. System usa OUT2 para bancos.
    virtual void out_latch(uint8_t /*value*/) {}
    virtual bool irq() const { return false; }
    // Som de expansao, na escala do mixer da APU (0 sem chip de som).
    virtual double audio_out() const { return 0.0; }
    virtual void reset(bool /*hard*/) {}

    // Serializacao: base + memoria do cartucho + estado do mapper.
    size_t state_size() const;
    void save(uint8_t* out) const;
    void load(const uint8_t* in);

    std::span<uint8_t> battery_ram();
    // RAM do cartucho ao ligar (antes de a plataforma carregar o save).
    void fill_prg_ram(uint8_t value) { std::fill(prg_ram_.begin(), prg_ram_.end(), value); }
    // RAM de trabalho em $6000 (com ou sem bateria), sem passar pelo
    // controle de habilitacao do mapper. Para o mapa de memoria logico.
    std::span<uint8_t> work_ram() { return prg_ram_; }
    std::span<const uint8_t> work_ram() const { return prg_ram_; }
    const CartInfo& info() const { return info_; }

protected:
    virtual size_t extra_size() const { return 0; }
    virtual void save_extra(uint8_t*) const {}
    virtual void load_extra(const uint8_t*) {}

    // Utilitarios de banco. Tamanhos em KB; banco negativo conta do fim.
    void set_prg8(int slot, int bank);
    void set_prg16(int slot, int bank);  // slot 0 = $8000, 1 = $C000
    void set_prg32(int bank);
    void set_chr1(int slot, int bank);
    void set_chr2(int slot, int bank);
    void set_chr4(int slot, int bank);
    void set_chr8(int bank);
    void set_mirroring(Mirroring m);
    void set_nt_chr(int slot, int bank);  // nametable vinda da CHR ROM

    uint8_t prg_ram_read(uint16_t addr, uint8_t open_bus) const;
    void prg_ram_write(uint16_t addr, uint8_t v);

    CartInfo info_;
    std::vector<uint8_t> prg_rom_;
    std::vector<uint8_t> chr_;      // CHR ROM ou CHR RAM
    bool chr_is_ram_ = false;
    std::vector<uint8_t> prg_ram_;
    uint8_t ciram_[4096] = {};      // 2 KB do console + 2 KB extra (quatro telas)
    MapperBaseState base_;
};

std::unique_ptr<Mapper> create_mapper(std::span<const uint8_t> rom_file);

// Monta uma imagem NES 2.0 (header + PRG + CHR) a partir de um dump sem header
// e da descricao da placa (games.db ou deteccao). raw = PRG seguido da CHR.
std::vector<uint8_t> build_ines(std::span<const uint8_t> raw, const CartInfo& info);

} // namespace playtendo::vega
