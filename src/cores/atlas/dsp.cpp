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

// Pesos da interpolacao gaussiana: a tabela da ROM do S-DSP, 512 entradas,
// como publicada na documentacao do hardware (nocash fullsnes). Ela nao
// pode ser gerada por formula: cada grupo de quatro pesos soma de $7FF a
// $801, e esses desvios fazem parte do som do console.
constexpr std::array<int16_t, 512> kGauss = {
    0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000, 0x000,
    0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x001, 0x002, 0x002, 0x002, 0x002, 0x002,
    0x002, 0x002, 0x003, 0x003, 0x003, 0x003, 0x003, 0x004, 0x004, 0x004, 0x004, 0x004, 0x005, 0x005, 0x005, 0x005,
    0x006, 0x006, 0x006, 0x006, 0x007, 0x007, 0x007, 0x008, 0x008, 0x008, 0x009, 0x009, 0x009, 0x00A, 0x00A, 0x00A,
    0x00B, 0x00B, 0x00B, 0x00C, 0x00C, 0x00D, 0x00D, 0x00E, 0x00E, 0x00F, 0x00F, 0x00F, 0x010, 0x010, 0x011, 0x011,
    0x012, 0x013, 0x013, 0x014, 0x014, 0x015, 0x015, 0x016, 0x017, 0x017, 0x018, 0x018, 0x019, 0x01A, 0x01B, 0x01B,
    0x01C, 0x01D, 0x01D, 0x01E, 0x01F, 0x020, 0x020, 0x021, 0x022, 0x023, 0x024, 0x024, 0x025, 0x026, 0x027, 0x028,
    0x029, 0x02A, 0x02B, 0x02C, 0x02D, 0x02E, 0x02F, 0x030, 0x031, 0x032, 0x033, 0x034, 0x035, 0x036, 0x037, 0x038,
    0x03A, 0x03B, 0x03C, 0x03D, 0x03E, 0x040, 0x041, 0x042, 0x043, 0x045, 0x046, 0x047, 0x049, 0x04A, 0x04C, 0x04D,
    0x04E, 0x050, 0x051, 0x053, 0x054, 0x056, 0x057, 0x059, 0x05A, 0x05C, 0x05E, 0x05F, 0x061, 0x063, 0x064, 0x066,
    0x068, 0x06A, 0x06B, 0x06D, 0x06F, 0x071, 0x073, 0x075, 0x076, 0x078, 0x07A, 0x07C, 0x07E, 0x080, 0x082, 0x084,
    0x086, 0x089, 0x08B, 0x08D, 0x08F, 0x091, 0x093, 0x096, 0x098, 0x09A, 0x09C, 0x09F, 0x0A1, 0x0A3, 0x0A6, 0x0A8,
    0x0AB, 0x0AD, 0x0AF, 0x0B2, 0x0B4, 0x0B7, 0x0BA, 0x0BC, 0x0BF, 0x0C1, 0x0C4, 0x0C7, 0x0C9, 0x0CC, 0x0CF, 0x0D2,
    0x0D4, 0x0D7, 0x0DA, 0x0DD, 0x0E0, 0x0E3, 0x0E6, 0x0E9, 0x0EC, 0x0EF, 0x0F2, 0x0F5, 0x0F8, 0x0FB, 0x0FE, 0x101,
    0x104, 0x107, 0x10B, 0x10E, 0x111, 0x114, 0x118, 0x11B, 0x11E, 0x122, 0x125, 0x129, 0x12C, 0x130, 0x133, 0x137,
    0x13A, 0x13E, 0x141, 0x145, 0x148, 0x14C, 0x150, 0x153, 0x157, 0x15B, 0x15F, 0x162, 0x166, 0x16A, 0x16E, 0x172,
    0x176, 0x17A, 0x17D, 0x181, 0x185, 0x189, 0x18D, 0x191, 0x195, 0x19A, 0x19E, 0x1A2, 0x1A6, 0x1AA, 0x1AE, 0x1B2,
    0x1B7, 0x1BB, 0x1BF, 0x1C3, 0x1C8, 0x1CC, 0x1D0, 0x1D5, 0x1D9, 0x1DD, 0x1E2, 0x1E6, 0x1EB, 0x1EF, 0x1F3, 0x1F8,
    0x1FC, 0x201, 0x205, 0x20A, 0x20F, 0x213, 0x218, 0x21C, 0x221, 0x226, 0x22A, 0x22F, 0x233, 0x238, 0x23D, 0x241,
    0x246, 0x24B, 0x250, 0x254, 0x259, 0x25E, 0x263, 0x267, 0x26C, 0x271, 0x276, 0x27B, 0x280, 0x284, 0x289, 0x28E,
    0x293, 0x298, 0x29D, 0x2A2, 0x2A6, 0x2AB, 0x2B0, 0x2B5, 0x2BA, 0x2BF, 0x2C4, 0x2C9, 0x2CE, 0x2D3, 0x2D8, 0x2DC,
    0x2E1, 0x2E6, 0x2EB, 0x2F0, 0x2F5, 0x2FA, 0x2FF, 0x304, 0x309, 0x30E, 0x313, 0x318, 0x31D, 0x322, 0x326, 0x32B,
    0x330, 0x335, 0x33A, 0x33F, 0x344, 0x349, 0x34E, 0x353, 0x357, 0x35C, 0x361, 0x366, 0x36B, 0x370, 0x374, 0x379,
    0x37E, 0x383, 0x388, 0x38C, 0x391, 0x396, 0x39B, 0x39F, 0x3A4, 0x3A9, 0x3AD, 0x3B2, 0x3B7, 0x3BB, 0x3C0, 0x3C5,
    0x3C9, 0x3CE, 0x3D2, 0x3D7, 0x3DC, 0x3E0, 0x3E5, 0x3E9, 0x3ED, 0x3F2, 0x3F6, 0x3FB, 0x3FF, 0x403, 0x408, 0x40C,
    0x410, 0x415, 0x419, 0x41D, 0x421, 0x425, 0x42A, 0x42E, 0x432, 0x436, 0x43A, 0x43E, 0x442, 0x446, 0x44A, 0x44E,
    0x452, 0x455, 0x459, 0x45D, 0x461, 0x465, 0x468, 0x46C, 0x470, 0x473, 0x477, 0x47A, 0x47E, 0x481, 0x485, 0x488,
    0x48C, 0x48F, 0x492, 0x496, 0x499, 0x49C, 0x49F, 0x4A2, 0x4A6, 0x4A9, 0x4AC, 0x4AF, 0x4B2, 0x4B5, 0x4B7, 0x4BA,
    0x4BD, 0x4C0, 0x4C3, 0x4C5, 0x4C8, 0x4CB, 0x4CD, 0x4D0, 0x4D2, 0x4D5, 0x4D7, 0x4D9, 0x4DC, 0x4DE, 0x4E0, 0x4E3,
    0x4E5, 0x4E7, 0x4E9, 0x4EB, 0x4ED, 0x4EF, 0x4F1, 0x4F3, 0x4F5, 0x4F6, 0x4F8, 0x4FA, 0x4FB, 0x4FD, 0x4FF, 0x500,
    0x502, 0x503, 0x504, 0x506, 0x507, 0x508, 0x50A, 0x50B, 0x50C, 0x50D, 0x50E, 0x50F, 0x510, 0x511, 0x511, 0x512,
    0x513, 0x514, 0x514, 0x515, 0x516, 0x516, 0x517, 0x517, 0x517, 0x518, 0x518, 0x518, 0x518, 0x518, 0x519, 0x519,
};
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
