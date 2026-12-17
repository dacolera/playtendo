#include "dsp.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace playtendo::atlas {

namespace {

// Registradores globais.
enum : uint8_t {
    kMvolL = 0x0C, kMvolR = 0x1C, kEvolL = 0x2C, kEvolR = 0x3C, kKon = 0x4C, kKoff = 0x5C,
    kFlg = 0x6C, kEndx = 0x7C, kEfb = 0x0D, kPmon = 0x2D, kNon = 0x3D, kEon = 0x4D,
    kDir = 0x5D, kEsa = 0x6D, kEdl = 0x7D,
};
enum : uint8_t { kAttack, kDecay, kSustain, kRelease };

int clamp16(int v) { return std::clamp(v, -32768, 32767); }

// Periodo (em amostras) de cada uma das 32 taxas: tres valores por oitava,
// na razao 1 : 3/4 : 5/8, partindo de 2048; a taxa 0 nunca dispara.
constexpr std::array<uint16_t, 32> make_periods() {
    std::array<uint16_t, 32> p{};
    const int num[3] = {8, 6, 5};
    for (int r = 1; r < 32; ++r) {
        const int g = (r - 1) / 3, k = (r - 1) % 3;
        p[r] = uint16_t((2048 * num[k]) / (8 << g));
    }
    // As duas ultimas taxas caem abaixo de 3 amostras, onde a razao nao e
    // exata: o hardware usa 2 e 1.
    p[30] = 2;
    p[31] = 1;
    return p;
}
constexpr std::array<uint16_t, 32> kPeriod = make_periods();
static_assert(kPeriod[1] == 2048 && kPeriod[6] == 640 && kPeriod[27] == 5 && kPeriod[29] == 3);

// Fase de cada taxa no contador global, pela posicao dentro da oitava.
constexpr uint16_t rate_offset(unsigned r) {
    return r == 0 ? 0 : ((r - 1) % 3 == 0) ? 0 : ((r - 1) % 3 == 1) ? 1040 : 536;
}

// Pesos da interpolacao gaussiana, gerados a partir de uma curva gaussiana
// calibrada pelas propriedades documentadas do hardware (cada grupo de 4
// pesos soma 2048 e o pico e $519). Nao e copia da tabela do console: a
// soma de cada grupo fica a no maximo 3 unidades de 2048.
constexpr double cexp(double x) {
    // e^x = (e^(x/64))^64, com serie de Taylor curta para e^(x/64).
    double y = x / 64, term = 1, sum = 1;
    for (int i = 1; i < 16; ++i) {
        term *= y / i;
        sum += term;
    }
    for (int i = 0; i < 6; ++i) sum *= sum;
    return sum;
}
constexpr std::array<int16_t, 512> make_gauss() {
    std::array<int16_t, 512> g{};
    constexpr double sigma = 0.629, peak = 0.63701399688958;
    for (int k = 0; k < 512; ++k) {
        const double d = (512 - k) / 256.0;
        g[k] = int16_t(2048 * peak * cexp(-(d * d) / (2 * sigma * sigma)) + 0.5);
    }
    return g;
}
constexpr std::array<int16_t, 512> kGauss = make_gauss();
static_assert(kGauss[511] == 0x519);

} // namespace

void Dsp::power() {
    std::memset(&s, 0, sizeof s);
    s.noise = 0x4000;
    s.echo_len = 1;
    reset();
}

void Dsp::reset() {
    s.regs[kFlg] = 0xE0;  // reset suave, mudo, escrita do eco desligada
    for (auto& v : s.v) {
        v.mode = kRelease;
        v.env = 0;
    }
}

void Dsp::write(uint8_t addr, uint8_t value) {
    addr &= 0x7F;
    if (addr == kEndx) value = 0;  // qualquer escrita zera todos os bits
    if (addr == kKon) s.kon_latch = value;
    s.regs[addr] = value;
}

bool Dsp::fires(unsigned rate) const {
    if (!rate) return false;
    return (unsigned(s.counter) + rate_offset(rate)) % kPeriod[rate] == 0;
}

// KON/KOFF sao lidos a cada duas amostras (16 kHz).
void Dsp::key_poll() {
    const uint8_t koff = s.regs[kKoff];
    const bool soft_reset = s.regs[kFlg] & 0x80;
    for (int n = 0; n < 8; ++n) {
        DspVoice& v = s.v[n];
        const uint8_t bit = uint8_t(1 << n);
        if ((koff & bit) || soft_reset) {
            v.mode = kRelease;
            if (soft_reset) v.env = 0;
        }
        if (s.kon_latch & bit) {
            const uint16_t dir = uint16_t((s.regs[kDir] << 8) + s.regs[n * 16 + 4] * 4);
            v.addr = uint16_t(ram_[dir] | (ram_[uint16_t(dir + 1)] << 8));
            v.group = 0;
            v.pos = 0;
            v.env = 0;
            v.mode = kAttack;
            v.kon_delay = 5;
            v.w = 0;
            std::memset(v.ring, 0, sizeof v.ring);
            s.regs[kEndx] &= uint8_t(~bit);
        }
    }
    s.kon_latch = 0;
}

// Decodifica as 4 amostras seguintes do bloco BRR.
void Dsp::decode_group(DspVoice& v, int n) {
    if (v.group == 0) {
        v.header = ram_[v.addr];
        if (v.header & 1) s.regs[kEndx] |= uint8_t(1 << n);
    }
    const int shift = v.header >> 4, filter = (v.header >> 2) & 3;
    for (int i = 0; i < 4; ++i) {
        const uint8_t byte = ram_[uint16_t(v.addr + 1 + v.group * 2 + (i >> 1))];
        int nib = (i & 1) ? (byte & 15) : (byte >> 4);
        if (nib >= 8) nib -= 16;
        int sm = shift <= 12 ? (nib * (1 << shift)) >> 1 : (nib < 0 ? -2048 : 0);
        const int old = v.ring[(v.w + 11) % 12], older = v.ring[(v.w + 10) % 12];
        switch (filter) {
        case 1: sm += old + ((-old) >> 4); break;
        case 2: sm += 2 * old + ((-3 * old) >> 5) - older + (older >> 4); break;
        case 3: sm += 2 * old + ((-13 * old) >> 6) - older + ((3 * older) >> 4); break;
        default: break;
        }
        // Satura em 16 bits e guarda 15: o bit 15 se perde (volta de sinal).
        sm = int16_t(uint16_t(clamp16(sm) << 1)) >> 1;
        v.ring[v.w] = int16_t(sm);
        v.w = uint8_t((v.w + 1) % 12);
    }
    if (++v.group == 4) {
        v.group = 0;
        if (v.header & 1) {
            const uint16_t dir = uint16_t((s.regs[kDir] << 8) + s.regs[n * 16 + 4] * 4 + 2);
            v.addr = uint16_t(ram_[dir] | (ram_[uint16_t(dir + 1)] << 8));
            if (!(v.header & 2)) {
                v.mode = kRelease;
                v.env = 0;
            }
        } else {
            v.addr = uint16_t(v.addr + 9);
        }
    }
}

void Dsp::envelope(DspVoice& v, int n) {
    const uint8_t* r = &s.regs[n * 16];
    const uint8_t adsr1 = r[5], adsr2 = r[6], gain = r[7];
    int env = v.env;
    auto exp_dec = [&] { env -= ((env - 1) >> 8) + 1; };
    if (v.mode == kRelease) {
        env -= 8;
    } else if (adsr1 & 0x80) {
        if (v.mode == kDecay && (env >> 8) == (adsr2 >> 5)) v.mode = kSustain;
        switch (v.mode) {
        case kAttack: {
            const int a = adsr1 & 15;
            if (fires(unsigned(a * 2 + 1))) env += a == 15 ? 1024 : 32;
            if (env >= 0x7E0) v.mode = kDecay;
            break;
        }
        case kDecay:
            if (fires(16u + ((adsr1 >> 4) & 7) * 2)) exp_dec();
            break;
        default:
            if (fires(adsr2 & 31u)) exp_dec();
            break;
        }
    } else if (!(gain & 0x80)) {
        env = (gain & 0x7F) * 16;
    } else if (fires(gain & 31u)) {
        switch ((gain >> 5) & 3) {
        case 0: env -= 32; break;
        case 1: exp_dec(); break;
        case 2: env += 32; break;
        default: env += env < 0x600 ? 32 : 8; break;
        }
    }
    v.env = int16_t(std::clamp(env, 0, 0x7FF));
}

int Dsp::voice_output(int n, int prev_out) {
    DspVoice& v = s.v[n];
    uint8_t* r = &s.regs[n * 16];
    if (v.kon_delay) {
        if (--v.kon_delay == 0) decode_group(v, n);
        v.out = 0;
        r[8] = 0;
        r[9] = 0;
        return 0;
    }

    int sample;
    if (s.regs[kNon] & (1 << n)) {
        sample = int16_t(uint16_t(s.noise << 1)) >> 1;
    } else {
        const int i = (v.pos >> 4) & 0xFF;
        const int base = v.w + (v.pos >> 12);
        const int s0 = v.ring[base % 12], s1 = v.ring[(base + 1) % 12];
        const int s2 = v.ring[(base + 2) % 12], s3 = v.ring[(base + 3) % 12];
        int acc = (kGauss[0xFF - i] * s0) >> 10;
        acc += (kGauss[0x1FF - i] * s1) >> 10;
        acc += (kGauss[0x100 + i] * s2) >> 10;
        acc = int16_t(uint16_t(acc));  // a soma parcial da volta em 16 bits
        acc += (kGauss[i] * s3) >> 10;
        sample = clamp16(acc) >> 1;
    }

    envelope(v, n);
    v.out = int16_t((sample * v.env) >> 11);
    r[8] = uint8_t(v.env >> 4);
    r[9] = uint8_t(v.out >> 7);

    // Passo do pitch, modulado pela saida da voz anterior (PMON).
    int step = (r[2] | (r[3] << 8)) & 0x3FFF;
    if (n > 0 && (s.regs[kPmon] & (1 << n))) step = (step * ((prev_out >> 4) + 0x400)) >> 10;
    const int pos = v.pos + std::clamp(step, 0, 0x3FFF);
    v.pos = uint16_t(pos);
    if (pos >= 0x4000) {
        v.pos = uint16_t(pos - 0x4000);
        decode_group(v, n);
    }
    return v.out;
}

void Dsp::sample() {
    s.counter = s.counter == 0 ? 0x77FF : uint16_t(s.counter - 1);
    if (fires(s.regs[kFlg] & 31u)) {
        const uint16_t fb = (s.noise ^ (s.noise >> 1)) & 1;
        s.noise = uint16_t((s.noise >> 1) | (fb << 14));
    }
    if ((s.poll ^= 1)) key_poll();

    int main_l = 0, main_r = 0, echo_l = 0, echo_r = 0, prev = 0;
    for (int n = 0; n < 8; ++n) {
        const int o = voice_output(n, prev);
        prev = o;
        const int l = (o * int8_t(s.regs[n * 16 + 0])) >> 6;
        const int r = (o * int8_t(s.regs[n * 16 + 1])) >> 6;
        main_l = clamp16(main_l + l);
        main_r = clamp16(main_r + r);
        if (s.regs[kEon] & (1 << n)) {
            echo_l = clamp16(echo_l + l);
            echo_r = clamp16(echo_r + r);
        }
    }

    // Eco: le a entrada atual, passa pelo FIR, mistura e grava de volta.
    const uint16_t addr = uint16_t((s.regs[kEsa] << 8) + s.echo_idx * 4);
    auto rd16 = [&](uint16_t a) { return int16_t(uint16_t(ram_[a] | (ram_[uint16_t(a + 1)] << 8))) >> 1; };
    s.fir_pos = uint8_t((s.fir_pos + 1) & 7);
    s.fir[0][s.fir_pos] = int16_t(rd16(addr));
    s.fir[1][s.fir_pos] = int16_t(rd16(uint16_t(addr + 2)));
    int fir_out[2];
    for (int c = 0; c < 2; ++c) {
        int acc = 0;
        for (int k = 0; k < 7; ++k)
            acc += (s.fir[c][(s.fir_pos + 1 + k) & 7] * int8_t(s.regs[k * 16 + 0x0F])) >> 6;
        acc = int16_t(uint16_t(acc));  // os 7 primeiros termos dao a volta
        acc += (s.fir[c][s.fir_pos] * int8_t(s.regs[0x7F])) >> 6;
        fir_out[c] = clamp16(acc) & ~1;
    }

    int out_l = clamp16((main_l * int8_t(s.regs[kMvolL])) >> 7);
    int out_r = clamp16((main_r * int8_t(s.regs[kMvolR])) >> 7);
    out_l = clamp16(out_l + ((fir_out[0] * int8_t(s.regs[kEvolL])) >> 7));
    out_r = clamp16(out_r + ((fir_out[1] * int8_t(s.regs[kEvolR])) >> 7));
    if (s.regs[kFlg] & 0x40) out_l = out_r = 0;

    if (!(s.regs[kFlg] & 0x20)) {
        const int el = clamp16(echo_l + ((fir_out[0] * int8_t(s.regs[kEfb])) >> 7)) & ~1;
        const int er = clamp16(echo_r + ((fir_out[1] * int8_t(s.regs[kEfb])) >> 7)) & ~1;
        ram_[addr] = uint8_t(el);
        ram_[uint16_t(addr + 1)] = uint8_t(el >> 8);
        ram_[uint16_t(addr + 2)] = uint8_t(er);
        ram_[uint16_t(addr + 3)] = uint8_t(er >> 8);
    }
    if (++s.echo_idx >= s.echo_len) {
        s.echo_idx = 0;
        s.echo_len = uint16_t((s.regs[kEdl] & 15) ? (s.regs[kEdl] & 15) * 512 : 1);
    }

    out.push_back(int16_t(out_l));
    out.push_back(int16_t(out_r));
}

} // namespace playtendo::atlas
