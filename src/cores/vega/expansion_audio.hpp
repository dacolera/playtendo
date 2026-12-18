#pragma once
// Vega: som de expansao dos cartuchos (VRC6, VRC7, Sunsoft 5B, Namco 163, MMC5).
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

// ---------------------------------------------------------------- VRC7
// Sintese FM do VRC7 (derivado do OPLL da Yamaha): 6 canais de 2 operadores,
// todos atualizados a cada 36 ciclos de CPU (49716 Hz). Senoide pela tabela
// log-sin e exponencial (geradas por formula), atenuacao em passos de 0,375 dB.
struct Vrc7Tables {
    uint16_t logsin[256];
    uint16_t exp[256];
};
inline const Vrc7Tables& vrc7_tables() {
    static const Vrc7Tables t = [] {
        Vrc7Tables r{};
        for (int i = 0; i < 256; ++i) {
            const double sn = std::sin((i + 0.5) * 3.14159265358979323846 / 512.0);
            r.logsin[i] = uint16_t(std::lround(-std::log2(sn) * 256.0));
            r.exp[i] = uint16_t(std::lround((std::pow(2.0, i / 256.0) - 1.0) * 1024.0));
        }
        return r;
    }();
    return t;
}

// Instrumentos fixos 1-15: dump da ROM do chip (NESdev, "VRC7 audio").
inline constexpr uint8_t kVrc7Patches[15][8] = {
    {0x03, 0x21, 0x05, 0x06, 0xE8, 0x81, 0x42, 0x27}, {0x13, 0x41, 0x14, 0x0D, 0xD8, 0xF6, 0x23, 0x12},
    {0x11, 0x11, 0x08, 0x08, 0xFA, 0xB2, 0x20, 0x12}, {0x31, 0x61, 0x0C, 0x07, 0xA8, 0x64, 0x61, 0x27},
    {0x32, 0x21, 0x1E, 0x06, 0xE1, 0x76, 0x01, 0x28}, {0x02, 0x01, 0x06, 0x00, 0xA3, 0xE2, 0xF4, 0xF4},
    {0x21, 0x61, 0x1D, 0x07, 0x82, 0x81, 0x11, 0x07}, {0x23, 0x21, 0x22, 0x17, 0xA2, 0x72, 0x01, 0x17},
    {0x35, 0x11, 0x25, 0x00, 0x40, 0x73, 0x72, 0x01}, {0xB5, 0x01, 0x0F, 0x0F, 0xA8, 0xA5, 0x51, 0x02},
    {0x17, 0xC1, 0x24, 0x07, 0xF8, 0xF8, 0x22, 0x12}, {0x71, 0x23, 0x11, 0x06, 0x65, 0x74, 0x18, 0x16},
    {0x01, 0x02, 0xD3, 0x05, 0xC9, 0x95, 0x03, 0x02}, {0x61, 0x63, 0x0C, 0x00, 0x94, 0xC0, 0x33, 0xF6},
    {0x21, 0x72, 0x0D, 0x00, 0xC1, 0xD5, 0x56, 0x06},
};
// Atenuacao do key scale level (familia OPL), em passos de 0,375 dB, pelos 4
// bits altos da frequencia na oitava 7; cada oitava abaixo tira 6 dB.
inline constexpr uint8_t kVrc7Ksl[16] = {0, 24, 32, 37, 40, 43, 45, 47, 48, 50, 51, 52, 53, 54, 55, 56};

struct Vrc7Audio {
    enum : uint8_t { kAttack, kDecay, kSustain, kRelease };
    uint8_t regs[64] = {};
    uint32_t phase[12] = {};    // 19 bits; operador 2*ch (modulador) e 2*ch+1 (portadora)
    uint32_t eg_counter = 0;
    int16_t fb[6][2] = {};      // duas ultimas saidas do modulador (realimentacao)
    int16_t out[6] = {};        // ultima saida da portadora de cada canal
    uint8_t env[12] = {};
    uint8_t stage[12] = {};
    uint16_t am_step = 0;       // tremolo: triangulo de 210 passos, 1 passo a cada 64 amostras
    uint16_t pm_step = 0;       // vibrato: 8 passos, 1 a cada 1024 amostras
    uint8_t sel = 0, div = 0, reset = 0, pad_ = 0;

    Vrc7Audio() {
        for (auto& e : env) e = 127;
        for (auto& st : stage) st = kRelease;
    }

    void set_reset(bool on) {
        if (on && !reset) *this = Vrc7Audio{};
        reset = on;
    }
    void write_select(uint8_t v) { if (!reset) sel = v; }
    void write_data(uint8_t v) {
        if (reset) return;
        const uint8_t r = sel;
        if (r < 8) { regs[r] = v; return; }
        const int ch = r & 0x0F;
        if (ch > 5) return;
        switch (r & 0xF0) {
        case 0x10: case 0x30: regs[r] = v; break;
        case 0x20: {
            const uint8_t old = regs[r];
            regs[r] = v;
            if (!(old & 0x10) && (v & 0x10)) key_on(ch);
            else if ((old & 0x10) && !(v & 0x10)) key_off(ch);
            break;
        }
        default: break;
        }
    }

    void cpu_cycle() {
        if (reset) return;
        if (++div < 36) return;
        div = 0;
        sample();
    }

    double output() const {
        if (reset) return 0.0;
        int sum = 0;
        for (int16_t o : out) sum += o;
        // Um canal no maximo soa como um pulso da APU no volume 15 (a calibrar).
        return sum * (kApuPulseStep * 15.0 / 4095.0);
    }

private:
    const uint8_t* patch(int ch) const {
        const int inst = regs[0x30 + ch] >> 4;
        return inst ? kVrc7Patches[inst - 1] : regs;
    }
    void key_on(int ch) {
        for (int op = 0; op < 2; ++op) {
            stage[ch * 2 + op] = kAttack;
            phase[ch * 2 + op] = 0;
        }
        fb[ch][0] = fb[ch][1] = 0;
    }
    void key_off(int ch) {
        const uint8_t* p = patch(ch);
        stage[ch * 2 + 1] = kRelease;
        // O modulador com o bit de sustain do instrumento segura na liberacao.
        if (!(p[0] & 0x20)) stage[ch * 2] = kRelease;
    }
    static int eg_inc(int rate, uint32_t counter) {
        static constexpr uint8_t kPat[4][8] = {
            {0, 1, 0, 1, 0, 1, 0, 1}, {0, 1, 0, 1, 1, 1, 0, 1}, {0, 1, 1, 1, 0, 1, 1, 1}, {0, 1, 1, 1, 1, 1, 1, 1}};
        if (rate == 0) return 0;
        const int hi = rate >> 2;
        if (hi < 12) {
            const int shift = 13 - hi;
            if (counter & ((1u << shift) - 1)) return 0;
            return kPat[rate & 3][(counter >> shift) & 7];
        }
        return (hi - 11) + kPat[rate & 3][counter & 7];
    }
    void step_env(int i, const uint8_t* p, int op, int rks, bool ch_sus) {
        const int ar = p[4 + op] >> 4, dr = p[4 + op] & 15;
        const int sl = p[6 + op] >> 4, rr = p[6 + op] & 15;
        const bool sustained = p[op] & 0x20;
        int r = 0;
        switch (stage[i]) {
        case kAttack: r = ar; break;
        case kDecay: r = dr; break;
        case kSustain: r = sustained ? 0 : rr; break;
        default: r = (op == 1 && ch_sus) ? 5 : rr; break;
        }
        const int rate = r ? (r * 4 + rks > 63 ? 63 : r * 4 + rks) : 0;
        int e = env[i];
        if (stage[i] == kAttack) {
            if (rate >= 60) e = 0;
            else for (int n = eg_inc(rate, eg_counter); n > 0 && e > 0; --n) e -= (e >> 3) + 1;
            if (e <= 0) {
                e = 0;
                stage[i] = kDecay;
            }
        } else {
            e += eg_inc(rate, eg_counter);
            if (e > 127) e = 127;
            if (stage[i] == kDecay && e >= sl * 8) stage[i] = kSustain;
        }
        env[i] = uint8_t(e);
    }
    static int op_out(int ph, int att, bool half) {
        if (att < 0) return 0;
        const Vrc7Tables& t = vrc7_tables();
        ph &= 1023;
        const bool neg = ph & 512;
        if (half && neg) return 0;
        int q = ph & 255;
        if (ph & 256) q = 255 - q;
        const int l = t.logsin[q] + (att << 4);
        const int sh = l >> 8;
        if (sh > 12) return 0;
        const int v = ((t.exp[~l & 255] | 1024) << 1) >> sh;
        return neg ? -v : v;
    }
    void sample() {
        static constexpr uint8_t kMul2[16] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30};
        static constexpr int8_t kPm[8] = {0, 1, 2, 1, 0, -1, -2, -1};
        ++eg_counter;
        if ((eg_counter & 63) == 0 && ++am_step >= 210) am_step = 0;
        if ((eg_counter & 1023) == 0) pm_step = uint16_t((pm_step + 1) & 7);
        const int am = (am_step < 105 ? am_step : 209 - am_step) >> 3;
        for (int ch = 0; ch < 6; ++ch) {
            const uint8_t* p = patch(ch);
            const int fnum = regs[0x10 + ch] | ((regs[0x20 + ch] & 1) << 8);
            const int block = (regs[0x20 + ch] >> 1) & 7;
            const bool ch_sus = regs[0x20 + ch] & 0x20;
            const int vol = regs[0x30 + ch] & 15;
            int ksl_base = kVrc7Ksl[fnum >> 5] - 16 * (7 - block);
            if (ksl_base < 0) ksl_base = 0;
            int ops[2];
            for (int op = 0; op < 2; ++op) {
                const int i = ch * 2 + op;
                const uint8_t c = p[op];
                int f = fnum;
                if (c & 0x40) f += (fnum * kPm[pm_step] * 8) >> 11;
                phase[i] = (phase[i] + uint32_t(((f << block) * kMul2[c & 15]) >> 1)) & 0x7FFFF;
                const int rks = (c & 0x10) ? (block << 1 | fnum >> 8) : (block >> 1);
                step_env(i, p, op, rks, ch_sus);
                const int ksl_bits = (op ? p[3] : p[2]) >> 6;
                int att = env[i] + (op ? vol * 8 : (p[2] & 0x3F) * 2);
                if (ksl_bits) att += ksl_base >> (3 - ksl_bits);
                if (c & 0x80) att += am;
                // Envelope no fim (127) desliga o operador: 7 bits so cobrem 48 dB.
                ops[op] = env[i] >= 127 ? -1 : (att > 127 ? 127 : att);
            }
            const int fbv = p[3] & 7;
            const int mod_in = fbv ? (fb[ch][0] + fb[ch][1]) >> (9 - fbv) : 0;
            const int m = op_out(int(phase[ch * 2] >> 9) + mod_in, ops[0], p[3] & 0x08);
            fb[ch][1] = fb[ch][0];
            fb[ch][0] = int16_t(m);
            out[ch] = int16_t(op_out(int(phase[ch * 2 + 1] >> 9) + m, ops[1], p[3] & 0x10));
        }
    }
};

} // namespace playtendo::vega
