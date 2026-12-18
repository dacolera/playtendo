#include "apu.hpp"

#include <algorithm>
#include <cmath>

namespace playtendo::vega {
namespace {

// Valores gravados no chip (contador de duracao, periodos NTSC em ciclos de CPU).
constexpr uint8_t kLength[32] = {10, 254, 20, 2,  40, 4,  80, 6,  160, 8,  60, 10, 14, 12, 26, 14,
                                 12, 16,  24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
constexpr uint8_t kDuty[4][8] = {
    {0, 1, 0, 0, 0, 0, 0, 0},
    {0, 1, 1, 0, 0, 0, 0, 0},
    {0, 1, 1, 1, 1, 0, 0, 0},
    {1, 0, 0, 1, 1, 1, 1, 1},
};
constexpr uint8_t kTriangle[32] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
                                   0,  1,  2,  3,  4,  5,  6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

// Frame counter NTSC (ciclos de CPU desde o reset do contador).
// Periodos por variante da APU. Dendy usa os periodos do NTSC.
// Passos do frame counter em ciclos de CPU: 4 passos com IRQ nos 3 ciclos
// em volta do ultimo, 5 passos sem IRQ.
constexpr ApuTimingTable kNtscTable = {
    {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068},
    {428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54},
    7457, 14913, 22371, 29828, 29829, 29830, 37281, 37282};
constexpr ApuTimingTable kPalTable = {
    {4, 8, 14, 30, 60, 88, 118, 148, 188, 236, 354, 472, 708, 944, 1890, 3778},
    {398, 354, 316, 298, 276, 236, 210, 198, 176, 148, 132, 118, 98, 78, 66, 50},
    8313, 16627, 24939, 33252, 33253, 33254, 41565, 41566};

uint8_t* length_of(ApuState& s, int ch) {
    switch (ch) {
    case 0: return &s.pulse[0].length;
    case 1: return &s.pulse[1].length;
    case 2: return &s.tri.length;
    default: return &s.noise.length;
    }
}
uint8_t* halt_of(ApuState& s, int ch) {
    switch (ch) {
    case 0: return &s.pulse[0].halt;
    case 1: return &s.pulse[1].halt;
    case 2: return &s.tri.halt;
    default: return &s.noise.halt;
    }
}
bool enabled_of(const ApuState& s, int ch) {
    switch (ch) {
    case 0: return s.pulse[0].enabled;
    case 1: return s.pulse[1].enabled;
    case 2: return s.tri.enabled;
    default: return s.noise.enabled;
    }
}

} // namespace

void Apu::set_pal(bool pal) { tt_ = pal ? &kPalTable : &kNtscTable; }

void Apu::power_on() {
    st_ = ApuState{};
    st_.noise.lfsr = 1;
    st_.dmc.timer = tt_->dmc[0] / 2 - 1;
    st_.noise.timer = tt_->noise[0] - 1;
}

void Apu::reset() {
    // Reset: canais desligados ($4015 = 0); modo do frame counter mantido.
    write(0x4015, 0);
    st_.fc_pending = 1;
    st_.fc_pending_value = uint8_t((st_.fc_mode5 ? 0x80 : 0) | (st_.fc_irq_inhibit ? 0x40 : 0));
    st_.fc_pending_delay = 3;
    st_.fc_irq = 0;
    st_.dmc.irq_flag = 0;
}

void Apu::set_output(int16_t* buf, size_t capacity_frames, double cpu_hz, double sample_rate) {
    out_ = buf;
    out_cap_ = capacity_frames;
    out_count_ = 0;
    cycles_per_sample_ = cpu_hz / sample_rate;
    const double dt = 1.0 / sample_rate;
    auto hp = [&](double hz) { const double rc = 1.0 / (2.0 * 3.14159265358979 * hz); return rc / (rc + dt); };
    auto lp = [&](double hz) { const double rc = 1.0 / (2.0 * 3.14159265358979 * hz); return dt / (rc + dt); };
    hp1_a_ = hp(90.0);
    hp2_a_ = hp(440.0);
    lp_a_ = lp(14000.0);
}

size_t Apu::take_samples() {
    const size_t n = out_count_;
    out_count_ = 0;
    return n;
}

// ---------------------------------------------------------------- registradores

void Apu::write(uint16_t addr, uint8_t v) {
    switch (addr) {
    case 0x4000:
    case 0x4004: {
        ApuPulse& p = st_.pulse[(addr >> 2) & 1];
        const int ch = (addr >> 2) & 1;
        p.duty = v >> 6;
        st_.halt_pending[ch] = 1;
        st_.halt_value[ch] = (v >> 5) & 1;
        p.env.loop = (v >> 5) & 1;
        p.env.constant = (v >> 4) & 1;
        p.env.period = v & 0x0F;
        break;
    }
    case 0x4001:
    case 0x4005: {
        ApuPulse& p = st_.pulse[(addr >> 2) & 1];
        p.sweep_enabled = v >> 7;
        p.sweep_period = (v >> 4) & 7;
        p.sweep_negate = (v >> 3) & 1;
        p.sweep_shift = v & 7;
        p.sweep_reload = 1;
        break;
    }
    case 0x4002:
    case 0x4006: {
        ApuPulse& p = st_.pulse[(addr >> 2) & 1];
        p.period = uint16_t((p.period & 0x700) | v);
        break;
    }
    case 0x4003:
    case 0x4007: {
        const int ch = (addr >> 2) & 1;
        ApuPulse& p = st_.pulse[ch];
        p.period = uint16_t((p.period & 0xFF) | ((v & 7) << 8));
        if (p.enabled) {
            st_.len_reload_pending[ch] = 1;
            st_.len_reload_value[ch] = kLength[v >> 3];
        }
        p.step = 0;
        p.env.start = 1;
        break;
    }
    case 0x4008:
        st_.halt_pending[2] = 1;
        st_.halt_value[2] = v >> 7;
        st_.tri.linear_reload_value = v & 0x7F;
        break;
    case 0x400A:
        st_.tri.period = uint16_t((st_.tri.period & 0x700) | v);
        break;
    case 0x400B:
        st_.tri.period = uint16_t((st_.tri.period & 0xFF) | ((v & 7) << 8));
        if (st_.tri.enabled) {
            st_.len_reload_pending[2] = 1;
            st_.len_reload_value[2] = kLength[v >> 3];
        }
        st_.tri.linear_reload = 1;
        break;
    case 0x400C:
        st_.halt_pending[3] = 1;
        st_.halt_value[3] = (v >> 5) & 1;
        st_.noise.env.loop = (v >> 5) & 1;
        st_.noise.env.constant = (v >> 4) & 1;
        st_.noise.env.period = v & 0x0F;
        break;
    case 0x400E:
        st_.noise.mode = v >> 7;
        st_.noise.period_index = v & 0x0F;
        break;
    case 0x400F:
        if (st_.noise.enabled) {
            st_.len_reload_pending[3] = 1;
            st_.len_reload_value[3] = kLength[v >> 3];
        }
        st_.noise.env.start = 1;
        break;
    case 0x4010:
        st_.dmc.irq_enabled = v >> 7;
        if (!st_.dmc.irq_enabled) st_.dmc.irq_flag = 0;
        st_.dmc.loop = (v >> 6) & 1;
        st_.dmc.rate_index = v & 0x0F;
        break;
    case 0x4011:
        st_.dmc.output = v & 0x7F;
        break;
    case 0x4012:
        st_.dmc.sample_addr = uint16_t(0xC000 | (v << 6));
        break;
    case 0x4013:
        st_.dmc.sample_len = uint16_t((v << 4) | 1);
        break;
    case 0x4015:
        st_.pulse[0].enabled = v & 1;
        st_.pulse[1].enabled = (v >> 1) & 1;
        st_.tri.enabled = (v >> 2) & 1;
        st_.noise.enabled = (v >> 3) & 1;
        for (int ch = 0; ch < 4; ++ch) {
            if (!enabled_of(st_, ch)) {
                *length_of(st_, ch) = 0;
                st_.len_reload_pending[ch] = 0;
            }
        }
        st_.dmc.irq_flag = 0;
        if (!(v & 0x10)) {
            if (st_.dmc.bytes_left) { st_.dmc_stop_age = 1; st_.dmc_stop_implicit = 0; }
            st_.dmc.bytes_left = 0;
        } else if (st_.dmc.bytes_left == 0) {
            st_.dmc.cur_addr = st_.dmc.sample_addr;
            st_.dmc.bytes_left = st_.dmc.sample_len;
            // O canal so passa a buscar 3 ou 4 ciclos depois da escrita (4 se
            // ela cai num ciclo get), mesmo que o buffer esvazie antes disso.
            st_.dmc.enable_delay = st_.odd_cycle ? 4 : 3;
        }
        break;
    case 0x4017:
        // Inibir IRQ vale na hora; o reset do contador tem atraso de 3 ou 4 ciclos.
        st_.fc_irq_inhibit = (v >> 6) & 1;
        if (st_.fc_irq_inhibit) st_.fc_irq = 0;
        st_.fc_pending = 1;
        st_.fc_pending_value = v;
        st_.fc_pending_delay = st_.odd_cycle ? 4 : 3;
        break;
    default:
        break;
    }
}

uint8_t Apu::peek_status() const {
    uint8_t r = 0;
    if (st_.pulse[0].length) r |= 0x01;
    if (st_.pulse[1].length) r |= 0x02;
    if (st_.tri.length) r |= 0x04;
    if (st_.noise.length) r |= 0x08;
    if (st_.dmc.bytes_left) r |= 0x10;
    if (st_.fc_irq) r |= 0x40;
    if (st_.dmc.irq_flag) r |= 0x80;
    return r;
}

uint8_t Apu::read_status(uint8_t open_bus) {
    const uint8_t r = uint8_t(peek_status() | (open_bus & 0x20));
    st_.fc_irq_clear = 1;
    return r;
}

// ---------------------------------------------------------------- unidades

void Apu::clock_envelope(ApuEnvelope& e) {
    if (e.start) {
        e.start = 0;
        e.decay = 15;
        e.divider = e.period;
    } else if (e.divider == 0) {
        e.divider = e.period;
        if (e.decay) e.decay--;
        else if (e.loop) e.decay = 15;
    } else {
        e.divider--;
    }
}

uint16_t Apu::sweep_target(const ApuPulse& p, int channel) const {
    const uint16_t change = uint16_t(p.period >> p.sweep_shift);
    if (p.sweep_negate) return uint16_t(p.period - change - (channel == 0 ? 1 : 0));
    return uint16_t(p.period + change);
}

void Apu::clock_sweep(ApuPulse& p, int channel) {
    const uint16_t target = sweep_target(p, channel);
    const bool muted = p.period < 8 || target > 0x7FF;
    if (p.sweep_divider == 0 && p.sweep_enabled && p.sweep_shift && !muted) p.period = target;
    if (p.sweep_divider == 0 || p.sweep_reload) {
        p.sweep_divider = p.sweep_period;
        p.sweep_reload = 0;
    } else {
        p.sweep_divider--;
    }
}

void Apu::quarter_frame() {
    clock_envelope(st_.pulse[0].env);
    clock_envelope(st_.pulse[1].env);
    clock_envelope(st_.noise.env);
    ApuTriangle& t = st_.tri;
    if (t.linear_reload) t.linear = t.linear_reload_value;
    else if (t.linear) t.linear--;
    if (!t.halt) t.linear_reload = 0;
}

void Apu::half_frame() {
    for (int ch = 0; ch < 4; ++ch) {
        uint8_t* len = length_of(st_, ch);
        if (*len && !*halt_of(st_, ch)) (*len)--;
    }
    clock_sweep(st_.pulse[0], 0);
    clock_sweep(st_.pulse[1], 1);
}

void Apu::clock_timers() {
    // Pulsos: um passo a cada 2 ciclos de CPU.
    if (st_.odd_cycle) {
        for (auto& p : st_.pulse) {
            if (p.timer == 0) {
                p.timer = p.period;
                p.step = uint8_t((p.step - 1) & 7);
            } else {
                p.timer--;
            }
        }
    }
    ApuTriangle& t = st_.tri;
    if (t.timer == 0) {
        t.timer = t.period;
        if (t.length && t.linear) t.step = uint8_t((t.step + 1) & 31);
    } else {
        t.timer--;
    }
    ApuNoise& n = st_.noise;
    if (n.timer == 0) {
        n.timer = uint16_t(tt_->noise[n.period_index] - 1);
        const uint16_t fb = uint16_t((n.lfsr ^ (n.lfsr >> (n.mode ? 6 : 1))) & 1);
        n.lfsr = uint16_t((n.lfsr >> 1) | (fb << 14));
    } else {
        n.timer--;
    }
    // DMC: o timer anda em ciclos de APU (periodo da tabela / 2), o que fixa a
    // paridade dos pedidos de DMA em relacao aos ciclos de leitura da CPU.
    ApuDmc& d = st_.dmc;
    if (st_.odd_cycle) {
        if (d.timer == 0) {
            d.timer = uint16_t(tt_->dmc[d.rate_index] / 2 - 1);
            dmc_clock();
        } else {
            d.timer--;
        }
    }
}

void Apu::dmc_clock() {
    ApuDmc& d = st_.dmc;
    if (!d.silence) {
        if (d.shift & 1) {
            if (d.output <= 125) d.output = uint8_t(d.output + 2);
        } else if (d.output >= 2) {
            d.output = uint8_t(d.output - 2);
        }
    }
    d.shift >>= 1;
    if (--d.bits_left == 0) {
        d.bits_left = 8;
        // Um byte que a DMA leu no ciclo anterior ainda nao chegou ao buffer
        // para a unidade de saida: o ciclo de saida comeca em silencio.
        if (d.buffer_full && !st_.dmc_fill_fresh) {
            d.silence = 0;
            d.shift = d.buffer;
            d.buffer_full = 0;
            dmc_start_if_needed();
        } else {
            d.silence = 1;
        }
    }
}

void Apu::dmc_start_if_needed() {
    ApuDmc& d = st_.dmc;
    // Canal recem-desligado: a parada so chega a unidade de DMA depois. Um
    // pedido no ciclo seguinte a escrita ainda busca; no 2o ou 3o ciclo a DMA
    // para a CPU por um ciclo e e abortada.
    if (!d.buffer_full && !d.bytes_left && st_.dmc_stop_age && !d.dma_pending) {
        // A recarga inesperada so existe na parada por $4015; no fim
        // implicito da amostra o 2A03 anterior a 1990 nao busca nada.
        if (st_.dmc_stop_age <= 2) {
            if (!st_.dmc_stop_implicit) {
                d.dma_pending = 1;
                bus_.request_dmc_dma();
            }
        } else if (st_.dmc_stop_age <= 4) {
            d.dma_pending = 1;
            st_.dmc_abort = 1;
            bus_.request_dmc_dma();
        }
        return;
    }
    // Enquanto a escrita em $4015 nao fez efeito, o canal ainda nao busca.
    if (!d.buffer_full && d.bytes_left && !d.dma_pending && !d.enable_delay) {
        d.dma_pending = 1;
        bus_.request_dmc_dma();
    }
}

void Apu::dmc_dma_complete(uint8_t value) {
    ApuDmc& d = st_.dmc;
    d.dma_pending = 0;
    d.buffer = value;
    d.buffer_full = 1;
    st_.dmc_fill_fresh = 1;
    d.cur_addr = d.cur_addr == 0xFFFF ? 0x8000 : uint16_t(d.cur_addr + 1);
    // Busca que ja estava a caminho quando o canal foi desligado: o byte
    // entra no buffer, mas a amostra nao recomeca nem gera IRQ.
    if (!d.bytes_left) return;
    if (--d.bytes_left == 0) {
        if (d.loop) {
            d.cur_addr = d.sample_addr;
            d.bytes_left = d.sample_len;
        } else {
            // Fim da amostra sem loop: parada implicita. Se o buffer esvaziar
            // logo depois, a DMA de recarga e agendada e abortada como na
            // parada por $4015 (abort implicito).
            st_.dmc_stop_age = 1;
            st_.dmc_stop_implicit = 1;
            if (d.irq_enabled) d.irq_flag = 1;
        }
    }
}

// ---------------------------------------------------------------- tick

void Apu::tick(double expansion) {
    if (st_.dmc_stop_age && ++st_.dmc_stop_age > 8) st_.dmc_stop_age = 0;
    // Frame counter.
    bool q = false, h = false;
    // O flag lido em $4015 so cai na passagem de put para get.
    if (st_.fc_irq_clear && !st_.odd_cycle) {
        st_.fc_irq_clear = 0;
        st_.fc_irq = 0;
    }
    if (st_.fc_pending && --st_.fc_pending_delay == 0) {
        st_.fc_pending = 0;
        st_.fc_mode5 = st_.fc_pending_value >> 7;
        st_.fc_cycle = 0;
        if (st_.fc_mode5) q = h = true;
    } else {
        st_.fc_cycle++;
        const uint32_t c = st_.fc_cycle;
        if (c == tt_->step1 || c == tt_->step3) q = true;
        else if (c == tt_->step2) q = h = true;
        else if (!st_.fc_mode5) {
            // O sequenciador liga o flag nos dois primeiros ciclos mesmo com a
            // supressao ativa (ela so o derruba no terceiro); a linha de IRQ
            // respeita a supressao.
            if (c == tt_->step4a) st_.fc_irq = 1;
            else if (c == tt_->step4b) { q = h = true; st_.fc_irq = 1; }
            else if (c == tt_->step4c) { st_.fc_irq = !st_.fc_irq_inhibit; st_.fc_cycle = 0; }
        } else {
            if (c == tt_->step5) q = h = true;
            else if (c == tt_->step5_end) st_.fc_cycle = 0;
        }
    }

    uint8_t len_before[4];
    for (int ch = 0; ch < 4; ++ch) len_before[ch] = *length_of(st_, ch);
    if (q) quarter_frame();
    if (h) half_frame();

    // Escritas deste ciclo: o clock usou o halt antigo; recarga de duracao feita
    // junto com um clock de meio quadro e ignorada se o contador nao era zero.
    for (int ch = 0; ch < 4; ++ch) {
        if (st_.len_reload_pending[ch]) {
            st_.len_reload_pending[ch] = 0;
            if (!(h && len_before[ch])) *length_of(st_, ch) = st_.len_reload_value[ch];
        }
        if (st_.halt_pending[ch]) {
            st_.halt_pending[ch] = 0;
            *halt_of(st_, ch) = st_.halt_value[ch];
        }
    }

    clock_timers();

    if (st_.dmc.enable_delay && --st_.dmc.enable_delay == 0) dmc_start_if_needed();

    st_.odd_cycle ^= 1;
    st_.dmc_fill_fresh = 0;

    // Saida de audio.
    st_.acc += mix() + expansion;
    st_.acc_count++;
    st_.sample_phase += 1.0;
    if (st_.sample_phase >= cycles_per_sample_) {
        st_.sample_phase -= cycles_per_sample_;
        emit(st_.acc / st_.acc_count);
        st_.acc = 0.0;
        st_.acc_count = 0;
    }
}

double Apu::mix() const {
    auto pulse_out = [&](const ApuPulse& p, int ch) -> int {
        if (!p.length || p.period < 8 || sweep_target(p, ch) > 0x7FF) return 0;
        if (!kDuty[p.duty][p.step]) return 0;
        return p.env.constant ? p.env.period : p.env.decay;
    };
    const int p1 = pulse_out(st_.pulse[0], 0), p2 = pulse_out(st_.pulse[1], 1);
    const int t = kTriangle[st_.tri.step];
    const int n = (st_.noise.length && !(st_.noise.lfsr & 1))
                      ? (st_.noise.env.constant ? st_.noise.env.period : st_.noise.env.decay)
                      : 0;
    const int d = st_.dmc.output;
    const double pulse = (p1 + p2) ? 95.88 / (8128.0 / double(p1 + p2) + 100.0) : 0.0;
    const double tnd_in = t / 8227.0 + n / 12241.0 + d / 22638.0;
    const double tnd = tnd_in > 0 ? 159.79 / (1.0 / tnd_in + 100.0) : 0.0;
    return pulse + tnd;
}

void Apu::emit(double v) {
    // Circuito de saida do console: dois passa-altas e um passa-baixas.
    double y = hp1_a_ * (st_.hp1_prev_out + v - st_.hp1_prev_in);
    st_.hp1_prev_in = v;
    st_.hp1_prev_out = y;
    double y2 = hp2_a_ * (st_.hp2_prev_out + y - st_.hp2_prev_in);
    st_.hp2_prev_in = y;
    st_.hp2_prev_out = y2;
    st_.lp_prev += lp_a_ * (y2 - st_.lp_prev);
    if (!out_ || out_count_ >= out_cap_) return;
    const double s = std::clamp(st_.lp_prev * 2.5, -1.0, 1.0) * 32767.0;
    const int16_t si = int16_t(std::lround(s));
    out_[out_count_ * 2] = si;
    out_[out_count_ * 2 + 1] = si;
    out_count_++;
}

} // namespace playtendo::vega
