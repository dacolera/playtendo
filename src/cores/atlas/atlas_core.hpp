#pragma once
// Atlas: console SNES completo atras do contrato ICore.
#include <cstdio>
#include <type_traits>
#include <vector>

#include "cart.hpp"
#include "core_interface/icore.hpp"
#include "cpu.hpp"
#include "cx4.hpp"
#include "msu1.hpp"
#include "sdd1.hpp"
#include "st018.hpp"
#include "dsp.hpp"
#include "gsu.hpp"
#include "obc1.hpp"
#include "upd7725.hpp"
#include "sa1.hpp"
#include "smp.hpp"
#include "ppu.hpp"

namespace playtendo::atlas {

struct DmaChannel {
    uint8_t dmap = 0xFF, bbad = 0xFF;
    uint16_t a1t = 0xFFFF;
    uint8_t a1b = 0xFF, dasb = 0xFF;
    uint16_t das = 0xFFFF;
    uint16_t a2a = 0xFFFF;
    uint8_t ntrl = 0xFF, unused = 0xFF;
    uint8_t hdma_do = 0, hdma_done = 1, pad_[2] = {};
};
static_assert(std::has_unique_object_representations_v<DmaChannel>);

struct SystemState {
    uint64_t master = 0;          // ciclos do relogio mestre desde que ligou
    uint64_t cpu_cycles = 0;
    uint16_t hclock = 0, vcounter = 0;
    uint16_t htime = 0x1FF, vtime = 0x1FF;
    uint16_t wrdiv = 0xFFFF, rddiv = 0, rdmpy = 0, autojoy_left = 0;
    uint16_t joy[4] = {};          // $4218-$421F
    uint32_t wram_addr = 0;        // $2181-$2183
    uint32_t joy_shift[2] = {};    // leitura manual por $4016/$4017
    uint8_t field = 0, nmitimen = 0, wrio = 0xFF, memsel = 0;
    uint8_t rdnmi = 0, timeup = 0, nmi_line = 0, nmi_pending = 0;
    uint8_t nmi_sampled = 0, irq_sampled = 0, hdmaen = 0, mdr = 0;
    uint8_t wrmpya = 0xFF, wrmpyb = 0xFF, wrdivb = 0xFF, math_mode = 0;
    uint8_t math_step = 0, math_b = 0, joy_strobe = 0, frame_done = 0;
    uint8_t irq_cpu = 0;   // pedido de IRQ como a CPU o ve (4 clocks depois do TIMEUP)
    // Transferencias a espera de um inicio de ciclo da CPU: HDMA da linha,
    // inicializacao do HDMA e DMA geral (mascara de $420B). O primeiro inicio
    // de ciclo depois do pedido so passa o aviso adiante (xfer_delay).
    uint8_t hdma_pending = 0, hinit_pending = 0, dma_pending = 0, xfer_delay = 0;
    // Relogio mestre & 7 no inicio da linha: o refresh da DRAM e o HDMA init
    // andam com o alinhamento da CPU.
    uint8_t line_phase = 0;
    // Entrelacado visto no fim da linha 0: decide se o quadro tem a linha
    // extra (uma escrita em SETINI depois disso so vale no proximo).
    uint8_t frame_interlace = 0;
    uint8_t pad_[9] = {};
    // Relogio do SMP (1,024 MHz) contra o mestre: resto da conversao e
    // ciclos que o SMP ainda deve executar para alcancar a CPU.
    int64_t apu_accum = 0, apu_debt = 0;
};
static_assert(std::has_unique_object_representations_v<SystemState>);

class AtlasCore final : public ICore, private CpuBus, private SmpBus {
public:
    AtlasCore();
    ~AtlasCore() override;

    void set_firmware(Firmware id, std::span<const uint8_t> data) override;
    void set_region(Region region) override { region_hint_ = region; }
    void set_media(MediaProvider* media) override { media_ = media; }
    bool load_rom(std::span<const uint8_t> rom_data) override;
    void reset(bool hard_reset) override;
    AvInfo av_info() const override;
    void run_frame(const InputFrame& input, bool render_video) override;

    size_t state_size() const override;
    bool serialize(std::span<uint8_t> buffer) const override;
    bool unserialize(std::span<const uint8_t> buffer) override;

    std::span<uint8_t> battery_ram() override;
    const uint32_t* get_framebuffer(uint32_t& width, uint32_t& height) const override;
    std::span<const int16_t> get_audio_samples() const override;

    // Ferramentas e testes.
    void set_ram_init(uint8_t v) { ram_init_ = v; }
    void set_trace(std::FILE* out, uint64_t from, uint64_t count) { cpu_.set_trace(out, from, count); }
    uint8_t debug_read(uint32_t addr) { return peek(addr); }
    const CpuState& cpu_state() const { return cpu_.s; }
    uint64_t instructions() const { return cpu_.instructions(); }
    const SystemState& sys_state() const { return sys_; }
    const Ppu& ppu() const { return ppu_; }
    const CartInfo& cart() const { return cart_; }
    const Smp& smp() const { return smp_; }
    const Dsp& dsp() const { return dsp_; }
    Sa1* sa1() { return sa1_on_ ? &sa1_ : nullptr; }
    Gsu* gsu() { return gsu_on_ ? &gsu_ : nullptr; }
    // O coprocessador do cartucho pode rodar (falso sem suporte ou sem firmware).
    bool coproc_ready() const;

private:
    // CpuBus
    uint8_t read(uint32_t addr) override;
    void write(uint32_t addr, uint8_t value) override;
    void idle() override;
    uint8_t peek(uint32_t addr) override;
    bool nmi_sampled() const override { return sys_.nmi_sampled; }
    bool irq_sampled() const override { return sys_.irq_sampled; }
    bool irq_line() const { return sys_.irq_cpu || (sa1_on_ && sa1_.snes_irq()) || (gsu_on_ && gsu_.snes_irq()); }
    void nmi_taken() override { sys_.nmi_pending = 0; sys_.nmi_sampled = 0; }
    bool wake_line() const override { return sys_.nmi_pending || irq_line(); }
    uint32_t beam() const override { return (uint32_t(sys_.vcounter) << 16) | (sys_.hclock >> 2); }

    // SmpBus
    uint8_t dsp_read(uint8_t addr) override { return dsp_.read(addr); }
    void dsp_write(uint8_t addr, uint8_t value) override { dsp_.write(addr, value); }
    void dsp_clock() override { dsp_.clock(); }
    void sync_apu();
    void ppu_catch_up();

    unsigned speed(uint32_t addr) const;
    void begin_cycle(unsigned speed);
    void advance(unsigned clocks);
    uint16_t line_length() const;
    uint16_t line_count() const;
    uint16_t irq_position() const;
    void new_line();
    void update_nmi_line();

    uint8_t bus_read(uint32_t addr);
    void bus_write(uint32_t addr, uint8_t value);
    uint8_t bbus_read(uint8_t reg);
    void bbus_write(uint8_t reg, uint8_t value);
    uint8_t reg_read(uint16_t addr);
    void reg_write(uint16_t addr, uint8_t value);
    bool dma_a_valid(uint32_t addr) const;
    uint8_t dma_a_read(uint32_t addr);
    void dma_a_write(uint32_t addr, uint8_t value);

    void dma_checkpoint();
    unsigned run_dma(uint8_t mask);
    unsigned hdma_run(unsigned base = 0);
    unsigned hdma_init();
    void xfer_synced(int kind, unsigned speed);
    void math_step();
    void autojoy_latch();

    Cpu cpu_;
    Ppu ppu_;
    Smp smp_;
    Dsp dsp_;
    SystemState sys_;
    DmaChannel dma_[8];
    std::vector<uint8_t> wram_;   // 128 KB
    std::vector<uint8_t> rom_;
    std::vector<uint8_t> sram_;
    CartInfo cart_;
    Sa1 sa1_;
    Gsu gsu_;
    Obc1 obc1_;
    Upd7725 upd_;
    Cx4 cx4_;
    bool cx4_on_ = false;
    Sdd1 sdd1_;
    bool sdd1_on_ = false;
    // Canais com DMA geral pendente ou em andamento; a inicializacao ou a
    // transferencia de HDMA no mesmo canal cancela o DMA dele.
    // Um DMA comeca e termina dentro de uma escrita em $420B: fora do estado.
    uint8_t dma_active_ = 0;
    // Clocks ja gastos pelo HDMA que roda num bloco so (o relogio anda no
    // fim): as escritas na PPU acontecem nesse ponto da linha.
    uint16_t xfer_ofs_ = 0;
    std::vector<int16_t> audio_carry_;  // audio de quadros ainda nao entregues
    Msu1 msu_;
    bool msu_on_ = false;
    MediaProvider* media_ = nullptr;
    St018 st018_;
    bool st018_on_ = false;
    bool sa1_on_ = false, gsu_on_ = false, obc1_on_ = false, dsp_on_ = false;
    enum class DspMap : uint8_t { Lo1M, Lo2M, Hi, Lo20, St01x } dsp_map_ = DspMap::Lo1M;
    std::vector<uint8_t> firmware_[size_t(Firmware::Count)];
    void setup_dsp();
    bool dsp_hit(uint32_t addr, bool& sr) const;
    bool st01x_area(uint32_t addr) const;
    bool st01x_ram(uint32_t addr) const;
    uint8_t gsu_version() const;
    bool chip_on() const { return sa1_on_ || gsu_on_; }
    uint8_t chip_read(uint32_t addr) { return sa1_on_ ? sa1_.snes_read(addr, sys_.mdr) : gsu_.snes_read(addr, sys_.mdr); }
    void chip_write(uint32_t addr, uint8_t v) { sa1_on_ ? sa1_.snes_write(addr, v) : gsu_.snes_write(addr, v); }
    Region region_hint_ = Region::NTSC;
    bool pal_ = false;
    uint8_t ram_init_ = 0x55;
    InputFrame input_{};
    std::vector<int16_t> audio_;
};

} // namespace playtendo::atlas
