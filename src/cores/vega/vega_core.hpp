#pragma once
// Vega: console NES completo atras do contrato ICore.
#include <array>
#include <cstdio>
#include <memory>
#include <vector>

#include "apu.hpp"
#include "cart.hpp"
#include "core_interface/icore.hpp"
#include "core_interface/imemory_map.hpp"
#include "cpu.hpp"
#include "ppu.hpp"

namespace playtendo::vega {

struct SystemState {
    uint64_t master_clock = 0;   // em ciclos do cristal (21,477272 MHz no NTSC)
    uint64_t ppu_clock = 0;      // instante do proximo dot da PPU
    uint64_t cpu_cycle = 0;
    uint8_t open_bus = 0;
    uint8_t oam_dma_pending = 0;
    uint8_t dmc_dma_pending = 0;
    uint8_t apu_ticked = 0;      // APU ja avancou no ciclo atual
    uint8_t pad_last_bit[2] = {}; // bit devolvido na ultima leitura de cada porta
    uint8_t pad0_[2] = {};
    uint64_t pad_last_read[2] = {~0ull, ~0ull};
    uint8_t oam_dma_page = 0;
    uint8_t pad_strobe = 0;
    uint8_t pad_shift[2] = {};
    uint8_t pad_latched[2] = {};
    uint8_t pad_out = 0;         // bit 0 escrito em $4016, ainda nao visto na saida OUT0
    uint8_t int_bus = 0;         // barramento interno do 2A03 (ultimo byte da CPU)
};

// Contadores para ferramentas (deteccao de placa em dumps sem header).
// Fora do estado serializado; nao afetam a emulacao.
struct ProbeStats {
    uint32_t nt_writes[4] = {};       // escritas do PPU por quadrante de nametable
    uint32_t wram_writes = 0, wram_reads = 0;
};

class VegaCore final : public ICore, public IMemoryMap, private CpuBus, private PpuBus, private ApuDmaBus {
public:
    VegaCore();
    ~VegaCore() override;

    void set_firmware(Firmware id, std::span<const uint8_t> data) override;
    bool load_rom(std::span<const uint8_t> rom_data) override;
    void set_region(Region region) override { region_hint_ = region; }
    // Famicom Disk System: lados da imagem, lado no drive e troca (-1 ejeta).
    int disk_sides() const;
    int disk_side() const;
    void insert_disk(int side);
    // Troca de lado automatica pelo ID que a BIOS pede (desligada por padrao).
    void set_disk_auto(bool on) { disk_auto_ = on; }
    // Valor da RAM interna e da RAM do cartucho ao ligar (o hardware liga com
    // lixo; $FF e o padrao porque e o que mais jogos esperam). Chamar antes de
    // load_rom para valer tambem na RAM do cartucho.
    void set_ram_init(uint8_t value) { ram_init_ = value; }
    // Trava do PPU depois de ligar ou do reset (NES); o Famicom nao tem.
    void set_ppu_warmup(bool on) { ppu_.set_warmup(on); }
    // Depuracao: imprime as instrucoes de numero from a from + count - 1.
    void set_trace(std::FILE* out, uint64_t from, uint64_t count) {
        trace_out_ = out;
        trace_from_ = from;
        trace_count_ = count;
        trace_index_ = 0;
    }
    void reset(bool hard_reset) override;
    AvInfo av_info() const override;
    void run_frame(const InputFrame& input, bool render_video) override;

    size_t state_size() const override;
    bool serialize(std::span<uint8_t> buffer) const override;
    bool unserialize(std::span<const uint8_t> buffer) override;

    std::span<uint8_t> battery_ram() override;
    const uint32_t* get_framebuffer(uint32_t& width, uint32_t& height) const override;
    std::span<const int16_t> get_audio_samples() const override;

    // IMemoryMap: RAM interna em 0x0000-0x07FF (sem espelhos) e a RAM do
    // cartucho em 0x6000, quando houver.
    std::span<const MemoryRegion> memory_regions() const override {
        return {regions_.data(), region_count_};
    }
    uint8_t mem_read(uint32_t address) const override;
    void mem_write(uint32_t address, uint8_t value) override;

    // Ferramentas e testes: leitura sem efeito colateral.
    uint8_t peek(uint16_t addr);
    uint8_t nt_peek(uint16_t addr) const { return mapper_ ? mapper_->nt_peek(addr) : 0; }
    uint64_t frame_count() const { return frames_; }
    const CpuState& cpu_state() const { return cpu_.state(); }
    const ApuState& apu_state() const { return apu_.state(); }
    const PpuState& ppu_state() const { return ppu_.state(); }
    const ProbeStats& probe_stats() const { return probe_; }

private:
    // CpuBus
    uint8_t cpu_read(uint16_t addr) override;
    void cpu_write(uint16_t addr, uint8_t value) override;
    bool nmi_line() const override { return ppu_.nmi_line(); }
    bool irq_line() const override;
    uint32_t dma_count() const override { return dma_count_; }
    // PpuBus
    uint8_t ppu_read(uint16_t addr) override { return mapper_->ppu_read(addr); }
    void ppu_write(uint16_t addr, uint8_t value) override {
        if (addr >= 0x2000 && addr < 0x3000) probe_.nt_writes[(addr >> 10) & 3]++;
        mapper_->ppu_write(addr, value);
    }
    void ppu_addr_bus(uint16_t addr) override { mapper_->ppu_addr(addr); }
    // ApuDmaBus
    void request_dmc_dma() override { sys_.dmc_dma_pending = 1; }

    ProbeStats probe_;
    bool vs_ = false;          // Vs. System
    bool fds_ = false;         // Famicom Disk System
    bool disk_auto_ = false;
    void disk_auto_swap();
    std::vector<uint8_t> fds_bios_;
    uint8_t vs_dip_ = 0;       // DIP switches 1-8 (bit 0 = DIP 1)
    uint32_t dma_count_ = 0; // fora do estado: so compara dentro de uma instrucao

    void apu_step();
    void begin_cycle(bool read);
    void end_cycle(bool read);
    void run_ppu_until(uint64_t clock);
    uint8_t bus_read(uint16_t addr);
    void bus_write(uint16_t addr, uint8_t value);
    void run_oam_dma(uint16_t halted_addr);
    void run_dmc_dma(uint16_t halted_addr);
    void dmc_get_cycle(uint16_t halted_addr);
    uint8_t dma_read(uint16_t addr, uint16_t halted_addr, bool oam);
    uint8_t vs_port_bits(int port, uint8_t bit) const;
    void latch_pads();

    Cpu cpu_;
    Ppu ppu_;
    Apu apu_;
    std::unique_ptr<Mapper> mapper_;
    // Estado do cartucho logo apos a criacao: o reset(true) volta a ele (power
    // cycle), preservando so a RAM com bateria.
    std::vector<uint8_t> mapper_power_on_;
    std::vector<uint8_t> battery_scratch_;
    SystemState sys_;
    uint8_t ram_[2048] = {};

    InputFrame input_{};
    std::array<uint16_t, Ppu::kWidth * Ppu::kHeight> pixels_{};
    std::array<uint32_t, Ppu::kWidth * Ppu::kHeight> rgb_{};
    std::array<uint32_t, 512> palette_{};
    std::array<int16_t, 2 * 2048> audio_{};
    void apply_region();
    uint8_t ram_init_ = 0xFF;
    void trace_line();
    std::FILE* trace_out_ = nullptr;
    uint64_t trace_from_ = 0, trace_count_ = 0, trace_index_ = 0;
    Region region_ = Region::NTSC, region_hint_ = Region::NTSC;
    uint64_t cpu_div_ = 12, ppu_div_ = 4, read_phase_ = 8, write_phase_ = 7;
    size_t audio_count_ = 0;
    uint64_t frames_ = 0;
    std::array<MemoryRegion, 2> regions_{};
    size_t region_count_ = 0;
};

} // namespace playtendo::vega
