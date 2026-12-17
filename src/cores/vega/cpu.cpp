#include "cpu.hpp"

namespace playtendo::vega {
namespace {

enum Mode : uint8_t { IMP, ACC, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IZX, IZY, REL, IND };

enum Op : uint8_t {
    ADC, AND, ASL, BCC, BCS, BEQ, BIT, BMI, BNE, BPL, BRK, BVC, BVS, CLC, CLD, CLI, CLV,
    CMP, CPX, CPY, DEC, DEX, DEY, EOR, INC, INX, INY, JMP, JSR, LDA, LDX, LDY, LSR, NOP,
    ORA, PHA, PHP, PLA, PLP, ROL, ROR, RTI, RTS, SBC, SEC, SED, SEI, STA, STX, STY, TAX,
    TAY, TSX, TXA, TXS, TYA,
    // Nao oficiais
    ALR, ANC, ARR, AXS, DCP, ISC, KIL, LAS, LAX, LXA, RLA, RRA, SAX, SHA, SHX, SHY, SLO,
    SRE, TAS, XAA,
};

// Matriz de opcodes do 6502 (linhas 0x00..0xF0, colunas 0x0..0xF).
constexpr Op kOp[256] = {
    BRK, ORA, KIL, SLO, NOP, ORA, ASL, SLO, PHP, ORA, ASL, ANC, NOP, ORA, ASL, SLO,
    BPL, ORA, KIL, SLO, NOP, ORA, ASL, SLO, CLC, ORA, NOP, SLO, NOP, ORA, ASL, SLO,
    JSR, AND, KIL, RLA, BIT, AND, ROL, RLA, PLP, AND, ROL, ANC, BIT, AND, ROL, RLA,
    BMI, AND, KIL, RLA, NOP, AND, ROL, RLA, SEC, AND, NOP, RLA, NOP, AND, ROL, RLA,
    RTI, EOR, KIL, SRE, NOP, EOR, LSR, SRE, PHA, EOR, LSR, ALR, JMP, EOR, LSR, SRE,
    BVC, EOR, KIL, SRE, NOP, EOR, LSR, SRE, CLI, EOR, NOP, SRE, NOP, EOR, LSR, SRE,
    RTS, ADC, KIL, RRA, NOP, ADC, ROR, RRA, PLA, ADC, ROR, ARR, JMP, ADC, ROR, RRA,
    BVS, ADC, KIL, RRA, NOP, ADC, ROR, RRA, SEI, ADC, NOP, RRA, NOP, ADC, ROR, RRA,
    NOP, STA, NOP, SAX, STY, STA, STX, SAX, DEY, NOP, TXA, XAA, STY, STA, STX, SAX,
    BCC, STA, KIL, SHA, STY, STA, STX, SAX, TYA, STA, TXS, TAS, SHY, STA, SHX, SHA,
    LDY, LDA, LDX, LAX, LDY, LDA, LDX, LAX, TAY, LDA, TAX, LXA, LDY, LDA, LDX, LAX,
    BCS, LDA, KIL, LAX, LDY, LDA, LDX, LAX, CLV, LDA, TSX, LAS, LDY, LDA, LDX, LAX,
    CPY, CMP, NOP, DCP, CPY, CMP, DEC, DCP, INY, CMP, DEX, AXS, CPY, CMP, DEC, DCP,
    BNE, CMP, KIL, DCP, NOP, CMP, DEC, DCP, CLD, CMP, NOP, DCP, NOP, CMP, DEC, DCP,
    CPX, SBC, NOP, ISC, CPX, SBC, INC, ISC, INX, SBC, NOP, SBC, CPX, SBC, INC, ISC,
    BEQ, SBC, KIL, ISC, NOP, SBC, INC, ISC, SED, SBC, NOP, ISC, NOP, SBC, INC, ISC,
};

constexpr Mode kMode[256] = {
    IMP, IZX, IMP, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, ACC, IMM, ABS, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPX, ZPX, IMP, ABY, IMP, ABY, ABX, ABX, ABX, ABX,
    ABS, IZX, IMP, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, ACC, IMM, ABS, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPX, ZPX, IMP, ABY, IMP, ABY, ABX, ABX, ABX, ABX,
    IMP, IZX, IMP, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, ACC, IMM, ABS, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPX, ZPX, IMP, ABY, IMP, ABY, ABX, ABX, ABX, ABX,
    IMP, IZX, IMP, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, ACC, IMM, IND, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPX, ZPX, IMP, ABY, IMP, ABY, ABX, ABX, ABX, ABX,
    IMM, IZX, IMM, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, IMP, IMM, ABS, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPY, ZPY, IMP, ABY, IMP, ABY, ABX, ABX, ABY, ABY,
    IMM, IZX, IMM, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, IMP, IMM, ABS, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPY, ZPY, IMP, ABY, IMP, ABY, ABX, ABX, ABY, ABY,
    IMM, IZX, IMM, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, IMP, IMM, ABS, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPX, ZPX, IMP, ABY, IMP, ABY, ABX, ABX, ABX, ABX,
    IMM, IZX, IMM, IZX, ZP,  ZP,  ZP,  ZP,  IMP, IMM, IMP, IMM, ABS, ABS, ABS, ABS,
    REL, IZY, IMP, IZY, ZPX, ZPX, ZPX, ZPX, IMP, ABY, IMP, ABY, ABX, ABX, ABX, ABX,
};

} // namespace

// ---------------------------------------------------------------- ciclos

uint8_t Cpu::read(uint16_t addr) {
    const uint8_t v = bus_.cpu_read(addr);
    poll();
    return v;
}

void Cpu::write(uint16_t addr, uint8_t v) {
    bus_.cpu_write(addr, v);
    poll();
}

void Cpu::poll() {
    st_.cycles++;
    const bool line = bus_.nmi_line();
    if (line && !st_.nmi_prev_line) st_.nmi_latched = 1;
    st_.nmi_prev_line = line;
    st_.poll_prev = st_.poll_cur;
    st_.poll_cur = st_.nmi_latched || (bus_.irq_line() && !(st_.p & FLAG_I));
}

uint16_t Cpu::fetch16() {
    const uint8_t lo = fetch();
    const uint8_t hi = fetch();
    return uint16_t(lo | (hi << 8));
}

// ---------------------------------------------------------------- reset e interrupcoes

void Cpu::power_on() {
    st_ = CpuState{};
    st_.a = st_.x = st_.y = 0;
    st_.s = 0x00;
    st_.p = FLAG_I | FLAG_U | FLAG_B;
    reset();
}

void Cpu::reset() {
    st_.jammed = 0;
    read(st_.pc);
    read(st_.pc);
    read(0x0100 | st_.s); st_.s--;
    read(0x0100 | st_.s); st_.s--;
    read(0x0100 | st_.s); st_.s--;
    st_.p |= FLAG_I;
    const uint8_t lo = read(0xFFFC);
    const uint8_t hi = read(0xFFFD);
    st_.pc = uint16_t(lo | (hi << 8));
    st_.nmi_latched = 0;
    st_.poll_prev = 0;
}

void Cpu::interrupt(bool from_brk) {
    if (from_brk) {
        fetch(); // byte de preenchimento depois do BRK
    } else {
        read(st_.pc); // opcode buscado e descartado
        read(st_.pc);
    }
    push(uint8_t(st_.pc >> 8));
    push(uint8_t(st_.pc));
    // Um NMI detectado ate o ciclo que empilha PCL sequestra BRK e IRQ: o
    // vetor ja e o do NMI (P vai para a pilha com B do BRK).
    const bool nmi = st_.nmi_latched;
    push(uint8_t(st_.p | FLAG_U | (from_brk ? FLAG_B : 0)));
    if (nmi) st_.nmi_latched = 0;
    st_.p |= FLAG_I;
    const uint16_t vec = nmi ? 0xFFFA : 0xFFFE;
    const uint8_t lo = read(vec);
    const uint8_t hi = read(uint16_t(vec + 1));
    st_.pc = uint16_t(lo | (hi << 8));
    // A primeira instrucao do tratador sempre executa.
    st_.poll_prev = 0;
}

// ---------------------------------------------------------------- enderecamento

uint16_t Cpu::addr_zp() { return fetch(); }

uint16_t Cpu::addr_zpi(uint8_t idx) {
    const uint8_t z = fetch();
    read(z); // leitura falsa enquanto soma o indice
    return uint8_t(z + idx);
}

uint16_t Cpu::addr_abs() { return fetch16(); }

uint16_t Cpu::addr_absi_read(uint8_t idx) {
    const uint16_t base = fetch16();
    const uint16_t eff = uint16_t(base + idx);
    if ((base ^ eff) & 0xFF00) read(uint16_t((base & 0xFF00) | (eff & 0x00FF)));
    return eff;
}

uint16_t Cpu::addr_absi_write(uint8_t idx) {
    const uint16_t base = fetch16();
    const uint16_t eff = uint16_t(base + idx);
    read(uint16_t((base & 0xFF00) | (eff & 0x00FF)));
    return eff;
}

uint16_t Cpu::addr_indx() {
    uint8_t z = fetch();
    read(z);
    z = uint8_t(z + st_.x);
    const uint8_t lo = read(z);
    const uint8_t hi = read(uint8_t(z + 1));
    return uint16_t(lo | (hi << 8));
}

uint16_t Cpu::addr_indy_read() {
    const uint8_t z = fetch();
    const uint8_t lo = read(z);
    const uint8_t hi = read(uint8_t(z + 1));
    const uint16_t base = uint16_t(lo | (hi << 8));
    const uint16_t eff = uint16_t(base + st_.y);
    if ((base ^ eff) & 0xFF00) read(uint16_t((base & 0xFF00) | (eff & 0x00FF)));
    return eff;
}

uint16_t Cpu::addr_indy_write() {
    const uint8_t z = fetch();
    const uint8_t lo = read(z);
    const uint8_t hi = read(uint8_t(z + 1));
    const uint16_t base = uint16_t(lo | (hi << 8));
    const uint16_t eff = uint16_t(base + st_.y);
    read(uint16_t((base & 0xFF00) | (eff & 0x00FF)));
    return eff;
}

// ---------------------------------------------------------------- ALU

void Cpu::op_adc(uint8_t v) {
    const unsigned sum = unsigned(st_.a) + v + (st_.p & FLAG_C);
    set_flag(FLAG_V, (~(st_.a ^ v) & (st_.a ^ sum) & 0x80) != 0);
    set_flag(FLAG_C, sum > 0xFF);
    st_.a = uint8_t(sum);
    set_zn(st_.a);
}

void Cpu::op_cmp(uint8_t reg, uint8_t v) {
    set_flag(FLAG_C, reg >= v);
    set_zn(uint8_t(reg - v));
}

uint8_t Cpu::op_asl(uint8_t v) { set_flag(FLAG_C, v & 0x80); v = uint8_t(v << 1); set_zn(v); return v; }
uint8_t Cpu::op_lsr(uint8_t v) { set_flag(FLAG_C, v & 0x01); v >>= 1; set_zn(v); return v; }
uint8_t Cpu::op_rol(uint8_t v) {
    const uint8_t c = st_.p & FLAG_C;
    set_flag(FLAG_C, v & 0x80);
    v = uint8_t((v << 1) | c);
    set_zn(v);
    return v;
}
uint8_t Cpu::op_ror(uint8_t v) {
    const uint8_t c = (st_.p & FLAG_C) ? 0x80 : 0;
    set_flag(FLAG_C, v & 0x01);
    v = uint8_t((v >> 1) | c);
    set_zn(v);
    return v;
}

template <class F>
void Cpu::rmw_l(uint16_t addr, F fn) {
    uint8_t v = read(addr);
    write(addr, v); // escrita falsa do valor antigo
    v = fn(v);
    write(addr, v);
}

void Cpu::rmw(uint16_t addr, uint8_t (Cpu::*fn)(uint8_t)) {
    rmw_l(addr, [this, fn](uint8_t v) { return (this->*fn)(v); });
}

void Cpu::branch(bool cond) {
    const int8_t off = int8_t(fetch());
    if (!cond) return;
    const uint8_t poll_after_opcode = st_.poll_prev;
    read(st_.pc);
    const uint16_t target = uint16_t(st_.pc + off);
    if ((target ^ st_.pc) & 0xFF00) {
        read(uint16_t((st_.pc & 0xFF00) | (target & 0x00FF)));
        st_.pc = target;
    } else {
        st_.pc = target;
        // Desvio tomado sem cruzar pagina nao amostra interrupcao no ultimo ciclo.
        st_.poll_prev = poll_after_opcode;
    }
}

void Cpu::store_unstable(uint16_t base, uint8_t idx, uint8_t value) {
    const uint16_t eff = uint16_t(base + idx);
    const uint32_t dmas = bus_.dma_count();
    read(uint16_t((base & 0xFF00) | (eff & 0x00FF)));
    // Com uma DMA parando a CPU antes da escrita, o byte alto nao entra no AND.
    const uint8_t v = bus_.dma_count() != dmas ? value : uint8_t(value & ((base >> 8) + 1));
    uint16_t addr = eff;
    if ((base ^ eff) & 0xFF00) addr = uint16_t((v << 8) | (eff & 0x00FF));
    write(addr, v);
}

// ---------------------------------------------------------------- execucao

void Cpu::step() {
    if (st_.jammed) {
        read(0xFFFF);
        return;
    }
    if (st_.poll_prev) {
        interrupt(false);
        return;
    }

    const uint8_t opcode = fetch();
    const Op op = kOp[opcode];
    const Mode mode = kMode[opcode];

    auto operand = [&]() -> uint8_t {
        switch (mode) {
        case IMM: return fetch();
        case ZP:  return read(addr_zp());
        case ZPX: return read(addr_zpi(st_.x));
        case ZPY: return read(addr_zpi(st_.y));
        case ABS: return read(addr_abs());
        case ABX: return read(addr_absi_read(st_.x));
        case ABY: return read(addr_absi_read(st_.y));
        case IZX: return read(addr_indx());
        case IZY: return read(addr_indy_read());
        default:  return 0;
        }
    };
    auto waddr = [&]() -> uint16_t {
        switch (mode) {
        case ZP:  return addr_zp();
        case ZPX: return addr_zpi(st_.x);
        case ZPY: return addr_zpi(st_.y);
        case ABS: return addr_abs();
        case ABX: return addr_absi_write(st_.x);
        case ABY: return addr_absi_write(st_.y);
        case IZX: return addr_indx();
        case IZY: return addr_indy_write();
        default:  return 0;
        }
    };
    auto implied = [&]() { read(st_.pc); };
    auto shift = [&](uint8_t (Cpu::*fn)(uint8_t)) {
        if (mode == ACC) {
            implied();
            st_.a = (this->*fn)(st_.a);
        } else {
            rmw(waddr(), fn);
        }
    };

    switch (op) {
    // Leitura
    case LDA: st_.a = operand(); set_zn(st_.a); break;
    case LDX: st_.x = operand(); set_zn(st_.x); break;
    case LDY: st_.y = operand(); set_zn(st_.y); break;
    case LAX: st_.a = st_.x = operand(); set_zn(st_.a); break;
    case ORA: st_.a |= operand(); set_zn(st_.a); break;
    case AND: st_.a &= operand(); set_zn(st_.a); break;
    case EOR: st_.a ^= operand(); set_zn(st_.a); break;
    case ADC: op_adc(operand()); break;
    case SBC: op_sbc(operand()); break;
    case CMP: op_cmp(st_.a, operand()); break;
    case CPX: op_cmp(st_.x, operand()); break;
    case CPY: op_cmp(st_.y, operand()); break;
    case BIT: {
        const uint8_t v = operand();
        set_flag(FLAG_Z, (st_.a & v) == 0);
        st_.p = (st_.p & 0x3F) | (v & 0xC0);
        break;
    }
    case NOP:
        if (mode == IMP) implied();
        else operand();
        break;
    case LAS: {
        const uint8_t v = uint8_t(operand() & st_.s);
        st_.a = st_.x = st_.s = v;
        set_zn(v);
        break;
    }
    case ANC: st_.a &= operand(); set_zn(st_.a); set_flag(FLAG_C, st_.a & 0x80); break;
    case ALR: st_.a &= operand(); st_.a = op_lsr(st_.a); break;
    case ARR: {
        st_.a &= operand();
        st_.a = uint8_t((st_.a >> 1) | ((st_.p & FLAG_C) << 7));
        set_zn(st_.a);
        set_flag(FLAG_C, st_.a & 0x40);
        set_flag(FLAG_V, ((st_.a >> 6) ^ (st_.a >> 5)) & 1);
        break;
    }
    case AXS: {
        const uint8_t v = operand();
        const uint8_t ax = st_.a & st_.x;
        set_flag(FLAG_C, ax >= v);
        st_.x = uint8_t(ax - v);
        set_zn(st_.x);
        break;
    }
    case XAA: st_.a = uint8_t((st_.a | 0xFF) & st_.x & operand()); set_zn(st_.a); break;
    case LXA: st_.a = st_.x = uint8_t((st_.a | 0xFF) & operand()); set_zn(st_.a); break;

    // Escrita
    case STA: write(waddr(), st_.a); break;
    case STX: write(waddr(), st_.x); break;
    case STY: write(waddr(), st_.y); break;
    case SAX: write(waddr(), uint8_t(st_.a & st_.x)); break;
    case SHA:
        if (mode == IZY) {
            const uint8_t z = fetch();
            const uint8_t lo = read(z);
            const uint8_t hi = read(uint8_t(z + 1));
            store_unstable(uint16_t(lo | (hi << 8)), st_.y, uint8_t(st_.a & st_.x));
        } else {
            store_unstable(fetch16(), st_.y, uint8_t(st_.a & st_.x));
        }
        break;
    case SHX: store_unstable(fetch16(), st_.y, st_.x); break;
    case SHY: store_unstable(fetch16(), st_.x, st_.y); break;
    case TAS:
        st_.s = st_.a & st_.x;
        store_unstable(fetch16(), st_.y, st_.s);
        break;

    // Leitura-modificacao-escrita
    case ASL: shift(&Cpu::op_asl); break;
    case LSR: shift(&Cpu::op_lsr); break;
    case ROL: shift(&Cpu::op_rol); break;
    case ROR: shift(&Cpu::op_ror); break;
    case INC: rmw_l(waddr(), [this](uint8_t v) { v++; set_zn(v); return v; }); break;
    case DEC: rmw_l(waddr(), [this](uint8_t v) { v--; set_zn(v); return v; }); break;
    case SLO: rmw_l(waddr(), [this](uint8_t v) { v = op_asl(v); st_.a |= v; set_zn(st_.a); return v; }); break;
    case RLA: rmw_l(waddr(), [this](uint8_t v) { v = op_rol(v); st_.a &= v; set_zn(st_.a); return v; }); break;
    case SRE: rmw_l(waddr(), [this](uint8_t v) { v = op_lsr(v); st_.a ^= v; set_zn(st_.a); return v; }); break;
    case RRA: rmw_l(waddr(), [this](uint8_t v) { v = op_ror(v); op_adc(v); return v; }); break;
    case DCP: rmw_l(waddr(), [this](uint8_t v) { v--; op_cmp(st_.a, v); return v; }); break;
    case ISC: rmw_l(waddr(), [this](uint8_t v) { v++; op_sbc(v); return v; }); break;

    // Implicitos
    case CLC: implied(); st_.p &= ~FLAG_C; break;
    case SEC: implied(); st_.p |= FLAG_C; break;
    case CLI: implied(); st_.p &= ~FLAG_I; break;
    case SEI: implied(); st_.p |= FLAG_I; break;
    case CLV: implied(); st_.p &= ~FLAG_V; break;
    case CLD: implied(); st_.p &= ~FLAG_D; break;
    case SED: implied(); st_.p |= FLAG_D; break;
    case INX: implied(); st_.x++; set_zn(st_.x); break;
    case INY: implied(); st_.y++; set_zn(st_.y); break;
    case DEX: implied(); st_.x--; set_zn(st_.x); break;
    case DEY: implied(); st_.y--; set_zn(st_.y); break;
    case TAX: implied(); st_.x = st_.a; set_zn(st_.x); break;
    case TAY: implied(); st_.y = st_.a; set_zn(st_.y); break;
    case TXA: implied(); st_.a = st_.x; set_zn(st_.a); break;
    case TYA: implied(); st_.a = st_.y; set_zn(st_.a); break;
    case TSX: implied(); st_.x = st_.s; set_zn(st_.x); break;
    case TXS: implied(); st_.s = st_.x; break;

    // Pilha
    case PHA: implied(); push(st_.a); break;
    case PHP: implied(); push(uint8_t(st_.p | FLAG_B | FLAG_U)); break;
    case PLA: implied(); read(0x0100 | st_.s); st_.a = pull(); set_zn(st_.a); break;
    case PLP: implied(); read(0x0100 | st_.s); st_.p = uint8_t((pull() & ~FLAG_B) | FLAG_U); break;

    // Fluxo
    case JMP:
        if (mode == ABS) {
            st_.pc = fetch16();
        } else {
            const uint16_t ptr = fetch16();
            const uint8_t lo = read(ptr);
            const uint8_t hi = read(uint16_t((ptr & 0xFF00) | ((ptr + 1) & 0x00FF)));
            st_.pc = uint16_t(lo | (hi << 8));
        }
        break;
    case JSR: {
        const uint8_t lo = fetch();
        read(0x0100 | st_.s);
        push(uint8_t(st_.pc >> 8));
        push(uint8_t(st_.pc));
        const uint8_t hi = read(st_.pc);
        st_.pc = uint16_t(lo | (hi << 8));
        break;
    }
    case RTS: {
        implied();
        read(0x0100 | st_.s);
        const uint8_t lo = pull();
        const uint8_t hi = pull();
        st_.pc = uint16_t(lo | (hi << 8));
        read(st_.pc);
        st_.pc++;
        break;
    }
    case RTI: {
        implied();
        read(0x0100 | st_.s);
        st_.p = uint8_t((pull() & ~FLAG_B) | FLAG_U);
        const uint8_t lo = pull();
        const uint8_t hi = pull();
        st_.pc = uint16_t(lo | (hi << 8));
        break;
    }
    case BRK: interrupt(true); break;
    case BPL: branch(!(st_.p & FLAG_N)); break;
    case BMI: branch(st_.p & FLAG_N); break;
    case BVC: branch(!(st_.p & FLAG_V)); break;
    case BVS: branch(st_.p & FLAG_V); break;
    case BCC: branch(!(st_.p & FLAG_C)); break;
    case BCS: branch(st_.p & FLAG_C); break;
    case BNE: branch(!(st_.p & FLAG_Z)); break;
    case BEQ: branch(st_.p & FLAG_Z); break;

    case KIL:
        st_.jammed = 1;
        read(0xFFFF);
        break;
    }
}

} // namespace playtendo::vega
