#include "gsu.hpp"

#include <cstring>

#include "cart.hpp"

namespace playtendo::atlas {

void Gsu::power(uint8_t version) {
    version_ = version;
    s = GsuState{};
    std::memset(cache, 0, sizeof(cache));
}

void Gsu::run(uint64_t target) {
    while (s.clock < target) {
        if (!(s.sfr & kGo)) {
            s.clock = target;
            break;
        }
        step();
    }
}

// ---------------------------------------------------------------- memoria

// Lado GSU: 00-3F e LoROM (0000-7FFF espelha 8000-FFFF), 40-5F e HiROM,
// 70-71 e a RAM do cartucho.
uint8_t Gsu::bus_read(uint8_t bank, uint16_t addr) const {
    if (bank < 0x40) return rom_[mirror_address((uint32_t(bank) << 15) | (addr & 0x7FFF), uint32_t(rom_.size()))];
    if (bank < 0x60) return rom_[mirror_address((uint32_t(bank & 0x1F) << 16) | addr, uint32_t(rom_.size()))];
    if (bank == 0x70 || bank == 0x71) {
        if (ram_.empty()) return 0;
        return ram_[ram_offset((uint32_t(bank & 1) << 16) | addr)];
    }
    return 0;
}

uint32_t Gsu::ram_offset(uint32_t addr) const { return addr % uint32_t(ram_.size()); }

uint8_t Gsu::ram_read(uint16_t addr) const {
    if (ram_.empty()) return 0;
    return ram_[ram_offset((uint32_t(s.rambr & 1) << 16) | addr)];
}

void Gsu::ram_write(uint16_t addr, uint8_t v) {
    if (ram_.empty()) return;
    ram_[ram_offset((uint32_t(s.rambr & 1) << 16) | addr)] = v;
}

// Busca de opcode. Dentro da janela de 512 bytes a partir de CBR o codigo
// vem do cache (1 ciclo); uma linha ausente e carregada inteira da memoria.
uint8_t Gsu::fetch() {
    const uint16_t pc = s.r[15];
    if (uint16_t(pc - s.cbr) < 0x200) {
        const unsigned idx = pc & 0x1FF, line = idx >> 4;
        if (!(s.cache_valid & (1u << line))) {
            const uint16_t base = uint16_t(pc & 0xFFF0);
            for (unsigned i = 0; i < 16; ++i) cache[(idx & 0x1F0) + i] = bus_read(s.pbr, uint16_t(base + i));
            s.cache_valid |= 1u << line;
            tick(mem_cycles());
        }
        tick(1);
        return cache[idx];
    }
    tick(mem_cycles());
    return bus_read(s.pbr, pc);
}

// O pipeline guarda o byte seguinte ao opcode em execucao. Um operando sai
// do pipeline e o pipeline busca o proximo byte.
uint8_t Gsu::imm() {
    s.r[15]++;
    const uint8_t v = s.pipe;
    s.pipe = fetch();
    return v;
}

// ---------------------------------------------------------------- execucao

void Gsu::step() {
    const uint8_t op = s.pipe;
    s.r15_written = 0;
    s.pipe = fetch();
    exec(op);
    if (!s.r15_written) s.r[15]++;
}

void Gsu::reset_prefix() {
    s.sfr &= uint16_t(~(kAlt1 | kAlt2 | kB));
    s.sreg = s.dreg = 0;
}

// Escrever R15 e um salto (o byte ja no pipeline executa antes); escrever
// R14 dispara a leitura do byte de ROM em [ROMBR:R14].
void Gsu::set_reg(unsigned n, uint16_t v) {
    s.r[n] = v;
    if (n == 15) s.r15_written = 1;
    else if (n == 14) {
        s.rombuf = bus_read(s.rombr, v);
        tick(mem_cycles());
    }
}

void Gsu::flags_sz(uint16_t v) {
    s.sfr = uint16_t((s.sfr & ~(kS | kZ)) | ((v & 0x8000) ? kS : 0) | (v ? 0 : kZ));
}

void Gsu::branch(bool cond) {
    const int8_t d = int8_t(imm());
    if (cond) set_reg(15, uint16_t(s.r[15] + d));
}

// COLOR e GETC: com POR bit 2 o nibble alto da fonte vai para o nibble
// baixo; com POR bit 3 o nibble alto do registrador de cor fica congelado.
uint8_t Gsu::color_rule(uint8_t src) const {
    if (s.por & 0x04) return uint8_t((s.colr & 0xF0) | (src >> 4));
    if (s.por & 0x08) return uint8_t((s.colr & 0xF0) | (src & 0x0F));
    return src;
}

unsigned Gsu::bpp() const {
    switch (s.scmr & 3) {
    case 0: return 2;
    case 3: return 8;
    default: return 4;
    }
}

// Endereco da linha do tile que contem o pixel. Nas alturas 128, 160 e 192
// os tiles correm em colunas; no modo OBJ a tela de 256x256 e dividida em
// quatro blocos de 16x16 tiles.
uint32_t Gsu::pixel_addr(uint8_t x, uint8_t y) const {
    unsigned ht = ((s.scmr >> 2) & 1) | ((s.scmr >> 4) & 2);
    if (s.por & 0x10) ht = 3;
    uint32_t tile;
    switch (ht) {
    case 0: tile = (x >> 3) * 16u + (y >> 3); break;
    case 1: tile = (x >> 3) * 20u + (y >> 3); break;
    case 2: tile = (x >> 3) * 24u + (y >> 3); break;
    default: tile = ((y >> 7) << 9) + ((x >> 7) << 8) + (((y >> 3) & 15u) << 4) + ((x >> 3) & 15u); break;
    }
    return uint32_t(s.scbr) * 0x400 + tile * 8 * bpp() + (y & 7u) * 2;
}

// PLOT grava direto na RAM: o resultado final e o mesmo dos dois caches de
// pixel do chip, que so agrupam as escritas. A cor 0 e transparente quando
// POR bit 0 esta em 0; o dither escolhe o nibble alto em pixels alternados.
void Gsu::plot() {
    const uint8_t x = uint8_t(s.r[1]), y = uint8_t(s.r[2]);
    const unsigned n = bpp();
    uint8_t c = s.colr;
    if ((s.por & 0x02) && n != 8) c = uint8_t(((x ^ y) & 1) ? (c >> 4) : (c & 0x0F));
    bool draw = true;
    if (!(s.por & 0x01)) {
        if (n == 2) draw = c & 3;
        else if (n == 4) draw = c & 15;
        else draw = (s.por & 0x08) ? (c & 15) : c;
    }
    if (draw && !ram_.empty()) {
        const uint32_t base = pixel_addr(x, y);
        const uint8_t bit = uint8_t(0x80 >> (x & 7));
        for (unsigned p = 0; p < n; ++p) {
            uint8_t& b = ram_[ram_offset(base + (p >> 1) * 16 + (p & 1))];
            b = uint8_t((c >> p) & 1 ? (b | bit) : (b & ~bit));
        }
    }
    tick(n * mem_cycles() / 4 + 1);
    s.r[1]++;
}

uint8_t Gsu::rpix() {
    const uint8_t x = uint8_t(s.r[1]), y = uint8_t(s.r[2]);
    const unsigned n = bpp();
    if (ram_.empty()) return 0;
    const uint32_t base = pixel_addr(x, y);
    const unsigned sh = 7 - (x & 7);
    uint8_t c = 0;
    for (unsigned p = 0; p < n; ++p) c = uint8_t(c | (((ram_[ram_offset(base + (p >> 1) * 16 + (p & 1))] >> sh) & 1) << p));
    tick(n * mem_cycles());
    return c;
}

void Gsu::exec(uint8_t op) {
    const unsigned alt = (s.sfr >> 8) & 3;
    const unsigned n = op & 15;
    const bool fast_mul = s.cfgr & 0x20;
    switch (op >> 4) {
    case 0x0:
        switch (op) {
        case 0x00:  // STOP
            s.sfr = uint16_t((s.sfr & ~kGo) | kIrq);
            break;
        case 0x01: break;  // NOP
        case 0x02:  // CACHE
            if (s.cbr != (s.r[15] & 0xFFF0)) {
                s.cbr = uint16_t(s.r[15] & 0xFFF0);
                flush_cache();
            }
            break;
        case 0x03: {  // LSR
            const uint16_t v = sr(), r = uint16_t(v >> 1);
            s.sfr = uint16_t((s.sfr & ~kCy) | ((v & 1) ? kCy : 0));
            set_dr(r);
            flags_sz(r);
            break;
        }
        case 0x04: {  // ROL
            const uint16_t v = sr(), r = uint16_t((v << 1) | ((s.sfr & kCy) ? 1 : 0));
            s.sfr = uint16_t((s.sfr & ~kCy) | ((v & 0x8000) ? kCy : 0));
            set_dr(r);
            flags_sz(r);
            break;
        }
        // Os desvios nao consomem os prefixos.
        case 0x05: branch(true); return;
        case 0x06: branch(!(s.sfr & kS) == !(s.sfr & kOv)); return;
        case 0x07: branch(!(s.sfr & kS) != !(s.sfr & kOv)); return;
        case 0x08: branch(!(s.sfr & kZ)); return;
        case 0x09: branch(s.sfr & kZ); return;
        case 0x0A: branch(!(s.sfr & kS)); return;
        case 0x0B: branch(s.sfr & kS); return;
        case 0x0C: branch(!(s.sfr & kCy)); return;
        case 0x0D: branch(s.sfr & kCy); return;
        case 0x0E: branch(!(s.sfr & kOv)); return;
        case 0x0F: branch(s.sfr & kOv); return;
        }
        break;
    case 0x1:  // TO Rn, ou MOVE Rn,Rs depois de WITH
        if (s.sfr & kB) {
            set_reg(n, sr());
            break;
        }
        s.dreg = uint8_t(n);
        return;
    case 0x2:  // WITH Rn
        s.sreg = s.dreg = uint8_t(n);
        s.sfr |= kB;
        return;
    case 0x3:
        if (n < 12) {  // STW (Rn) / STB (Rn)
            const uint16_t a = s.r[n];
            s.ramaddr = a;
            ram_write(a, uint8_t(sr()));
            if (!(alt & 1)) ram_write(a ^ 1, uint8_t(sr() >> 8));
            tick(mem_cycles());
            break;
        }
        if (op == 0x3C) {  // LOOP
            s.r[12]--;
            flags_sz(s.r[12]);
            if (s.r[12]) set_reg(15, s.r[13]);
            break;
        }
        // ALT1, ALT2, ALT3: preservam FROM/TO/WITH.
        s.sfr = uint16_t((s.sfr & ~(kAlt1 | kAlt2)) | (op == 0x3D ? kAlt1 : op == 0x3E ? kAlt2 : (kAlt1 | kAlt2)));
        return;
    case 0x4:
        if (n < 12) {  // LDW (Rn) / LDB (Rn)
            const uint16_t a = s.r[n];
            s.ramaddr = a;
            uint16_t v = ram_read(a);
            if (!(alt & 1)) v = uint16_t(v | (ram_read(a ^ 1) << 8));
            tick(mem_cycles() * ((alt & 1) ? 1 : 2));
            set_dr(v);
            break;
        }
        switch (op) {
        case 0x4C:
            if (alt & 1) {  // RPIX
                const uint8_t c = rpix();
                set_dr(c);
                flags_sz(c);
            } else {
                plot();
            }
            break;
        case 0x4D: {  // SWAP
            const uint16_t r = uint16_t((sr() >> 8) | (sr() << 8));
            set_dr(r);
            flags_sz(r);
            break;
        }
        case 0x4E:
            if (alt & 1) s.por = uint8_t(sr() & 0x1F);  // CMODE
            else s.colr = color_rule(uint8_t(sr()));     // COLOR
            break;
        case 0x4F: {  // NOT
            const uint16_t r = uint16_t(~sr());
            set_dr(r);
            flags_sz(r);
            break;
        }
        }
        break;
    case 0x5: {  // ADD/ADC, registrador ou imediato
        const uint32_t a = sr(), b = (alt & 2) ? n : s.r[n];
        const uint32_t c = (alt & 1) && (s.sfr & kCy) ? 1 : 0;
        const uint32_t r = a + b + c;
        s.sfr = uint16_t((s.sfr & ~(kCy | kOv)) | (r > 0xFFFF ? kCy : 0) | ((~(a ^ b) & (b ^ r) & 0x8000) ? kOv : 0));
        set_dr(uint16_t(r));
        flags_sz(uint16_t(r));
        break;
    }
    case 0x6: {  // SUB, SBC, SUB #n, CMP
        const int32_t a = sr(), b = (alt == 2) ? int32_t(n) : int32_t(s.r[n]);
        const int32_t c = (alt == 1 && !(s.sfr & kCy)) ? 1 : 0;
        const int32_t r = a - b - c;
        s.sfr = uint16_t((s.sfr & ~(kCy | kOv)) | (r >= 0 ? kCy : 0) | (((a ^ b) & (a ^ r) & 0x8000) ? kOv : 0));
        if (alt != 3) set_dr(uint16_t(r));
        flags_sz(uint16_t(r));
        break;
    }
    case 0x7:
        if (op == 0x70) {  // MERGE: bytes altos de R7 e R8
            const uint16_t r = uint16_t((s.r[7] & 0xFF00) | (s.r[8] >> 8));
            set_dr(r);
            s.sfr = uint16_t(s.sfr & ~(kS | kOv | kCy | kZ));
            if (r & 0x8080) s.sfr |= kS;
            if (r & 0xC0C0) s.sfr |= kOv;
            if (r & 0xE0E0) s.sfr |= kCy;
            if (r & 0xF0F0) s.sfr |= kZ;
        } else {  // AND, BIC, AND #n, BIC #n
            const uint16_t b = (alt & 2) ? uint16_t(n) : s.r[n];
            const uint16_t r = (alt & 1) ? uint16_t(sr() & ~b) : uint16_t(sr() & b);
            set_dr(r);
            flags_sz(r);
        }
        break;
    case 0x8: {  // MULT, UMULT (8x8), registrador ou imediato
        const uint16_t b = (alt & 2) ? uint16_t(n) : s.r[n];
        const uint16_t r = (alt & 1) ? uint16_t(uint8_t(sr()) * uint8_t(b)) : uint16_t(int8_t(sr()) * int8_t(b));
        set_dr(r);
        flags_sz(r);
        if (!fast_mul) tick(1);
        break;
    }
    case 0x9:
        switch (op) {
        case 0x90:  // SBK
            ram_write(s.ramaddr, uint8_t(sr()));
            ram_write(s.ramaddr ^ 1, uint8_t(sr() >> 8));
            tick(mem_cycles());
            break;
        case 0x91: case 0x92: case 0x93: case 0x94:  // LINK #n
            s.r[11] = uint16_t(s.r[15] + n);
            break;
        case 0x95: {  // SEX
            const uint16_t r = uint16_t(int16_t(int8_t(sr())));
            set_dr(r);
            flags_sz(r);
            break;
        }
        case 0x96: {  // ASR / DIV2
            const uint16_t v = sr();
            uint16_t r = uint16_t(int16_t(v) >> 1);
            if ((alt & 1) && v == 0xFFFF) r = 0;
            s.sfr = uint16_t((s.sfr & ~kCy) | ((v & 1) ? kCy : 0));
            set_dr(r);
            flags_sz(r);
            break;
        }
        case 0x97: {  // ROR
            const uint16_t v = sr(), r = uint16_t((v >> 1) | ((s.sfr & kCy) ? 0x8000 : 0));
            s.sfr = uint16_t((s.sfr & ~kCy) | ((v & 1) ? kCy : 0));
            set_dr(r);
            flags_sz(r);
            break;
        }
        case 0x9E: {  // LOB
            const uint16_t r = uint16_t(sr() & 0xFF);
            set_dr(r);
            s.sfr = uint16_t((s.sfr & ~(kS | kZ)) | ((r & 0x80) ? kS : 0) | (r ? 0 : kZ));
            break;
        }
        case 0x9F: {  // FMULT / LMULT: 16x16 com sinal
            const int32_t p = int32_t(int16_t(sr())) * int16_t(s.r[6]);
            if (alt & 1) s.r[4] = uint16_t(p);
            const uint16_t r = uint16_t(uint32_t(p) >> 16);
            set_dr(r);
            s.sfr = uint16_t((s.sfr & ~kCy) | ((p & 0x8000) ? kCy : 0));
            flags_sz(r);
            tick((fast_mul ? 3u : 7u) + (alt & 1));
            break;
        }
        default:  // JMP Rn / LJMP Rn (98-9D)
            if (alt & 1) {
                s.pbr = uint8_t(s.r[n] & 0x7F);
                set_reg(15, sr());
                s.cbr = uint16_t(s.r[15] & 0xFFF0);
                flush_cache();
            } else {
                set_reg(15, s.r[n]);
            }
            break;
        }
        break;
    case 0xA: {  // IBT Rn,#pp / LMS Rn,(kk) / SMS (kk),Rn
        const uint8_t k = imm();
        if (alt == 2) {
            const uint16_t a = uint16_t(k << 1);
            s.ramaddr = a;
            ram_write(a, uint8_t(s.r[n]));
            ram_write(a ^ 1, uint8_t(s.r[n] >> 8));
            tick(mem_cycles());
        } else if (alt & 1) {
            const uint16_t a = uint16_t(k << 1);
            s.ramaddr = a;
            tick(mem_cycles() * 2);
            set_reg(n, uint16_t(ram_read(a) | (ram_read(a ^ 1) << 8)));
        } else {
            set_reg(n, uint16_t(int16_t(int8_t(k))));
        }
        break;
    }
    case 0xB:  // FROM Rn, ou MOVES Rd,Rn depois de WITH
        if (s.sfr & kB) {
            const uint16_t v = s.r[n];
            set_dr(v);
            s.sfr = uint16_t((s.sfr & ~kOv) | ((v & 0x80) ? kOv : 0));
            flags_sz(v);
            break;
        }
        s.sreg = uint8_t(n);
        return;
    case 0xC:
        if (op == 0xC0) {  // HIB
            const uint16_t r = uint16_t(sr() >> 8);
            set_dr(r);
            s.sfr = uint16_t((s.sfr & ~(kS | kZ)) | ((r & 0x80) ? kS : 0) | (r ? 0 : kZ));
        } else {  // OR, XOR, OR #n, XOR #n
            const uint16_t b = (alt & 2) ? uint16_t(n) : s.r[n];
            const uint16_t r = (alt & 1) ? uint16_t(sr() ^ b) : uint16_t(sr() | b);
            set_dr(r);
            flags_sz(r);
        }
        break;
    case 0xD:
        if (n < 15) {  // INC Rn
            set_reg(n, uint16_t(s.r[n] + 1));
            flags_sz(s.r[n]);
        } else if (alt == 2) {  // RAMB
            s.rambr = uint8_t(sr() & 1);
        } else if (alt == 3) {  // ROMB
            s.rombr = uint8_t(sr() & 0x7F);
        } else {  // GETC
            s.colr = color_rule(s.rombuf);
        }
        break;
    case 0xE:
        if (n < 15) {  // DEC Rn
            set_reg(n, uint16_t(s.r[n] - 1));
            flags_sz(s.r[n]);
        } else {  // GETB, GETBH, GETBL, GETBS
            uint16_t v;
            switch (alt) {
            case 0: v = s.rombuf; break;
            case 1: v = uint16_t((s.rombuf << 8) | (sr() & 0xFF)); break;
            case 2: v = uint16_t((sr() & 0xFF00) | s.rombuf); break;
            default: v = uint16_t(int16_t(int8_t(s.rombuf))); break;
            }
            set_dr(v);
        }
        break;
    case 0xF: {  // IWT Rn,#xx / LM Rn,(xx) / SM (xx),Rn
        const uint8_t lo = imm();
        const uint8_t hi = imm();
        const uint16_t w = uint16_t(lo | (hi << 8));
        if (alt == 2) {
            s.ramaddr = w;
            ram_write(w, uint8_t(s.r[n]));
            ram_write(w ^ 1, uint8_t(s.r[n] >> 8));
            tick(mem_cycles());
        } else if (alt & 1) {
            s.ramaddr = w;
            tick(mem_cycles() * 2);
            set_reg(n, uint16_t(ram_read(w) | (ram_read(w ^ 1) << 8)));
        } else {
            set_reg(n, w);
        }
        break;
    }
    }
    reset_prefix();
}

// ---------------------------------------------------------------- lado SNES

namespace {
// Com a GSU dona da ROM, a CPU principal le valores fixos que apontam os
// vetores para a RAM de trabalho: 0100 em geral, 0104 (COP), 0108 (NMI) e
// 010C (IRQ).
uint8_t rom_locked_value(uint32_t addr) {
    const unsigned nib = addr & 15;
    if (nib & 1) return 0x01;
    if (nib == 0x4) return 0x04;
    if (nib == 0xA) return 0x08;
    if (nib == 0xE) return 0x0C;
    return 0x00;
}
} // namespace

uint8_t Gsu::snes_read(uint32_t addr, uint8_t mdr) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    const bool running = s.sfr & kGo;
    const bool rom_locked = running && (s.scmr & 0x10), ram_locked = running && (s.scmr & 0x08);
    if (!(bank & 0x40)) {
        if (a >= 0x3000 && a < 0x3500) {
            if (a >= 0x3100 && a < 0x3300) return cache[a - 0x3100];
            unsigned reg = a & 0x3F;
            if (reg >= 0x20 && reg < 0x30) reg += 0x10;
            if (reg < 0x20) return uint8_t(s.r[reg >> 1] >> ((reg & 1) * 8));
            switch (reg) {
            case 0x30: return uint8_t(s.sfr);
            case 0x31: {
                const uint8_t v = uint8_t(s.sfr >> 8);
                s.sfr &= uint16_t(~kIrq);
                return v;
            }
            case 0x34: return s.pbr;
            case 0x36: return s.rombr;
            case 0x3B: return version_;
            case 0x3C: return s.rambr;
            case 0x3E: return uint8_t(s.cbr);
            case 0x3F: return uint8_t(s.cbr >> 8);
            default: return 0;
            }
        }
        if (a >= 0x6000 && a < 0x8000) return (ram_locked || ram_.empty()) ? mdr : ram_[ram_offset(a - 0x6000)];
        if (a & 0x8000) {
            if (rom_locked) return rom_locked_value(addr);
            return rom_[mirror_address(((bank & 0x3F) << 15) | (a & 0x7FFF), uint32_t(rom_.size()))];
        }
        return mdr;
    }
    const uint32_t b = bank & 0x7F;
    if (b < 0x60) {
        if (rom_locked) return rom_locked_value(addr);
        return rom_[mirror_address(((b & 0x1F) << 16) | a, uint32_t(rom_.size()))];
    }
    if (b == 0x70 || b == 0x71) return (ram_locked || ram_.empty()) ? mdr : ram_[ram_offset(((b & 1) << 16) | a)];
    return mdr;
}

uint8_t Gsu::snes_peek(uint32_t addr, uint8_t mdr) {
    const uint32_t a = addr & 0xFFFF;
    if (!(addr & 0x400000) && a >= 0x3000 && a < 0x3500 && !(a >= 0x3100 && a < 0x3300)) return mdr;
    return snes_read(addr, mdr);
}

void Gsu::snes_write(uint32_t addr, uint8_t v) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    const bool ram_locked = (s.sfr & kGo) && (s.scmr & 0x08);
    if (!(bank & 0x40)) {
        if (a >= 0x3000 && a < 0x3500) {
            if (a >= 0x3100 && a < 0x3300) {
                // Escrever o ultimo byte de uma linha marca a linha como cheia.
                const unsigned i = a - 0x3100;
                cache[i] = v;
                if ((i & 15) == 15) s.cache_valid |= 1u << (i >> 4);
                return;
            }
            unsigned reg = a & 0x3F;
            if (reg >= 0x20 && reg < 0x30) reg += 0x10;
            if (reg < 0x20) {
                // O byte baixo fica num latch; o alto grava os dois.
                if (!(reg & 1)) {
                    s.latch = v;
                    return;
                }
                const unsigned n = reg >> 1;
                s.r[n] = uint16_t(s.latch | (v << 8));
                if (n == 14) s.rombuf = bus_read(s.rombr, s.r[14]);
                if (n == 15) {
                    s.sfr |= kGo;
                    s.pipe = 0x01;
                }
                return;
            }
            switch (reg) {
            case 0x30: {
                const bool was = s.sfr & kGo;
                s.sfr = uint16_t((s.sfr & ~0x3E) | (v & 0x3E));
                if (was && !(s.sfr & kGo)) {
                    s.cbr = 0;
                    flush_cache();
                }
                break;
            }
            case 0x33: s.bramr = v; break;
            case 0x34: s.pbr = uint8_t(v & 0x7F); break;
            case 0x37: s.cfgr = v; break;
            case 0x38: s.scbr = v; break;
            case 0x39: s.clsr = v; break;
            case 0x3A: s.scmr = v; break;
            default: break;
            }
            return;
        }
        if (a >= 0x6000 && a < 0x8000 && !ram_locked && !ram_.empty()) ram_[ram_offset(a - 0x6000)] = v;
        return;
    }
    const uint32_t b = bank & 0x7F;
    if ((b == 0x70 || b == 0x71) && !ram_locked && !ram_.empty()) ram_[ram_offset(((b & 1) << 16) | a)] = v;
}

} // namespace playtendo::atlas
