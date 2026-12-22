#include <array>
#include <utility>
#include "rsp.hpp"

#include "rsp_jit.hpp"

#include <cstring>

#if defined(__SSE4_1__)
#include <smmintrin.h>
#endif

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
    // Tabelas da ROM do divisor (n64brew, "RSP reciprocal"), guardadas sem o
    // bit 16 (implicito). Reciproca: (2^34 / (512 + i) + 1) >> 8, com a
    // entrada 0 em 0xFFFF (conferida com o n64-systemtest, todas as entradas).
    rcp_rom_[0] = 0xFFFF;
    for (int i = 1; i < 512; ++i) rcp_rom_[i] = uint16_t((((1ull << 34) / (512 + uint64_t(i))) + 1) >> 8);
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

uint32_t Rsp::run_jit(uint32_t max_cycles) {
    if (!jit_on_ || trace_ || s.branch || !jit_ || !jit_->available()) return 0;
    return jit_->run(max_cycles);
}

void Rsp::invalidate_imem(uint32_t offset, uint32_t size) {
    if (jit_) jit_->invalidate(offset, size);
}

#if defined(__ORDER_LITTLE_ENDIAN__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
// Host little-endian: o byte i (big-endian) do registro fica no byte i ^ 1.
uint8_t Rsp::vbyte(int r, int i) const { return reinterpret_cast<const uint8_t*>(s.vr[r])[(i & 15) ^ 1]; }
void Rsp::set_vbyte(int r, int i, uint8_t v) { reinterpret_cast<uint8_t*>(s.vr[r])[(i & 15) ^ 1] = v; }
#else
uint8_t Rsp::vbyte(int r, int i) const {
    const uint16_t e = s.vr[r][(i >> 1) & 7];
    return uint8_t((i & 1) ? e : e >> 8);
}

void Rsp::set_vbyte(int r, int i, uint8_t v) {
    uint16_t& e = s.vr[r][(i >> 1) & 7];
    e = (i & 1) ? uint16_t((e & 0xFF00) | v) : uint16_t((e & 0x00FF) | (v << 8));
}
#endif

void Rsp::branch(bool taken, uint32_t target) {
    s.branch = 1;
    s.taken = taken;
    if (taken) s.npc = target & 0xFFC;
}

// ---------------------------------------------------------------- pipeline

RspOpInfo rsp_op_info(uint32_t op) {
    RspOpInfo o;
    const uint32_t rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31;
    const uint32_t vd = (op >> 6) & 31, vs = rd, vt = rt;
    auto use = [&](uint32_t g) { o.r_use |= 1u << g; };
    auto def = [&](uint32_t g, bool bypass) {
        o.r_def |= 1u << g;
        if (bypass) o.flags |= RspOpInfo::kBypass;
    };
    auto alu = [&](uint32_t d, bool two) { def(d, true); use(rs); if (two) use(rt); };
    constexpr uint32_t kVco = 1, kVcc = 2, kVce = 4;
    switch (op >> 26) {
    case 0x00:
        switch (op & 0x3F) {
        case 0x00: case 0x02: case 0x03: def(rd, true); use(rt); break;          // SLL, SRL, SRA
        case 0x04: case 0x06: case 0x07: def(rd, true); use(rt); use(rs); break; // SLLV, SRLV, SRAV
        case 0x08: use(rs); o.flags |= RspOpInfo::kBranch; break;                // JR
        case 0x09: def(rd, true); use(rs); o.flags |= RspOpInfo::kBranch; break; // JALR
        case 0x0D: o.flags |= RspOpInfo::kBranch; break;                         // BREAK
        case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
        case 0x2A: case 0x2B: alu(rd, true); break;
        default: break;
        }
        break;
    case 0x01:
        if ((rt & 0xF) <= 1 && (rt & 0xE) == 0) {  // BLTZ, BGEZ, BLTZAL, BGEZAL
            if (rt & 0x10) def(31, true);
            use(rs);
            o.flags |= RspOpInfo::kBranch;
        }
        break;
    case 0x02: o.flags |= RspOpInfo::kBranch; break;
    case 0x03: def(31, true); o.flags |= RspOpInfo::kBranch; break;
    case 0x04: case 0x05: use(rs); use(rt); o.flags |= RspOpInfo::kBranch; break;
    case 0x06: case 0x07: use(rs); o.flags |= RspOpInfo::kBranch; break;
    case 0x08: case 0x09: case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: alu(rt, false); break;
    case 0x0F: def(rt, true); break;  // LUI
    case 0x10:  // COP0: MFC0 e MTC0 passam pelo estagio de memoria
        if (rs == 0) { def(rt, false); o.flags |= RspOpInfo::kLoad | RspOpInfo::kStore; }
        else if (rs == 4) { use(rt); o.flags |= RspOpInfo::kLoad | RspOpInfo::kStore; }
        break;
    case 0x12:
        if (rs & 0x10) {  // operacao vetorial
            o.flags |= RspOpInfo::kVector;
            const uint32_t fn = op & 0x3F;
            auto std3 = [&] { o.v_def |= 1u << vd; o.v_use |= (1u << vs) | (1u << vt); };
            if (fn <= 0x01 || (fn >= 0x03 && fn <= 0x09) || (fn >= 0x0C && fn <= 0x0F) || (fn >= 0x28 && fn <= 0x2D)) {
                std3();
            } else if (fn == 0x02 || fn == 0x0A) {  // VRNDP, VRNDN
                o.v_def |= 1u << vd;
                o.v_use |= 1u << vt;
            } else if (fn == 0x0B || fn == 0x1D) {  // VMACQ, VSAR
                o.v_def |= 1u << vd;
            } else if (fn == 0x10 || fn == 0x11 || fn == 0x13 || fn == 0x14 || fn == 0x15) {  // VADD, VSUB, VABS, VADDC, VSUBC
                std3();
                o.vc_use |= kVco; o.vc_def |= kVco;
            } else if (fn >= 0x20 && fn <= 0x23) {  // VLT, VEQ, VNE, VGE
                std3();
                o.vc_use |= kVco | kVcc; o.vc_def |= kVco | kVcc;
            } else if (fn >= 0x24 && fn <= 0x26) {  // VCL, VCH, VCR
                std3();
                o.vc_use |= kVco | kVcc | kVce; o.vc_def |= kVco | kVcc | kVce;
            } else if (fn == 0x27) {  // VMRG
                std3();
                o.vc_use |= kVco | kVcc; o.vc_def |= kVco | kVcc;
            } else if (fn >= 0x30 && fn <= 0x36) {  // VRCP*, VMOV, VRSQ*
                o.v_def |= 1u << vd;
                o.v_use |= 1u << vt;
                o.vfake |= 1u << vs;
            } else if (fn == 0x37) {  // VNOP
                o.vfake |= 1u << vd;
                o.flags |= RspOpInfo::kVnopGroup;
            }
        } else {
            switch (rs) {
            case 0x00: def(rt, false); o.v_use |= 1u << vs; o.flags |= RspOpInfo::kLoad | RspOpInfo::kStore; break;  // MFC2
            case 0x02: def(rt, false); o.vc_use |= 1u << (rd & 3); o.flags |= RspOpInfo::kLoad | RspOpInfo::kStore; break;  // CFC2
            case 0x04: use(rt); o.v_def |= 1u << vs; o.flags |= RspOpInfo::kLoad | RspOpInfo::kStore | RspOpInfo::kVnopGroup; break;  // MTC2
            case 0x06: use(rt); o.vc_def |= 1u << (rd & 3); o.flags |= RspOpInfo::kLoad | RspOpInfo::kStore; break;  // CTC2
            default: break;
            }
        }
        break;
    case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x27:
        def(rt, false); use(rs); o.flags |= RspOpInfo::kLoad;
        break;
    case 0x28: case 0x29: case 0x2B:
        use(rt); use(rs); o.flags |= RspOpInfo::kStore;
        break;
    case 0x32:  // LWC2
        if (rd <= 0x09) { o.v_def |= 1u << vt; use(rs); o.flags |= RspOpInfo::kLoad; }
        else if (rd == 0x0B) { o.v_def |= 0xFFu << (vt & ~7u); use(rs); o.flags |= RspOpInfo::kLoad | RspOpInfo::kVnopGroup; }  // LTV
        break;
    case 0x3A:  // SWC2
        if (rd <= 0x0A) { o.v_use |= 1u << vt; use(rs); o.flags |= RspOpInfo::kStore; }
        else if (rd == 0x0B) { o.v_use |= 0xFFu << (vt & ~7u); use(rs); o.flags |= RspOpInfo::kStore; }  // STV
        break;
    default: break;
    }
    return o;
}

// Uma escalar e uma vetorial saem juntas se a segunda nao depender do que a
// primeira escreve nos registros vetoriais ou de controle. VNOP so ve o
// falso conflito quando vem depois de MTC2 ou LTV.
bool rsp_can_pair(const RspOpInfo& a, const RspOpInfo& b) {
    if (((a.flags ^ b.flags) & RspOpInfo::kVector) == 0) return false;
    if (a.v_def & (b.v_use | b.v_def)) return false;
    if (a.vc_def & (b.vc_use | b.vc_def)) return false;
    const bool fake_counts = (a.flags & RspOpInfo::kVnopGroup) || !(b.flags & RspOpInfo::kVnopGroup);
    return !(fake_counts && (a.v_def & b.vfake));
}

namespace {
// GPR e load so importam ate duas emissoes atras: a terceira posicao fica
// zerada (menos estados diferentes para o recompilador).
void pipe_shift(RspPipe& p, uint32_t r, uint32_t v, bool load) {
    p.r[1] = p.r[0]; p.r[0] = r;
    p.v[2] = p.v[1]; p.v[1] = p.v[0]; p.v[0] = v;
    p.load = uint8_t(((p.load << 1) | (load ? 1 : 0)) & 3);
}
} // namespace

// Paradas antes da emissao: GPR escrito por load/MFC na emissao anterior
// (2 ciclos) ou na de antes (1); registro vetorial escrito ate 3 emissoes
// antes (3, 2 ou 1); store com um load duas emissoes antes. Cada parada
// empurra uma bolha no pipeline, entao a conferencia seguinte ja a ve.
uint32_t rsp_pipe_issue(RspPipe& p, const RspOpInfo* ops, int n) {
    uint32_t rr = 0, rw = 0, vr = 0, vw = 0;
    bool ld = false, st = false, br = false;
    for (int k = 0; k < n; ++k) {
        const RspOpInfo& o = ops[k];
        rr |= o.r_use;
        if (!(o.flags & RspOpInfo::kBypass)) rw |= o.r_def & ~1u;
        vr |= o.v_use;
        vw |= o.v_def;
        ld |= (o.flags & RspOpInfo::kLoad) != 0;
        st |= (o.flags & RspOpInfo::kStore) != 0;
        br |= (o.flags & RspOpInfo::kBranch) != 0;
    }
    uint32_t c = 0;
    auto stall = [&](uint32_t k) { for (uint32_t i = 0; i < k; ++i) { pipe_shift(p, 0, 0, false); ++c; } };
    if (rr & p.r[0]) stall(2);
    else if (rr & p.r[1]) stall(1);
    if (vr & p.v[0]) stall(3);
    else if (vr & p.v[1]) stall(2);
    else if (vr & p.v[2]) stall(1);
    if (st) while (p.load & 2) stall(1);
    p.single = br;
    pipe_shift(p, rw, vw, ld);
    return c + 1;
}

uint32_t rsp_pipe_taken(RspPipe& p, uint32_t target) {
    pipe_shift(p, 0, 0, false);
    if (target & 4) p.single = 1;
    return 1;
}

void Rsp::exec_one(uint32_t op) {
    if (trace_) std::fprintf(trace_, "RSP %03X %08X\n", s.pc, op);
    s.branch = 0;
    s.taken = 0;
    s.pc = s.npc;
    s.npc = (s.npc + 4) & 0xFFC;
    execute(op);
    s.gpr[0] = 0;
}

uint32_t Rsp::imem_word(uint32_t pc) const {
    const uint32_t a = 0x1000 + (pc & 0xFFC);
    return (uint32_t(mem_[a]) << 24) | (uint32_t(mem_[a + 1]) << 16) | (uint32_t(mem_[a + 2]) << 8) | mem_[a + 3];
}

uint32_t Rsp::step() {
    const bool delay_taken = s.branch && s.taken;
    s.cop0_at = 0;  // a emissao comeca na hora em que a rodada comeca
    RspOpInfo info[2];
    const uint32_t op0 = imem_word(s.pc);
    info[0] = rsp_op_info(op0);
    exec_one(op0);
    int n = 1;
    if (!s.pipe.single && !(info[0].flags & RspOpInfo::kBranch)) {
        // A segunda e a palavra seguinte (op0 nao e desvio nem delay slot).
        const uint32_t op1 = imem_word(s.pc);
        info[1] = rsp_op_info(op1);
        if (rsp_can_pair(info[0], info[1])) {
            exec_one(op1);
            n = 2;
        }
    }
    uint32_t c = rsp_pipe_issue(s.pipe, info, n);
    if (delay_taken) c += rsp_pipe_taken(s.pipe, s.pc);
    return c;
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
uint32_t divide(int32_t data, bool /*dp*/, const uint16_t* rom) {
    if (data == 0) return 0x7FFFFFFF;
    if (data == -32768) return 0xFFFF0000;  // tambem com 32 bits (VRCPL/VRSQL apos VRCPH)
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

void Rsp::vector_op_scalar(uint32_t op) {
    int64_t acc[8];
    for (int i = 0; i < 8; ++i)
        acc[i] = wrap48(int64_t((uint64_t(s.acc_h[i]) << 32) | (uint64_t(s.acc_m[i]) << 16) | s.acc_l[i]));
    vector_op_core(op, acc);
    for (int i = 0; i < 8; ++i) {
        s.acc_l[i] = acc_lo(acc[i]);
        s.acc_m[i] = acc_mid(acc[i]);
        s.acc_h[i] = acc_hi(acc[i]);
    }
}

void Rsp::vector_op_core(uint32_t op, int64_t* acc) {
    const int e = (op >> 21) & 15;
    const int vt = (op >> 16) & 31, vs = (op >> 11) & 31, vd = (op >> 6) & 31;
    const uint32_t fn = op & 0x3F;
    int16_t t[8], sv[8];
    for (int i = 0; i < 8; ++i) {
        t[i] = int16_t(s.vr[vt][kSel.lane[e][i]]);
        sv[i] = int16_t(s.vr[vs][i]);
    }
    uint16_t out[8];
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
                    le = ce ? (lz || !carry) : (lz && !carry);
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
        // VMOV pega a lane de com o broadcast de e; o divisor le o elemento
        // e & 7 de vt direto (n64-systemtest, "register and element combinations").
        const uint16_t in = fn == 0x33 ? uint16_t(t[de]) : s.vr[vt][e & 7];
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
    case 0x37: case 0x3F:  // VNOP e VNULL: nada (n64-systemtest)
        return;
    default:  // reservados (VSUM, VINST... ): vs + vt na parte baixa do acumulador, resultado 0
        for (int i = 0; i < 8; ++i) {
            set_acc_lo(acc[i], uint16_t(sv[i] + t[i]));
            out[i] = 0;
        }
        break;
    }
    std::memcpy(s.vr[vd], out, sizeof out);
}

#if defined(__SSE4_1__)
namespace {

// Mascaras do pshufb para o seletor de elemento (campo e) e lanes a partir de
// 8 bits de flag (bit i -> elemento i todo em 1).
struct SimdTables {
    alignas(16) uint8_t sel[16][16];
    alignas(16) uint16_t bits[256][8];
    constexpr SimdTables() : sel{}, bits{} {
        for (int e = 0; e < 16; ++e)
            for (int i = 0; i < 8; ++i) {
                sel[e][2 * i] = uint8_t(2 * kSel.lane[e][i]);
                sel[e][2 * i + 1] = uint8_t(2 * kSel.lane[e][i] + 1);
            }
        for (int m = 0; m < 256; ++m)
            for (int i = 0; i < 8; ++i) bits[m][i] = (m >> i) & 1 ? 0xFFFF : 0;
    }
};
constexpr SimdTables kSimd;

inline __m128i ld(const uint16_t* p) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); }
inline void st(uint16_t* p, __m128i v) { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v); }
inline __m128i lanes(uint32_t bits8) { return _mm_load_si128(reinterpret_cast<const __m128i*>(kSimd.bits[bits8 & 0xFF])); }
// 8 lanes de mascara (0 ou 0xFFFF) para 8 bits.
inline uint32_t mask8(__m128i m) { return uint32_t(_mm_movemask_epi8(_mm_packs_epi16(m, _mm_setzero_si128()))) & 0xFF; }
inline __m128i sign_bias() { return _mm_set1_epi16(int16_t(0x8000)); }
// a < b sem sinal.
inline __m128i ltu(__m128i a, __m128i b) { return _mm_cmpgt_epi16(_mm_xor_si128(b, sign_bias()), _mm_xor_si128(a, sign_bias())); }

// acc (h:m:l) += (h2:m2:l2), 48 bits.
inline void add48(__m128i& h, __m128i& m, __m128i& l, __m128i h2, __m128i m2, __m128i l2) {
    const __m128i nl = _mm_add_epi16(l, l2);
    const __m128i c0 = ltu(nl, l);  // -1 onde houve vai-um
    const __m128i m1 = _mm_add_epi16(m, m2);
    const __m128i c1 = ltu(m1, m);
    const __m128i nm = _mm_sub_epi16(m1, c0);
    const __m128i c2 = _mm_and_si128(c0, _mm_cmpeq_epi16(nm, _mm_setzero_si128()));
    h = _mm_sub_epi16(_mm_add_epi16(h, h2), _mm_or_si128(c1, c2));
    m = nm;
    l = nl;
}

// acc (h:m:l) += (h2:m2:0): a parte baixa nao muda nem gera vai-um.
inline void add48_hm(__m128i& h, __m128i& m, __m128i h2, __m128i m2) {
    const __m128i m1 = _mm_add_epi16(m, m2);
    h = _mm_sub_epi16(_mm_add_epi16(h, h2), ltu(m1, m));
    m = m1;
}

// Saidas a partir de (h:m) = acc >> 16 como inteiro de 32 bits.
inline __m128i sat_signed_v(__m128i h, __m128i m) {
    return _mm_packs_epi32(_mm_unpacklo_epi16(m, h), _mm_unpackhi_epi16(m, h));
}
inline __m128i sat_unsigned_v(__m128i h, __m128i m) {
    const __m128i r = _mm_packus_epi32(_mm_unpacklo_epi16(m, h), _mm_unpackhi_epi16(m, h));
    return _mm_or_si128(r, _mm_srai_epi16(r, 15));
}
inline __m128i sat_low_v(__m128i h, __m128i m, __m128i l) {
    const __m128i in_range = _mm_cmpeq_epi16(h, _mm_srai_epi16(m, 15));
    const __m128i out = _mm_xor_si128(_mm_srai_epi16(h, 15), _mm_set1_epi16(-1));
    return _mm_blendv_epi8(out, l, in_range);
}
// Valor exato com sinal em 32 bits, saturado para 16.
inline __m128i clamp_sum(__m128i lo32, __m128i hi32) { return _mm_packs_epi32(lo32, hi32); }

} // namespace

template <uint32_t Fn>
void Rsp::vector_op_fn(uint32_t op) {
    constexpr uint32_t fn = Fn;
    const int e = (op >> 21) & 15;
    const int vt = (op >> 16) & 31, vs = (op >> 11) & 31, vd = (op >> 6) & 31;
    const __m128i a = ld(s.vr[vs]);
    const __m128i b = _mm_shuffle_epi8(ld(s.vr[vt]), _mm_load_si128(reinterpret_cast<const __m128i*>(kSimd.sel[e])));
    const __m128i zero = _mm_setzero_si128();
    __m128i h = ld(s.acc_h), m = ld(s.acc_m), l = ld(s.acc_l);
    __m128i out;
    switch (fn) {
    case 0x00: case 0x01: case 0x08: case 0x09: {  // VMULF, VMULU, VMACF, VMACU
        const __m128i lo = _mm_mullo_epi16(a, b), hi = _mm_mulhi_epi16(a, b);
        // 2 * produto em 33 bits.
        const __m128i l2 = _mm_slli_epi16(lo, 1);
        const __m128i m2 = _mm_or_si128(_mm_slli_epi16(hi, 1), _mm_srli_epi16(lo, 15));
        const __m128i h2 = _mm_srai_epi16(hi, 15);
        if (fn < 0x08) {  // acc = 2p + 0x8000
            h = h2;
            m = m2;
            l = l2;
            add48(h, m, l, zero, zero, _mm_set1_epi16(int16_t(0x8000)));
        } else {
            add48(h, m, l, h2, m2, l2);
        }
        out = (fn & 1) ? sat_unsigned_v(h, m) : sat_signed_v(h, m);
        break;
    }
    case 0x04: case 0x0C: {  // VMUDL, VMADL
        const __m128i p = _mm_mulhi_epu16(a, b);
        if (fn == 0x04) {
            h = zero;
            m = zero;
            l = p;
        } else {
            add48(h, m, l, zero, zero, p);
        }
        out = sat_low_v(h, m, l);
        break;
    }
    case 0x05: case 0x0D: {  // VMUDM, VMADM: vs com sinal x vt sem sinal
        const __m128i lo = _mm_mullo_epi16(a, b);
        const __m128i hi = _mm_sub_epi16(_mm_mulhi_epu16(a, b), _mm_and_si128(b, _mm_srai_epi16(a, 15)));
        if (fn == 0x05) {
            h = _mm_srai_epi16(hi, 15);
            m = hi;
            l = lo;
        } else {
            add48(h, m, l, _mm_srai_epi16(hi, 15), hi, lo);
        }
        out = sat_signed_v(h, m);
        break;
    }
    case 0x06: case 0x0E: {  // VMUDN, VMADN: vs sem sinal x vt com sinal
        const __m128i lo = _mm_mullo_epi16(a, b);
        const __m128i hi = _mm_sub_epi16(_mm_mulhi_epu16(a, b), _mm_and_si128(a, _mm_srai_epi16(b, 15)));
        if (fn == 0x06) {
            h = _mm_srai_epi16(hi, 15);
            m = hi;
            l = lo;
        } else {
            add48(h, m, l, _mm_srai_epi16(hi, 15), hi, lo);
        }
        out = sat_low_v(h, m, l);
        break;
    }
    case 0x07: case 0x0F: {  // VMUDH, VMADH
        const __m128i lo = _mm_mullo_epi16(a, b), hi = _mm_mulhi_epi16(a, b);
        if (fn == 0x07) {
            h = hi;
            m = lo;
            l = zero;
        } else {
            add48_hm(h, m, hi, lo);
        }
        out = sat_signed_v(h, m);
        break;
    }
    case 0x10: case 0x11: {  // VADD, VSUB: conta exata em 32 bits
        const __m128i c = _mm_and_si128(lanes(s.vco), _mm_set1_epi16(1));
        const __m128i a0 = _mm_cvtepi16_epi32(a), a1 = _mm_cvtepi16_epi32(_mm_srli_si128(a, 8));
        const __m128i b0 = _mm_cvtepi16_epi32(b), b1 = _mm_cvtepi16_epi32(_mm_srli_si128(b, 8));
        const __m128i c0 = _mm_cvtepi16_epi32(c), c1 = _mm_cvtepi16_epi32(_mm_srli_si128(c, 8));
        __m128i r0, r1;
        if (fn == 0x10) {
            r0 = _mm_add_epi32(_mm_add_epi32(a0, b0), c0);
            r1 = _mm_add_epi32(_mm_add_epi32(a1, b1), c1);
            l = _mm_add_epi16(_mm_add_epi16(a, b), c);
        } else {
            r0 = _mm_sub_epi32(_mm_sub_epi32(a0, b0), c0);
            r1 = _mm_sub_epi32(_mm_sub_epi32(a1, b1), c1);
            l = _mm_sub_epi16(_mm_sub_epi16(a, b), c);
        }
        out = clamp_sum(r0, r1);
        s.vco = 0;
        break;
    }
    case 0x14: {  // VADDC
        out = _mm_add_epi16(a, b);
        l = out;
        s.vco = uint16_t(mask8(ltu(out, a)));
        break;
    }
    case 0x15: {  // VSUBC
        out = _mm_sub_epi16(a, b);
        l = out;
        const uint32_t borrow = mask8(ltu(a, b));
        const uint32_t ne = mask8(_mm_cmpeq_epi16(a, b)) ^ 0xFF;
        s.vco = uint16_t(borrow | (ne << 8));
        break;
    }
    case 0x1D:  // VSAR
        out = e == 8 ? h : e == 9 ? m : e == 10 ? l : zero;
        break;
    case 0x20: case 0x21: case 0x22: case 0x23: {  // VLT, VEQ, VNE, VGE
        const __m128i carry = lanes(s.vco), ne = lanes(s.vco >> 8);
        const __m128i eq = _mm_cmpeq_epi16(a, b);
        __m128i c;
        if (fn == 0x20) c = _mm_or_si128(_mm_cmpgt_epi16(b, a), _mm_and_si128(eq, _mm_and_si128(carry, ne)));
        else if (fn == 0x21) c = _mm_andnot_si128(ne, eq);
        else if (fn == 0x22) c = _mm_or_si128(_mm_xor_si128(eq, _mm_set1_epi16(-1)), ne);
        else c = _mm_or_si128(_mm_cmpgt_epi16(a, b), _mm_andnot_si128(_mm_and_si128(carry, ne), eq));
        out = _mm_blendv_epi8(b, a, c);
        l = out;
        s.vcc = uint16_t(mask8(c));
        s.vco = 0;
        break;
    }
    case 0x25: {  // VCH
        const __m128i sign = _mm_cmplt_epi16(_mm_xor_si128(a, b), zero);
        const __m128i sum = _mm_add_epi16(a, b), diff = _mm_sub_epi16(a, b);
        const __m128i bneg = _mm_cmplt_epi16(b, zero);
        // sign: ge = b < 0, le = sum <= 0; senao: le = b < 0, ge = diff >= 0.
        const __m128i sum_le = _mm_cmpgt_epi16(_mm_set1_epi16(1), sum);
        const __m128i diff_ge = _mm_cmpgt_epi16(diff, _mm_set1_epi16(-1));
        const __m128i le = _mm_blendv_epi8(bneg, sum_le, sign);
        const __m128i ge = _mm_blendv_epi8(diff_ge, bneg, sign);
        const __m128i ce = _mm_and_si128(sign, _mm_cmpeq_epi16(sum, _mm_set1_epi16(-1)));
        const __m128i eq = _mm_cmpeq_epi16(_mm_blendv_epi8(diff, sum, sign), zero);
        const __m128i ne = _mm_xor_si128(_mm_or_si128(eq, ce), _mm_set1_epi16(-1));
        const __m128i neg_b = _mm_sub_epi16(zero, b);
        const __m128i res_sign = _mm_blendv_epi8(a, neg_b, le);
        const __m128i res_same = _mm_blendv_epi8(a, b, ge);
        out = _mm_blendv_epi8(res_same, res_sign, sign);
        l = out;
        s.vcc = uint16_t(mask8(le) | (mask8(ge) << 8));
        s.vco = uint16_t(mask8(sign) | (mask8(ne) << 8));
        s.vce = uint8_t(mask8(ce));
        break;
    }
    case 0x26: {  // VCR
        const __m128i sign = _mm_cmplt_epi16(_mm_xor_si128(a, b), zero);
        const __m128i sum = _mm_add_epi16(a, b), diff = _mm_sub_epi16(a, b);
        const __m128i bneg = _mm_cmplt_epi16(b, zero);
        const __m128i sum_le = _mm_cmplt_epi16(sum, zero);  // a + b + 1 <= 0
        const __m128i diff_ge = _mm_cmpgt_epi16(diff, _mm_set1_epi16(-1));
        const __m128i le = _mm_blendv_epi8(bneg, sum_le, sign);
        const __m128i ge = _mm_blendv_epi8(diff_ge, bneg, sign);
        const __m128i not_b = _mm_xor_si128(b, _mm_set1_epi16(-1));
        const __m128i res_sign = _mm_blendv_epi8(a, not_b, le);
        const __m128i res_same = _mm_blendv_epi8(a, b, ge);
        out = _mm_blendv_epi8(res_same, res_sign, sign);
        l = out;
        s.vcc = uint16_t(mask8(le) | (mask8(ge) << 8));
        s.vco = 0;
        s.vce = 0;
        break;
    }
    case 0x13: {  // VABS
        l = _mm_sign_epi16(b, a);
        out = _mm_add_epi16(l, _mm_and_si128(_mm_cmplt_epi16(a, zero), _mm_cmpeq_epi16(b, sign_bias())));
        break;
    }
    case 0x24: {  // VCL
        const __m128i sign = lanes(s.vco), ne = lanes(s.vco >> 8), ce = lanes(s.vce);
        const __m128i sum = _mm_add_epi16(a, b);
        const __m128i carry = ltu(sum, a), lz = _mm_cmpeq_epi16(sum, zero);
        const __m128i ncarry = _mm_xor_si128(carry, _mm_set1_epi16(-1));
        const __m128i le_new = _mm_blendv_epi8(_mm_and_si128(lz, ncarry), _mm_or_si128(lz, ncarry), ce);
        const __m128i ge_new = _mm_xor_si128(ltu(a, b), _mm_set1_epi16(-1));
        const __m128i le = _mm_blendv_epi8(lanes(s.vcc), le_new, _mm_andnot_si128(ne, sign));
        const __m128i ge = _mm_blendv_epi8(lanes(s.vcc >> 8), ge_new, _mm_andnot_si128(_mm_or_si128(ne, sign), _mm_set1_epi16(-1)));
        const __m128i res_sign = _mm_blendv_epi8(a, _mm_sub_epi16(zero, b), le);
        const __m128i res_same = _mm_blendv_epi8(a, b, ge);
        out = _mm_blendv_epi8(res_same, res_sign, sign);
        l = out;
        s.vcc = uint16_t(mask8(le) | (mask8(ge) << 8));
        s.vco = 0;
        s.vce = 0;
        break;
    }
    case 0x30: case 0x31: case 0x32: case 0x33: case 0x34: case 0x35: case 0x36: {
        // VRCP, VRCPL, VRCPH, VMOV, VRSQ, VRSQL, VRSQH: so um elemento de saida (de = vs)
        st(s.acc_l, b);
        alignas(16) uint16_t tv[8];
        _mm_store_si128(reinterpret_cast<__m128i*>(tv), b);
        const int de = vs & 7;
        const uint16_t in = fn == 0x33 ? tv[de] : s.vr[vt][e & 7];  // como no caminho escalar
        uint16_t res;
        switch (fn) {
        case 0x32: case 0x36:
            s.divin = in;
            s.dph = 1;
            res = s.divout;
            break;
        case 0x33:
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
    case 0x27:  // VMRG
        out = _mm_blendv_epi8(b, a, lanes(s.vcc));
        l = out;
        s.vco = 0;
        break;
    case 0x28: out = _mm_and_si128(a, b); l = out; break;
    case 0x29: out = _mm_xor_si128(_mm_and_si128(a, b), _mm_set1_epi16(-1)); l = out; break;
    case 0x2A: out = _mm_or_si128(a, b); l = out; break;
    case 0x2B: out = _mm_xor_si128(_mm_or_si128(a, b), _mm_set1_epi16(-1)); l = out; break;
    case 0x2C: out = _mm_xor_si128(a, b); l = out; break;
    case 0x2D: out = _mm_xor_si128(_mm_xor_si128(a, b), _mm_set1_epi16(-1)); l = out; break;
    case 0x37: case 0x3F:  // VNOP, VNULL
        return;
    default:
        vector_op_scalar(op);
        return;
    }
    st(s.acc_h, h);
    st(s.acc_m, m);
    st(s.acc_l, l);
    st(s.vr[vd], out);
}

Rsp::VecFn Rsp::vector_fn(uint32_t fn) {
    static constexpr auto table = []<uint32_t... I>(std::integer_sequence<uint32_t, I...>) {
        return std::array<VecFn, 64>{&Rsp::vec_entry<I>...};
    }(std::make_integer_sequence<uint32_t, 64>{});
    return table[fn & 63];
}

void Rsp::vector_op(uint32_t op) { vector_fn(op)(this, op); }
#else
void Rsp::vector_op(uint32_t op) { vector_op_scalar(op); }
Rsp::VecFn Rsp::vector_fn(uint32_t) {
    return [](Rsp* r, uint32_t op) { r->vector_op_scalar(op); };
}
#endif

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
#if defined(__SSE4_1__) && defined(__ORDER_LITTLE_ENDIAN__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if (e == 0 && (addr & 15) == 0) {  // caso comum: 16 bytes alinhados
            const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(mem_ + (addr & 0xFF0)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(s.vr[vt]), _mm_shuffle_epi8(v, swap));
            return;
        }
#endif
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
    case 9: {  // LFV: monta 8 elementos e grava so os bytes de e a e + 7 (ate o 15)
        const uint32_t addr = base + uint32_t(off * 16);
        const int idx = int(addr & 7) - e;
        uint16_t tmp[8];
        for (int i = 0; i < 4; ++i) {
            tmp[i] = uint16_t(dmem((addr & ~7u) + (uint32_t(idx + i * 4) & 15)) << 7);
            tmp[i + 4] = uint16_t(dmem((addr & ~7u) + (uint32_t(idx + i * 4 + 8) & 15)) << 7);
        }
        for (int b = e; b < std::min(e + 8, 16); ++b)
            set_vbyte(vt, b, uint8_t((b & 1) ? tmp[b >> 1] : tmp[b >> 1] >> 8));
        return;
    }
    case 11: {  // LTV: transposto em 8 registros
        const uint32_t addr = base + uint32_t(off * 16);
        // Os 16 bytes a partir de addr & ~7, lidos em sequencia (dando a
        // volta) a partir de (e + (addr & 8)) & 15.
        const uint32_t start = addr & ~7u;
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
#if defined(__SSE4_1__) && defined(__ORDER_LITTLE_ENDIAN__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        if (e == 0 && (addr & 15) == 0) {
            const __m128i swap = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s.vr[vt]));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(mem_ + (addr & 0xFF0)), _mm_shuffle_epi8(v, swap));
            return;
        }
#endif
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
        // Elementos gravados (de 4 em 4 bytes) para cada e; os outros valores
        // de e gravam zeros (n64-systemtest, "RSP SFV").
        static constexpr int8_t kOrder[16][4] = {
            {0, 1, 2, 3}, {6, 7, 4, 5}, {-1, -1, -1, -1}, {-1, -1, -1, -1},
            {1, 2, 3, 0}, {7, 4, 5, 6}, {-1, -1, -1, -1}, {-1, -1, -1, -1},
            {4, 5, 6, 7}, {-1, -1, -1, -1}, {-1, -1, -1, -1}, {3, 0, 1, 2},
            {5, 6, 7, 4}, {-1, -1, -1, -1}, {-1, -1, -1, -1}, {0, 1, 2, 3}};
        const uint32_t addr = base + uint32_t(off * 16);
        for (int i = 0; i < 4; ++i) {
            const int lane = kOrder[e][i];
            set_dmem((addr & ~7u) + (((addr & 7) + uint32_t(i * 4)) & 15), lane < 0 ? 0 : uint8_t(s.vr[vt][lane] >> 7));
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
