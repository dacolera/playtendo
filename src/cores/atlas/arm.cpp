#include "arm.hpp"

#include <bit>

namespace playtendo::atlas {

namespace {
constexpr uint32_t kN = 0x80000000, kZ = 0x40000000, kC = 0x20000000, kV = 0x10000000;
constexpr uint32_t bit(uint32_t v, unsigned n) { return (v >> n) & 1; }
} // namespace

int Arm::bank_of(uint32_t mode) {
    switch (mode & 0x1F) {
    case Fiq: return 1;
    case Irq: return 2;
    case Svc: return 3;
    case Abt: return 4;
    case Und: return 5;
    default: return 0;
    }
}

void Arm::reset() {
    s = ArmState{};
    s.r[15] = 0;
}

// Troca os registradores visiveis pelo banco do novo modo.
void Arm::set_mode(uint32_t mode) {
    const uint32_t old = s.cpsr & 0x1F;
    mode &= 0x1F;
    if (old == mode) return;
    const int b0 = bank_of(old), b1 = bank_of(mode);
    if (b0 != b1) {
        s.bank_r13[b0] = s.r[13];
        s.bank_r14[b0] = s.r[14];
        s.r[13] = s.bank_r13[b1];
        s.r[14] = s.bank_r14[b1];
    }
    if (old == Fiq && mode != Fiq) {
        for (int i = 0; i < 5; ++i) {
            s.fiq_r8_12[i] = s.r[8 + i];
            s.r[8 + i] = s.usr_r8_12[i];
        }
    } else if (mode == Fiq && old != Fiq) {
        for (int i = 0; i < 5; ++i) {
            s.usr_r8_12[i] = s.r[8 + i];
            s.r[8 + i] = s.fiq_r8_12[i];
        }
    }
    s.cpsr = (s.cpsr & ~0x1Fu) | mode;
}

void Arm::write_cpsr(uint32_t v, uint32_t mask) {
    if ((s.cpsr & 0x1F) == Usr) mask &= 0xFF000000;
    if (mask & 0xFF) set_mode(v & 0x1F);
    s.cpsr = (s.cpsr & ~mask) | (v & mask);
    s.cpsr |= 0x10;  // bit 4 sempre ligado (modos de 32 bits)
}

void Arm::exception(uint32_t mode, uint32_t vector, uint32_t ret) {
    const uint32_t old = s.cpsr;
    set_mode(mode);
    s.spsr[bank_of(mode)] = old;
    s.r[14] = ret;
    s.cpsr |= 0x80;
    if (mode == Fiq) s.cpsr |= 0x40;
    jump(vector);
}

bool Arm::cond(uint32_t c) const {
    const bool n = s.cpsr & kN, z = s.cpsr & kZ, cy = s.cpsr & kC, v = s.cpsr & kV;
    switch (c) {
    case 0x0: return z;
    case 0x1: return !z;
    case 0x2: return cy;
    case 0x3: return !cy;
    case 0x4: return n;
    case 0x5: return !n;
    case 0x6: return v;
    case 0x7: return !v;
    case 0x8: return cy && !z;
    case 0x9: return !cy || z;
    case 0xA: return n == v;
    case 0xB: return n != v;
    case 0xC: return !z && n == v;
    case 0xD: return z || n != v;
    case 0xE: return true;
    default: return false;  // 0xF: "never" no ARMv3
    }
}

// Segundo operando: imediato rotacionado ou registrador deslocado (por
// imediato ou pelo byte baixo de outro registrador).
uint32_t Arm::shifter(uint32_t op, bool& carry) {
    carry = s.cpsr & kC;
    if (op & 0x02000000) {
        const unsigned rot = ((op >> 8) & 15) * 2;
        const uint32_t v = std::rotr(op & 0xFF, int(rot));
        if (rot) carry = v >> 31;
        return v;
    }
    const bool by_reg = op & 0x10;
    uint32_t rm = s.r[op & 15];
    if (by_reg && (op & 15) == 15) rm += 4;
    unsigned amt = by_reg ? (s.r[(op >> 8) & 15] & 0xFF) : ((op >> 7) & 31);
    switch ((op >> 5) & 3) {
    case 0:  // LSL
        if (amt == 0) return rm;
        if (amt < 32) { carry = bit(rm, 32 - amt); return rm << amt; }
        carry = amt == 32 ? (rm & 1) : 0;
        return 0;
    case 1:  // LSR
        if (amt == 0) {
            if (by_reg) return rm;
            amt = 32;
        }
        if (amt < 32) { carry = bit(rm, amt - 1); return rm >> amt; }
        carry = amt == 32 ? (rm >> 31) : 0;
        return 0;
    case 2:  // ASR
        if (amt == 0) {
            if (by_reg) return rm;
            amt = 32;
        }
        if (amt < 32) { carry = bit(rm, amt - 1); return uint32_t(int32_t(rm) >> amt); }
        carry = rm >> 31;
        return (rm >> 31) ? 0xFFFFFFFF : 0;
    default:  // ROR, ou RRX com imediato 0
        if (amt == 0) {
            if (by_reg) return rm;
            const uint32_t r = (uint32_t(carry) << 31) | (rm >> 1);
            carry = rm & 1;
            return r;
        }
        amt &= 31;
        if (amt == 0) { carry = rm >> 31; return rm; }
        carry = bit(rm, amt - 1);
        return std::rotr(rm, int(amt));
    }
}

void Arm::data_proc(uint32_t op) {
    const unsigned opc = (op >> 21) & 15, rdn = (op >> 12) & 15, rnn = (op >> 16) & 15;
    const bool setf = op & 0x00100000;
    bool sc = false;
    const uint32_t b = shifter(op, sc);
    uint32_t a = s.r[rnn];
    if (rnn == 15 && !(op & 0x02000000) && (op & 0x10)) a += 4;
    const uint32_t cin = (s.cpsr & kC) ? 1 : 0;
    uint32_t res = 0;
    bool logical = true, carry = sc, ovf = false;
    auto add = [&](uint32_t x, uint32_t y, uint32_t c) {
        const uint64_t r = uint64_t(x) + y + c;
        carry = r >> 32;
        ovf = (~(x ^ y) & (x ^ uint32_t(r))) >> 31;
        logical = false;
        return uint32_t(r);
    };
    switch (opc) {
    case 0x0: case 0x8: res = a & b; break;          // AND, TST
    case 0x1: case 0x9: res = a ^ b; break;          // EOR, TEQ
    case 0x2: case 0xA: res = add(a, ~b, 1); break;  // SUB, CMP
    case 0x3: res = add(b, ~a, 1); break;            // RSB
    case 0x4: case 0xB: res = add(a, b, 0); break;   // ADD, CMN
    case 0x5: res = add(a, b, cin); break;           // ADC
    case 0x6: res = add(a, ~b, cin); break;          // SBC
    case 0x7: res = add(b, ~a, cin); break;          // RSC
    case 0xC: res = a | b; break;                    // ORR
    case 0xD: res = b; break;                        // MOV
    case 0xE: res = a & ~b; break;                   // BIC
    default: res = ~b; break;                        // MVN
    }
    const bool test = opc >= 0x8 && opc <= 0xB;
    if (setf) {
        if (rdn == 15 && !test) {
            // Volta de excecao: CPSR recebe o SPSR do modo atual.
            const int bk = bank_of(s.cpsr);
            if (bk) write_cpsr(s.spsr[bk], 0xFFFFFFFF);
        } else {
            set_nz(res);
            s.cpsr = (s.cpsr & ~kC) | (carry ? kC : 0);
            if (!logical) s.cpsr = (s.cpsr & ~kV) | (ovf ? kV : 0);
        }
    }
    if (test) return;
    if (rdn == 15) jump(res);
    else s.r[rdn] = res;
}

void Arm::multiply(uint32_t op) {
    const unsigned rd = (op >> 16) & 15, rn = (op >> 12) & 15, rs = (op >> 8) & 15, rm = op & 15;
    const bool setf = op & 0x00100000;
    if (op & 0x00800000) {
        // Multiplicacao longa (UMULL/UMLAL/SMULL/SMLAL): rd = alto, rn = baixo.
        uint64_t r = (op & 0x00400000) ? uint64_t(int64_t(int32_t(s.r[rm])) * int32_t(s.r[rs]))
                                       : uint64_t(s.r[rm]) * s.r[rs];
        if (op & 0x00200000) r += (uint64_t(s.r[rd]) << 32) | s.r[rn];
        s.r[rn] = uint32_t(r);
        s.r[rd] = uint32_t(r >> 32);
        if (setf) s.cpsr = (s.cpsr & 0x3FFFFFFF) | (uint32_t(r >> 32) & kN) | (r == 0 ? kZ : 0);
        return;
    }
    uint32_t r = s.r[rm] * s.r[rs];
    if (op & 0x00200000) r += s.r[rn];
    s.r[rd] = r;
    if (setf) set_nz(r);
}

void Arm::swap(uint32_t op) {
    const unsigned rn = (op >> 16) & 15, rd = (op >> 12) & 15, rm = op & 15;
    const bool byte = op & 0x00400000;
    const uint32_t addr = s.r[rn];
    uint32_t v = bus_.arm_read(byte ? addr : addr & ~3u, byte);
    if (!byte) v = std::rotr(v, int((addr & 3) * 8));
    bus_.arm_write(byte ? addr : addr & ~3u, s.r[rm], byte);
    s.r[rd] = v;
}

void Arm::psr_transfer(uint32_t op) {
    const bool spsr = op & 0x00400000;
    const int bk = bank_of(s.cpsr);
    if (!(op & 0x00200000)) {  // MRS
        s.r[(op >> 12) & 15] = spsr ? s.spsr[bk] : s.cpsr;
        return;
    }
    uint32_t v;
    if (op & 0x02000000) v = std::rotr(op & 0xFF, int(((op >> 8) & 15) * 2));
    else v = s.r[op & 15];
    uint32_t mask = 0;
    if (op & 0x00010000) mask |= 0x000000FF;
    if (op & 0x00020000) mask |= 0x0000FF00;
    if (op & 0x00040000) mask |= 0x00FF0000;
    if (op & 0x00080000) mask |= 0xFF000000;
    if (spsr) {
        if (bk) s.spsr[bk] = (s.spsr[bk] & ~mask) | (v & mask);
    } else {
        write_cpsr(v, mask);
    }
}

unsigned Arm::single_transfer(uint32_t op) {
    const unsigned rn = (op >> 16) & 15, rd = (op >> 12) & 15;
    const bool pre = op & 0x01000000, up = op & 0x00800000, byte = op & 0x00400000;
    const bool wb = op & 0x00200000, load = op & 0x00100000;
    uint32_t off;
    if (op & 0x02000000) {
        bool c;
        off = shifter(op & ~0x02000010u, c);  // registrador deslocado por imediato
    } else {
        off = op & 0xFFF;
    }
    const uint32_t base = s.r[rn];
    const uint32_t moved = up ? base + off : base - off;
    const uint32_t addr = pre ? moved : base;
    if (load) {
        uint32_t v = bus_.arm_read(byte ? addr : addr & ~3u, byte);
        if (!byte) v = std::rotr(v, int((addr & 3) * 8));
        if (!pre || wb) s.r[rn] = moved;
        if (rd == 15) jump(v);
        else s.r[rd] = v;
        return 3;
    }
    const uint32_t v = rd == 15 ? s.r[15] + 4 : s.r[rd];
    bus_.arm_write(byte ? addr : addr & ~3u, byte ? (v & 0xFF) : v, byte);
    if (!pre || wb) s.r[rn] = moved;
    return 2;
}

uint32_t& Arm::reg_user(unsigned n) {
    const uint32_t mode = s.cpsr & 0x1F;
    if (n >= 8 && n <= 12 && mode == Fiq) return s.usr_r8_12[n - 8];
    if ((n == 13 || n == 14) && bank_of(mode) != 0) return n == 13 ? s.bank_r13[0] : s.bank_r14[0];
    return s.r[n];
}

unsigned Arm::block_transfer(uint32_t op) {
    const unsigned rn = (op >> 16) & 15;
    const bool pre = op & 0x01000000, up = op & 0x00800000, user = op & 0x00400000;
    const bool wb = op & 0x00200000, load = op & 0x00100000;
    uint32_t list = op & 0xFFFF;
    unsigned n = unsigned(std::popcount(list));
    unsigned span = n * 4;
    if (n == 0) {  // lista vazia: transfere r15 e o endereco anda 64 bytes
        list = 0x8000;
        n = 1;
        span = 0x40;
    }
    const uint32_t base = s.r[rn];
    uint32_t addr = up ? base + (pre ? 4 : 0) : base - span + (pre ? 0 : 4);
    const uint32_t final_base = up ? base + span : base - span;
    const bool pc_in = list & 0x8000;
    const bool user_regs = user && !(load && pc_in);
    bool first = true;
    for (unsigned r = 0; r < 16; ++r) {
        if (!(list & (1u << r))) continue;
        if (load) {
            const uint32_t v = bus_.arm_read(addr, false);
            if (first && wb) s.r[rn] = final_base;
            if (r == 15) {
                jump(v);
                if (user) {
                    const int bk = bank_of(s.cpsr);
                    if (bk) write_cpsr(s.spsr[bk], 0xFFFFFFFF);
                }
            } else if (user_regs) {
                reg_user(r) = v;
            } else {
                s.r[r] = v;
            }
        } else {
            uint32_t v = user_regs ? reg_user(r) : s.r[r];
            if (r == 15) v = s.r[15] + 4;
            bus_.arm_write(addr, v, false);
            if (first && wb) s.r[rn] = final_base;
        }
        first = false;
        addr += 4;
    }
    return n + (load ? 2 : 1);
}

unsigned Arm::step() {
    const uint32_t addr = s.r[15];
    if (s.fiq_line && !(s.cpsr & 0x40)) {
        exception(Fiq, 0x1C, addr + 4);
        s.r[15] = 0x1C;
        return 3;
    }
    if (s.irq_line && !(s.cpsr & 0x80)) {
        exception(Irq, 0x18, addr + 4);
        s.r[15] = 0x18;
        return 3;
    }
    const uint32_t op = bus_.arm_read(addr, false);
    s.r[15] = addr + 8;  // o PC visivel esta duas instrucoes a frente
    s.branched = 0;
    unsigned cyc = 1;
    if (cond(op >> 28)) {
        switch ((op >> 25) & 7) {
        case 0:
            if ((op & 0x0F0000F0) == 0x00000090) { multiply(op); cyc = 4; }
            else if ((op & 0x0FB00FF0) == 0x01000090) { swap(op); cyc = 4; }
            else if ((op & 0x0F900000) == 0x01000000) psr_transfer(op);
            else { data_proc(op); if (op & 0x10) cyc = 2; }
            break;
        case 1:
            if ((op & 0x0FB00000) == 0x03200000) psr_transfer(op);
            else if ((op & 0x0FB00000) == 0x03000000) exception(Und, 0x04, addr + 4);
            else data_proc(op);
            break;
        case 2: cyc = single_transfer(op); break;
        case 3:
            if (op & 0x10) exception(Und, 0x04, addr + 4);
            else cyc = single_transfer(op);
            break;
        case 4: cyc = block_transfer(op); break;
        case 5: {
            const int32_t off = int32_t(op << 8) >> 6;
            if (op & 0x01000000) s.r[14] = addr + 4;
            jump(s.r[15] + uint32_t(off));
            break;
        }
        case 6: exception(Und, 0x04, addr + 4); break;  // coprocessador: nao ha
        default:
            if (op & 0x01000000) exception(Svc, 0x08, addr + 4);
            else exception(Und, 0x04, addr + 4);
            break;
        }
    }
    if (!s.branched) s.r[15] = addr + 4;
    else cyc += 2;
    s.cycles += cyc;
    return cyc;
}

} // namespace playtendo::atlas
