#include "vega_core.hpp"
#include "pod_state.hpp"
#include "unif.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

#include "fds.hpp"
#include "palette.hpp"

namespace playtendo::vega {
namespace {
// Relogio mestre e divisores de cada console. read/write: ponto do ciclo de
// CPU (em ciclos do mestre) em que o acesso ao barramento acontece. No NTSC
// esses pontos foram ajustados pelas ROMs de teste; no PAL e no Dendy eles
// ficam na mesma distancia em dots do PPU (estimativa, sem ROM de teste).
struct ClockSpec {
    double master_hz;
    uint64_t cpu_div, ppu_div, read_phase, write_phase;
};
constexpr ClockSpec kNtscClock = {21477272.0, 12, 4, 8, 7};
constexpr ClockSpec kPalClock = {26601712.5, 16, 5, 10, 9};
constexpr ClockSpec kDendyClock = {26601712.5, 15, 5, 10, 9};
const ClockSpec& clock_of(Region r) {
    return r == Region::PAL ? kPalClock : r == Region::Dendy ? kDendyClock : kNtscClock;
}
} // namespace

VegaCore::VegaCore() : cpu_(*this), ppu_(*this), apu_(*this) {
    palette_ = generate_ntsc_palette();
    ppu_.set_output(pixels_.data());
    apply_region();
}

void VegaCore::apply_region() {
    const ClockSpec& c = clock_of(region_);
    cpu_div_ = c.cpu_div;
    ppu_div_ = c.ppu_div;
    read_phase_ = c.read_phase;
    write_phase_ = c.write_phase;
    ppu_.set_timing(region_ == Region::PAL ? PpuTiming::Pal : region_ == Region::Dendy ? PpuTiming::Dendy : PpuTiming::Ntsc);
    apu_.set_pal(region_ == Region::PAL);
    apu_.set_output(audio_.data(), audio_.size() / 2, c.master_hz / double(c.cpu_div), 48000.0);
}

VegaCore::~VegaCore() = default;

void VegaCore::set_firmware(Firmware id, std::span<const uint8_t> data) {
    if (id == Firmware::FdsBios) fds_bios_.assign(data.begin(), data.end());
}

int VegaCore::disk_sides() const {
    return fds_ ? static_cast<const FdsMapper&>(*mapper_).side_count() : 0;
}
int VegaCore::disk_side() const { return fds_ ? static_cast<const FdsMapper&>(*mapper_).side() : -1; }
// Troca automatica de lado (conveniencia da plataforma, desligada por padrao):
// as rotinas de disco da BIOS recebem, depois do JSR, o endereco do ID de 10
// bytes do disco esperado (os bytes $0F-$18 do bloco 1). Os bytes 6 e 7 sao o
// lado e o numero do disco; $FF aceita qualquer um.
void VegaCore::disk_auto_swap() {
    const CpuState& c = cpu_.state();
    switch (c.pc) {
    case 0xE1F8: case 0xE237: case 0xE239: case 0xE2B7: case 0xE2BB: case 0xE301: case 0xE305: break;
    default: return;
    }
    const uint16_t ret = uint16_t(ram_[0x100 | uint8_t(c.s + 1)] | (ram_[0x100 | uint8_t(c.s + 2)] << 8));
    const uint16_t id = uint16_t(peek(uint16_t(ret + 1)) | (peek(uint16_t(ret + 2)) << 8));
    const uint8_t side = peek(uint16_t(id + 6)), disk = peek(uint16_t(id + 7));
    auto& m = static_cast<FdsMapper&>(*mapper_);
    const int cur = m.side();
    const int want_disk = disk == 0xFF ? (cur < 0 ? 0 : cur / 2) : disk;
    const int want_side = side == 0xFF ? (cur < 0 ? 0 : cur & 1) : (side & 1);
    const int want = want_disk * 2 + want_side;
    if (want != cur && want < m.side_count()) m.insert(want);
}

void VegaCore::insert_disk(int side) {
    if (fds_) static_cast<FdsMapper&>(*mapper_).insert(side);
}

bool VegaCore::load_rom(std::span<const uint8_t> rom_data) {
    region_count_ = 0;
    fds_ = is_fds_image(rom_data);
    if (fds_) {
        // Famicom Disk System: sem a BIOS do adaptador nao ha como rodar (LLE).
        mapper_ = create_fds(rom_data, fds_bios_);
        if (mapper_) static_cast<FdsMapper&>(*mapper_).set_auto(disk_auto_);
    } else if (is_unif(rom_data)) {
        std::vector<uint8_t> image;
        if (!unif_to_ines(rom_data, image)) return false;
        mapper_ = create_mapper(image);
    } else {
        mapper_ = create_mapper(rom_data);
    }
    probe_ = ProbeStats{};
    if (!mapper_) return false;
    // SRAM e WRAM reais ligam com ruido, nunca zeradas; jogos que conferem a
    // assinatura do save (Famicom Jump II) aceitam zeros como save valido.
    mapper_->fill_prg_ram(ram_init_);
    // Regiao: o header NES 2.0 manda; sem ele, a dica da plataforma.
    switch (mapper_->info().timing) {
    case 1: region_ = Region::PAL; break;
    case 3: region_ = Region::Dendy; break;
    default: region_ = mapper_->info().nes2 && mapper_->info().timing == 0 ? Region::NTSC : region_hint_; break;
    }
    apply_region();
    // Vs. System: PPU RGB (paleta propria) e, no 2C05, registradores trocados.
    const CartInfo& ci = mapper_->info();
    vs_ = ci.vs;
    palette_ = vs_ ? generate_rgb_palette(ci.vs_ppu) : generate_ntsc_palette();
    static constexpr uint8_t k2c05_id[4] = {0, 0x1D, 0x1C, 0x1B};  // -01 sem assinatura conhecida
    const bool is_2c05 = vs_ && ci.vs_ppu >= 8 && ci.vs_ppu <= 11;
    ppu_.set_2c05(is_2c05, is_2c05 ? k2c05_id[ci.vs_ppu - 8] : 0);
    regions_[0] = {"WRAM", 0x0000, sizeof(ram_), MemEndian::Little};
    region_count_ = 1;
    if (const auto wram = mapper_->work_ram(); !wram.empty())
        regions_[region_count_++] = {"PRG-RAM", 0x6000, uint32_t(std::min<size_t>(wram.size(), 0x2000)),
                                     MemEndian::Little};
    mapper_power_on_.resize(mapper_->state_size());
    mapper_->save(mapper_power_on_.data());
    battery_scratch_.resize(mapper_->battery_ram().size());
    reset(true);
    return true;
}

uint8_t VegaCore::mem_read(uint32_t address) const {
    if (address < sizeof(ram_)) return ram_[address];
    if (mapper_ && address >= 0x6000 && address < 0x8000) {
        const auto wram = std::as_const(*mapper_).work_ram();
        if (address - 0x6000 < wram.size()) return wram[address - 0x6000];
    }
    return 0;
}

void VegaCore::mem_write(uint32_t address, uint8_t value) {
    if (address < sizeof(ram_)) {
        ram_[address] = value;
        return;
    }
    if (mapper_ && address >= 0x6000 && address < 0x8000) {
        const auto wram = mapper_->work_ram();
        if (address - 0x6000 < wram.size()) wram[address - 0x6000] = value;
    }
}

void VegaCore::reset(bool hard_reset) {
    if (!mapper_) return;
    if (hard_reset) {
        // Power cycle: tudo volta ao estado de ligar, inclusive o cartucho
        // (registradores de banco, contadores, CHR-RAM). So a RAM com bateria
        // sobrevive. Assim ligar depois de jogar da o mesmo estado que ligar
        // do zero, e um replay desde o power-on e reproduzivel.
        const auto battery = mapper_->battery_ram();
        std::copy(battery.begin(), battery.end(), battery_scratch_.begin());
        mapper_->load(mapper_power_on_.data());
        std::copy(battery_scratch_.begin(), battery_scratch_.end(), battery.begin());
        sys_ = SystemState{};
        std::memset(ram_, ram_init_, sizeof(ram_));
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
    const ClockSpec& c = clock_of(region_);
    // NTSC: 262 linhas e um dot a menos a cada dois quadros; PAL e Dendy: 312.
    info.fps = region_ == Region::NTSC ? c.master_hz / double(c.ppu_div) / (341.0 * 262.0 - 0.5)
                                       : c.master_hz / double(c.ppu_div) / (341.0 * 312.0);
    info.sample_rate = 48000;
    info.max_width = Ppu::kWidth;
    info.max_height = Ppu::kHeight;
    info.region = region_;
    return info;
}

// ---------------------------------------------------------------- relogio

void VegaCore::run_ppu_until(uint64_t clock) {
    while (sys_.ppu_clock + ppu_div_ <= clock) {
        sys_.ppu_clock += ppu_div_;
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
    sys_.master_clock += read ? read_phase_ : write_phase_;
    run_ppu_until(sys_.master_clock);
}

void VegaCore::end_cycle(bool read) {
    sys_.master_clock += cpu_div_ - (read ? read_phase_ : write_phase_);
    run_ppu_until(sys_.master_clock);
    // OUT0 copia o latch de $4016 no fim de um ciclo get (pares, como os gets da DMA).
    if (!(sys_.cpu_cycle & 1) && (sys_.pad_out || sys_.pad_strobe)) {
        latch_pads();
        sys_.pad_strobe = sys_.pad_out;
    }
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
    // O barramento interno so muda com acessos da CPU (a DMA do DMC mexe
    // apenas no externo).
    sys_.int_bus = v;
    end_cycle(true);
    return v;
}

void VegaCore::cpu_write(uint16_t addr, uint8_t value) {
    sys_.int_bus = value;
    // A DMA abortada so ocupa o ciclo de parada; se a parada cai numa
    // escrita da CPU, ela nao acontece.
    if (sys_.dmc_dma_pending && apu_.dmc_dma_aborted()) {
        sys_.dmc_dma_pending = 0;
        apu_.dmc_dma_cancel();
    }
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
            } else if (sys_.pad_last_read[port] + 1 == sys_.cpu_cycle) {
                // O /OE fica baixo em leituras de ciclos seguidos (DMA ou
                // instrucao que le duas vezes): uma borda so, o mesmo bit.
                bit = sys_.pad_last_bit[port];
            } else {
                bit = sys_.pad_shift[port] & 1;
                sys_.pad_shift[port] = uint8_t((sys_.pad_shift[port] >> 1) | 0x80);
            }
            sys_.pad_last_bit[port] = bit;
            sys_.pad_last_read[port] = sys_.cpu_cycle;
            v = uint8_t((sys_.open_bus & 0xE0) | bit);
            if (vs_) v = vs_port_bits(port, bit);
        } else if (addr == 0x4015) {
            // $4015 e interno ao 2A03: o valor (o bit 5 vem do barramento
            // interno) nao passa pelo barramento externo.
            const uint8_t s = apu_.read_status(sys_.int_bus);
            sys_.int_bus = s;
            return s;
        }
    } else {
        if (addr >= 0x6000 && addr < 0x8000) probe_.wram_reads++;
        v = mapper_->cpu_read(addr, sys_.open_bus);
    }
    sys_.open_bus = v;
    return v;
}

// Vs. System: o 74LS240 dirige o byte inteiro. $4016: bit 2 servico, bits 3-4
// DIP 2 e 1, bit 5 moeda; $4017: bits 2-7 DIP 3 a 8. Moeda no L do controle 1,
// servico no R (so o bit $20: com os dois bits de moeda alguns jogos contam 2).
uint8_t VegaCore::vs_port_bits(int port, uint8_t bit) const {
    const uint32_t b = input_.port[0].buttons;
    if (port == 1) return uint8_t(bit | (vs_dip_ & 0xFC));
    uint8_t v = bit;
    if (b & BTN_R) v |= 0x04;
    if (vs_dip_ & 0x02) v |= 0x08;
    if (vs_dip_ & 0x01) v |= 0x10;
    if (b & BTN_L) v |= 0x20;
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
            // A saida OUT0 so copia o registrador no fim de um ciclo get.
            sys_.pad_out = value & 1;
            mapper_->out_latch(value);
        } else if (addr <= 0x4013 || addr == 0x4015 || addr == 0x4017) {
            apu_.write(addr, value);
        }
    } else {
        if (addr >= 0x6000 && addr < 0x8000) probe_.wram_writes++;
        mapper_->cpu_write(addr, value);
    }
}

// Leitura feita por uma DMA. Os registradores do 2A03 decodificam A15-A5 da
// CPU (parada no endereco que ia ler) e A4-A0 da DMA: so com a CPU em
// $4000-$401F eles respondem, e entao em qualquer endereco da DMA cujos bits
// baixos apontem para eles. Num controle o conflito poe no barramento os bits
// 7-5 da memoria e os baixos da porta. $4015 e interno ao chip: o barramento
// externo fica com a memoria, mas o registrador da DMA de OAM pega o status
// (e o devolve ao barramento na escrita em $2004).
uint8_t VegaCore::dma_read(uint16_t addr, uint16_t halted_addr, bool oam) {
    const bool active = (halted_addr & 0xFFE0) == 0x4000;
    const bool in_regs = (addr & 0xFFE0) == 0x4000;
    if (!active) return in_regs ? sys_.open_bus : bus_read(addr);
    const uint16_t reg = uint16_t(0x4000 | (addr & 0x1F));
    if (reg != 0x4015 && reg != 0x4016 && reg != 0x4017) return in_regs ? sys_.open_bus : bus_read(addr);
    if (reg == 0x4015 && oam && !in_regs) {
        // A DMA de OAM passa pelo barramento interno: o bit 5 do status vem
        // do byte de memoria lido no mesmo ciclo.
        const uint8_t m = bus_read(addr);
        sys_.int_bus = m;
        return bus_read(reg);
    }
    const uint8_t r = bus_read(reg);
    if (in_regs) return r;
    const uint8_t m = bus_read(addr);
    if (reg == 0x4015) return oam ? r : m;
    sys_.open_bus = uint8_t((m & 0xE0) | (r & 0x1F));
    return sys_.open_bus;
}

void VegaCore::run_oam_dma(uint16_t halted_addr) {
    dma_count_++;
    sys_.oam_dma_pending = 0;
    // Ciclo a ciclo: a OAM le nos ciclos get (pares) e escreve nos put. Um
    // pedido do DMC no meio usa o ciclo atual como parada e o seguinte como
    // ciclo falso, ambos sobrepostos a OAM; depois toma o proximo ciclo get
    // para ler a amostra, e a OAM espera. Ciclos sem trabalho repetem a
    // leitura que a CPU ia fazer.
    const uint16_t base = uint16_t(sys_.oam_dma_page << 8);
    int i = 0;
    bool have = false, halted = false;
    uint8_t v = 0;
    int dmc = 0;  // 0 nada, 1 parada feita, 2 falso feito (pronto para ler)
    for (;;) {
        apu_step();
        const bool get = !(sys_.cpu_cycle & 1);
        const bool dmc_new = sys_.dmc_dma_pending && dmc == 0;
        if (dmc == 2 && get) {
            dmc_get_cycle(halted_addr);
            dmc = 0;
            continue;
        }
        const bool oam_left = i < 256 || have;
        if (!oam_left && dmc == 0 && !dmc_new) break;
        if (halted && oam_left && !get && have) {
            begin_cycle(false);
            sys_.open_bus = v;  // a escrita em $2004 dirige o barramento
            ppu_.write_oam_dma(v);
            end_cycle(false);
            have = false;
            ++i;
        } else {
            begin_cycle(true);
            if (halted && oam_left && get && !have) {
                v = dma_read(uint16_t(base | i), halted_addr, true);
                have = true;
            } else {
                bus_read(halted_addr);  // parada, alinhamento ou ciclo do DMC
            }
            end_cycle(true);
        }
        if (dmc_new) dmc = 1;
        else if (dmc == 1) dmc = 2;
        halted = true;
    }
}

void VegaCore::dmc_get_cycle(uint16_t halted_addr) {
    sys_.dmc_dma_pending = 0;
    if (apu_.dmc_dma_aborted()) {
        apu_.dmc_dma_cancel();
        return;
    }
    const uint16_t addr = apu_.dmc_dma_addr();
    begin_cycle(true);
    const uint8_t v = dma_read(addr, halted_addr, false);
    end_cycle(true);
    apu_.dmc_dma_complete(v);
}

void VegaCore::run_dmc_dma(uint16_t halted_addr) {
    dma_count_++;
    if (apu_.dmc_dma_aborted()) {
        // Abortada: so o ciclo de parada.
        sys_.dmc_dma_pending = 0;
        apu_.dmc_dma_cancel();
        begin_cycle(true);
        bus_read(halted_addr);
        end_cycle(true);
        return;
    }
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
    dmc_get_cycle(halted_addr);
}

void VegaCore::trace_line() {
    const uint64_t n = trace_index_++;
    if (n < trace_from_ || n >= trace_from_ + trace_count_) return;
    const CpuState& c = cpu_.state();
    const PpuState& p = ppu_.state();
    std::fprintf(trace_out_, "%04X  %02X %02X %02X  A:%02X X:%02X Y:%02X P:%02X S:%02X  L:%d D:%d\n", c.pc, peek(c.pc),
                 peek(uint16_t(c.pc + 1)), peek(uint16_t(c.pc + 2)), c.a, c.x, c.y, c.p, c.s, p.scanline, p.dot);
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
        if (trace_out_) trace_line();
        if (fds_ && disk_auto_ && cpu_.state().pc >= 0xE1F8 && cpu_.state().pc <= 0xE305) disk_auto_swap();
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

static_assert(kPodStateOk<CpuState>, "CpuState com padding (pod_state.hpp)");
static_assert(kPodStateOk<PpuState>, "PpuState com padding (pod_state.hpp)");
static_assert(kPodStateOk<SystemState>, "SystemState com padding (pod_state.hpp)");
static_assert(kPodStateOk<MapperBaseState>, "MapperBaseState com padding (pod_state.hpp)");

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
