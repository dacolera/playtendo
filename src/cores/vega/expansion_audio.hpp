#pragma once
// Vega: som de expansao dos cartuchos (VRC6, Sunsoft 5B, Namco 163, MMC5).
//
// Cada chip e uma struct POD com o proprio estado, avancada um ciclo de CPU
// por vez. output() devolve o nivel na mesma escala do mixer da APU (um pulso
// da APU no volume 15 da cerca de 0,149), para somar antes dos filtros.
#include <cmath>
#include <cstdint>

namespace playtendo::vega {

// Unidade comum: um passo de volume de um pulso da APU perto do maximo.
constexpr double kApuPulseStep = 0.1494 / 15.0;

// ---------------------------------------------------------------- VRC6
struct Vrc6Pulse {
    uint8_t ctrl = 0, enabled = 0, step = 15, pad_ = 0;
    uint16_t period = 0, timer = 0;
};
struct Vrc6Saw {
    uint8_t rate = 0, enabled = 0, step = 0, acc = 0;
    uint16_t period = 0, timer = 0;
};
struct Vrc6Audio {
    Vrc6Pulse pulse[2];
    Vrc6Saw saw;
    uint8_t freq_ctrl = 0;
    uint8_t pad_[3] = {};

    // reg: 0-2 do canal (ja com as linhas trocadas do mapper 26); base: $9000/$A000/$B000.
    void write(uint16_t base, int reg, uint8_t v) {
        if (base == 0x9000 && reg == 3) {
            freq_ctrl = v & 7;
            return;
        }
        if (base == 0xB000) {
            switch (reg) {
            case 0: saw.rate = v & 0x3F; break;
            case 1: saw.period = uint16_t((saw.period & 0xF00) | v); break;
            case 2:
                saw.period = uint16_t((saw.period & 0x0FF) | ((v & 0x0F) << 8));
                saw.enabled = v >> 7;
                if (!saw.enabled) {
                    saw.step = 0;
                    saw.acc = 0;
                }
                break;
            }
            return;
        }
        Vrc6Pulse& p = pulse[base == 0x9000 ? 0 : 1];
        switch (reg) {
        case 0: p.ctrl = v; break;
        case 1: p.period = uint16_t((p.period & 0xF00) | v); break;
        case 2:
            p.period = uint16_t((p.period & 0x0FF) | ((v & 0x0F) << 8));
            p.enabled = v >> 7;
            if (!p.enabled) p.step = 15;
            break;
        }
    }
    uint16_t effective(uint16_t period) const {
        if (freq_ctrl & 4) return uint16_t(period >> 8);
        if (freq_ctrl & 2) return uint16_t(period >> 4);
        return period;
    }
    void cpu_cycle() {
        if (freq_ctrl & 1) return;  // halt
        for (Vrc6Pulse& p : pulse) {
            if (!p.enabled) continue;
            if (p.timer == 0) {
                p.timer = effective(p.period);
                p.step = uint8_t((p.step - 1) & 15);
            } else {
                p.timer--;
            }
        }
        if (saw.enabled) {
            if (saw.timer == 0) {
                saw.timer = effective(saw.period);
                // O acumulador soma a taxa a cada dois clocks e zera no 14o.
                saw.step++;
                if (saw.step == 14) {
                    saw.step = 0;
                    saw.acc = 0;
                } else if (!(saw.step & 1)) {
                    saw.acc = uint8_t(saw.acc + saw.rate);
                }
            } else {
                saw.timer--;
            }
        }
    }
    double output() const {
        int sum = 0;
        for (const Vrc6Pulse& p : pulse) {
            if (!p.enabled) continue;
            const int duty = (p.ctrl >> 4) & 7;
            if ((p.ctrl & 0x80) || p.step <= duty) sum += p.ctrl & 0x0F;
        }
        if (saw.enabled) sum += saw.acc >> 3;
        return sum * kApuPulseStep;
    }
};

// ---------------------------------------------------------------- Sunsoft 5B
// YM2149F simplificado ao que o 5B expoe: tres tons, ruido e envelope.
struct Sunsoft5bAudio {
    uint8_t select = 0, regs[16] = {};
    uint8_t divider = 0;
    uint8_t tone_out[3] = {};
    uint8_t env_level = 0, env_holding = 0, env_attack = 0, noise_out = 0;
    uint8_t pad_[1] = {};
    uint16_t tone_timer[3] = {};
    uint16_t noise_timer = 0;
    uint16_t pad2_ = 0;
    uint32_t env_timer = 0;
    uint32_t lfsr = 1;

    void write_select(uint8_t v) { select = v & 0x0F; }
    void write_data(uint8_t v) {
        regs[select] = v;
        if (select == 13) {  // novo formato de envelope reinicia
            env_attack = (v & 4) ? 1 : 0;
            env_level = env_attack ? 0 : 31;
            env_holding = 0;
            env_timer = 0;
        }
    }
    void cpu_cycle() {
        // O chip anda a M2/2; tons e ruido contam a cada 8 desses (16 de CPU).
        if (++divider < 16) return;
        divider = 0;
        for (int c = 0; c < 3; ++c) {
            const uint16_t period = uint16_t(regs[c * 2] | ((regs[c * 2 + 1] & 0x0F) << 8));
            if (++tone_timer[c] >= (period ? period : 1)) {
                tone_timer[c] = 0;
                tone_out[c] ^= 1;
            }
        }
        const uint8_t np = regs[6] & 0x1F;
        if (++noise_timer >= uint16_t((np ? np : 1) * 2)) {
            noise_timer = 0;
            const uint32_t bit = (lfsr ^ (lfsr >> 3)) & 1;
            lfsr = (lfsr >> 1) | (bit << 16);
            noise_out = lfsr & 1;
        }
        // Envelope: 32 passos; periodo em unidades de 16 clocks do tom.
        const uint32_t ep = uint32_t(regs[11] | (regs[12] << 8));
        if (++env_timer >= (ep ? ep : 1) * 2u) {
            env_timer = 0;
            step_envelope();
        }
    }
    void step_envelope() {
        if (env_holding) return;
        const uint8_t shape = regs[13];
        if (env_attack) {
            if (env_level < 31) { env_level++; return; }
        } else {
            if (env_level > 0) { env_level--; return; }
        }
        // Fim de uma rampa.
        if (!(shape & 8)) { env_level = 0; env_holding = 1; return; }
        if (shape & 1) {  // hold
            if (shape & 2) env_level = env_attack ? 0 : 31;
            env_holding = 1;
            return;
        }
        if (shape & 2) env_attack ^= 1;  // alterna
        else env_level = env_attack ? 0 : 31;
    }
    double output() const {
        // Volume logaritmico: 1,5 dB por passo de 32 (4 bits usam os impares).
        static const double* table = [] {
            static double t[32];
            for (int i = 0; i < 32; ++i) t[i] = i ? std::pow(10.0, -(31 - i) * 1.5 / 20.0) : 0.0;
            return t;
        }();
        double sum = 0.0;
        const uint8_t mixer = regs[7];
        for (int c = 0; c < 3; ++c) {
            const bool tone = tone_out[c] || (mixer & (1 << c));
            const bool noise = noise_out || (mixer & (8 << c));
            if (!(tone && noise)) continue;
            const uint8_t v = regs[8 + c];
            const int level = (v & 0x10) ? env_level : (v & 0x0F) ? (v & 0x0F) * 2 + 1 : 0;
            sum += table[level];
        }
        // Um canal no maximo soa como um pulso da APU no maximo, aproximadamente.
        return sum * 15.0 * kApuPulseStep;
    }
};

// ---------------------------------------------------------------- Namco 163
// Os registros dos canais vivem na RAM interna de 128 bytes do mapper.
struct N163Audio {
    uint8_t channel = 7, divider = 0, disabled = 0, pad_ = 0;
    int16_t out[8] = {};

    void cpu_cycle(uint8_t* ram) {
        if (disabled) return;
        if (++divider < 15) return;
        divider = 0;
        const int active = ((ram[0x7F] >> 4) & 7) + 1;
        const int base = 0x40 + channel * 8;
        uint32_t freq = uint32_t(ram[base] | (ram[base + 2] << 8) | ((ram[base + 4] & 3) << 16));
        uint32_t phase = uint32_t(ram[base + 1] | (ram[base + 3] << 8) | (ram[base + 5] << 16));
        const uint32_t length = 256u - (ram[base + 4] & 0xFC);
        phase = (phase + freq) % (length << 16);
        ram[base + 1] = uint8_t(phase);
        ram[base + 3] = uint8_t(phase >> 8);
        ram[base + 5] = uint8_t(phase >> 16);
        const uint32_t idx = ((phase >> 16) + ram[base + 6]) & 0xFF;
        const uint8_t byte = ram[idx >> 1];
        const int sample = (idx & 1) ? (byte >> 4) : (byte & 0x0F);
        out[channel] = int16_t((sample - 8) * (ram[base + 7] & 0x0F));
        // Canais ativos: do 7 para baixo.
        channel = uint8_t(channel == 0 || channel <= 8 - active ? 7 : channel - 1);
    }
    double output(const uint8_t* ram) const {
        if (disabled) return 0.0;
        const int active = ((ram[0x7F] >> 4) & 7) + 1;
        int sum = 0;
        for (int c = 8 - active; c < 8; ++c) sum += out[c];
        // O chip multiplexa os canais no tempo; a media e o que sai depois do filtro.
        return double(sum) / active * kApuPulseStep * 0.5;
    }
};

// ---------------------------------------------------------------- MMC5
struct Mmc5Pulse {
    uint8_t ctrl = 0, length = 0, step = 0, env_start = 0, env_decay = 0, env_div = 0;
    uint16_t period = 0, timer = 0;
};
struct Mmc5Audio {
    Mmc5Pulse pulse[2];
    uint8_t enabled = 0, pcm_mode = 0, pcm = 0, odd = 0;
    uint16_t frame_timer = 0;
    uint16_t pad_ = 0;

    void write(uint16_t addr, uint8_t v) {
        static constexpr uint8_t kLength[32] = {10, 254, 20, 2,  40, 4,  80, 6,  160, 8,  60, 10, 14, 12, 26, 14,
                                                12, 16,  24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
        if (addr <= 0x5007) {
            Mmc5Pulse& p = pulse[(addr >> 2) & 1];
            switch (addr & 3) {
            case 0: p.ctrl = v; break;
            case 1: break;  // sem sweep
            case 2: p.period = uint16_t((p.period & 0x700) | v); break;
            case 3:
                p.period = uint16_t((p.period & 0x0FF) | ((v & 7) << 8));
                if (enabled & (1 << ((addr >> 2) & 1))) p.length = kLength[v >> 3];
                p.step = 0;
                p.env_start = 1;
                break;
            }
        } else if (addr == 0x5010) {
            pcm_mode = v;
        } else if (addr == 0x5011) {
            if (!(pcm_mode & 1) && v) pcm = v;
        } else if (addr == 0x5015) {
            enabled = v & 3;
            for (int i = 0; i < 2; ++i)
                if (!(enabled & (1 << i))) pulse[i].length = 0;
        }
    }
    uint8_t status() const { return uint8_t((pulse[0].length ? 1 : 0) | (pulse[1].length ? 2 : 0)); }
    void cpu_cycle() {
        odd ^= 1;
        if (odd) {
            for (Mmc5Pulse& p : pulse) {
                if (p.timer == 0) {
                    p.timer = p.period;
                    p.step = uint8_t((p.step + 1) & 7);
                } else {
                    p.timer--;
                }
            }
        }
        // Envelope e duracao a cerca de 240 Hz, sem o frame counter da APU.
        if (++frame_timer >= 7457) {
            frame_timer = 0;
            for (Mmc5Pulse& p : pulse) {
                if (p.env_start) {
                    p.env_start = 0;
                    p.env_decay = 15;
                    p.env_div = p.ctrl & 0x0F;
                } else if (p.env_div == 0) {
                    p.env_div = p.ctrl & 0x0F;
                    if (p.env_decay) p.env_decay--;
                    else if (p.ctrl & 0x20) p.env_decay = 15;
                } else {
                    p.env_div--;
                }
                if (!(p.ctrl & 0x20) && p.length) p.length--;
            }
        }
    }
    double output() const {
        static constexpr uint8_t kDuty[4][8] = {
            {0, 1, 0, 0, 0, 0, 0, 0}, {0, 1, 1, 0, 0, 0, 0, 0}, {0, 1, 1, 1, 1, 0, 0, 0}, {1, 0, 0, 1, 1, 1, 1, 1}};
        int sum = 0;
        for (const Mmc5Pulse& p : pulse) {
            if (!p.length || p.period < 8) continue;
            if (!kDuty[p.ctrl >> 6][p.step]) continue;
            sum += (p.ctrl & 0x10) ? (p.ctrl & 0x0F) : p.env_decay;
        }
        return sum * kApuPulseStep + pcm * (kApuPulseStep * 15.0 / 255.0);
    }
};

} // namespace playtendo::vega
