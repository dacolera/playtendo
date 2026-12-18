#include "cpu.hpp"

namespace playtendo::atlas {

void Cpu::power() {
    s = CpuState{};
    instr_count_ = 0;
}

void Cpu::reset() {
    s.e = 1;
    s.p = uint8_t((s.p | I | MF | XF) & ~D);
    s.x &= 0xFF;
    s.y &= 0xFF;
    s.d = 0;
    s.dbr = 0;
    s.pbr = 0;
    s.s = uint16_t(0x0100 | (s.s & 0xFF));
    s.wai = s.stp = s.int_pending = 0;
    // A sequencia de reset gasta ciclos como uma interrupcao, sem gravar
    // na pilha (as escritas viram leituras); S desce tres posicoes.
    io();
    io();
    for (int i = 0; i < 3; ++i) {
        bus_.read(s.s);
        s.s = uint16_t(0x0100 | ((s.s - 1) & 0xFF));
    }
    const uint8_t lo = rd(0xFFFC), hi = rd(0xFFFD);
    s.pc = uint16_t(lo | (hi << 8));
}

// ---------------------------------------------------------------- busca e pilha

uint8_t Cpu::fetch8() {
    const uint8_t v = rd((uint32_t(s.pbr) << 16) | s.pc);
    s.pc++;
    return v;
}

uint16_t Cpu::fetch16() {
    const uint8_t lo = fetch8();
    return uint16_t(lo | (fetch8() << 8));
}

uint32_t Cpu::fetch24() {
    const uint16_t lo = fetch16();
    return lo | (uint32_t(fetch8()) << 16);
}

// Pagina direta: em emulacao com o byte baixo de D zerado o endereco fica
// preso na pagina; nos outros casos soma 16 bits no banco 0.
uint32_t Cpu::dp_addr(uint32_t off) const {
    if (s.e && !(s.d & 0xFF)) return s.d | (off & 0xFF);
    return (s.d + off) & 0xFFFF;
}

void Cpu::push8(uint8_t v) {
    wr(s.s, v);
    s.s = s.e ? uint16_t(0x0100 | ((s.s - 1) & 0xFF)) : uint16_t(s.s - 1);
}

uint8_t Cpu::pull8() {
    s.s = s.e ? uint16_t(0x0100 | ((s.s + 1) & 0xFF)) : uint16_t(s.s + 1);
    return rd(s.s);
}

void Cpu::push_n(uint8_t v) {
    wr(s.s, v);
    s.s--;
}

uint8_t Cpu::pull_n() {
    s.s++;
    return rd(s.s);
}

uint16_t Cpu::read_data(const Ea& ea, bool wide) {
    const uint8_t lo = rd(ea.addr);
    if (!wide) return lo;
    return uint16_t(lo | (rd(next(ea)) << 8));
}

void Cpu::write_data(const Ea& ea, uint16_t v, bool wide) {
    wr(ea.addr, uint8_t(v));
    if (wide) wr(next(ea), uint8_t(v >> 8));
}

// ---------------------------------------------------------------- enderecamento

Cpu::Ea Cpu::ea_abs() { return {(uint32_t(s.dbr) << 16) | fetch16(), false}; }

Cpu::Ea Cpu::ea_absx(bool write) {
    const uint16_t base = fetch16();
    if (write || !x8() || ((base + s.x) ^ base) & 0xFF00) io();
    return {(((uint32_t(s.dbr) << 16) | base) + s.x) & 0xFFFFFF, false};
}

Cpu::Ea Cpu::ea_absy(bool write) {
    const uint16_t base = fetch16();
    if (write || !x8() || ((base + s.y) ^ base) & 0xFF00) io();
    return {(((uint32_t(s.dbr) << 16) | base) + s.y) & 0xFFFFFF, false};
}

Cpu::Ea Cpu::ea_long() { return {fetch24(), false}; }

Cpu::Ea Cpu::ea_longx() { return {(fetch24() + s.x) & 0xFFFFFF, false}; }

Cpu::Ea Cpu::ea_dp() {
    const uint8_t off = fetch8();
    dp_penalty();
    return {dp_addr(off), true};
}

Cpu::Ea Cpu::ea_dpx() {
    const uint8_t off = fetch8();
    dp_penalty();
    io();
    return {dp_addr(off + s.x), true};
}

Cpu::Ea Cpu::ea_dpy() {
    const uint8_t off = fetch8();
    dp_penalty();
    io();
    return {dp_addr(off + s.y), true};
}

Cpu::Ea Cpu::ea_dpind() {
    const uint8_t off = fetch8();
    dp_penalty();
    const uint8_t lo = rd(dp_addr(off)), hi = rd(dp_addr(off + 1u));
    return {(uint32_t(s.dbr) << 16) | lo | (hi << 8), false};
}

// (dp,X): em emulacao com o byte baixo de D diferente de zero o byte baixo
// do ponteiro vem de D+dp+X sem prender na pagina, mas o +1 do byte alto
// da a volta dentro da pagina.
Cpu::Ea Cpu::ea_dpindx() {
    const uint8_t off = fetch8();
    dp_penalty();
    io();
    uint32_t a, a2;
    if (s.e) {
        if (!(s.d & 0xFF)) {
            a = s.d | ((off + s.x) & 0xFF);
            a2 = s.d | ((off + s.x + 1) & 0xFF);
        } else {
            a = (s.d + off + s.x) & 0xFFFF;
            a2 = (a & 0xFF00) | ((a + 1) & 0xFF);
        }
    } else {
        a = (s.d + off + s.x) & 0xFFFF;
        a2 = (a + 1) & 0xFFFF;
    }
    const uint8_t lo = rd(a), hi = rd(a2);
    return {(uint32_t(s.dbr) << 16) | lo | (hi << 8), false};
}

Cpu::Ea Cpu::ea_dpindy(bool write) {
    const uint8_t off = fetch8();
    dp_penalty();
    const uint8_t lo = rd(dp_addr(off)), hi = rd(dp_addr(off + 1u));
    const uint16_t base = uint16_t(lo | (hi << 8));
    if (write || !x8() || ((base + s.y) ^ base) & 0xFF00) io();
    return {(((uint32_t(s.dbr) << 16) | base) + s.y) & 0xFFFFFF, false};
}

Cpu::Ea Cpu::ea_dplong() {
    const uint8_t off = fetch8();
    dp_penalty();
    const uint8_t lo = rd(dpn_addr(off)), hi = rd(dpn_addr(off + 1u)), bank = rd(dpn_addr(off + 2u));
    return {lo | (hi << 8) | (uint32_t(bank) << 16), false};
}

Cpu::Ea Cpu::ea_dplongy() {
    Ea ea = ea_dplong();
    ea.addr = (ea.addr + s.y) & 0xFFFFFF;
    return ea;
}

Cpu::Ea Cpu::ea_sr() {
    const uint8_t off = fetch8();
    io();
    return {uint32_t((s.s + off) & 0xFFFF), true};
}

Cpu::Ea Cpu::ea_sriy() {
    const uint8_t off = fetch8();
    io();
    const uint32_t a = (s.s + off) & 0xFFFF;
    const uint8_t lo = rd(a), hi = rd((a + 1) & 0xFFFF);
    io();
    return {(((uint32_t(s.dbr) << 16) | lo | (hi << 8)) + s.y) & 0xFFFFFF, false};
}

// ---------------------------------------------------------------- operacoes

void Cpu::set_p(uint8_t v) {
    if (s.e) v |= MF | XF;
    s.p = v;
    if (v & XF) {
        s.x &= 0xFF;
        s.y &= 0xFF;
    }
}

void Cpu::set_a(uint16_t v) {
    if (m8()) {
        s.a = uint16_t((s.a & 0xFF00) | (v & 0xFF));
        nz8(uint8_t(v));
    } else {
        s.a = v;
        nz16(v);
    }
}

void Cpu::set_index(uint16_t& r, uint16_t v) {
    if (x8()) {
        r = v & 0xFF;
        nz8(uint8_t(r));
    } else {
        r = v;
        nz16(v);
    }
}

void Cpu::adc(uint16_t v) {
    const int c = s.p & C;
    const bool dec = s.p & D;
    int r;
    if (m8()) {
        const int a = s.a & 0xFF, d = v & 0xFF;
        if (!dec) {
            r = a + d + c;
        } else {
            r = (a & 0x0F) + (d & 0x0F) + c;
            if (r > 0x09) r += 0x06;
            const int c1 = r > 0x0F;
            r = (a & 0xF0) + (d & 0xF0) + (c1 << 4) + (r & 0x0F);
        }
        const bool ov = ~(a ^ d) & (a ^ r) & 0x80;
        if (dec && r > 0x9F) r += 0x60;
        s.p = uint8_t((s.p & ~(C | V)) | (r > 0xFF ? C : 0) | (ov ? V : 0));
        set_a(uint16_t(r & 0xFF));
    } else {
        const int a = s.a, d = v;
        if (!dec) {
            r = a + d + c;
        } else {
            r = (a & 0x000F) + (d & 0x000F) + c;
            if (r > 0x0009) r += 0x0006;
            int cc = r > 0x000F;
            r = (a & 0x00F0) + (d & 0x00F0) + (cc << 4) + (r & 0x000F);
            if (r > 0x009F) r += 0x0060;
            cc = r > 0x00FF;
            r = (a & 0x0F00) + (d & 0x0F00) + (cc << 8) + (r & 0x00FF);
            if (r > 0x09FF) r += 0x0600;
            cc = r > 0x0FFF;
            r = (a & 0xF000) + (d & 0xF000) + (cc << 12) + (r & 0x0FFF);
        }
        const bool ov = ~(a ^ d) & (a ^ r) & 0x8000;
        if (dec && r > 0x9FFF) r += 0x6000;
        s.p = uint8_t((s.p & ~(C | V)) | (r > 0xFFFF ? C : 0) | (ov ? V : 0));
        set_a(uint16_t(r & 0xFFFF));
    }
}

void Cpu::sbc(uint16_t v) {
    const int c = s.p & C;
    const bool dec = s.p & D;
    int r;
    if (m8()) {
        const int a = s.a & 0xFF, d = ~v & 0xFF;
        if (!dec) {
            r = a + d + c;
        } else {
            r = (a & 0x0F) + (d & 0x0F) + c;
            if (r <= 0x0F) r -= 0x06;
            const int c1 = r > 0x0F;
            r = (a & 0xF0) + (d & 0xF0) + (c1 << 4) + (r & 0x0F);
        }
        const bool ov = ~(a ^ d) & (a ^ r) & 0x80;
        if (dec && r <= 0xFF) r -= 0x60;
        s.p = uint8_t((s.p & ~(C | V)) | (r > 0xFF ? C : 0) | (ov ? V : 0));
        set_a(uint16_t(r & 0xFF));
    } else {
        const int a = s.a, d = ~v & 0xFFFF;
        if (!dec) {
            r = a + d + c;
        } else {
            r = (a & 0x000F) + (d & 0x000F) + c;
            if (r <= 0x000F) r -= 0x0006;
            int cc = r > 0x000F;
            r = (a & 0x00F0) + (d & 0x00F0) + (cc << 4) + (r & 0x000F);
            if (r <= 0x00FF) r -= 0x0060;
            cc = r > 0x00FF;
            r = (a & 0x0F00) + (d & 0x0F00) + (cc << 8) + (r & 0x00FF);
            if (r <= 0x0FFF) r -= 0x0600;
            cc = r > 0x0FFF;
            r = (a & 0xF000) + (d & 0xF000) + (cc << 12) + (r & 0x0FFF);
        }
        const bool ov = ~(a ^ d) & (a ^ r) & 0x8000;
        if (dec && r <= 0xFFFF) r -= 0x6000;
        s.p = uint8_t((s.p & ~(C | V)) | (r > 0xFFFF ? C : 0) | (ov ? V : 0));
        set_a(uint16_t(r & 0xFFFF));
    }
}

void Cpu::compare(uint16_t reg, uint16_t v, bool wide) {
    const uint32_t mask = wide ? 0xFFFF : 0xFF;
    reg &= mask;
    v &= mask;
    const uint16_t r = uint16_t((reg - v) & mask);
    s.p = uint8_t((s.p & ~C) | (reg >= v ? C : 0));
    nz(r, wide);
}

void Cpu::bit(uint16_t v, bool imm) {
    const bool wide = !m8();
    const uint16_t a = wide ? s.a : (s.a & 0xFF);
    s.p = uint8_t((s.p & ~Z) | ((a & v) ? 0 : Z));
    if (imm) return;
    if (wide) s.p = uint8_t((s.p & ~(N | V)) | ((v >> 8) & (N | V)));
    else s.p = uint8_t((s.p & ~(N | V)) | (v & (N | V)));
}

void Cpu::alu(int group, uint16_t v) {
    const bool wide = !m8();
    switch (group) {
    case 0: set_a(uint16_t(s.a | v)); break;
    case 1: set_a(uint16_t(s.a & (wide ? v : (v | 0xFF00)))); break;
    case 2: set_a(uint16_t(s.a ^ v)); break;
    case 3: adc(v); break;
    case 5: set_a(v); break;
    case 6: compare(s.a, v, wide); break;
    case 7: sbc(v); break;
    default: break;
    }
}

// 0 ASL, 1 ROL, 2 LSR, 3 ROR, 4 DEC, 5 INC, 6 TSB, 7 TRB
uint16_t Cpu::rmw_op(int op, uint16_t v, bool wide) {
    const uint32_t mask = wide ? 0xFFFF : 0xFF, top = wide ? 0x8000 : 0x80;
    uint32_t r = v;
    switch (op) {
    case 0:
        s.p = uint8_t((s.p & ~C) | ((r & top) ? C : 0));
        r = (r << 1) & mask;
        break;
    case 1: {
        const uint32_t cin = s.p & C;
        s.p = uint8_t((s.p & ~C) | ((r & top) ? C : 0));
        r = ((r << 1) | cin) & mask;
        break;
    }
    case 2:
        s.p = uint8_t((s.p & ~C) | (r & 1));
        r >>= 1;
        break;
    case 3: {
        const uint32_t cin = (s.p & C) ? top : 0;
        s.p = uint8_t((s.p & ~C) | (r & 1));
        r = (r >> 1) | cin;
        break;
    }
    case 4: r = (r - 1) & mask; break;
    case 5: r = (r + 1) & mask; break;
    case 6:
    case 7: {
        const uint32_t a = s.a & mask;
        s.p = uint8_t((s.p & ~Z) | ((a & r) ? 0 : Z));
        r = op == 6 ? (r | a) : (r & ~a & mask);
        return uint16_t(r);
    }
    }
    nz(uint16_t(r), wide);
    return uint16_t(r);
}

void Cpu::rmw_mem(int op, const Ea& ea) {
    const bool wide = !m8();
    uint16_t v = read_data(ea, wide);
    io();
    v = rmw_op(op, v, wide);
    if (wide) wr(next(ea), uint8_t(v >> 8));
    wr(ea.addr, uint8_t(v));
}

void Cpu::branch(bool cond) {
    const int8_t off = int8_t(fetch8());
    if (!cond) return;
    io();
    const uint16_t target = uint16_t(s.pc + off);
    if (s.e && ((target ^ s.pc) & 0xFF00)) io();
    s.pc = target;
}

void Cpu::interrupt(uint16_t native_vec, uint16_t emu_vec, bool software) {
    if (!s.e) push8(s.pbr);
    push8(uint8_t(s.pc >> 8));
    push8(uint8_t(s.pc));
    // Em emulacao o bit 4 empilhado e o B: 1 para BRK, 0 para IRQ/NMI.
    push8(s.e && !software ? uint8_t(s.p & ~XF) : s.p);
    s.p = uint8_t((s.p | I) & ~D);
    s.pbr = 0;
    const uint16_t vec = s.e ? emu_vec : native_vec;
    const uint8_t lo = rd(vec), hi = rd(vec + 1u);
    s.pc = uint16_t(lo | (hi << 8));
}

// ---------------------------------------------------------------- execucao

void Cpu::step() {
    if (s.stp) {
        io();
        return;
    }
    if (s.wai) {
        if (!bus_.wake_line()) {
            io();
            return;
        }
        // O pedido e visto no inicio de um ciclo interno; o WAI ainda gasta
        // esse ciclo e mais um antes de seguir.
        s.wai = 0;
        io();
        io();
        s.int_pending = bus_.nmi_sampled() || (!(s.p & I) && bus_.irq_sampled());
    }
    if (s.int_pending) {
        s.int_pending = 0;
        io();
        io();
        if (bus_.nmi_sampled()) {
            bus_.nmi_taken();
            interrupt(0xFFEA, 0xFFFA, false);
        } else {
            interrupt(0xFFEE, 0xFFFE, false);
        }
    } else {
        if (trace_out_ && instr_count_ >= trace_from_ && instr_count_ < trace_from_ + trace_count_) trace();
        instr_count_++;
        exec(fetch8());
    }
    s.int_pending = bus_.nmi_sampled() || (!(s.p & I) && bus_.irq_sampled());
}

void Cpu::trace() {
    const uint32_t pc = (uint32_t(s.pbr) << 16) | s.pc;
    const uint32_t b = bus_.beam();
    std::fprintf(trace_out_, "%02X:%04X  %02X %02X %02X %02X  A:%04X X:%04X Y:%04X S:%04X D:%04X DB:%02X P:%02X V:%03u H:%03u%s\n",
                 s.pbr, s.pc, bus_.peek(pc), bus_.peek((pc & 0xFF0000) | ((pc + 1) & 0xFFFF)),
                 bus_.peek((pc & 0xFF0000) | ((pc + 2) & 0xFFFF)), bus_.peek((pc & 0xFF0000) | ((pc + 3) & 0xFFFF)),
                 s.a, s.x, s.y, s.s, s.d, s.dbr, s.p, b >> 16, b & 0xFFFF, s.e ? " E" : "");
}

void Cpu::exec(uint8_t op) {
    // Grupo da ULA: ORA AND EOR ADC STA LDA CMP SBC nas colunas impares
    // (menos $xB) e na coluna $x2 das linhas impares.
    const uint8_t col = op & 0x1F;
    if (((col & 1) && (col & 0x0F) != 0x0B) || col == 0x12) {
        if (op == 0x89) {  // BIT #imm
            const uint16_t v = m8() ? fetch8() : fetch16();
            bit(v, true);
            return;
        }
        const int group = op >> 5;
        const bool store = group == 4;
        Ea ea{};
        switch (col) {
        case 0x01: ea = ea_dpindx(); break;
        case 0x03: ea = ea_sr(); break;
        case 0x05: ea = ea_dp(); break;
        case 0x07: ea = ea_dplong(); break;
        case 0x09: alu(group, m8() ? fetch8() : fetch16()); return;
        case 0x0D: ea = ea_abs(); break;
        case 0x0F: ea = ea_long(); break;
        case 0x11: ea = ea_dpindy(store); break;
        case 0x12: ea = ea_dpind(); break;
        case 0x13: ea = ea_sriy(); break;
        case 0x15: ea = ea_dpx(); break;
        case 0x17: ea = ea_dplongy(); break;
        case 0x19: ea = ea_absy(store); break;
        case 0x1D: ea = ea_absx(store); break;
        case 0x1F: ea = ea_longx(); break;
        }
        if (store) write_data(ea, s.a, !m8());
        else alu(group, read_data(ea, !m8()));
        return;
    }

    switch (op) {
    // ---- leitura-modificacao-escrita
    case 0x06: rmw_mem(0, ea_dp()); break;
    case 0x0E: rmw_mem(0, ea_abs()); break;
    case 0x16: rmw_mem(0, ea_dpx()); break;
    case 0x1E: rmw_mem(0, ea_absx(true)); break;
    case 0x26: rmw_mem(1, ea_dp()); break;
    case 0x2E: rmw_mem(1, ea_abs()); break;
    case 0x36: rmw_mem(1, ea_dpx()); break;
    case 0x3E: rmw_mem(1, ea_absx(true)); break;
    case 0x46: rmw_mem(2, ea_dp()); break;
    case 0x4E: rmw_mem(2, ea_abs()); break;
    case 0x56: rmw_mem(2, ea_dpx()); break;
    case 0x5E: rmw_mem(2, ea_absx(true)); break;
    case 0x66: rmw_mem(3, ea_dp()); break;
    case 0x6E: rmw_mem(3, ea_abs()); break;
    case 0x76: rmw_mem(3, ea_dpx()); break;
    case 0x7E: rmw_mem(3, ea_absx(true)); break;
    case 0xC6: rmw_mem(4, ea_dp()); break;
    case 0xCE: rmw_mem(4, ea_abs()); break;
    case 0xD6: rmw_mem(4, ea_dpx()); break;
    case 0xDE: rmw_mem(4, ea_absx(true)); break;
    case 0xE6: rmw_mem(5, ea_dp()); break;
    case 0xEE: rmw_mem(5, ea_abs()); break;
    case 0xF6: rmw_mem(5, ea_dpx()); break;
    case 0xFE: rmw_mem(5, ea_absx(true)); break;
    case 0x04: rmw_mem(6, ea_dp()); break;
    case 0x0C: rmw_mem(6, ea_abs()); break;
    case 0x14: rmw_mem(7, ea_dp()); break;
    case 0x1C: rmw_mem(7, ea_abs()); break;
    case 0x0A: io(); s.a = m8() ? uint16_t((s.a & 0xFF00) | rmw_op(0, s.a & 0xFF, false)) : rmw_op(0, s.a, true); break;
    case 0x2A: io(); s.a = m8() ? uint16_t((s.a & 0xFF00) | rmw_op(1, s.a & 0xFF, false)) : rmw_op(1, s.a, true); break;
    case 0x4A: io(); s.a = m8() ? uint16_t((s.a & 0xFF00) | rmw_op(2, s.a & 0xFF, false)) : rmw_op(2, s.a, true); break;
    case 0x6A: io(); s.a = m8() ? uint16_t((s.a & 0xFF00) | rmw_op(3, s.a & 0xFF, false)) : rmw_op(3, s.a, true); break;
    case 0x3A: io(); s.a = m8() ? uint16_t((s.a & 0xFF00) | rmw_op(4, s.a & 0xFF, false)) : rmw_op(4, s.a, true); break;
    case 0x1A: io(); s.a = m8() ? uint16_t((s.a & 0xFF00) | rmw_op(5, s.a & 0xFF, false)) : rmw_op(5, s.a, true); break;

    // ---- indices
    case 0xA2: set_index(s.x, x8() ? fetch8() : fetch16()); break;
    case 0xA6: set_index(s.x, read_data(ea_dp(), !x8())); break;
    case 0xAE: set_index(s.x, read_data(ea_abs(), !x8())); break;
    case 0xB6: set_index(s.x, read_data(ea_dpy(), !x8())); break;
    case 0xBE: set_index(s.x, read_data(ea_absy(false), !x8())); break;
    case 0xA0: set_index(s.y, x8() ? fetch8() : fetch16()); break;
    case 0xA4: set_index(s.y, read_data(ea_dp(), !x8())); break;
    case 0xAC: set_index(s.y, read_data(ea_abs(), !x8())); break;
    case 0xB4: set_index(s.y, read_data(ea_dpx(), !x8())); break;
    case 0xBC: set_index(s.y, read_data(ea_absx(false), !x8())); break;
    case 0x86: write_data(ea_dp(), s.x, !x8()); break;
    case 0x8E: write_data(ea_abs(), s.x, !x8()); break;
    case 0x96: write_data(ea_dpy(), s.x, !x8()); break;
    case 0x84: write_data(ea_dp(), s.y, !x8()); break;
    case 0x8C: write_data(ea_abs(), s.y, !x8()); break;
    case 0x94: write_data(ea_dpx(), s.y, !x8()); break;
    case 0x64: write_data(ea_dp(), 0, !m8()); break;
    case 0x74: write_data(ea_dpx(), 0, !m8()); break;
    case 0x9C: write_data(ea_abs(), 0, !m8()); break;
    case 0x9E: write_data(ea_absx(true), 0, !m8()); break;
    case 0xE0: compare(s.x, x8() ? fetch8() : fetch16(), !x8()); break;
    case 0xE4: compare(s.x, read_data(ea_dp(), !x8()), !x8()); break;
    case 0xEC: compare(s.x, read_data(ea_abs(), !x8()), !x8()); break;
    case 0xC0: compare(s.y, x8() ? fetch8() : fetch16(), !x8()); break;
    case 0xC4: compare(s.y, read_data(ea_dp(), !x8()), !x8()); break;
    case 0xCC: compare(s.y, read_data(ea_abs(), !x8()), !x8()); break;
    case 0x24: bit(read_data(ea_dp(), !m8()), false); break;
    case 0x2C: bit(read_data(ea_abs(), !m8()), false); break;
    case 0x34: bit(read_data(ea_dpx(), !m8()), false); break;
    case 0x3C: bit(read_data(ea_absx(false), !m8()), false); break;
    case 0xE8: io(); set_index(s.x, uint16_t(s.x + 1)); break;
    case 0xC8: io(); set_index(s.y, uint16_t(s.y + 1)); break;
    case 0xCA: io(); set_index(s.x, uint16_t(s.x - 1)); break;
    case 0x88: io(); set_index(s.y, uint16_t(s.y - 1)); break;

    // ---- transferencias
    case 0xAA: io(); set_index(s.x, s.a); break;
    case 0xA8: io(); set_index(s.y, s.a); break;
    case 0x8A: io(); set_a(s.x); break;
    case 0x98: io(); set_a(s.y); break;
    case 0xBA: io(); set_index(s.x, s.s); break;
    case 0x9A: io(); s.s = s.e ? uint16_t(0x0100 | (s.x & 0xFF)) : s.x; break;
    case 0x9B: io(); set_index(s.y, s.x); break;
    case 0xBB: io(); set_index(s.x, s.y); break;
    case 0x5B: io(); s.d = s.a; nz16(s.d); break;
    case 0x7B: io(); s.a = s.d; nz16(s.a); break;
    case 0x1B: io(); s.s = s.e ? uint16_t(0x0100 | (s.a & 0xFF)) : s.a; break;
    case 0x3B: io(); s.a = s.s; nz16(s.a); break;
    case 0xEB:
        io();
        io();
        s.a = uint16_t((s.a >> 8) | (s.a << 8));
        nz8(uint8_t(s.a));
        break;

    // ---- flags
    case 0x18: io(); s.p &= uint8_t(~C); break;
    case 0x38: io(); s.p |= C; break;
    case 0x58: io(); s.p &= uint8_t(~I); break;
    case 0x78: io(); s.p |= I; break;
    case 0xD8: io(); s.p &= uint8_t(~D); break;
    case 0xF8: io(); s.p |= D; break;
    case 0xB8: io(); s.p &= uint8_t(~V); break;
    case 0xC2: { const uint8_t v = fetch8(); io(); set_p(uint8_t(s.p & ~v)); break; }
    case 0xE2: { const uint8_t v = fetch8(); io(); set_p(uint8_t(s.p | v)); break; }
    case 0xFB: {
        io();
        const uint8_t c = s.p & C;
        s.p = uint8_t((s.p & ~C) | s.e);
        s.e = c;
        if (s.e) {
            set_p(s.p);
            s.s = uint16_t(0x0100 | (s.s & 0xFF));
        }
        break;
    }

    // ---- desvios
    case 0x10: branch(!(s.p & N)); break;
    case 0x30: branch(s.p & N); break;
    case 0x50: branch(!(s.p & V)); break;
    case 0x70: branch(s.p & V); break;
    case 0x90: branch(!(s.p & C)); break;
    case 0xB0: branch(s.p & C); break;
    case 0xD0: branch(!(s.p & Z)); break;
    case 0xF0: branch(s.p & Z); break;
    case 0x80: branch(true); break;
    case 0x82: {
        const uint16_t off = fetch16();
        io();
        s.pc = uint16_t(s.pc + off);
        break;
    }

    // ---- saltos
    case 0x4C: s.pc = fetch16(); break;
    case 0x5C: {
        const uint16_t pc = fetch16();
        s.pbr = fetch8();
        s.pc = pc;
        break;
    }
    case 0x6C: {
        const uint16_t ptr = fetch16();
        const uint8_t lo = rd(ptr), hi = rd((ptr + 1u) & 0xFFFF);
        s.pc = uint16_t(lo | (hi << 8));
        break;
    }
    case 0x7C: {
        const uint16_t ptr = fetch16();
        io();
        const uint32_t bank = uint32_t(s.pbr) << 16;
        const uint8_t lo = rd(bank | ((ptr + s.x) & 0xFFFF)), hi = rd(bank | ((ptr + s.x + 1u) & 0xFFFF));
        s.pc = uint16_t(lo | (hi << 8));
        break;
    }
    case 0xDC: {
        const uint16_t ptr = fetch16();
        const uint8_t lo = rd(ptr), hi = rd((ptr + 1u) & 0xFFFF), bank = rd((ptr + 2u) & 0xFFFF);
        s.pc = uint16_t(lo | (hi << 8));
        s.pbr = bank;
        break;
    }
    case 0x20: {
        const uint16_t target = fetch16();
        io();
        const uint16_t ret = uint16_t(s.pc - 1);
        push8(uint8_t(ret >> 8));
        push8(uint8_t(ret));
        s.pc = target;
        break;
    }
    case 0xFC: {
        const uint8_t lo = fetch8();
        push_n(uint8_t(s.pc >> 8));
        push_n(uint8_t(s.pc));
        const uint8_t hi = fetch8();
        io();
        const uint16_t ptr = uint16_t(lo | (hi << 8));
        const uint32_t bank = uint32_t(s.pbr) << 16;
        const uint8_t tl = rd(bank | ((ptr + s.x) & 0xFFFF)), th = rd(bank | ((ptr + s.x + 1u) & 0xFFFF));
        s.pc = uint16_t(tl | (th << 8));
        fix_stack();
        break;
    }
    case 0x22: {
        const uint16_t target = fetch16();
        push_n(s.pbr);
        io();
        const uint8_t bank = fetch8();
        const uint16_t ret = uint16_t(s.pc - 1);
        push_n(uint8_t(ret >> 8));
        push_n(uint8_t(ret));
        s.pbr = bank;
        s.pc = target;
        fix_stack();
        break;
    }
    case 0x60: {
        io();
        io();
        const uint8_t lo = pull8(), hi = pull8();
        io();
        s.pc = uint16_t((lo | (hi << 8)) + 1);
        break;
    }
    case 0x6B: {
        io();
        io();
        const uint8_t lo = pull_n(), hi = pull_n(), bank = pull_n();
        s.pc = uint16_t((lo | (hi << 8)) + 1);
        s.pbr = bank;
        fix_stack();
        break;
    }
    case 0x40: {
        io();
        io();
        set_p(pull8());
        const uint8_t lo = pull8(), hi = pull8();
        s.pc = uint16_t(lo | (hi << 8));
        if (!s.e) s.pbr = pull8();
        break;
    }

    // ---- pilha
    case 0x48:
        io();
        if (!m8()) push8(uint8_t(s.a >> 8));
        push8(uint8_t(s.a));
        break;
    case 0xDA:
        io();
        if (!x8()) push8(uint8_t(s.x >> 8));
        push8(uint8_t(s.x));
        break;
    case 0x5A:
        io();
        if (!x8()) push8(uint8_t(s.y >> 8));
        push8(uint8_t(s.y));
        break;
    case 0x68: {
        io();
        io();
        const uint8_t lo = pull8();
        set_a(m8() ? lo : uint16_t(lo | (pull8() << 8)));
        break;
    }
    case 0xFA: {
        io();
        io();
        const uint8_t lo = pull8();
        set_index(s.x, x8() ? lo : uint16_t(lo | (pull8() << 8)));
        break;
    }
    case 0x7A: {
        io();
        io();
        const uint8_t lo = pull8();
        set_index(s.y, x8() ? lo : uint16_t(lo | (pull8() << 8)));
        break;
    }
    case 0x08: io(); push8(s.p); break;
    case 0x28: io(); io(); set_p(pull8()); break;
    case 0x8B: io(); push8(s.dbr); break;
    case 0xAB:
        io();
        io();
        s.dbr = pull_n();
        nz8(s.dbr);
        fix_stack();
        break;
    case 0x4B: io(); push8(s.pbr); break;
    case 0x0B:
        io();
        push_n(uint8_t(s.d >> 8));
        push_n(uint8_t(s.d));
        fix_stack();
        break;
    case 0x2B: {
        io();
        io();
        const uint8_t lo = pull_n(), hi = pull_n();
        s.d = uint16_t(lo | (hi << 8));
        nz16(s.d);
        fix_stack();
        break;
    }
    case 0xF4: {
        const uint16_t v = fetch16();
        push_n(uint8_t(v >> 8));
        push_n(uint8_t(v));
        fix_stack();
        break;
    }
    case 0xD4: {
        const uint8_t off = fetch8();
        dp_penalty();
        // PEI e instrucao nova: o ponteiro nao fica preso na pagina em emulacao.
        const uint8_t lo = rd(dpn_addr(off)), hi = rd(dpn_addr(off + 1u));
        push_n(hi);
        push_n(lo);
        fix_stack();
        break;
    }
    case 0x62: {
        const uint16_t off = fetch16();
        io();
        const uint16_t v = uint16_t(s.pc + off);
        push_n(uint8_t(v >> 8));
        push_n(uint8_t(v));
        fix_stack();
        break;
    }

    // ---- interrupcoes de software e diversos
    case 0x00: fetch8(); interrupt(0xFFE6, 0xFFFE, true); break;
    case 0x02: fetch8(); interrupt(0xFFE4, 0xFFF4, true); break;
    case 0x42: fetch8(); break;
    case 0xEA: io(); break;
    case 0xCB: io(); io(); s.wai = 1; break;
    case 0xDB: io(); io(); s.stp = 1; break;
    case 0x44:
    case 0x54: {
        const uint8_t dst = fetch8(), src = fetch8();
        s.dbr = dst;
        const uint8_t v = rd((uint32_t(src) << 16) | s.x);
        wr((uint32_t(dst) << 16) | s.y, v);
        io();
        io();
        const int dir = op == 0x54 ? 1 : -1;
        if (x8()) {
            s.x = uint16_t((s.x + dir) & 0xFF);
            s.y = uint16_t((s.y + dir) & 0xFF);
        } else {
            s.x = uint16_t(s.x + dir);
            s.y = uint16_t(s.y + dir);
        }
        if (s.a-- != 0) s.pc = uint16_t(s.pc - 3);
        break;
    }
    default: break;
    }
}

} // namespace playtendo::atlas
