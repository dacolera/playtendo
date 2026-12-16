#include "vega_core.hpp"
#include "unif.hpp"

#include <cstring>

#include "palette.hpp"

namespace playtendo::vega {
namespace {
// NTSC: CPU = mestre / 12, PPU = mestre / 4.
constexpr uint64_t kCpuDivider = 12;
constexpr uint64_t kPpuDivider = 4;
// Ponto do ciclo de CPU em que o acesso ao barramento acontece.
constexpr uint64_t kReadPhase = 8;
constexpr uint64_t kWritePhase = 7;
constexpr double kCpuHz = 21477272.0 / 12.0;
} // namespace

VegaCore::VegaCore() : cpu_(*this), ppu_(*this), apu_(*this) {
    palette_ = generate_ntsc_palette();
    ppu_.set_output(pixels_.data());
    apu_.set_output(audio_.data(), audio_.size() / 2, kCpuHz, 48000.0);
}

VegaCore::~VegaCore() = default;

void VegaCore::set_firmware(Firmware, std::span<const uint8_t>) {}

bool VegaCore::load_rom(std::span<const uint8_t> rom_data) {
    if (is_unif(rom_data)) {
        std::vector<uint8_t> image;
        if (!unif_to_ines(rom_data, image)) return false;
        mapper_ = create_mapper(image);
    } else {
        mapper_ = create_mapper(rom_data);
    }
    probe_ = ProbeStats{};
    if (!mapper_) return false;
    reset(true);
    return true;
}

void VegaCore::reset(bool hard_reset) {
    if (!mapper_) return;
    if (hard_reset) {
        sys_ = SystemState{};
        std::memset(ram_, 0xFF, sizeof(ram_));
        ppu_.power_on();
        apu_.power_on();
        mapper_->reset(true);
        cpu_.power_on();
    } else {
        ppu_.reset();
        apu_.reset();
        mapper_->reset(false);
        cpu_.reset();
    }
}

AvInfo VegaCore::av_info() const {
    AvInfo info;
    info.fps = 21477272.0 / 4.0 / (341.0 * 262.0 - 0.5);
    info.sample_rate = 48000;
    info.max_width = Ppu::kWidth;
    info.max_height = Ppu::kHeight;
    info.region = Region::NTSC;
    return info;
}

// ---------------------------------------------------------------- relogio

void VegaCore::run_ppu_until(uint64_t clock) {
    while (sys_.ppu_clock + kPpuDivider <= clock) {
        sys_.ppu_clock += kPpuDivider;
        ppu_.tick();
    }
}

void VegaCore::apu_step() {
    if (!sys_.apu_ticked) {
        apu_.tick(mapper_->audio_out());
        sys_.apu_ticked = 1;
    }
}

void VegaCore::begin_cycle(bool read) {
    apu_step();
    sys_.master_clock += read ? kReadPhase : kWritePhase;
    run_ppu_until(sys_.master_clock);
}

void VegaCore::end_cycle(bool read) {
    sys_.master_clock += kCpuDivider - (read ? kReadPhase : kWritePhase);
    run_ppu_until(sys_.master_clock);
    sys_.cpu_cycle++;
    sys_.apu_ticked = 0;
    mapper_->cpu_cycle();
}

// ---------------------------------------------------------------- barramento da CPU

uint8_t VegaCore::cpu_read(uint16_t addr) {
    // A APU avanca antes: um pedido de DMA gerado neste ciclo ja para a CPU nele.
    apu_step();
    if (sys_.dmc_dma_pending && !sys_.oam_dma_pending) run_dmc_dma(addr);
    if (sys_.oam_dma_pending) run_oam_dma(addr);
    begin_cycle(true);
    const uint8_t v = bus_read(addr);
    end_cycle(true);
    return v;
}

void VegaCore::cpu_write(uint16_t addr, uint8_t value) {
    begin_cycle(false);
    bus_write(addr, value);
    end_cycle(false);
}

bool VegaCore::irq_line() const { return mapper_->irq() || apu_.irq(); }

uint8_t VegaCore::bus_read(uint16_t addr) {
    uint8_t v = sys_.open_bus;
    if (addr < 0x2000) {
        v = ram_[addr & 0x7FF];
    } else if (addr < 0x4000) {
        v = ppu_.read_reg(addr);
    } else if (addr < 0x4020) {
        if (addr == 0x4016 || addr == 0x4017) {
            const int port = addr & 1;
            uint8_t bit;
            if (sys_.pad_strobe) {
                bit = sys_.pad_latched[port] & 1;
            } else {
                bit = sys_.pad_shift[port] & 1;
                // O registro anda na borda do /OE: leituras em ciclos seguidos
                // (DMA repetindo a leitura) contam uma vez so.
                if (sys_.pad_last_read[port] + 1 != sys_.cpu_cycle)
                    sys_.pad_shift[port] = uint8_t((sys_.pad_shift[port] >> 1) | 0x80);
            }
            sys_.pad_last_read[port] = sys_.cpu_cycle;
            v = uint8_t((sys_.open_bus & 0xE0) | bit);
        } else if (addr == 0x4015) {
            v = apu_.read_status(sys_.open_bus);
            sys_.open_bus = uint8_t((sys_.open_bus & 0x20) | (v & ~0x20)); // $4015 nao carrega o barramento
            return v;
        }
    } else {
        if (addr >= 0x6000 && addr < 0x8000) probe_.wram_reads++;
        v = mapper_->cpu_read(addr, sys_.open_bus);
    }
    sys_.open_bus = v;
    return v;
}

void VegaCore::latch_pads() {
    for (int p = 0; p < 2; ++p) {
        const uint32_t b = input_.port[p].buttons;
        uint8_t s = 0;
        if (b & BTN_A) s |= 0x01;
        if (b & BTN_B) s |= 0x02;
        if (b & BTN_SELECT) s |= 0x04;
        if (b & BTN_START) s |= 0x08;
        if (b & BTN_UP) s |= 0x10;
        if (b & BTN_DOWN) s |= 0x20;
        if (b & BTN_LEFT) s |= 0x40;
        if (b & BTN_RIGHT) s |= 0x80;
        // Direcoes opostas ao mesmo tempo sao impossiveis no controle original.
        if ((s & 0x30) == 0x30) s &= uint8_t(~0x30);
        if ((s & 0xC0) == 0xC0) s &= uint8_t(~0xC0);
        sys_.pad_latched[p] = s;
        sys_.pad_shift[p] = s;
    }
}

void VegaCore::bus_write(uint16_t addr, uint8_t value) {
    sys_.open_bus = value;
    if (addr < 0x2000) {
        ram_[addr & 0x7FF] = value;
    } else if (addr < 0x4000) {
        ppu_.write_reg(addr, value);
        mapper_->ppu_reg_write(uint16_t(addr & 0x2007), value);
    } else if (addr < 0x4020) {
        if (addr == 0x4014) {
            sys_.oam_dma_page = value;
            sys_.oam_dma_pending = 1;
        } else if (addr == 0x4016) {
            const uint8_t strobe = value & 1;
            if (strobe || sys_.pad_strobe) latch_pads();
            sys_.pad_strobe = strobe;
        } else if (addr <= 0x4013 || addr == 0x4015 || addr == 0x4017) {
            apu_.write(addr, value);
        }
    } else {
        if (addr >= 0x6000 && addr < 0x8000) probe_.wram_writes++;
        mapper_->cpu_write(addr, value);
    }
}

void VegaCore::run_oam_dma(uint16_t halted_addr) {
    sys_.oam_dma_pending = 0;
    // Ciclo de parada: a CPU repete a leitura que ia fazer.
    begin_cycle(true);
    bus_read(halted_addr);
    end_cycle(true);
    // Alinhamento: as leituras da DMA caem em ciclos pares.
    if (sys_.cpu_cycle & 1) {
        begin_cycle(true);
        bus_read(halted_addr);
        end_cycle(true);
    }
    const uint16_t base = uint16_t(sys_.oam_dma_page << 8);
    for (int i = 0; i < 256; ++i) {
        // Busca do DMC no meio da DMA de OAM: usa um ciclo de leitura e o
        // seguinte realinha.
        if (sys_.dmc_dma_pending) {
            dmc_get_cycle();
            begin_cycle(true);
            bus_read(halted_addr);
            end_cycle(true);
        }
        begin_cycle(true);
        const uint8_t v = bus_read(uint16_t(base | i));
        end_cycle(true);
        begin_cycle(false);
        ppu_.write_oam_dma(v);
        end_cycle(false);
    }
}

void VegaCore::dmc_get_cycle() {
    sys_.dmc_dma_pending = 0;
    begin_cycle(true);
    const uint8_t v = bus_read(apu_.dmc_dma_addr());
    end_cycle(true);
    apu_.dmc_dma_complete(v);
}

void VegaCore::run_dmc_dma(uint16_t halted_addr) {
    // Parada + ciclo falso, ambos repetindo a leitura da CPU (efeito colateral
    // em $4016 e $2007, como no console), alinhamento e a leitura da amostra.
    begin_cycle(true);
    bus_read(halted_addr);
    end_cycle(true);
    begin_cycle(true);
    bus_read(halted_addr);
    end_cycle(true);
    if (sys_.cpu_cycle & 1) {
        begin_cycle(true);
        bus_read(halted_addr);
        end_cycle(true);
    }
    dmc_get_cycle();
}

uint8_t VegaCore::peek(uint16_t addr) {
    if (addr < 0x2000) return ram_[addr & 0x7FF];
    if (addr >= 0x4020) return mapper_->peek(addr);
    return 0;
}

// ---------------------------------------------------------------- quadro

void VegaCore::run_frame(const InputFrame& input, bool render_video) {
    if (!mapper_) return;
    input_ = input;
    if (sys_.pad_strobe) latch_pads();
    ppu_.set_render(render_video);
    // Limite de seguranca: um quadro NTSC tem ~29781 ciclos de CPU.
    for (int guard = 0; guard < 200000; ++guard) {
        cpu_.step();
        if (ppu_.take_frame_done()) break;
    }
    if (render_video) {
        for (size_t i = 0; i < pixels_.size(); ++i) rgb_[i] = palette_[pixels_[i] & 0x1FF];
    }
    audio_count_ = apu_.take_samples();
    frames_++;
}

// ---------------------------------------------------------------- estado

size_t VegaCore::state_size() const {
    if (!mapper_) return 0;
    return sizeof(CpuState) + sizeof(PpuState) + sizeof(ApuState) + sizeof(SystemState) + sizeof(ram_) +
           mapper_->state_size();
}

bool VegaCore::serialize(std::span<uint8_t> buffer) const {
    if (!mapper_ || buffer.size() < state_size()) return false;
    uint8_t* p = buffer.data();
    std::memcpy(p, &cpu_.state(), sizeof(CpuState)); p += sizeof(CpuState);
    std::memcpy(p, &ppu_.state(), sizeof(PpuState)); p += sizeof(PpuState);
    std::memcpy(p, &apu_.state(), sizeof(ApuState)); p += sizeof(ApuState);
    std::memcpy(p, &sys_, sizeof(sys_)); p += sizeof(sys_);
    std::memcpy(p, ram_, sizeof(ram_)); p += sizeof(ram_);
    mapper_->save(p);
    return true;
}

bool VegaCore::unserialize(std::span<const uint8_t> buffer) {
    if (!mapper_ || buffer.size() < state_size()) return false;
    const uint8_t* p = buffer.data();
    std::memcpy(&cpu_.state(), p, sizeof(CpuState)); p += sizeof(CpuState);
    std::memcpy(&ppu_.state(), p, sizeof(PpuState)); p += sizeof(PpuState);
    std::memcpy(&apu_.state(), p, sizeof(ApuState)); p += sizeof(ApuState);
    std::memcpy(&sys_, p, sizeof(sys_)); p += sizeof(sys_);
    std::memcpy(ram_, p, sizeof(ram_)); p += sizeof(ram_);
    mapper_->load(p);
    return true;
}

std::span<uint8_t> VegaCore::battery_ram() { return mapper_ ? mapper_->battery_ram() : std::span<uint8_t>{}; }

const uint32_t* VegaCore::get_framebuffer(uint32_t& width, uint32_t& height) const {
    width = Ppu::kWidth;
    height = Ppu::kHeight;
    return rgb_.data();
}

std::span<const int16_t> VegaCore::get_audio_samples() const { return {audio_.data(), audio_count_ * 2}; }

} // namespace playtendo::vega
