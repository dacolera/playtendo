#include "atlas_core.hpp"

#include <algorithm>
#include <cstring>
#include <string>

namespace playtendo::atlas {

namespace {

// Padroes de endereco do barramento B por modo de transferencia ($43x0 bits 0-2).
constexpr uint8_t kDmaLen[8] = {1, 2, 2, 4, 4, 4, 2, 4};
constexpr uint8_t kDmaOff[8][4] = {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1},
                                   {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}};

// Inicio do vblank, em clocks mestre depois do inicio da linha. O flag de
// $4210 sobe em H=0.5 (2 clocks); a CPU so enxerga o pedido de NMI depois
// de kNmiDelay. A documentacao nao da esse atraso: ele foi calibrado por
// jogos que esperam o bit 7 de $4210 com o NMI ligado (Football Fury,
// Lagoon). Sem atraso, o NMI pode ser atendido entre o LDA e o BPL do laco,
// o handler le $4210 e limpa o flag, e o laco nunca sai. Com 16 clocks ou
// mais, os dois funcionam em qualquer fase do laco.
constexpr unsigned kResetClocks = 186;
constexpr unsigned kNmiAt = 2, kNmiDelay = 4, kNmiLineAt = kNmiAt + kNmiDelay;
constexpr unsigned kRefreshAt = 538, kRefreshLen = 40, kHdmaAt = 1104, kHdmaInitAt = 12;
constexpr unsigned kAutoJoyLen = 4224;
constexpr int kPpuLead = 16;
constexpr int64_t kSmpHz = 1024000, kMasterHzNtsc = 21477272, kMasterHzPal = 21281370;

// Botoes do contrato para a palavra serial do controle: B Y Select Start
// Cima Baixo Esquerda Direita A X L R e quatro bits de assinatura em zero.
uint16_t pad_word(const InputState& in) {
    const uint32_t b = in.buttons;
    uint16_t w = 0;
    if (b & BTN_B) w |= 0x8000;
    if (b & BTN_Y) w |= 0x4000;
    if (b & BTN_SELECT) w |= 0x2000;
    if (b & BTN_START) w |= 0x1000;
    if (b & BTN_UP) w |= 0x0800;
    if (b & BTN_DOWN) w |= 0x0400;
    if (b & BTN_LEFT) w |= 0x0200;
    if (b & BTN_RIGHT) w |= 0x0100;
    if (b & BTN_A) w |= 0x0080;
    if (b & BTN_X) w |= 0x0040;
    if (b & BTN_L) w |= 0x0020;
    if (b & BTN_R) w |= 0x0010;
    return w;
}

} // namespace

AtlasCore::AtlasCore() : cpu_(*this), smp_(*this), dsp_(smp_.ram), wram_(0x20000, 0), sa1_(rom_, sram_), gsu_(rom_, sram_), obc1_(sram_), cx4_(rom_), sdd1_(rom_) { upd_.attach_ram(&sram_); }
AtlasCore::~AtlasCore() = default;

// Versao do chip lida em VCR: a GSU2 (cartuchos acima de 1 MB) responde 4,
// a GSU1 responde 1.
uint8_t AtlasCore::gsu_version() const { return cart_.rom_size > 0x100000 ? 4 : 1; }

void AtlasCore::set_firmware(Firmware id, std::span<const uint8_t> data) {
    if (id < Firmware::Count) firmware_[size_t(id)].assign(data.begin(), data.end());
}

bool AtlasCore::coproc_ready() const {
    switch (cart_.coproc) {
    case Coproc::Dsp: return dsp_on_;
    case Coproc::Cx4: return cx4_on_;
    case Coproc::Sdd1: return sdd1_on_;
    case Coproc::St018: return st018_on_;
    case Coproc::Unsupported: return false;
    default: return true;
    }
}

// DSP-n: o header nao diz qual firmware o cartucho usa nem onde o chip fica,
// entao o firmware sai do titulo e o mapa do tipo de cartucho. Pilotwings
// precisa do DSP-1 original (a demo sai de sincronia com o DSP-1B); os
// demais DSP-1 usam o DSP-1B, que corrige um comando, e caem no outro se so
// ele estiver disponivel.
void AtlasCore::setup_dsp() {
    dsp_on_ = false;
    const std::string& t = cart_.title;
    auto has = [&](const char* s) { return t.find(s) != std::string::npos; };
    Firmware first = Firmware::SnesDsp1B, second = Firmware::SnesDsp1;
    dsp_map_ = cart_.map == MapMode::HiRom ? DspMap::Hi : cart_.rom_size > 0x100000 ? DspMap::Lo2M : DspMap::Lo1M;
    if (cart_.chipset == 0xF6) {
        // ST010 (F1-ROC II, 1 MB) ou ST011 (shogi, 512 KB).
        first = second = cart_.rom_size > 0x80000 ? Firmware::SnesSt010 : Firmware::SnesSt011;
        dsp_map_ = DspMap::St01x;
    } else if (has("DUNGEON MASTER")) {
        first = second = Firmware::SnesDsp2;
        dsp_map_ = DspMap::Lo20;
    } else if (has("SD GUNDAM GX")) {
        first = second = Firmware::SnesDsp3;
        dsp_map_ = DspMap::Lo20;
    } else if (has("TOP GEAR 3000")) {
        first = second = Firmware::SnesDsp4;
    } else if (has("PILOTWINGS")) {
        first = Firmware::SnesDsp1;
        second = Firmware::SnesDsp1B;
    }
    for (Firmware id : {first, second}) {
        if (upd_.load(firmware_[size_t(id)])) {
            dsp_on_ = true;
            break;
        }
    }
}

// Onde o DR e o SR aparecem: LoROM de 1 MB em 30-3F:8000-FFFF, LoROM maior
// em 60-6F:0000-7FFF, HiROM em 00-1F:6000-7FFF e DSP-2/DSP-3 em
// 20-3F:8000-FFFF, com espelho em 80-FF. O SR fica na metade alta (A14, ou
// A12 no HiROM).
bool AtlasCore::dsp_hit(uint32_t addr, bool& sr) const {
    const uint32_t b = (addr >> 16) & 0x7F, a = addr & 0xFFFF;
    switch (dsp_map_) {
    case DspMap::Lo1M: if (b >= 0x30 && b < 0x40 && a >= 0x8000) { sr = a & 0x4000; return true; } break;
    case DspMap::Lo20: if (b >= 0x20 && b < 0x40 && a >= 0x8000) { sr = a & 0x4000; return true; } break;
    case DspMap::Lo2M: if (b >= 0x60 && b < 0x70 && a < 0x8000) { sr = a & 0x4000; return true; } break;
    case DspMap::Hi: if (b < 0x20 && a >= 0x6000 && a < 0x8000) { sr = a & 0x1000; return true; } break;
    case DspMap::St01x: if (b >= 0x60 && b < 0x68 && a < 0x1000) { sr = a & 1; return true; } break;
    }
    return false;
}

// ST010/ST011: 60-67 sao as portas do chip, 68-6F:0000-0FFF a RAM com
// bateria dele, e o resto de 60-7D:0000-7FFF fica em barramento aberto
// (o cartucho nao tem SRAM externa).
bool AtlasCore::st01x_area(uint32_t addr) const {
    const uint8_t b = uint8_t((addr >> 16) & 0x7F);
    return dsp_map_ == DspMap::St01x && b >= 0x60 && b < 0x7E && (addr & 0xFFFF) < 0x8000;
}

bool AtlasCore::st01x_ram(uint32_t addr) const {
    const uint8_t b = uint8_t((addr >> 16) & 0x7F);
    return b >= 0x68 && b < 0x70 && (addr & 0xFFFF) < 0x1000;
}

bool AtlasCore::load_rom(std::span<const uint8_t> rom_data) {
    if (!parse_cart(rom_data, cart_, rom_)) return false;
    sa1_on_ = cart_.coproc == Coproc::Sa1;
    gsu_on_ = cart_.coproc == Coproc::Gsu;
    obc1_on_ = cart_.coproc == Coproc::Obc1;
    if (cart_.coproc == Coproc::Dsp) setup_dsp();
    else dsp_on_ = false;
    sdd1_on_ = cart_.coproc == Coproc::Sdd1;
    msu_on_ = msu_.attach(media_);
    st018_on_ = cart_.coproc == Coproc::St018 && st018_.load(firmware_[size_t(Firmware::SnesSt018)]);
    cx4_on_ = cart_.coproc == Coproc::Cx4 && cx4_.load(firmware_[size_t(Firmware::SnesCx4)]);
    // A BW-RAM do SA-1 e a RAM do cartucho; sem tamanho no header, 2 KB.
    if (sa1_on_ && !cart_.sram_size) cart_.sram_size = 0x800;
    sram_.assign(cart_.sram_size, 0xFF);
    pal_ = cart_.pal;
    ppu_.set_pal(pal_);
    reset(true);
    return true;
}

void AtlasCore::reset(bool hard_reset) {
    if (hard_reset) {
        sys_ = SystemState{};
        for (auto& d : dma_) d = DmaChannel{};
        std::fill(wram_.begin(), wram_.end(), ram_init_);
        ppu_.power();
        cpu_.power();
        smp_.power();
        dsp_.power();
        msu_.power();
        if (sa1_on_) sa1_.power(pal_);
        if (gsu_on_) gsu_.power(gsu_version());
        if (dsp_on_) upd_.power();
        if (cx4_on_) cx4_.power();
        if (sdd1_on_) sdd1_.power();
        if (st018_on_) st018_.power();
    } else {
        sys_.nmitimen = 0;
        sys_.hdmaen = 0;
        sys_.memsel = 0;
        sys_.wrio = 0xFF;
        sys_.timeup = sys_.irq_cpu = sys_.rdnmi = sys_.nmi_line = sys_.nmi_pending = 0;
        sys_.htime = sys_.vtime = 0x1FF;
        ppu_.reset();
        smp_.reset();
        dsp_.reset();
        if (sa1_on_) {
            const uint64_t clock = sa1_.s.clock;
            sa1_.power(pal_);
            sa1_.s.clock = clock;
        }
        if (gsu_on_) {
            const uint64_t clock = gsu_.s.clock;
            gsu_.power(gsu_version());
            gsu_.s.clock = clock;
        }
        if (dsp_on_) upd_.power();
        if (cx4_on_) cx4_.power();
        if (sdd1_on_) sdd1_.power();
        if (st018_on_) st018_.power();
    }
    sys_.frame_done = 0;
    audio_carry_.clear();
    audio_carry_.reserve(32768);  // sem alocacao em run_frame
    // A primeira instrucao comeca 186 clocks depois do reset: a sequencia
    // do 65816 mais o tempo em que a S-CPU segura o reset. Isso fixa a fase
    // dos ciclos da CPU em relacao ao relogio mestre (e as linhas).
    const uint64_t t0 = sys_.master;
    cpu_.reset();
    const uint64_t spent = sys_.master - t0;
    if (spent < kResetClocks) advance(unsigned(kResetClocks - spent));
}

AvInfo AtlasCore::av_info() const {
    AvInfo av;
    av.region = pal_ ? Region::PAL : Region::NTSC;
    av.fps = pal_ ? 21281370.0 / (1364.0 * 312.0) : 21477272.0 / (1364.0 * 262.0 - 2.0);
    av.sample_rate = 32000;  // 1,024 MHz do SMP / 32
    av.max_width = 512;
    av.max_height = 478;
    return av;
}

// ---------------------------------------------------------------- tempo

unsigned AtlasCore::speed(uint32_t addr) const {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (bank & 0x40) return ((bank & 0x80) && (sys_.memsel & 1)) ? 6 : 8;
    if (a & 0x8000) return ((bank & 0x80) && (sys_.memsel & 1)) ? 6 : 8;
    if (a < 0x2000) return 8;
    if (a < 0x4000) return 6;
    if (a < 0x4200) return 12;
    if (a < 0x6000) return 6;
    return 8;
}

uint16_t AtlasCore::line_length() const {
    if (!pal_ && !ppu_.interlace() && sys_.field && sys_.vcounter == 240) return 1360;
    if (pal_ && ppu_.interlace() && sys_.field && sys_.vcounter == 311) return 1368;
    return 1364;
}

uint16_t AtlasCore::line_count() const {
    const uint16_t base = pal_ ? 312 : 262;
    return uint16_t(base + ((sys_.frame_interlace && !sys_.field) ? 1 : 0));
}

// Posicao do disparo da IRQ na linha: HTIME em dots, ou o inicio da linha
// quando so o VTIME esta ligado.
uint16_t AtlasCore::irq_position() const {
    const uint8_t mode = (sys_.nmitimen >> 4) & 3;
    if (mode == 2) return 10;
    return uint16_t(sys_.htime * 4 + 14);
}

void AtlasCore::begin_cycle(unsigned speed) {
    // Transferencias pendentes comecam no segundo inicio de ciclo da CPU
    // depois do pedido; uma por vez, nesta ordem de prioridade.
    if (sys_.hdma_pending | sys_.hinit_pending | sys_.dma_pending) {
        if (sys_.xfer_delay) sys_.xfer_delay = 0;
        else if (sys_.hdma_pending) { sys_.hdma_pending = 0; xfer_synced(0, speed); }
        else if (sys_.hinit_pending) { sys_.hinit_pending = 0; xfer_synced(1, speed); }
        else xfer_synced(2, speed);
    }
    // Os pedidos valem para a CPU como estavam no inicio do ciclo.
    sys_.nmi_sampled = sys_.nmi_pending;
    sys_.irq_sampled = irq_line();
    math_step();
    sys_.cpu_cycles++;
}

void AtlasCore::advance(unsigned clocks) {
    while (clocks) {
        const uint16_t len = line_length();
        uint16_t next = len;
        auto consider = [&](unsigned pos) {
            if (pos > sys_.hclock && pos < next) next = uint16_t(pos);
        };
        const unsigned refresh_at = kRefreshAt - sys_.line_phase, hinit_at = kHdmaInitAt + sys_.line_phase;
        consider(refresh_at);
        consider(kHdmaAt);
        if (sys_.vcounter == 0) consider(hinit_at);
        if (sys_.vcounter == ppu_.vdisp_end) { consider(kNmiAt); consider(kNmiLineAt); }
        const uint8_t irq_mode = (sys_.nmitimen >> 4) & 3;
        if (irq_mode) { consider(irq_position()); consider(irq_position() + 4u); }
        const unsigned step = std::min<unsigned>(clocks, unsigned(next - sys_.hclock));
        sys_.hclock = uint16_t(sys_.hclock + step);
        sys_.master += step;
        sys_.apu_accum += int64_t(step) * kSmpHz;
        const int64_t mhz = pal_ ? kMasterHzPal : kMasterHzNtsc;
        sys_.apu_debt += sys_.apu_accum / mhz;
        sys_.apu_accum %= mhz;
        if (dsp_on_) upd_.run(step, mhz);
        if (cx4_on_) cx4_.run(step, mhz);
        if (st018_on_) st018_.run(step, mhz);
        clocks -= step;
        if (sys_.autojoy_left) sys_.autojoy_left = uint16_t(sys_.autojoy_left > step ? sys_.autojoy_left - step : 0);

        if (sys_.hclock == refresh_at) clocks += kRefreshLen;  // CPU parada durante o refresh da DRAM
        // So os canais ligados agora pedem o HDMA da linha. O pedido espera
        // um ponto de parada (inicio de ciclo da CPU ou fim de um byte do DMA
        // geral) e comeca no seguinte.
        if (sys_.hclock == kHdmaAt && sys_.vcounter < ppu_.vdisp_end && sys_.hdmaen)
            sys_.hdma_pending = sys_.xfer_delay = 1;
        if (sys_.hclock == hinit_at && sys_.vcounter == 0) sys_.hinit_pending = sys_.xfer_delay = 1;
        if (sys_.hclock == kNmiAt && sys_.vcounter == ppu_.vdisp_end) sys_.rdnmi = 1;
        if (sys_.hclock == kNmiLineAt && sys_.vcounter == ppu_.vdisp_end) {
            const uint8_t line = (sys_.nmitimen & 0x80) ? 1 : 0;
            if (line && !sys_.nmi_line) sys_.nmi_pending = 1;
            sys_.nmi_line = line;
        }
        if (irq_mode && sys_.hclock == irq_position()) {
            const bool fire = irq_mode == 1 || sys_.vcounter == sys_.vtime;
            if (fire) sys_.timeup = 1;
        }
        // O flag sai do contador um tique (4 clocks) antes de chegar a linha
        // de IRQ da CPU.
        if (irq_mode && sys_.hclock == irq_position() + 4u && sys_.timeup) sys_.irq_cpu = 1;
        if (sys_.hclock >= len) new_line();
    }
    if (sa1_on_) sa1_.run(sys_.master);
    if (gsu_on_) gsu_.run(sys_.master);
}

// A PPU busca os tiles alguns pixels antes de exibi-los: uma escrita no
// ciclo H afeta a partir do pixel H/4 - 22 + kPpuLead. Com isso o HDMA
// (H=1104) ja cai depois do fim da linha, como no console.
void AtlasCore::ppu_catch_up() {
    ppu_.render_to(sys_.vcounter, int((sys_.hclock + xfer_ofs_) / 4) - 22 + kPpuLead);
}

void AtlasCore::new_line() {
    ppu_.render_to(sys_.vcounter, 256);
    sys_.hclock = 0;
    sys_.line_phase = uint8_t(sys_.master & 7);
    if (sys_.vcounter == 0) sys_.frame_interlace = ppu_.interlace() ? 1 : 0;
    sys_.vcounter++;
    if (sys_.vcounter >= line_count()) {
        sys_.vcounter = 0;
        sys_.field ^= 1;
        ppu_.r.field = sys_.field;
        sys_.rdnmi = 0;
        update_nmi_line();
        // Contador: um DMA longo dentro de um so passo da CPU pode cruzar mais
        // de um fim de quadro, e cada quadro tem de sair num run_frame.
        if (sys_.frame_done < 255) sys_.frame_done++;
        ppu_.frame_start();
    }
    ppu_.render_to(sys_.vcounter, 0);  // avaliacao de sprites no inicio da linha
    if (sys_.vcounter == ppu_.vdisp_end) {
        ppu_.frame_end();
        ppu_.vblank_start();
        if (sys_.nmitimen & 1) {
            autojoy_latch();
            sys_.autojoy_left = kAutoJoyLen;
        }
    }
}

void AtlasCore::update_nmi_line() {
    const uint8_t line = (sys_.rdnmi && (sys_.nmitimen & 0x80)) ? 1 : 0;
    if (line && !sys_.nmi_line) sys_.nmi_pending = 1;
    sys_.nmi_line = line;
}

void AtlasCore::math_step() {
    if (!sys_.math_mode) return;
    if (sys_.math_mode == 1) {
        const int i = sys_.math_step;
        if ((sys_.math_b >> i) & 1) sys_.rdmpy = uint16_t(sys_.rdmpy + (sys_.wrmpya << i));
        if (++sys_.math_step == 8) sys_.math_mode = 0;
    } else {
        const int bit = 15 - sys_.math_step;
        const uint32_t d = uint32_t(sys_.wrdivb) << bit;
        if (sys_.rdmpy >= d) {
            sys_.rdmpy = uint16_t(sys_.rdmpy - d);
            sys_.rddiv = uint16_t(sys_.rddiv | (1u << bit));
        }
        if (++sys_.math_step == 16) sys_.math_mode = 0;
    }
}

void AtlasCore::autojoy_latch() {
    for (int p = 0; p < 2; ++p) {
        sys_.joy[p] = pad_word(input_.port[p]);
        sys_.joy[p + 2] = 0;
        sys_.joy_shift[p] = 0xFFFFFFFF;  // a leitura automatica esvazia o registro serial
    }
}

// ---------------------------------------------------------------- CpuBus

uint8_t AtlasCore::read(uint32_t addr) {
    const unsigned sp = speed(addr);
    begin_cycle(sp);
    advance(sp);
    const uint8_t v = bus_read(addr);
    sys_.mdr = v;
    return v;
}

void AtlasCore::write(uint32_t addr, uint8_t value) {
    const unsigned sp = speed(addr);
    begin_cycle(sp);
    advance(sp);
    sys_.mdr = value;
    bus_write(addr, value);
}

void AtlasCore::idle() {
    begin_cycle(6);
    advance(6);
}

uint8_t AtlasCore::peek(uint32_t addr) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40) && a < 0x2000) return wram_[a];
    if ((bank & 0xFE) == 0x7E) return wram_[((bank & 1) << 16) | a];
    if (chip_on() && ((bank & 0x40) || (a >= 0x2200 && (a < 0x4000 || a >= 0x6000))))
        return sa1_on_ ? sa1_.snes_peek(addr, sys_.mdr) : gsu_.snes_peek(addr, sys_.mdr);
    if (obc1_on_ && !(bank & 0x40) && a >= 0x6000 && a < 0x8000) return obc1_.read(uint16_t(a));
    if (cx4_on_ && !(bank & 0x40) && a >= 0x6000 && a < 0x8000) return cx4_.read(uint16_t(a));
    if (!(bank & 0x40) && a < 0x8000 && !(a >= 0x6000)) return sys_.mdr;
    if (sdd1_on_) {
        uint32_t o = 0;
        if (sdd1_.rom_offset(addr, o)) return rom_[o];
    }
    uint32_t off = 0;
    switch (map_cart(cart_, addr, off)) {
    case CartTarget::Rom: return rom_[off];
    case CartTarget::Sram: return sram_[off];
    default: return sys_.mdr;
    }
}

// ---------------------------------------------------------------- mapa de memoria

uint8_t AtlasCore::bus_read(uint32_t addr) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40)) {
        if (a < 0x2000) return wram_[a];
        if (a >= 0x2100 && a < 0x2200) return bbus_read(uint8_t(a));
        if (st018_on_ && (a & 0xFF00) == 0x3800) return st018_.read(uint16_t(a));
        if (msu_on_ && (a & 0xFFF8) == 0x2000) return msu_.read(uint16_t(a));
        if (a < 0x4000) return chip_on() ? chip_read(addr) : sys_.mdr;
        if (a < 0x4200) {
            if (a == 0x4016) {
                const uint8_t bit = uint8_t(sys_.joy_shift[0] >> 31);
                if (!sys_.joy_strobe) sys_.joy_shift[0] = (sys_.joy_shift[0] << 1) | 1;
                return uint8_t((sys_.mdr & 0xFC) | bit);
            }
            if (a == 0x4017) {
                const uint8_t bit = uint8_t(sys_.joy_shift[1] >> 31);
                if (!sys_.joy_strobe) sys_.joy_shift[1] = (sys_.joy_shift[1] << 1) | 1;
                return uint8_t((sys_.mdr & 0xE0) | 0x1C | bit);
            }
            return sys_.mdr;
        }
        if (sdd1_on_ && (a & 0xFFF8) == 0x4800) return sdd1_.read_reg(uint16_t(a));
        if (a < 0x6000) return reg_read(uint16_t(a));
    } else if ((bank & 0xFE) == 0x7E) {
        return wram_[((bank & 1) << 16) | a];
    }
    if (chip_on()) return chip_read(addr);
    if (cx4_on_ && !(bank & 0x40) && a >= 0x6000 && a < 0x8000) return cx4_.read(uint16_t(a));
    if (dsp_on_) {
        bool sr = false;
        if (dsp_hit(addr, sr)) return upd_.read(sr);
        if (st01x_area(addr)) return st01x_ram(addr) ? sram_[addr & 0xFFF] : sys_.mdr;
    }
    if (obc1_on_ && !(bank & 0x40) && a >= 0x6000 && a < 0x8000) return obc1_.read(uint16_t(a));
    if (sdd1_on_) {
        uint32_t o = 0;
        if (sdd1_.rom_offset(addr, o)) return rom_[o];
    }
    uint32_t off = 0;
    switch (map_cart(cart_, addr, off)) {
    case CartTarget::Rom: return rom_[off];
    case CartTarget::Sram: return sram_[off];
    default: return sys_.mdr;
    }
}

void AtlasCore::bus_write(uint32_t addr, uint8_t value) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40)) {
        if (a < 0x2000) {
            wram_[a] = value;
            return;
        }
        if (a >= 0x2100 && a < 0x2200) return bbus_write(uint8_t(a), value);
        if (msu_on_ && (a & 0xFFF8) == 0x2000) return msu_.write(uint16_t(a), value);
        if (a < 0x4000) {
            if (chip_on()) chip_write(addr, value);
            else if (st018_on_ && (a & 0xFF00) == 0x3800) st018_.write(uint16_t(a), value);
            return;
        }
        if (a < 0x4200) {
            if (a == 0x4016) {
                const uint8_t strobe = value & 1;
                if (sys_.joy_strobe && !strobe) {
                    for (int p = 0; p < 2; ++p) sys_.joy_shift[p] = (uint32_t(pad_word(input_.port[p])) << 16) | 0xFFFF;
                }
                sys_.joy_strobe = strobe;
                if (strobe) {
                    for (int p = 0; p < 2; ++p) sys_.joy_shift[p] = (uint32_t(pad_word(input_.port[p])) << 16) | 0xFFFF;
                }
            }
            return;
        }
        if (sdd1_on_ && (a & 0xFFF8) == 0x4800) return sdd1_.write_reg(uint16_t(a), value);
        if (a < 0x6000) return reg_write(uint16_t(a), value);
    } else if ((bank & 0xFE) == 0x7E) {
        wram_[((bank & 1) << 16) | a] = value;
        return;
    }
    if (chip_on()) return chip_write(addr, value);
    if (cx4_on_ && !(bank & 0x40) && a >= 0x6000 && a < 0x8000) return cx4_.write(uint16_t(a), value);
    if (dsp_on_) {
        bool sr = false;
        if (dsp_hit(addr, sr)) return upd_.write(sr, value);
        if (st01x_area(addr)) {
            if (st01x_ram(addr)) sram_[addr & 0xFFF] = value;
            return;
        }
    }
    if (obc1_on_ && !(bank & 0x40) && a >= 0x6000 && a < 0x8000) return obc1_.write(uint16_t(a), value);
    uint32_t off = 0;
    if (map_cart(cart_, addr, off) == CartTarget::Sram) sram_[off] = value;
}

uint8_t AtlasCore::bbus_read(uint8_t reg) {
    if (reg < 0x40) return ppu_.read(reg, sys_.mdr, sys_.hclock, sys_.vcounter);
    if (reg < 0x80) {
        sync_apu();
        // O SMP roda instrucoes inteiras: uma escrita dele que ainda esta no
        // futuro (instrucao maior que o previsto) nao e vista.
        const unsigned i = reg & 3;
        const uint32_t now = uint32_t(int64_t(smp_.s.cycles) + sys_.apu_debt);
        if (int32_t(smp_.s.port_time[i] - now) > 0) return smp_.s.port_old[i];
        return smp_.s.port_out[i];
    }
    if (reg == 0x80) {
        const uint8_t v = wram_[sys_.wram_addr];
        sys_.wram_addr = (sys_.wram_addr + 1) & 0x1FFFF;
        return v;
    }
    return sys_.mdr;
}

void AtlasCore::bbus_write(uint8_t reg, uint8_t value) {
    if (reg < 0x40) {
        // INIDISP (blank e brilho) atua na saida do pixel, nao na busca dos
        // tiles: vale a partir do pixel H/4 - 21, sem o adiantamento.
        const uint16_t h = uint16_t(sys_.hclock + xfer_ofs_);
        if (reg == 0x00) ppu_.render_to(sys_.vcounter, int(h / 4) - 21);
        else ppu_catch_up();
        return ppu_.write(reg, value, h, sys_.vcounter);
    }
    if (reg < 0x80) {
        sync_apu();
        smp_.cpu_write_port(reg & 3u, value, uint32_t(int64_t(smp_.s.cycles) + sys_.apu_debt));
        return;
    }
    switch (reg) {
    case 0x80:
        wram_[sys_.wram_addr] = value;
        sys_.wram_addr = (sys_.wram_addr + 1) & 0x1FFFF;
        break;
    case 0x81: sys_.wram_addr = (sys_.wram_addr & 0x1FF00) | value; break;
    case 0x82: sys_.wram_addr = (sys_.wram_addr & 0x100FF) | (uint32_t(value) << 8); break;
    case 0x83: sys_.wram_addr = (sys_.wram_addr & 0x0FFFF) | (uint32_t(value & 1) << 16); break;
    default: break;
    }
}

uint8_t AtlasCore::reg_read(uint16_t a) {
    if (a >= 0x4300 && a < 0x4380) {
        const DmaChannel& d = dma_[(a >> 4) & 7];
        switch (a & 0x0F) {
        case 0x0: return d.dmap;
        case 0x1: return d.bbad;
        case 0x2: return uint8_t(d.a1t);
        case 0x3: return uint8_t(d.a1t >> 8);
        case 0x4: return d.a1b;
        case 0x5: return uint8_t(d.das);
        case 0x6: return uint8_t(d.das >> 8);
        case 0x7: return d.dasb;
        case 0x8: return uint8_t(d.a2a);
        case 0x9: return uint8_t(d.a2a >> 8);
        case 0xA: return d.ntrl;
        case 0xB: case 0xF: return d.unused;
        default: return sys_.mdr;
        }
    }
    switch (a) {
    case 0x4210: {
        // O dado e amostrado 4 clocks antes do fim do ciclo: na linha do NMI,
        // antes de H=2 o flag ainda nao aparece. A CPU segura o flag por 4
        // clocks depois de liga-lo (H=2 a 5): uma leitura nesse intervalo o
        // devolve e nao o apaga.
        const int at = int(sys_.hclock) - 4;
        const bool nmi_line = sys_.vcounter == ppu_.vdisp_end;
        if (nmi_line && at < int(kNmiAt)) return uint8_t((sys_.mdr & 0x70) | 0x02);
        const uint8_t v = uint8_t((sys_.rdnmi << 7) | (sys_.mdr & 0x70) | 0x02);
        if (!(nmi_line && at < int(kNmiAt) + 4)) sys_.rdnmi = 0;
        update_nmi_line();
        return v;
    }
    case 0x4211: {
        const uint8_t v = uint8_t((sys_.timeup << 7) | (sys_.mdr & 0x7F));
        sys_.timeup = sys_.irq_cpu = 0;
        return v;
    }
    case 0x4212: {
        const bool vblank = sys_.vcounter >= ppu_.vdisp_end;
        const bool hblank = sys_.hclock < 4 || sys_.hclock >= 1096;
        return uint8_t((vblank ? 0x80 : 0) | (hblank ? 0x40 : 0) | (sys_.mdr & 0x3E) | (sys_.autojoy_left ? 1 : 0));
    }
    case 0x4213: return sys_.wrio;
    case 0x4214: return uint8_t(sys_.rddiv);
    case 0x4215: return uint8_t(sys_.rddiv >> 8);
    case 0x4216: return uint8_t(sys_.rdmpy);
    case 0x4217: return uint8_t(sys_.rdmpy >> 8);
    default:
        if (a >= 0x4218 && a < 0x4220) {
            const uint16_t w = sys_.joy[(a - 0x4218) >> 1];
            return (a & 1) ? uint8_t(w >> 8) : uint8_t(w);
        }
        return sys_.mdr;
    }
}

void AtlasCore::reg_write(uint16_t a, uint8_t v) {
    if (a >= 0x4300 && a < 0x4380) {
        DmaChannel& d = dma_[(a >> 4) & 7];
        switch (a & 0x0F) {
        case 0x0: d.dmap = v; break;
        case 0x1: d.bbad = v; break;
        case 0x2: d.a1t = uint16_t((d.a1t & 0xFF00) | v); break;
        case 0x3: d.a1t = uint16_t((d.a1t & 0x00FF) | (v << 8)); break;
        case 0x4: d.a1b = v; break;
        case 0x5: d.das = uint16_t((d.das & 0xFF00) | v); break;
        case 0x6: d.das = uint16_t((d.das & 0x00FF) | (v << 8)); break;
        case 0x7: d.dasb = v; break;
        case 0x8: d.a2a = uint16_t((d.a2a & 0xFF00) | v); break;
        case 0x9: d.a2a = uint16_t((d.a2a & 0x00FF) | (v << 8)); break;
        case 0xA: d.ntrl = v; break;
        case 0xB: case 0xF: d.unused = v; break;
        default: break;
        }
        return;
    }
    switch (a) {
    case 0x4200:
        sys_.nmitimen = v;
        if (!(v & 0x30)) sys_.timeup = sys_.irq_cpu = 0;
        update_nmi_line();
        break;
    case 0x4201:
        if ((sys_.wrio & 0x80) && !(v & 0x80)) ppu_.latch_counters(sys_.hclock, sys_.vcounter);
        sys_.wrio = v;
        break;
    case 0x4202: sys_.wrmpya = v; break;
    case 0x4203:
        sys_.wrmpyb = v;
        sys_.math_b = v;
        sys_.rdmpy = 0;
        sys_.rddiv = v;
        sys_.math_mode = 1;
        sys_.math_step = 0;
        break;
    case 0x4204: sys_.wrdiv = uint16_t((sys_.wrdiv & 0xFF00) | v); break;
    case 0x4205: sys_.wrdiv = uint16_t((sys_.wrdiv & 0x00FF) | (v << 8)); break;
    case 0x4206:
        sys_.wrdivb = v;
        sys_.rdmpy = sys_.wrdiv;
        sys_.rddiv = 0;
        sys_.math_mode = 2;
        sys_.math_step = 0;
        break;
    case 0x4207: sys_.htime = uint16_t((sys_.htime & 0x100) | v); break;
    case 0x4208: sys_.htime = uint16_t((sys_.htime & 0x0FF) | ((v & 1) << 8)); break;
    case 0x4209: sys_.vtime = uint16_t((sys_.vtime & 0x100) | v); break;
    case 0x420A: sys_.vtime = uint16_t((sys_.vtime & 0x0FF) | ((v & 1) << 8)); break;
    case 0x420B:
        // O DMA comeca depois do proximo ciclo da CPU (ver begin_cycle).
        if (v) { sys_.dma_pending |= v; sys_.xfer_delay = 1; }
        break;
    case 0x420C: sys_.hdmaen = v; break;
    case 0x420D: sys_.memsel = v & 1; break;
    default: break;
    }
}

// ---------------------------------------------------------------- DMA e HDMA

// O barramento A nao alcanca os registradores do barramento B nem os do DMA.
bool AtlasCore::dma_a_valid(uint32_t addr) const {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (bank & 0x40) return true;
    if ((a & 0xFF00) == 0x2100) return false;
    if (a >= 0x4300 && a < 0x4380) return false;
    if (a == 0x420B || a == 0x420C) return false;
    return true;
}

uint8_t AtlasCore::dma_a_read(uint32_t addr) {
    const uint8_t v = dma_a_valid(addr) ? bus_read(addr) : sys_.mdr;
    sys_.mdr = v;
    return v;
}

void AtlasCore::dma_a_write(uint32_t addr, uint8_t value) {
    if (dma_a_valid(addr)) bus_write(addr, value);
}

// Ponto de parada dentro do DMA geral (depois do inicio, do custo de cada
// canal e de cada byte): um HDMA pedido entra no segundo ponto depois do
// pedido, sem sincronia, so com os 8 clocks de inicio.
void AtlasCore::dma_checkpoint() {
    if (!(sys_.hdma_pending | sys_.hinit_pending)) return;
    if (sys_.xfer_delay) {
        sys_.xfer_delay = 0;
    } else if (sys_.hdma_pending) {
        sys_.hdma_pending = 0;
        if (sys_.hdmaen) advance(8 + hdma_run(8));
    } else {
        sys_.hinit_pending = 0;
        const bool on = sys_.hdmaen != 0;
        const unsigned c = hdma_init();
        if (on) advance(8 + c);
    }
}

unsigned AtlasCore::run_dma(uint8_t mask) {
    // O alinhamento e o custo de inicio ficam com xfer_synced.
    dma_active_ = mask;
    dma_checkpoint();
    for (int ch = 0; ch < 8; ++ch) {
        if (!(dma_active_ & (1 << ch))) continue;
        DmaChannel& d = dma_[ch];
        advance(8);
        dma_checkpoint();
        const uint8_t mode = d.dmap & 7;
        const bool to_a = d.dmap & 0x80;
        const bool fixed = d.dmap & 0x08, dec = d.dmap & 0x10;
        const bool packed = sdd1_on_ && !to_a && sdd1_.dma_begin(unsigned(ch), (uint32_t(d.a1b) << 16) | d.a1t);
        unsigned i = 0;
        do {
            const uint8_t breg = uint8_t(d.bbad + kDmaOff[mode][i & 3]);
            const uint32_t aaddr = (uint32_t(d.a1b) << 16) | d.a1t;
            advance(8);
            if (packed) {
                const uint8_t v = sdd1_.dma_byte();
                sys_.mdr = v;
                bbus_write(breg, v);
            } else if (!to_a) {
                const uint8_t v = dma_a_read(aaddr);
                bbus_write(breg, v);
            } else {
                const uint8_t v = bbus_read(breg);
                sys_.mdr = v;
                dma_a_write(aaddr, v);
            }
            if (!fixed) d.a1t = uint16_t(dec ? d.a1t - 1 : d.a1t + 1);
            ++i;
            d.das--;
            dma_checkpoint();
        } while (d.das != 0 && (dma_active_ & (1 << ch)));
        dma_active_ &= uint8_t(~(1 << ch));
        if (packed) sdd1_.dma_end(unsigned(ch));
    }
    return 0;
}

unsigned AtlasCore::hdma_init() {
    // O inicio do quadro zera os flags de todos os canais; so os ligados
    // carregam a tabela e armam a transferencia. Um canal ligado no meio do
    // quadro segue com o que estiver nos seus registradores.
    for (auto& d : dma_) {
        d.hdma_done = 0;
        d.hdma_do = 0;
    }
    if (!sys_.hdmaen) return 0;
    unsigned cost = 0;
    for (int ch = 0; ch < 8; ++ch) {
        DmaChannel& d = dma_[ch];
        if (!(sys_.hdmaen & (1 << ch))) continue;
        d.a2a = d.a1t;
        d.ntrl = dma_a_read((uint32_t(d.a1b) << 16) | d.a2a++);
        cost += 8;
        if (d.dmap & 0x40) {
            // Com a tabela vazia ($00) so um byte do endereco indireto e lido.
            const uint8_t lo = dma_a_read((uint32_t(d.a1b) << 16) | d.a2a++);
            cost += 8;
            if (d.ntrl) {
                const uint8_t hi = dma_a_read((uint32_t(d.a1b) << 16) | d.a2a++);
                d.das = uint16_t(lo | (hi << 8));
                cost += 8;
            } else {
                d.das = uint16_t(lo << 8);
            }
        }
        d.hdma_do = 1;
        if (!d.ntrl) d.hdma_done = 1;
        dma_active_ &= uint8_t(~(1 << ch));
        sys_.dma_pending &= uint8_t(~(1 << ch));
    }
    return cost;
}

// Transferencia que para a CPU (0 HDMA da linha, 1 inicializacao do HDMA,
// 2 DMA geral): a CPU para no inicio de um ciclo, a transferencia espera
// chegar a um multiplo de 8 clocks desde que ligou (2 a 8 clocks), paga 8 de
// inicio, e no fim a CPU espera completar um numero inteiro dos seus ciclos
// contados desde a parada (2 a 8 clocks).
void AtlasCore::xfer_synced(int kind, unsigned speed) {
    if (kind == 0 && !sys_.hdmaen) return;
    if (kind == 1 && !sys_.hdmaen) {
        hdma_init();
        return;
    }
    const uint64_t start = sys_.master;
    advance(8 - unsigned(sys_.master & 7));
    advance(8);
    if (kind == 0) advance(hdma_run());
    else if (kind == 1) advance(hdma_init());
    else {
        const uint8_t mask = sys_.dma_pending;
        sys_.dma_pending = 0;
        run_dma(mask);
    }
    const unsigned elapsed = unsigned(sys_.master - start);
    advance(speed - elapsed % speed);
}

unsigned AtlasCore::hdma_run(unsigned base) {
    if (!sys_.hdmaen) return 0;
    unsigned cost = 0;
    struct Ofs {
        uint16_t& o;
        ~Ofs() { o = 0; }
    } ofs_guard{xfer_ofs_};
    // Primeiro as transferencias de todos os canais, depois a atualizacao de
    // cada um. Todo canal ativo le o proximo byte da tabela (o contador novo,
    // descartado se o atual nao zerou).
    for (int ch = 0; ch < 8; ++ch) {
        DmaChannel& d = dma_[ch];
        if (!(sys_.hdmaen & (1 << ch)) || d.hdma_done) continue;
        dma_active_ &= uint8_t(~(1 << ch));  // o HDMA no canal encerra o DMA geral dele
        sys_.dma_pending &= uint8_t(~(1 << ch));
        if (!d.hdma_do) continue;
        const uint8_t mode = d.dmap & 7;
        const bool indirect = d.dmap & 0x40, to_a = d.dmap & 0x80;
        for (unsigned i = 0; i < kDmaLen[mode]; ++i) {
            const uint8_t breg = uint8_t(d.bbad + kDmaOff[mode][i]);
            const uint32_t aaddr = indirect ? ((uint32_t(d.dasb) << 16) | d.das++) : ((uint32_t(d.a1b) << 16) | d.a2a++);
            xfer_ofs_ = uint16_t(base + cost);
            if (!to_a) bbus_write(breg, dma_a_read(aaddr));
            else dma_a_write(aaddr, bbus_read(breg));
            cost += 8;
        }
    }
    int last = -1;
    for (int ch = 0; ch < 8; ++ch)
        if ((sys_.hdmaen & (1 << ch)) && !dma_[ch].hdma_done) last = ch;
    for (int ch = 0; ch < 8; ++ch) {
        DmaChannel& d = dma_[ch];
        if (!(sys_.hdmaen & (1 << ch)) || d.hdma_done) continue;
        const bool indirect = d.dmap & 0x40;
        d.ntrl--;
        d.hdma_do = (d.ntrl & 0x80) ? 1 : 0;
        const uint8_t next = dma_a_read((uint32_t(d.a1b) << 16) | d.a2a);
        cost += 8;
        if (!(d.ntrl & 0x7F)) {
            d.ntrl = next;
            d.a2a++;
            if (indirect) {
                if (!d.ntrl && ch == last) {
                    // Fim da tabela no ultimo canal ativo: so o byte alto e lido.
                    d.das = uint16_t(dma_a_read((uint32_t(d.a1b) << 16) | d.a2a++) << 8);
                    cost += 8;
                } else {
                    const uint8_t lo = dma_a_read((uint32_t(d.a1b) << 16) | d.a2a++);
                    const uint8_t hi = dma_a_read((uint32_t(d.a1b) << 16) | d.a2a++);
                    d.das = uint16_t(lo | (hi << 8));
                    cost += 16;
                }
            }
            if (!d.ntrl) d.hdma_done = 1;
            d.hdma_do = 1;
        }
    }
    return cost;
}

// ---------------------------------------------------------------- APU

// O SMP anda atras da CPU e so e posto em dia quando a CPU toca nas portas
// (ou no fim do quadro). Ele so executa uma instrucao que termina ate o
// instante atual, entao nunca le uma porta antes de uma escrita da CPU que
// veio antes; as escritas da CPU levam o ciclo em que aconteceram, e uma
// leitura do SMP anterior a elas ainda ve o valor antigo (smp.cpp).
void AtlasCore::sync_apu() {
    while (sys_.apu_debt >= int64_t(smp_.max_cycles())) sys_.apu_debt -= int64_t(smp_.step());
}

// ---------------------------------------------------------------- quadro

void AtlasCore::run_frame(const InputFrame& input, bool /*render_video*/) {
    input_ = input;
    audio_.clear();
    dsp_.out.clear();
    if (!sys_.frame_done) {
        while (!sys_.frame_done) cpu_.step();
        sync_apu();
    }
    sys_.frame_done--;
    // Quadros que ja passaram dentro do mesmo passo (DMA longo) dividem o
    // audio gerado: cada um leva a sua parte, o resto fica para o proximo.
    audio_carry_.insert(audio_carry_.end(), dsp_.out.begin(), dsp_.out.end());
    size_t take = audio_carry_.size();
    if (sys_.frame_done) take = (take / (size_t(sys_.frame_done) + 1)) & ~size_t(1);
    audio_.assign(audio_carry_.begin(), audio_carry_.begin() + long(take));
    audio_carry_.erase(audio_carry_.begin(), audio_carry_.begin() + long(take));
    if (msu_on_) msu_.mix(audio_.data(), audio_.size() / 2);
}

// ---------------------------------------------------------------- estado

size_t AtlasCore::state_size() const {
    return sizeof(CpuState) + sizeof(SystemState) + sizeof(dma_) + sizeof(PpuRegs) + sizeof(PpuMem) + wram_.size() +
           sram_.size() + sizeof(SmpState) + sizeof(smp_.ram) + sizeof(DspState) +
           (sa1_on_ ? sizeof(CpuState) + sizeof(Sa1State) + sizeof(sa1_.iram) : 0) +
           (gsu_on_ ? sizeof(GsuState) + sizeof(gsu_.cache) : 0) + (dsp_on_ ? sizeof(Upd7725State) : 0) +
           (cx4_on_ ? sizeof(Cx4State) : 0) +
           (sdd1_on_ ? sizeof(Sdd1State) : 0) +
           (st018_on_ ? sizeof(ArmState) + sizeof(St018State) : 0) + (msu_on_ ? sizeof(Msu1State) : 0);
}

bool AtlasCore::serialize(std::span<uint8_t> buffer) const {
    if (buffer.size() < state_size()) return false;
    uint8_t* p = buffer.data();
    auto put = [&](const void* src, size_t n) {
        std::memcpy(p, src, n);
        p += n;
    };
    put(&cpu_.s, sizeof(CpuState));
    put(&sys_, sizeof(SystemState));
    put(dma_, sizeof(dma_));
    put(&ppu_.r, sizeof(PpuRegs));
    put(&ppu_.m, sizeof(PpuMem));
    put(wram_.data(), wram_.size());
    put(sram_.data(), sram_.size());
    put(&smp_.s, sizeof(SmpState));
    put(smp_.ram, sizeof(smp_.ram));
    put(&dsp_.s, sizeof(DspState));
    if (sa1_on_) {
        put(&sa1_.cpu().s, sizeof(CpuState));
        put(&sa1_.s, sizeof(Sa1State));
        put(sa1_.iram, sizeof(sa1_.iram));
    }
    if (gsu_on_) {
        put(&gsu_.s, sizeof(GsuState));
        put(gsu_.cache, sizeof(gsu_.cache));
    }
    if (dsp_on_) put(&upd_.s, sizeof(Upd7725State));
    if (cx4_on_) put(&cx4_.s, sizeof(Cx4State));
    if (sdd1_on_) put(&sdd1_.s, sizeof(Sdd1State));
    if (st018_on_) {
        put(&st018_.cpu.s, sizeof(ArmState));
        put(&st018_.s, sizeof(St018State));
    }
    if (msu_on_) put(&msu_.state(), sizeof(Msu1State));
    return true;
}

bool AtlasCore::unserialize(std::span<const uint8_t> buffer) {
    audio_carry_.clear();
    if (buffer.size() < state_size()) return false;
    const uint8_t* p = buffer.data();
    auto get = [&](void* dst, size_t n) {
        std::memcpy(dst, p, n);
        p += n;
    };
    get(&cpu_.s, sizeof(CpuState));
    get(&sys_, sizeof(SystemState));
    get(dma_, sizeof(dma_));
    get(&ppu_.r, sizeof(PpuRegs));
    get(&ppu_.m, sizeof(PpuMem));
    get(wram_.data(), wram_.size());
    get(sram_.data(), sram_.size());
    get(&smp_.s, sizeof(SmpState));
    get(smp_.ram, sizeof(smp_.ram));
    get(&dsp_.s, sizeof(DspState));
    if (sa1_on_) {
        get(&sa1_.cpu().s, sizeof(CpuState));
        get(&sa1_.s, sizeof(Sa1State));
        get(sa1_.iram, sizeof(sa1_.iram));
    }
    if (gsu_on_) {
        get(&gsu_.s, sizeof(GsuState));
        get(gsu_.cache, sizeof(gsu_.cache));
    }
    if (dsp_on_) get(&upd_.s, sizeof(Upd7725State));
    if (cx4_on_) get(&cx4_.s, sizeof(Cx4State));
    if (sdd1_on_) get(&sdd1_.s, sizeof(Sdd1State));
    if (st018_on_) {
        get(&st018_.cpu.s, sizeof(ArmState));
        get(&st018_.s, sizeof(St018State));
    }
    if (msu_on_) {
        get(&msu_.state(), sizeof(Msu1State));
        msu_.after_load();
    }
    ppu_.vdisp_end = (ppu_.r.setini & 0x04) ? 240 : 225;
    return true;
}

std::span<uint8_t> AtlasCore::battery_ram() {
    if (!cart_.battery) return {};
    return {sram_.data(), sram_.size()};
}

const uint32_t* AtlasCore::get_framebuffer(uint32_t& width, uint32_t& height) const {
    return ppu_.frame(width, height);
}

std::span<const int16_t> AtlasCore::get_audio_samples() const { return {audio_.data(), audio_.size()}; }

} // namespace playtendo::atlas
