#include "smp.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>

namespace playtendo::atlas {

namespace {

// ROM de boot propria (64 bytes em $FFC0), escrita para este projeto a
// partir do protocolo de transferencia documentado; nao e copia da ROM
// do console. Sequencia:
//   - pilha em $01EF, zera $01-$EF, poe $AA/$BB nas portas 0/1;
//   - espera a CPU escrever $CC na porta 0;
//   - bloco: endereco nas portas 2/3, porta 1 = 0 executa no endereco,
//     senao recebe bytes: a CPU poe o dado na porta 1 e o indice (0, 1, 2...)
//     na porta 0, e o SMP ecoa o indice. Um valor diferente do indice
//     esperado na porta 0 inicia o proximo bloco.
constexpr uint8_t kBootRom[64] = {
    0xCD, 0xEF,        // FFC0  mov x,#$EF
    0xBD,              // FFC2  mov sp,x
    0xE8, 0x00,        // FFC3  mov a,#$00
    0xC6,              // FFC5  mov (x),a
    0x1D,              // FFC6  dec x
    0xD0, 0xFC,        // FFC7  bne $FFC5
    0x8F, 0xAA, 0xF4,  // FFC9  mov $F4,#$AA
    0x8F, 0xBB, 0xF5,  // FFCC  mov $F5,#$BB
    0x78, 0xCC, 0xF4,  // FFCF  cmp $F4,#$CC
    0xD0, 0xFB,        // FFD2  bne $FFCF
    0xBA, 0xF6,        // FFD4  movw ya,$F6     ; inicio de bloco
    0xDA, 0x00,        // FFD6  movw $00,ya
    0xBA, 0xF4,        // FFD8  movw ya,$F4     ; A = sinal, Y = comando
    0xC4, 0xF4,        // FFDA  mov $F4,a       ; eco do sinal
    0x5D,              // FFDC  mov x,a         ; ultimo valor visto
    0xDD,              // FFDD  mov a,y
    0xF0, 0x19,        // FFDE  beq $FFF9       ; comando 0: executa
    0x8D, 0x00,        // FFE0  mov y,#$00
    0x3E, 0xF4,        // FFE2  cmp x,$F4       ; espera mudar
    0xF0, 0xFC,        // FFE4  beq $FFE2
    0x7E, 0xF4,        // FFE6  cmp y,$F4       ; indice esperado?
    0xD0, 0xEA,        // FFE8  bne $FFD4       ; nao: proximo bloco
    0xE4, 0xF5,        // FFEA  mov a,$F5
    0xD7, 0x00,        // FFEC  mov [$00]+y,a
    0xCB, 0xF4,        // FFEE  mov $F4,y       ; eco do indice
    0xDD,              // FFF0  mov a,y
    0x5D,              // FFF1  mov x,a
    0xFC,              // FFF2  inc y
    0xD0, 0xED,        // FFF3  bne $FFE2
    0xAB, 0x01,        // FFF5  inc $01
    0x2F, 0xE9,        // FFF7  bra $FFE2
    0xCD, 0x00,        // FFF9  mov x,#$00
    0x1F, 0x00, 0x00,  // FFFB  jmp [$0000+x]
    0xC0, 0xFF,        // FFFE  vetor de reset
};
static_assert(sizeof(kBootRom) == 64);

} // namespace

void Smp::power() {
    s = SmpState{};
    std::memset(ram, 0, sizeof ram);
    reset();
}

void Smp::reset() {
    s.pc = uint16_t(kBootRom[62] | (kBootRom[63] << 8));
    s.a = s.x = s.y = 0;
    s.sp = 0xEF;
    s.psw = 0x02;
    s.control = 0xB0;
    s.test = 0x0A;
    s.halted = 0;
    for (int i = 0; i < 3; ++i) s.timer_stage2[i] = s.timer_out[i] = 0;
    for (int i = 0; i < 4; ++i) s.port_out[i] = 0;
}

uint8_t Smp::peek(uint16_t addr) const {
    if (addr >= 0xFFC0 && (s.control & 0x80)) return kBootRom[addr - 0xFFC0];
    return ram[addr];
}

// Um ciclo: timers (0 e 1 a 8 kHz, 2 a 64 kHz) e o DSP.
void Smp::tick() {
    step_cycles_++;
    s.cycles++;
    s.divider++;
    auto timer = [&](int t) {
        if (!(s.control & (1 << t))) return;
        s.timer_stage2[t]++;
        if (s.timer_stage2[t] == s.timer_target[t]) {  // alvo 0 = 256 (o contador da a volta)
            s.timer_stage2[t] = 0;
            s.timer_out[t] = uint8_t((s.timer_out[t] + 1) & 0x0F);
        }
    };
    if ((s.divider & 15) == 0) timer(2);
    if ((s.divider & 127) == 0) {
        timer(0);
        timer(1);
    }
    bus_.dsp_clock();
}

uint8_t Smp::io_read(uint16_t addr) {
    switch (addr) {
    case 0xF0: case 0xF1: case 0xFA: case 0xFB: case 0xFC: return 0;  // so de escrita
    case 0xF2: return s.dsp_addr;
    case 0xF3: return bus_.dsp_read(s.dsp_addr & 0x7F);
    case 0xF4: case 0xF5: case 0xF6: case 0xF7: {
        const unsigned i = addr - 0xF4;
        return int32_t(s.port_in_time[i] - uint32_t(s.cycles)) > 0 ? s.port_in_old[i] : s.port_in[i];
    }
    case 0xF8: case 0xF9: return s.aux[addr - 0xF8];
    case 0xFD: case 0xFE: case 0xFF: {
        const uint8_t v = s.timer_out[addr - 0xFD];
        s.timer_out[addr - 0xFD] = 0;
        return v;
    }
    default: return ram[addr];
    }
}

void Smp::io_write(uint16_t addr, uint8_t v) {
    switch (addr) {
    case 0xF0: s.test = v; break;
    case 0xF1:
        for (int t = 0; t < 3; ++t) {
            if ((v & (1 << t)) && !(s.control & (1 << t))) {
                s.timer_stage2[t] = 0;
                s.timer_out[t] = 0;
            }
        }
        for (unsigned i = 0; i < 4; ++i) {
            if (v & (0x10 << (i >> 1))) s.port_in[i] = s.port_in_old[i] = 0;
        }
        s.control = v;
        break;
    case 0xF2: s.dsp_addr = v; break;
    case 0xF3: if (!(s.dsp_addr & 0x80)) bus_.dsp_write(s.dsp_addr, v); break;
    case 0xF4: case 0xF5: case 0xF6: case 0xF7:
        s.port_old[addr - 0xF4] = s.port_out[addr - 0xF4];
        s.port_out[addr - 0xF4] = v;
        s.port_time[addr - 0xF4] = uint32_t(s.cycles);
        break;
    case 0xF8: case 0xF9: s.aux[addr - 0xF8] = v; break;
    case 0xFA: case 0xFB: case 0xFC: s.timer_target[addr - 0xFA] = v; break;
    default: break;
    }
    ram[addr] = v;  // a escrita chega a RAM por baixo dos registradores
}

uint8_t Smp::rd(uint16_t addr) {
    tick();
    if ((addr & 0xFFF0) == 0x00F0) return io_read(addr);
    if (addr >= 0xFFC0 && (s.control & 0x80)) return kBootRom[addr - 0xFFC0];
    return ram[addr];
}

void Smp::wr(uint16_t addr, uint8_t v) {
    tick();
    if ((addr & 0xFFF0) == 0x00F0) return io_write(addr, v);
    ram[addr] = v;
}

// ---------------------------------------------------------------- ULA

uint8_t Smp::op_cmp(uint8_t a, uint8_t b) {
    const int r = a - b;
    s.psw = uint8_t((s.psw & ~C) | (r >= 0 ? C : 0));
    nz(uint8_t(r));
    return a;
}

uint8_t Smp::op_adc(uint8_t a, uint8_t b) {
    const int r = a + b + (s.psw & C);
    s.psw = uint8_t(s.psw & ~(C | H | V));
    if (r > 0xFF) s.psw |= C;
    if ((a ^ b ^ r) & 0x10) s.psw |= H;
    if (~(a ^ b) & (a ^ r) & 0x80) s.psw |= V;
    nz(uint8_t(r));
    return uint8_t(r);
}

// 0 OR, 1 AND, 2 EOR, 3 CMP, 4 ADC, 5 SBC
uint8_t Smp::alu(int op, uint8_t a, uint8_t b) {
    switch (op) {
    case 0: return op_or(a, b);
    case 1: return op_and(a, b);
    case 2: return op_eor(a, b);
    case 3: return op_cmp(a, b);
    case 4: return op_adc(a, b);
    default: return op_sbc(a, b);
    }
}

// 0 ASL, 1 ROL, 2 LSR, 3 ROR, 4 DEC, 5 INC
uint8_t Smp::shift(int op, uint8_t v) {
    unsigned r = v;
    switch (op) {
    case 0: s.psw = uint8_t((s.psw & ~C) | (v >> 7)); r = (v << 1) & 0xFF; break;
    case 1: r = ((v << 1) | (s.psw & C)) & 0xFF; s.psw = uint8_t((s.psw & ~C) | (v >> 7)); break;
    case 2: s.psw = uint8_t((s.psw & ~C) | (v & 1)); r = v >> 1; break;
    case 3: r = (v >> 1) | ((s.psw & C) << 7); s.psw = uint8_t((s.psw & ~C) | (v & 1)); break;
    case 4: r = (v - 1) & 0xFF; break;
    default: r = (v + 1) & 0xFF; break;
    }
    nz(uint8_t(r));
    return uint8_t(r);
}

void Smp::branch(bool cond) {
    const int8_t off = int8_t(fetch());
    if (!cond) return;
    io();
    io();
    s.pc = uint16_t(s.pc + off);
}

// ---------------------------------------------------------------- execucao

void Smp::cpu_write_port(unsigned i, uint8_t v, uint32_t now) {
    // Se o SMP ja passou da escrita anterior, o valor atual vira o antigo;
    // senao o antigo continua o de antes (duas escritas sem leitura no meio).
    if (int32_t(s.port_in_time[i] - uint32_t(s.cycles)) <= 0) s.port_in_old[i] = s.port_in[i];
    s.port_in[i] = v;
    s.port_in_time[i] = now;
}

namespace {

class NullBus final : public SmpBus {
public:
    uint8_t dsp_read(uint8_t) override { return 0; }
    void dsp_write(uint8_t, uint8_t) override {}
    void dsp_clock() override {}
};

// Ciclos maximos por opcode, medidos no proprio nucleo: cada opcode roda com
// memoria, flags, A e Y em valores que tomam e nao tomam cada desvio.
std::array<uint8_t, 256> measure_max_cycles() {
    std::array<uint8_t, 256> m{};
    NullBus bus;
    auto p = std::make_unique<Smp>(bus);
    for (unsigned op = 0; op < 256; ++op) {
        for (unsigned v = 0; v < 16; ++v) {
            p->power();
            std::memset(p->ram, (v & 1) ? 0xFF : 0x00, sizeof p->ram);
            p->s.control = 0;
            p->s.pc = 0x0200;
            p->ram[0x0200] = uint8_t(op);
            p->s.psw = (v & 2) ? 0xFF : 0x00;
            p->s.y = (v & 4) ? 2 : 1;
            p->s.a = (v & 8) ? 0xFF : 0x00;
            m[op] = uint8_t(std::max<unsigned>(m[op], p->step()));
        }
    }
    return m;
}

} // namespace

unsigned Smp::max_cycles() const {
    static const std::array<uint8_t, 256> table = measure_max_cycles();
    return s.halted ? 1 : table[peek(s.pc)];
}

unsigned Smp::step() {
    step_cycles_ = 0;
    if (s.halted) {
        io();
        return step_cycles_;
    }
    exec(fetch());
    return step_cycles_;
}

void Smp::exec(uint8_t op) {
    const uint8_t row = op >> 4, col = op & 0x0F;

    // ULA: OR AND EOR CMP ADC SBC nas colunas 4-9 das linhas $0-$B.
    if (row < 0xC && col >= 4 && col <= 9) {
        const int f = row >> 1;
        const bool odd = row & 1;
        if (!odd) {
            switch (col) {
            case 4: { const uint8_t d = fetch(); const uint8_t r = alu(f, s.a, rd(dp(d))); if (f != 3) s.a = r; return; }
            case 5: { const uint8_t lo = fetch(), hi = fetch(); const uint8_t m = rd(uint16_t(lo | (hi << 8))); const uint8_t r = alu(f, s.a, m); if (f != 3) s.a = r; return; }
            case 6: { io(); const uint8_t r = alu(f, s.a, rd(dp(s.x))); if (f != 3) s.a = r; return; }
            case 7: {
                const uint8_t d = fetch();
                io();
                const uint8_t lo = rd(dp(uint8_t(d + s.x))), hi = rd(dp(uint8_t(d + s.x + 1)));
                const uint8_t r = alu(f, s.a, rd(uint16_t(lo | (hi << 8))));
                if (f != 3) s.a = r;
                return;
            }
            case 8: { const uint8_t r = alu(f, s.a, fetch()); if (f != 3) s.a = r; return; }
            case 9: {
                const uint8_t src = fetch();
                const uint8_t b = rd(dp(src));
                const uint8_t dst = fetch();
                const uint8_t a = rd(dp(dst));
                const uint8_t r = alu(f, a, b);
                if (f != 3) wr(dp(dst), r);
                else io();
                return;
            }
            }
        } else {
            switch (col) {
            case 4: { const uint8_t d = fetch(); io(); const uint8_t r = alu(f, s.a, rd(dp(uint8_t(d + s.x)))); if (f != 3) s.a = r; return; }
            case 5: case 6: {
                const uint8_t lo = fetch(), hi = fetch();
                io();
                const uint16_t a = uint16_t((lo | (hi << 8)) + (col == 5 ? s.x : s.y));
                const uint8_t r = alu(f, s.a, rd(a));
                if (f != 3) s.a = r;
                return;
            }
            case 7: {
                const uint8_t d = fetch();
                const uint8_t lo = rd(dp(d)), hi = rd(dp(uint8_t(d + 1)));
                io();
                const uint8_t r = alu(f, s.a, rd(uint16_t((lo | (hi << 8)) + s.y)));
                if (f != 3) s.a = r;
                return;
            }
            case 8: {
                const uint8_t imm = fetch(), d = fetch();
                const uint8_t r = alu(f, rd(dp(d)), imm);
                if (f != 3) wr(dp(d), r);
                else io();
                return;
            }
            case 9: {
                io();
                const uint8_t b = rd(dp(s.y));
                const uint8_t a = rd(dp(s.x));
                const uint8_t r = alu(f, a, b);
                if (f != 3) wr(dp(s.x), r);
                else io();
                return;
            }
            }
        }
    }

    // Deslocamentos, INC e DEC: colunas B e C das linhas $0-$B.
    if (row < 0xC && (col == 0xB || col == 0xC)) {
        const int f = row >> 1;
        const bool odd = row & 1;
        if (col == 0xB) {
            const uint8_t d = fetch();
            if (odd) io();
            const uint16_t a = dp(odd ? uint8_t(d + s.x) : d);
            wr(a, shift(f, rd(a)));
        } else if (!odd) {
            const uint8_t lo = fetch(), hi = fetch();
            const uint16_t a = uint16_t(lo | (hi << 8));
            wr(a, shift(f, rd(a)));
        } else {
            io();
            s.a = shift(f, s.a);
        }
        return;
    }

    // SET1/CLR1 (coluna 2) e BBS/BBC (coluna 3), bit = linha / 2.
    if (col == 0x2) {
        const uint8_t d = fetch();
        const uint8_t bit = uint8_t(1 << (row >> 1));
        const uint8_t v = rd(dp(d));
        wr(dp(d), (row & 1) ? uint8_t(v & ~bit) : uint8_t(v | bit));
        return;
    }
    if (col == 0x3) {
        const uint8_t d = fetch();
        const uint8_t v = rd(dp(d));
        const int8_t off = int8_t(fetch());
        io();
        const bool set = v & (1 << (row >> 1));
        if ((row & 1) ? !set : set) {
            io();
            io();
            s.pc = uint16_t(s.pc + off);
        }
        return;
    }
    // TCALL n (coluna 1).
    if (col == 0x1) {
        io();
        push(uint8_t(s.pc >> 8));
        push(uint8_t(s.pc));
        io();
        const uint16_t vec = uint16_t(0xFFDE - 2 * row);
        const uint8_t lo = rd(vec), hi = rd(uint16_t(vec + 1));
        s.pc = uint16_t(lo | (hi << 8));
        return;
    }

    switch (op) {
    // ---- desvios
    case 0x10: branch(!(s.psw & N)); break;
    case 0x30: branch(s.psw & N); break;
    case 0x50: branch(!(s.psw & V)); break;
    case 0x70: branch(s.psw & V); break;
    case 0x90: branch(!(s.psw & C)); break;
    case 0xB0: branch(s.psw & C); break;
    case 0xD0: branch(!(s.psw & Z)); break;
    case 0xF0: branch(s.psw & Z); break;
    case 0x2F: branch(true); break;
    case 0x2E: {  // CBNE d,r
        const uint8_t d = fetch();
        const uint8_t v = rd(dp(d));
        const int8_t off = int8_t(fetch());
        io();
        if (v != s.a) { io(); io(); s.pc = uint16_t(s.pc + off); }
        break;
    }
    case 0xDE: {  // CBNE d+X,r
        const uint8_t d = fetch();
        io();
        const uint8_t v = rd(dp(uint8_t(d + s.x)));
        const int8_t off = int8_t(fetch());
        io();
        if (v != s.a) { io(); io(); s.pc = uint16_t(s.pc + off); }
        break;
    }
    case 0x6E: {  // DBNZ d,r
        const uint8_t d = fetch();
        const uint8_t v = uint8_t(rd(dp(d)) - 1);
        wr(dp(d), v);
        const int8_t off = int8_t(fetch());
        if (v) { io(); io(); s.pc = uint16_t(s.pc + off); }
        break;
    }
    case 0xFE: {  // DBNZ Y,r
        io();
        s.y--;
        const int8_t off = int8_t(fetch());
        io();
        if (s.y) { io(); io(); s.pc = uint16_t(s.pc + off); }
        break;
    }
    case 0x5F: { const uint8_t lo = fetch(), hi = fetch(); s.pc = uint16_t(lo | (hi << 8)); break; }
    case 0x1F: {
        const uint8_t lo = fetch(), hi = fetch();
        io();
        const uint16_t a = uint16_t((lo | (hi << 8)) + s.x);
        const uint8_t tl = rd(a), th = rd(uint16_t(a + 1));
        s.pc = uint16_t(tl | (th << 8));
        break;
    }
    case 0x3F: {
        const uint8_t lo = fetch(), hi = fetch();
        io();
        push(uint8_t(s.pc >> 8));
        push(uint8_t(s.pc));
        io();
        io();
        s.pc = uint16_t(lo | (hi << 8));
        break;
    }
    case 0x4F: {
        const uint8_t u = fetch();
        io();
        push(uint8_t(s.pc >> 8));
        push(uint8_t(s.pc));
        io();
        s.pc = uint16_t(0xFF00 | u);
        break;
    }
    case 0x6F: {
        io();
        const uint8_t lo = pull(), hi = pull();
        io();
        s.pc = uint16_t(lo | (hi << 8));
        break;
    }
    case 0x7F: {
        io();
        s.psw = pull();
        const uint8_t lo = pull(), hi = pull();
        io();
        s.pc = uint16_t(lo | (hi << 8));
        break;
    }
    case 0x0F: {
        io();
        push(uint8_t(s.pc >> 8));
        push(uint8_t(s.pc));
        push(s.psw);
        io();
        const uint8_t lo = rd(0xFFDE), hi = rd(0xFFDF);
        s.pc = uint16_t(lo | (hi << 8));
        s.psw = uint8_t((s.psw | B) & ~I);
        break;
    }

    // ---- pilha
    case 0x0D: io(); push(s.psw); io(); break;
    case 0x2D: io(); push(s.a); io(); break;
    case 0x4D: io(); push(s.x); io(); break;
    case 0x6D: io(); push(s.y); io(); break;
    case 0x8E: io(); io(); s.psw = pull(); break;
    case 0xAE: io(); io(); s.a = pull(); break;
    case 0xCE: io(); io(); s.x = pull(); break;
    case 0xEE: io(); io(); s.y = pull(); break;

    // ---- cargas
    case 0xE4: { const uint8_t d = fetch(); s.a = rd(dp(d)); nz(s.a); break; }
    case 0xE5: { const uint8_t lo = fetch(), hi = fetch(); s.a = rd(uint16_t(lo | (hi << 8))); nz(s.a); break; }
    case 0xE6: io(); s.a = rd(dp(s.x)); nz(s.a); break;
    case 0xE7: {
        const uint8_t d = fetch();
        io();
        const uint8_t lo = rd(dp(uint8_t(d + s.x))), hi = rd(dp(uint8_t(d + s.x + 1)));
        s.a = rd(uint16_t(lo | (hi << 8)));
        nz(s.a);
        break;
    }
    case 0xE8: s.a = fetch(); nz(s.a); break;
    case 0xF4: { const uint8_t d = fetch(); io(); s.a = rd(dp(uint8_t(d + s.x))); nz(s.a); break; }
    case 0xF5: case 0xF6: {
        const uint8_t lo = fetch(), hi = fetch();
        io();
        s.a = rd(uint16_t((lo | (hi << 8)) + (op == 0xF5 ? s.x : s.y)));
        nz(s.a);
        break;
    }
    case 0xF7: {
        const uint8_t d = fetch();
        const uint8_t lo = rd(dp(d)), hi = rd(dp(uint8_t(d + 1)));
        io();
        s.a = rd(uint16_t((lo | (hi << 8)) + s.y));
        nz(s.a);
        break;
    }
    case 0xBF: io(); s.a = rd(dp(s.x++)); io(); nz(s.a); break;
    case 0xF8: { const uint8_t d = fetch(); s.x = rd(dp(d)); nz(s.x); break; }
    case 0xF9: { const uint8_t d = fetch(); io(); s.x = rd(dp(uint8_t(d + s.y))); nz(s.x); break; }
    case 0xE9: { const uint8_t lo = fetch(), hi = fetch(); s.x = rd(uint16_t(lo | (hi << 8))); nz(s.x); break; }
    case 0xCD: s.x = fetch(); nz(s.x); break;
    case 0xEB: { const uint8_t d = fetch(); s.y = rd(dp(d)); nz(s.y); break; }
    case 0xFB: { const uint8_t d = fetch(); io(); s.y = rd(dp(uint8_t(d + s.x))); nz(s.y); break; }
    case 0xEC: { const uint8_t lo = fetch(), hi = fetch(); s.y = rd(uint16_t(lo | (hi << 8))); nz(s.y); break; }
    case 0x8D: s.y = fetch(); nz(s.y); break;

    // ---- gravacoes (a maioria le o destino antes de gravar)
    case 0xC4: { const uint8_t d = fetch(); rd(dp(d)); wr(dp(d), s.a); break; }
    case 0xC5: { const uint8_t lo = fetch(), hi = fetch(); const uint16_t a = uint16_t(lo | (hi << 8)); rd(a); wr(a, s.a); break; }
    case 0xC6: io(); rd(dp(s.x)); wr(dp(s.x), s.a); break;
    case 0xC7: {
        const uint8_t d = fetch();
        io();
        const uint8_t lo = rd(dp(uint8_t(d + s.x))), hi = rd(dp(uint8_t(d + s.x + 1)));
        const uint16_t a = uint16_t(lo | (hi << 8));
        rd(a);
        wr(a, s.a);
        break;
    }
    case 0xD4: { const uint8_t d = fetch(); io(); const uint16_t a = dp(uint8_t(d + s.x)); rd(a); wr(a, s.a); break; }
    case 0xD5: case 0xD6: {
        const uint8_t lo = fetch(), hi = fetch();
        io();
        const uint16_t a = uint16_t((lo | (hi << 8)) + (op == 0xD5 ? s.x : s.y));
        rd(a);
        wr(a, s.a);
        break;
    }
    case 0xD7: {
        const uint8_t d = fetch();
        const uint8_t lo = rd(dp(d)), hi = rd(dp(uint8_t(d + 1)));
        io();
        const uint16_t a = uint16_t((lo | (hi << 8)) + s.y);
        rd(a);
        wr(a, s.a);
        break;
    }
    case 0xAF: io(); wr(dp(s.x++), s.a); io(); break;
    case 0xD8: { const uint8_t d = fetch(); rd(dp(d)); wr(dp(d), s.x); break; }
    case 0xD9: { const uint8_t d = fetch(); io(); const uint16_t a = dp(uint8_t(d + s.y)); rd(a); wr(a, s.x); break; }
    case 0xC9: { const uint8_t lo = fetch(), hi = fetch(); const uint16_t a = uint16_t(lo | (hi << 8)); rd(a); wr(a, s.x); break; }
    case 0xCB: { const uint8_t d = fetch(); rd(dp(d)); wr(dp(d), s.y); break; }
    case 0xDB: { const uint8_t d = fetch(); io(); const uint16_t a = dp(uint8_t(d + s.x)); rd(a); wr(a, s.y); break; }
    case 0xCC: { const uint8_t lo = fetch(), hi = fetch(); const uint16_t a = uint16_t(lo | (hi << 8)); rd(a); wr(a, s.y); break; }
    case 0xFA: { const uint8_t src = fetch(); const uint8_t v = rd(dp(src)); const uint8_t d = fetch(); wr(dp(d), v); break; }
    case 0x8F: { const uint8_t imm = fetch(), d = fetch(); rd(dp(d)); wr(dp(d), imm); break; }

    // ---- registradores
    case 0x7D: io(); s.a = s.x; nz(s.a); break;
    case 0xDD: io(); s.a = s.y; nz(s.a); break;
    case 0x5D: io(); s.x = s.a; nz(s.x); break;
    case 0xFD: io(); s.y = s.a; nz(s.y); break;
    case 0x9D: io(); s.x = s.sp; nz(s.x); break;
    case 0xBD: io(); s.sp = s.x; break;
    case 0x1D: io(); s.x--; nz(s.x); break;
    case 0x3D: io(); s.x++; nz(s.x); break;
    case 0xDC: io(); s.y--; nz(s.y); break;
    case 0xFC: io(); s.y++; nz(s.y); break;
    case 0xC8: op_cmp(s.x, fetch()); break;
    case 0x3E: { const uint8_t d = fetch(); op_cmp(s.x, rd(dp(d))); break; }
    case 0x1E: { const uint8_t lo = fetch(), hi = fetch(); op_cmp(s.x, rd(uint16_t(lo | (hi << 8)))); break; }
    case 0xAD: op_cmp(s.y, fetch()); break;
    case 0x7E: { const uint8_t d = fetch(); op_cmp(s.y, rd(dp(d))); break; }
    case 0x5E: { const uint8_t lo = fetch(), hi = fetch(); op_cmp(s.y, rd(uint16_t(lo | (hi << 8)))); break; }

    // ---- 16 bits
    case 0xBA: {  // MOVW YA,d
        const uint8_t d = fetch();
        s.a = rd(dp(d));
        io();
        s.y = rd(dp(uint8_t(d + 1)));
        s.psw = uint8_t((s.psw & ~(N | Z)) | (s.y & N) | ((s.a | s.y) ? 0 : Z));
        break;
    }
    case 0xDA: {  // MOVW d,YA
        const uint8_t d = fetch();
        rd(dp(d));
        wr(dp(d), s.a);
        wr(dp(uint8_t(d + 1)), s.y);
        break;
    }
    case 0x1A: case 0x3A: {  // DECW / INCW
        const uint8_t d = fetch();
        const uint8_t lo = rd(dp(d));
        uint16_t w = uint16_t(lo | 0);
        const uint16_t r0 = uint16_t(op == 0x3A ? lo + 1 : lo - 1);
        wr(dp(d), uint8_t(r0));
        const uint8_t hi = rd(dp(uint8_t(d + 1)));
        w = uint16_t(lo | (hi << 8));
        w = uint16_t(op == 0x3A ? w + 1 : w - 1);
        wr(dp(uint8_t(d + 1)), uint8_t(w >> 8));
        s.psw = uint8_t((s.psw & ~(N | Z)) | ((w >> 8) & N) | (w ? 0 : Z));
        break;
    }
    case 0x7A: case 0x9A: case 0x5A: {  // ADDW / SUBW / CMPW
        const uint8_t d = fetch();
        const uint8_t lo = rd(dp(d));
        if (op != 0x5A) io();
        const uint8_t hi = rd(dp(uint8_t(d + 1)));
        const uint32_t ya = uint32_t(s.y << 8 | s.a), w = uint32_t(lo | (hi << 8));
        if (op == 0x5A) {
            const uint32_t r = (ya - w) & 0xFFFF;
            s.psw = uint8_t((s.psw & ~(N | Z | C)) | (ya >= w ? C : 0) | ((r >> 8) & N) | (r ? 0 : Z));
            break;
        }
        uint32_t r;
        s.psw = uint8_t(s.psw & ~(N | Z | C | V | H));
        if (op == 0x7A) {
            r = ya + w;
            if (r > 0xFFFF) s.psw |= C;
            if ((ya ^ w ^ r) & 0x1000) s.psw |= H;
            if (~(ya ^ w) & (ya ^ r) & 0x8000) s.psw |= V;
        } else {
            r = ya - w;
            if (ya >= w) s.psw |= C;
            if (!((ya ^ w ^ r) & 0x1000)) s.psw |= H;
            if ((ya ^ w) & (ya ^ r) & 0x8000) s.psw |= V;
        }
        r &= 0xFFFF;
        if (r & 0x8000) s.psw |= N;
        if (!r) s.psw |= Z;
        s.a = uint8_t(r);
        s.y = uint8_t(r >> 8);
        break;
    }
    case 0xCF: {  // MUL YA
        for (int i = 0; i < 8; ++i) io();
        const uint16_t r = uint16_t(s.y * s.a);
        s.a = uint8_t(r);
        s.y = uint8_t(r >> 8);
        nz(s.y);
        break;
    }
    case 0x9E: {  // DIV YA,X
        for (int i = 0; i < 11; ++i) io();
        const unsigned ya = unsigned(s.y << 8 | s.a), x = s.x;
        s.psw = uint8_t(s.psw & ~(V | H));
        if ((s.y & 15) >= (x & 15)) s.psw |= H;
        if (s.y >= x) s.psw |= V;
        if (s.y < (x << 1)) {
            s.a = uint8_t(ya / x);
            s.y = uint8_t(ya % x);
        } else {
            s.a = uint8_t(255 - (ya - (x << 9)) / (256 - x));
            s.y = uint8_t(x + (ya - (x << 9)) % (256 - x));
        }
        nz(s.a);
        break;
    }
    case 0x9F: io(); io(); io(); io(); s.a = uint8_t((s.a >> 4) | (s.a << 4)); nz(s.a); break;
    case 0xDF: {  // DAA
        io();
        io();
        if ((s.psw & C) || s.a > 0x99) { s.a = uint8_t(s.a + 0x60); s.psw |= C; }
        if ((s.psw & H) || (s.a & 15) > 9) s.a = uint8_t(s.a + 6);
        nz(s.a);
        break;
    }
    case 0xBE: {  // DAS
        io();
        io();
        if (!(s.psw & C) || s.a > 0x99) { s.a = uint8_t(s.a - 0x60); s.psw &= uint8_t(~C); }
        if (!(s.psw & H) || (s.a & 15) > 9) s.a = uint8_t(s.a - 6);
        nz(s.a);
        break;
    }

    // ---- bits
    case 0x0E: case 0x4E: {  // TSET1 / TCLR1
        const uint8_t lo = fetch(), hi = fetch();
        const uint16_t a = uint16_t(lo | (hi << 8));
        const uint8_t v = rd(a);
        nz(uint8_t(s.a - v));
        rd(a);
        wr(a, op == 0x0E ? uint8_t(v | s.a) : uint8_t(v & ~s.a));
        break;
    }
    case 0x0A: case 0x2A: case 0x4A: case 0x6A: case 0x8A: case 0xAA: case 0xCA: case 0xEA: {
        const uint8_t lo = fetch(), hi = fetch();
        const uint16_t w = uint16_t(lo | (hi << 8));
        const uint16_t a = w & 0x1FFF;
        const uint8_t bit = uint8_t(w >> 13);
        const uint8_t v = rd(a);
        const bool m = (v >> bit) & 1;
        const bool c = s.psw & C;
        switch (op) {
        case 0x0A: io(); if (m) s.psw |= C; break;                   // OR1 C,m.b
        case 0x2A: io(); if (!m) s.psw |= C; break;                  // OR1 C,/m.b
        case 0x4A: if (!m) s.psw &= uint8_t(~C); break;              // AND1 C,m.b
        case 0x6A: if (m) s.psw &= uint8_t(~C); break;               // AND1 C,/m.b
        case 0x8A: io(); if (m) s.psw ^= C; break;                   // EOR1 C,m.b
        case 0xAA: s.psw = uint8_t((s.psw & ~C) | (m ? C : 0)); break;  // MOV1 C,m.b
        case 0xCA: io(); wr(a, uint8_t((v & ~(1 << bit)) | (c ? (1 << bit) : 0))); break;  // MOV1 m.b,C
        case 0xEA: wr(a, uint8_t(v ^ (1 << bit))); break;            // NOT1 m.b
        }
        break;
    }

    // ---- flags e diversos
    case 0x00: io(); break;
    case 0x20: io(); s.psw &= uint8_t(~P); break;
    case 0x40: io(); s.psw |= P; break;
    case 0x60: io(); s.psw &= uint8_t(~C); break;
    case 0x80: io(); s.psw |= C; break;
    case 0xA0: io(); io(); s.psw |= I; break;
    case 0xC0: io(); io(); s.psw &= uint8_t(~I); break;
    case 0xE0: io(); s.psw &= uint8_t(~(V | H)); break;
    case 0xED: io(); io(); s.psw ^= C; break;
    case 0xEF: case 0xFF: io(); io(); s.halted = 1; break;
    default: break;
    }
}

} // namespace playtendo::atlas
