#include "rsp.hpp"

#include "rsp_jit.hpp"

#include <cstring>

namespace playtendo::pandora {
namespace {

inline uint32_t sext16(uint16_t v) { return uint32_t(int32_t(int16_t(v))); }
inline int32_t sext7(uint32_t v) { return int32_t(v << 25) >> 25; }

inline int64_t wrap48(int64_t v) { return int64_t(uint64_t(v) << 16) >> 16; }
inline int16_t clamp16(int32_t v) { return int16_t(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

// Seletor de elemento do operando vt (campo e): vetor inteiro, quartos,
// metades ou um elemento repetido.
struct SelTable {
    uint8_t lane[16][8];
    constexpr SelTable() : lane{} {
        for (int e = 0; e < 16; ++e)
            for (int i = 0; i < 8; ++i) {
                if (e < 2) lane[e][i] = uint8_t(i);
                else if (e < 4) lane[e][i] = uint8_t((i & ~1) | (e & 1));
                else if (e < 8) lane[e][i] = uint8_t((i & ~3) | (e & 3));
                else lane[e][i] = uint8_t(e & 7);
            }
    }
};
constexpr SelTable kSel;

// Acumulador: alto (47-32), medio (31-16) e baixo (15-0).
inline uint16_t acc_lo(int64_t a) { return uint16_t(a); }
inline uint16_t acc_mid(int64_t a) { return uint16_t(a >> 16); }
inline uint16_t acc_hi(int64_t a) { return uint16_t(a >> 32); }
inline void set_acc_lo(int64_t& a, uint16_t v) { a = wrap48(int64_t((uint64_t(a) & ~0xFFFFull) | v)); }

// Saturacoes do resultado a partir do acumulador.
inline uint16_t sat_signed(int64_t a) { return uint16_t(clamp16(int32_t(a >> 16))); }
inline uint16_t sat_unsigned(int64_t a) {
    const int32_t v = int32_t(a >> 16);
    if (v < 0) return 0;
    if (v > 32767) return 0xFFFF;
    return uint16_t(v);
}
inline uint16_t sat_low(int64_t a) {
    const int32_t v = int32_t(a >> 16);
    if (v < -32768) return 0;
    if (v > 32767) return 0xFFFF;
    return acc_lo(a);
}

inline int clz32(uint32_t v) { return v ? __builtin_clz(v) : 32; }

} // namespace

Rsp::Rsp(RspBus& bus) : bus_(bus), mem_(bus.sp_mem()) {
    // Tabelas da ROM do divisor (n64brew, "RSP reciprocal"): mantissa m em
    // [1, 2) e o valor guardado e ceil(2^17 / f(m)) - 1 sem o bit 16.
    for (int i = 0; i < 512; ++i) {
        const uint64_t d = 512 + uint64_t(i);
        rcp_rom_[i] = uint16_t(((1ull << 26) + d - 1) / d - 1 - 0x10000);
    }
    for (int i = 0; i < 512; ++i) {
        // Raiz inversa: metade com expoente par usa 2*m. Menor n com
        // n^2 * m' >= 2^34, onde m' = (256 + frac) / 256 * s.
        const uint64_t frac = uint64_t(i & 0xFF), s = (i & 0x100) ? 1 : 2;
        const unsigned __int128 lim = (unsigned __int128)1 << 42;
        uint64_t lo = 1, hi = 1ull << 18;
        while (lo < hi) {
            const uint64_t mid = (lo + hi) / 2;
            if ((unsigned __int128)mid * mid * (256 + frac) * s >= lim) hi = mid;
            else lo = mid + 1;
        }
        const int64_t v = int64_t(lo) - 1 - 0x10000;
        rsq_rom_[i] = uint16_t(v < 0 ? 0 : v > 0xFFFF ? 0xFFFF : v);
    }
    jit_ = std::make_unique<RspJit>(*this);
}

Rsp::~Rsp() = default;

void Rsp::power_on() {
    s = RspState{};
    if (jit_) jit_->flush();
}

uint32_t Rsp::run_jit(uint32_t max_steps) {
    if (!jit_on_ || trace_ || s.branch || !jit_ || !jit_->available()) return 0;
    return jit_->run(max_steps);
}

void Rsp::invalidate_imem(uint32_t offset, uint32_t size) {
    if (jit_) jit_->invalidate(offset, size);
}

uint8_t Rsp::vbyte(int r, int i) const {
    const uint16_t e = s.vr[r][(i >> 1) & 7];
    return uint8_t((i & 1) ? e : e >> 8);
}

void Rsp::set_vbyte(int r, int i, uint8_t v) {
    uint16_t& e = s.vr[r][(i >> 1) & 7];
    e = (i & 1) ? uint16_t((e & 0xFF00) | v) : uint16_t((e & 0x00FF) | (v << 8));
}

void Rsp::branch(bool taken, uint32_t target) {
    s.branch = 1;
    if (taken) s.npc = target & 0xFFC;
}

void Rsp::step() {
    const uint32_t a = 0x1000 + (s.pc & 0xFFC);
    const uint32_t op = (uint32_t(mem_[a]) << 24) | (uint32_t(mem_[a + 1]) << 16) | (uint32_t(mem_[a + 2]) << 8) | mem_[a + 3];
    if (trace_) std::fprintf(trace_, "RSP %03X %08X\n", s.pc, op);
    s.branch = 0;
    s.pc = s.npc;
    s.npc = (s.npc + 4) & 0xFFC;
    execute(op);
    s.gpr[0] = 0;
}

void Rsp::execute(uint32_t op) {
    const int rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31, sa = (op >> 6) & 31;
    uint32_t* r = s.gpr;
    const uint32_t a = r[rs], b = r[rt];
    const uint32_t imm = sext16(uint16_t(op));
    const uint32_t target = (s.pc + (imm << 2)) & 0xFFC;  // s.pc ja e o delay slot
    switch (op >> 26) {
    case 0x00:
        switch (op & 0x3F) {
        case 0x00: r[rd] = b << sa; return;
        case 0x02: r[rd] = b >> sa; return;
        case 0x03: r[rd] = uint32_t(int32_t(b) >> sa); return;
        case 0x04: r[rd] = b << (a & 31); return;
        case 0x06: r[rd] = b >> (a & 31); return;
        case 0x07: r[rd] = uint32_t(int32_t(b) >> (a & 31)); return;
        case 0x08: branch(true, a); return;
        case 0x09: {
            const uint32_t link = (s.npc) & 0xFFC;
            branch(true, a);
            r[rd] = link;
            return;
        }
        case 0x0D: bus_.rsp_break(); return;
        case 0x20: case 0x21: r[rd] = a + b; return;
        case 0x22: case 0x23: r[rd] = a - b; return;
        case 0x24: r[rd] = a & b; return;
        case 0x25: r[rd] = a | b; return;
        case 0x26: r[rd] = a ^ b; return;
        case 0x27: r[rd] = ~(a | b); return;
        case 0x2A: r[rd] = int32_t(a) < int32_t(b); return;
        case 0x2B: r[rd] = a < b; return;
        default: return;  // sem excecoes no RSP: o resto nao faz nada
        }
    case 0x01: {
        const bool lt = int32_t(a) < 0;
        switch (rt) {
        case 0x00: branch(lt, target); return;
        case 0x01: branch(!lt, target); return;
        case 0x10: r[31] = s.npc; branch(lt, target); return;
        case 0x11: r[31] = s.npc; branch(!lt, target); return;
        default: return;
        }
    }
    case 0x02: branch(true, (op & 0x3FF) << 2); return;
    case 0x03: r[31] = s.npc; branch(true, (op & 0x3FF) << 2); return;
    case 0x04: branch(a == b, target); return;
    case 0x05: branch(a != b, target); return;
    case 0x06: branch(int32_t(a) <= 0, target); return;
    case 0x07: branch(int32_t(a) > 0, target); return;
    case 0x08: case 0x09: r[rt] = a + imm; return;
    case 0x0A: r[rt] = int32_t(a) < int32_t(imm); return;
    case 0x0B: r[rt] = a < imm; return;
    case 0x0C: r[rt] = a & (op & 0xFFFF); return;
    case 0x0D: r[rt] = a | (op & 0xFFFF); return;
    case 0x0E: r[rt] = a ^ (op & 0xFFFF); return;
    case 0x0F: r[rt] = (op & 0xFFFF) << 16; return;
    case 0x10:
        if (rs == 0) r[rt] = bus_.rsp_cop0_read(rd & 15);
        else if (rs == 4) bus_.rsp_cop0_write(rd & 15, b);
        return;
    case 0x12: cop2(op); return;
    // Loads e stores escalares: sem alinhamento, dentro da DMEM de 4 KB.
    case 0x20: r[rt] = uint32_t(int32_t(int8_t(dmem(a + imm)))); return;
    case 0x21: r[rt] = sext16(uint16_t((dmem(a + imm) << 8) | dmem(a + imm + 1))); return;
    case 0x23: case 0x27: {
        const uint32_t ad = a + imm;
        r[rt] = (uint32_t(dmem(ad)) << 24) | (uint32_t(dmem(ad + 1)) << 16) | (uint32_t(dmem(ad + 2)) << 8) | dmem(ad + 3);
        return;
    }
    case 0x24: r[rt] = dmem(a + imm); return;
    case 0x25: r[rt] = (uint32_t(dmem(a + imm)) << 8) | dmem(a + imm + 1); return;
    case 0x28: set_dmem(a + imm, uint8_t(b)); return;
    case 0x29: set_dmem(a + imm, uint8_t(b >> 8)); set_dmem(a + imm + 1, uint8_t(b)); return;
    case 0x2B: {
        const uint32_t ad = a + imm;
        set_dmem(ad, uint8_t(b >> 24));
        set_dmem(ad + 1, uint8_t(b >> 16));
        set_dmem(ad + 2, uint8_t(b >> 8));
        set_dmem(ad + 3, uint8_t(b));
        return;
    }
    case 0x32: lwc2(op); return;
    case 0x3A: swc2(op); return;
    default: return;
    }
}

// ---------------------------------------------------------------- COP2

void Rsp::cop2(uint32_t op) {
    const int rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31;
    const int e = (op >> 7) & 15;
    if (rs & 0x10) { vector_op(op); return; }
    switch (rs) {
    case 0x00: s.gpr[rt] = sext16(uint16_t((vbyte(rd, e) << 8) | vbyte(rd, (e + 1) & 15))); break;
    case 0x02: {
        const int c = rd & 3;
        if (c == 0) s.gpr[rt] = sext16(s.vco);
        else if (c == 1) s.gpr[rt] = sext16(s.vcc);
        else s.gpr[rt] = s.vce;
        break;
    }
    case 0x04:
        set_vbyte(rd, e, uint8_t(s.gpr[rt] >> 8));
        if (e + 1 < 16) set_vbyte(rd, e + 1, uint8_t(s.gpr[rt]));
        break;
    case 0x06: {
        const int c = rd & 3;
        if (c == 0) s.vco = uint16_t(s.gpr[rt]);
        else if (c == 1) s.vcc = uint16_t(s.gpr[rt]);
        else s.vce = uint8_t(s.gpr[rt]);
        break;
    }
    default: break;
    }
}

namespace {

// Reciproco e raiz inversa do divisor do RSP. Negativos ate -32767 usam o
// valor absoluto; abaixo disso, o complemento de um.
template <bool kSqrt>
uint32_t divide(int32_t data, bool dp, const uint16_t* rom) {
    if (data == 0) return 0x7FFFFFFF;
    if (!dp && data == -32768) return 0xFFFF0000;
    const uint32_t mask = uint32_t(data >> 31);
    uint32_t in = uint32_t(data) ^ mask;
    if (data > -32768) in -= mask;
    if (in == 0) return 0x7FFFFFFF ^ mask;
    const int shift = clz32(in);
    const uint64_t norm = uint64_t(in) << shift;
    uint32_t result;
    if (kSqrt) {
        const uint32_t idx = uint32_t((norm & 0x7F800000) >> 23) | (uint32_t(shift & 1) << 8);
        result = uint32_t(((0x10000ull | rom[idx]) << 14) >> ((31 - shift) >> 1));
    } else {
        const uint32_t idx = uint32_t((norm & 0x7FC00000) >> 22);
        result = uint32_t(((0x10000ull | rom[idx]) << 14) >> (31 - shift));
    }
    return result ^ mask;
}

} // namespace

void Rsp::vector_op(uint32_t op) {
    const int e = (op >> 21) & 15;
    const int vt = (op >> 16) & 31, vs = (op >> 11) & 31, vd = (op >> 6) & 31;
    const uint32_t fn = op & 0x3F;
    int16_t t[8], sv[8];
    for (int i = 0; i < 8; ++i) {
        t[i] = int16_t(s.vr[vt][kSel.lane[e][i]]);
        sv[i] = int16_t(s.vr[vs][i]);
    }
    uint16_t out[8];
    int64_t* acc = s.acc;
    switch (fn) {
    case 0x00: case 0x01:  // VMULF, VMULU
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(int64_t(sv[i]) * t[i] * 2 + 0x8000);
            out[i] = fn == 0 ? sat_signed(acc[i]) : sat_unsigned(acc[i]);
        }
        break;
    case 0x02: case 0x0A:  // VRNDP, VRNDN
        for (int i = 0; i < 8; ++i) {
            int64_t v = t[i];
            if (vs & 1) v <<= 16;
            if (fn == 0x02 ? acc[i] >= 0 : acc[i] < 0) acc[i] = wrap48(acc[i] + v);
            out[i] = sat_signed(acc[i]);
        }
        break;
    case 0x03:  // VMULQ
        for (int i = 0; i < 8; ++i) {
            int32_t p = int32_t(sv[i]) * t[i];
            if (p < 0) p += 31;
            acc[i] = wrap48(int64_t(p) << 16);
            out[i] = uint16_t(clamp16(int32_t(acc[i] >> 16) >> 1) & ~0xF);
        }
        break;
    case 0x04:  // VMUDL
        for (int i = 0; i < 8; ++i) {
            acc[i] = int64_t((uint32_t(uint16_t(sv[i])) * uint16_t(t[i])) >> 16);
            out[i] = sat_low(acc[i]);
        }
        break;
    case 0x05:  // VMUDM
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(int64_t(sv[i]) * int64_t(uint16_t(t[i])));
            out[i] = sat_signed(acc[i]);
        }
        break;
    case 0x06:  // VMUDN
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(int64_t(uint16_t(sv[i])) * int64_t(t[i]));
            out[i] = sat_low(acc[i]);
        }
        break;
    case 0x07:  // VMUDH
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48((int64_t(sv[i]) * t[i]) << 16);
            out[i] = sat_signed(acc[i]);
        }
        break;
    case 0x08: case 0x09:  // VMACF, VMACU
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(acc[i] + int64_t(sv[i]) * t[i] * 2);
            out[i] = fn == 0x08 ? sat_signed(acc[i]) : sat_unsigned(acc[i]);
        }
        break;
    case 0x0B:  // VMACQ
        for (int i = 0; i < 8; ++i) {
            int32_t p = int32_t(acc[i] >> 16);
            if (p < 0 && !(p & 0x20)) p += 32;
            else if (p >= 32 && !(p & 0x20)) p -= 32;
            acc[i] = wrap48((int64_t(p) << 16) | (acc[i] & 0xFFFF));
            out[i] = uint16_t(clamp16(p >> 1) & ~0xF);
        }
        break;
    case 0x0C:  // VMADL
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(acc[i] + int64_t((uint32_t(uint16_t(sv[i])) * uint16_t(t[i])) >> 16));
            out[i] = sat_low(acc[i]);
        }
        break;
    case 0x0D:  // VMADM
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(acc[i] + int64_t(sv[i]) * int64_t(uint16_t(t[i])));
            out[i] = sat_signed(acc[i]);
        }
        break;
    case 0x0E:  // VMADN
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(acc[i] + int64_t(uint16_t(sv[i])) * int64_t(t[i]));
            out[i] = sat_low(acc[i]);
        }
        break;
    case 0x0F:  // VMADH
        for (int i = 0; i < 8; ++i) {
            acc[i] = wrap48(acc[i] + ((int64_t(sv[i]) * t[i]) << 16));
            out[i] = sat_signed(acc[i]);
        }
        break;
    case 0x10: case 0x11:  // VADD, VSUB
        for (int i = 0; i < 8; ++i) {
            const int32_t c = (s.vco >> i) & 1;
            const int32_t v = fn == 0x10 ? int32_t(sv[i]) + t[i] + c : int32_t(sv[i]) - t[i] - c;
            set_acc_lo(acc[i], uint16_t(v));
            out[i] = uint16_t(clamp16(v));
        }
        s.vco = 0;
        break;
    case 0x13:  // VABS
        for (int i = 0; i < 8; ++i) {
            int32_t v;
            if (sv[i] < 0) v = -int32_t(t[i]);
            else if (sv[i] == 0) v = 0;
            else v = t[i];
            set_acc_lo(acc[i], uint16_t(v));
            out[i] = uint16_t(clamp16(v));
        }
        break;
    case 0x14: {  // VADDC
        uint16_t vco = 0;
        for (int i = 0; i < 8; ++i) {
            const uint32_t v = uint32_t(uint16_t(sv[i])) + uint16_t(t[i]);
            out[i] = uint16_t(v);
            set_acc_lo(acc[i], out[i]);
            if (v >> 16) vco |= uint16_t(1u << i);
        }
        s.vco = vco;
        break;
    }
    case 0x15: {  // VSUBC
        uint16_t vco = 0;
        for (int i = 0; i < 8; ++i) {
            const int32_t v = int32_t(uint16_t(sv[i])) - int32_t(uint16_t(t[i]));
            out[i] = uint16_t(v);
            set_acc_lo(acc[i], out[i]);
            if (v < 0) vco |= uint16_t(1u << i);
            if (v != 0) vco |= uint16_t(0x100u << i);
        }
        s.vco = vco;
        break;
    }
    case 0x1D:  // VSAR: le uma fatia do acumulador
        for (int i = 0; i < 8; ++i) {
            if (e == 8) out[i] = acc_hi(acc[i]);
            else if (e == 9) out[i] = acc_mid(acc[i]);
            else if (e == 10) out[i] = acc_lo(acc[i]);
            else out[i] = 0;
        }
        break;
    case 0x20: case 0x21: case 0x22: case 0x23: {  // VLT, VEQ, VNE, VGE
        uint16_t vcc = 0;
        for (int i = 0; i < 8; ++i) {
            const bool carry = (s.vco >> i) & 1, ne = (s.vco >> (8 + i)) & 1;
            bool c;
            if (fn == 0x20) c = sv[i] < t[i] || (sv[i] == t[i] && carry && ne);
            else if (fn == 0x21) c = sv[i] == t[i] && !ne;
            else if (fn == 0x22) c = sv[i] != t[i] || ne;
            else c = sv[i] > t[i] || (sv[i] == t[i] && !(carry && ne));
            if (c) vcc |= uint16_t(1u << i);
            out[i] = uint16_t(c ? sv[i] : t[i]);
            set_acc_lo(acc[i], out[i]);
        }
        s.vcc = vcc;
        s.vco = 0;
        break;
    }
    case 0x24: {  // VCL
        uint16_t vcc = s.vcc;
        for (int i = 0; i < 8; ++i) {
            const uint16_t a = uint16_t(sv[i]), b = uint16_t(t[i]);
            const bool sign = (s.vco >> i) & 1, ne = (s.vco >> (8 + i)) & 1, ce = (s.vce >> i) & 1;
            bool le = (vcc >> i) & 1, ge = (vcc >> (8 + i)) & 1;
            uint16_t res;
            if (sign) {
                if (!ne) {
                    const uint32_t sum = uint32_t(a) + b;
                    const bool lz = (sum & 0xFFFF) == 0, carry = sum > 0xFFFF;
                    le = ce ? (lz || carry) : (lz && carry);
                }
                res = le ? uint16_t(-b) : a;
            } else {
                if (!ne) ge = int32_t(a) - int32_t(b) >= 0;
                res = ge ? b : a;
            }
            vcc = uint16_t((vcc & ~(0x101u << i)) | (le ? 1u << i : 0) | (ge ? 0x100u << i : 0));
            out[i] = res;
            set_acc_lo(acc[i], res);
        }
        s.vcc = vcc;
        s.vco = 0;
        s.vce = 0;
        break;
    }
    case 0x25: {  // VCH
        uint16_t vcc = 0, vco = 0;
        uint8_t vce = 0;
        for (int i = 0; i < 8; ++i) {
            const int32_t a = sv[i], b = t[i];
            const bool sign = (a ^ b) < 0;
            bool le, ge, eq, ce = false;
            int16_t res;
            if (sign) {
                const int32_t sum = a + b;
                ge = b < 0;
                le = sum <= 0;
                ce = sum == -1;
                eq = sum == 0;
                res = int16_t(le ? -b : a);
            } else {
                const int32_t diff = a - b;
                le = b < 0;
                ge = diff >= 0;
                eq = diff == 0;
                res = int16_t(ge ? b : a);
            }
            const bool ne = !(eq || ce);
            if (le) vcc |= uint16_t(1u << i);
            if (ge) vcc |= uint16_t(0x100u << i);
            if (sign) vco |= uint16_t(1u << i);
            if (ne) vco |= uint16_t(0x100u << i);
            if (ce) vce |= uint8_t(1u << i);
            out[i] = uint16_t(res);
            set_acc_lo(acc[i], out[i]);
        }
        s.vcc = vcc;
        s.vco = vco;
        s.vce = vce;
        break;
    }
    case 0x26: {  // VCR
        uint16_t vcc = 0;
        for (int i = 0; i < 8; ++i) {
            const int32_t a = sv[i], b = t[i];
            const bool sign = (a ^ b) < 0;
            bool le, ge;
            int16_t res;
            if (sign) {
                ge = b < 0;
                le = a + b + 1 <= 0;
                res = int16_t(le ? ~b : a);
            } else {
                le = b < 0;
                ge = a - b >= 0;
                res = int16_t(ge ? b : a);
            }
            if (le) vcc |= uint16_t(1u << i);
            if (ge) vcc |= uint16_t(0x100u << i);
            out[i] = uint16_t(res);
            set_acc_lo(acc[i], out[i]);
        }
        s.vcc = vcc;
        s.vco = 0;
        s.vce = 0;
        break;
    }
    case 0x27:  // VMRG
        for (int i = 0; i < 8; ++i) {
            out[i] = uint16_t(((s.vcc >> i) & 1) ? sv[i] : t[i]);
            set_acc_lo(acc[i], out[i]);
        }
        s.vco = 0;
        break;
    case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D:  // logicas
        for (int i = 0; i < 8; ++i) {
            const uint16_t a = uint16_t(sv[i]), b = uint16_t(t[i]);
            uint16_t v;
            switch (fn) {
            case 0x28: v = a & b; break;
            case 0x29: v = uint16_t(~(a & b)); break;
            case 0x2A: v = a | b; break;
            case 0x2B: v = uint16_t(~(a | b)); break;
            case 0x2C: v = a ^ b; break;
            default: v = uint16_t(~(a ^ b)); break;
            }
            out[i] = v;
            set_acc_lo(acc[i], v);
        }
        break;
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: {
        // VRCP, VRCPL, VRCPH, VMOV, VRSQ, VRSQL, VRSQH: um elemento de saida (de = vs)
        const int de = vs & 7;
        for (int i = 0; i < 8; ++i) set_acc_lo(acc[i], uint16_t(t[i]));
        const uint16_t in = uint16_t(t[de]);
        uint16_t res;
        switch (fn) {
        case 0x32: case 0x36:  // VRCPH, VRSQH
            s.divin = in;
            s.dph = 1;
            res = s.divout;
            break;
        case 0x33:  // VMOV
            res = in;
            break;
        default: {
            const bool dp = (fn == 0x31 || fn == 0x35) && s.dph;
            const int32_t data = dp ? int32_t((uint32_t(s.divin) << 16) | in) : int32_t(int16_t(in));
            const uint32_t r = (fn >= 0x34) ? divide<true>(data, dp, rsq_rom_) : divide<false>(data, dp, rcp_rom_);
            s.divout = uint16_t(r >> 16);
            s.dph = 0;
            res = uint16_t(r);
            break;
        }
        }
        s.vr[vd][de] = res;
        return;
    }
    case 0x37:  // VNOP
        return;
    case 0x3F:  // VNULL: zera o acumulador e nao escreve vd (RSPTest RESERVED V073)
        for (int i = 0; i < 8; ++i) acc[i] = 0;
        return;
    case 0x1C: case 0x1E: case 0x1F: case 0x3C: case 0x3D: case 0x3E:
        // Reservados que somam vs na parte baixa do acumulador (RSPTest RESERVED).
        for (int i = 0; i < 8; ++i) {
            set_acc_lo(acc[i], uint16_t(acc_lo(acc[i]) + uint16_t(sv[i])));
            out[i] = 0;
        }
        break;
    default:  // opcodes sem implementacao no RSP: soma no acumulador, resultado 0
        for (int i = 0; i < 8; ++i) {
            set_acc_lo(acc[i], uint16_t(sv[i] + t[i]));
            out[i] = 0;
        }
        break;
    }
    std::memcpy(s.vr[vd], out, sizeof out);
}

// ---------------------------------------------------------------- loads e stores vetoriais

void Rsp::lwc2(uint32_t op) {
    const int vt = (op >> 16) & 31, type = (op >> 11) & 31, e = (op >> 7) & 15;
    const int32_t off = sext7(op & 0x7F);
    const uint32_t base = s.gpr[(op >> 21) & 31];
    switch (type) {
    case 0: case 1: case 2: case 3: {  // LBV, LSV, LLV, LDV
        const int size = 1 << type;
        const uint32_t addr = base + uint32_t(off * size);
        for (int i = 0; i < size && e + i < 16; ++i) set_vbyte(vt, e + i, dmem(addr + uint32_t(i)));
        return;
    }
    case 4: {  // LQV: ate a fronteira de 16 bytes
        const uint32_t addr = base + uint32_t(off * 16);
        const int n = 16 - int(addr & 15);
        for (int i = 0; i < n && e + i < 16; ++i) set_vbyte(vt, e + i, dmem(addr + uint32_t(i)));
        return;
    }
    case 5: {  // LRV: da fronteira de 16 bytes ate o endereco
        const uint32_t addr = base + uint32_t(off * 16);
        const int n = int(addr & 15);
        const uint32_t start = addr & ~15u;
        for (int i = 0; i < n; ++i) {
            const int b = e + 16 - n + i;
            if (b < 16) set_vbyte(vt, b, dmem(start + uint32_t(i)));
        }
        return;
    }
    case 6: case 7: {  // LPV, LUV: bytes para os bits altos de cada elemento
        const uint32_t addr = base + uint32_t(off * 8);
        const int sh = type == 6 ? 8 : 7;
        for (int i = 0; i < 8; ++i)
            s.vr[vt][i] = uint16_t(dmem((addr & ~7u) + ((uint32_t(int(addr & 7) - e + i)) & 15)) << sh);
        return;
    }
    case 8: {  // LHV
        const uint32_t addr = base + uint32_t(off * 16);
        for (int i = 0; i < 8; ++i)
            s.vr[vt][i] = uint16_t(dmem((addr & ~7u) + ((uint32_t(int(addr & 7) - e + i * 2)) & 15)) << 7);
        return;
    }
    case 9: {  // LFV: quatro elementos
        const uint32_t addr = base + uint32_t(off * 16);
        for (int i = 0; i < 4; ++i) {
            const int lane = (e >> 1) + i;
            if (lane >= 8) break;
            s.vr[vt][lane] = uint16_t(dmem((addr & ~7u) + ((uint32_t(int(addr & 7) - e + i * 4)) & 15)) << 7);
        }
        return;
    }
    case 11: {  // LTV: transposto em 8 registros
        const uint32_t addr = base + uint32_t(off * 16);
        const uint32_t start = addr & ~15u;
        for (int i = 0; i < 8; ++i) {
            const int reg = (vt & ~7) | ((i + (e >> 1)) & 7);
            const uint32_t o = (uint32_t(e + i * 2) + (addr & 8)) & 15;
            s.vr[reg][i] = uint16_t((dmem(start + o) << 8) | dmem(start + ((o + 1) & 15)));
        }
        return;
    }
    default: return;
    }
}

void Rsp::swc2(uint32_t op) {
    const int vt = (op >> 16) & 31, type = (op >> 11) & 31, e = (op >> 7) & 15;
    const int32_t off = sext7(op & 0x7F);
    const uint32_t base = s.gpr[(op >> 21) & 31];
    switch (type) {
    case 0: case 1: case 2: case 3: {  // SBV, SSV, SLV, SDV
        const int size = 1 << type;
        const uint32_t addr = base + uint32_t(off * size);
        for (int i = 0; i < size; ++i) set_dmem(addr + uint32_t(i), vbyte(vt, (e + i) & 15));
        return;
    }
    case 4: {  // SQV
        const uint32_t addr = base + uint32_t(off * 16);
        const int n = 16 - int(addr & 15);
        for (int i = 0; i < n; ++i) set_dmem(addr + uint32_t(i), vbyte(vt, (e + i) & 15));
        return;
    }
    case 5: {  // SRV
        const uint32_t addr = base + uint32_t(off * 16);
        const int n = int(addr & 15);
        const uint32_t start = addr & ~15u;
        for (int i = 0; i < n; ++i) set_dmem(start + uint32_t(i), vbyte(vt, (e + 16 - n + i) & 15));
        return;
    }
    case 6: case 7: {  // SPV, SUV
        const uint32_t addr = base + uint32_t(off * 8);
        for (int i = 0; i < 8; ++i) {
            const int b = (e + i) & 15;
            const bool hi_half = b < 8;
            const int sh = (type == 6) == hi_half ? 8 : 7;
            set_dmem(addr + uint32_t(i), uint8_t(s.vr[vt][b & 7] >> sh));
        }
        return;
    }
    case 8: {  // SHV
        const uint32_t addr = base + uint32_t(off * 16);
        for (int i = 0; i < 8; ++i) {
            const int b = (e + i * 2) & 15;
            const uint8_t v = uint8_t((vbyte(vt, b) << 1) | (vbyte(vt, (b + 1) & 15) >> 7));
            set_dmem((addr & ~7u) + (((addr & 7) + uint32_t(i * 2)) & 15), v);
        }
        return;
    }
    case 9: {  // SFV
        const uint32_t addr = base + uint32_t(off * 16);
        const int start = (e >> 1) & 7;
        for (int i = 0; i < 4; ++i) {
            const int lane = (start & 4) | ((start + i) & 3);
            set_dmem((addr & ~7u) + (((addr & 7) + uint32_t(i * 4)) & 15), uint8_t(s.vr[vt][lane] >> 7));
        }
        return;
    }
    case 10: {  // SWV
        const uint32_t addr = base + uint32_t(off * 16);
        for (int i = 0; i < 16; ++i) set_dmem((addr & ~7u) + (((addr & 7) + uint32_t(i)) & 15), vbyte(vt, (e + i) & 15));
        return;
    }
    case 11: {  // STV
        const uint32_t addr = base + uint32_t(off * 16);
        const uint32_t start = addr & ~7u;
        for (int i = 0; i < 8; ++i) {
            const int reg = (vt & ~7) | ((i + (e >> 1)) & 7);
            const uint32_t o = ((addr & 7) + uint32_t(i * 2)) & 15;
            set_dmem(start + o, uint8_t(s.vr[reg][i] >> 8));
            set_dmem(start + ((o + 1) & 15), uint8_t(s.vr[reg][i]));
        }
        return;
    }
    default: return;
    }
}

} // namespace playtendo::pandora
