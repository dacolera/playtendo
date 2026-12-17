#include "cx4.hpp"

#include "cart.hpp"

namespace playtendo::atlas {

namespace {
constexpr int64_t kChipHz = 20000000;  // cristal de 20 MHz da placa
constexpr uint32_t kMask = 0xFFFFFF;

// Constantes que as instrucoes leem pelos codigos $50-$5F.
constexpr uint32_t kConst[16] = {0x000000, 0xFFFFFF, 0x00FF00, 0xFF0000, 0x00FFFF, 0xFFFF00, 0x800000, 0x7FFFFF,
                                 0x008000, 0x007FFF, 0xFF7FFF, 0xFFFF7F, 0x010000, 0xFEFFFF, 0x000100, 0x00FEFF};
} // namespace

// A ROM de dados vem como 1024 palavras de 3 bytes, little endian.
bool Cx4::load(std::span<const uint8_t> d) {
    loaded_ = false;
    if (d.size() < 3072) return false;
    for (unsigned i = 0; i < 1024; ++i) data_[i] = d[i * 3] | (d[i * 3 + 1] << 8) | (uint32_t(d[i * 3 + 2]) << 16);
    loaded_ = true;
    return true;
}

uint8_t Cx4::bus_read(uint32_t addr) const {
    const uint32_t off = (((addr >> 16) & 0x7F) << 15) | (addr & 0x7FFF);
    return rom_[mirror_address(off, uint32_t(rom_.size()))];
}

// ---------------------------------------------------------------- lado SNES

uint8_t Cx4::read(uint16_t a) const {
    if (a < 0x6C00) return s.ram[a - 0x6000];
    if (a == 0x7F5E) return s.busy ? 0x40 : 0x00;
    if (a >= 0x7F40 && a < 0x7F70) return s.regs[a - 0x7F40];
    if (a >= 0x7F80 && a < 0x7FB0) {
        const unsigned i = a - 0x7F80;
        return uint8_t(s.r[i / 3] >> ((i % 3) * 8));
    }
    return 0;
}

void Cx4::write(uint16_t a, uint8_t v) {
    if (a < 0x6C00) {
        s.ram[a - 0x6000] = v;
        return;
    }
    if (a >= 0x7F80 && a < 0x7FB0) {
        const unsigned i = a - 0x7F80, sh = (i % 3) * 8;
        s.r[i / 3] = (s.r[i / 3] & ~(0xFFu << sh)) | (uint32_t(v) << sh);
        return;
    }
    if (a < 0x7F40 || a >= 0x7F70) return;
    s.regs[a - 0x7F40] = v;
    switch (a) {
    case 0x7F47: {
        // DMA da ROM para a RAM de dados; termina antes da proxima leitura
        // de status.
        const uint32_t src = s.regs[0] | (s.regs[1] << 8) | (uint32_t(s.regs[2]) << 16);
        const uint32_t len = s.regs[3] | (s.regs[4] << 8);
        const uint32_t dst = s.regs[5] | (s.regs[6] << 8);
        for (uint32_t i = 0; i < len; ++i) {
            const uint32_t d = (dst + i) & 0x1FFF;
            if (d < 0xC00) s.ram[d] = bus_read((src + i) & kMask);
        }
        break;
    }
    case 0x7F4F:  // inicia na pagina de $7F4D-$7F4E, instrucao v
        s.page = uint16_t(s.regs[0x0D] | (s.regs[0x0E] << 8));
        s.pc = v;
        s.busy = 1;
        break;
    default: break;
    }
}

// ---------------------------------------------------------------- execucao

void Cx4::run(uint32_t master_delta, int64_t master_hz) {
    if (!s.busy) {
        s.debt = 0;
        return;
    }
    s.debt += int64_t(master_delta) * kChipHz;
    while (s.busy && s.debt >= master_hz) {
        s.debt -= master_hz;
        step();
    }
}

uint32_t Cx4::reg_read(uint8_t code) {
    switch (code) {
    case 0x00: return s.a;
    case 0x01: return s.mh;
    case 0x02: return s.ml;
    case 0x03: return s.ext_dta;
    case 0x08: return s.rom_dta;
    case 0x0C: return s.ram_dta;
    case 0x13: return s.ext_ptr;
    case 0x1C: return s.ram_ptr;
    case 0x2E: return bus_read(s.ext_ptr);
    default:
        if (code >= 0x50 && code < 0x60) return kConst[code & 15];
        if (code >= 0x60 && code < 0x70) return s.r[code & 15];
        return 0;
    }
}

void Cx4::reg_write(uint8_t code, uint32_t v) {
    v &= kMask;
    switch (code) {
    case 0x00: s.a = v; break;
    case 0x01: s.mh = v; break;
    case 0x02: s.ml = v; break;
    case 0x03: s.ext_dta = v; break;
    case 0x08: s.rom_dta = v; break;
    case 0x0C: s.ram_dta = v; break;
    case 0x13: s.ext_ptr = v; break;
    case 0x1C: s.ram_ptr = v; break;
    default:
        if (code >= 0x60 && code < 0x70) s.r[code & 15] = v;
        break;
    }
}

void Cx4::set_nz(uint32_t v) {
    s.fn = (v >> 23) & 1;
    s.fz = (v & kMask) == 0;
}

// Saltos e chamadas ficam na pagina atual ou, com o bit "far", vao para a
// pagina preparada em prg_page.
void Cx4::jump(bool far, uint8_t target, bool call) {
    if (call) {
        s.stack[s.sp & 7] = uint16_t((s.page << 8) | s.pc);
        s.sp = uint8_t((s.sp + 1) & 7);
    }
    if (far) s.page = s.prg_page;
    s.pc = target;
}

void Cx4::step() {
    const uint32_t at = (base() + ((uint32_t(s.page) << 8) + s.pc) * 2) & kMask;
    const uint16_t op = uint16_t(bus_read(at) | (bus_read((at + 1) & kMask) << 8));
    if (++s.pc == 0) s.page++;

    const uint8_t imm = uint8_t(op);
    const unsigned sub = (op >> 8) & 3;
    const bool far = op & 0x0200;
    // Segundo operando: registrador pelo codigo ou imediato de 8 bits (o bit
    // 10 da instrucao escolhe entre os dois nas familias ALU).
    auto operand = [&]() { return (op & 0x0400) ? uint32_t(imm) : reg_read(imm); };
    // Primeiro operando das familias ALU: A deslocado 0, 1, 8 ou 16 bits.
    auto avar = [&]() {
        static constexpr unsigned kShift[4] = {0, 1, 8, 16};
        return (s.a << kShift[sub]) & kMask;
    };
    auto sub_flags = [&](uint32_t x, uint32_t y) {
        const int64_t r = int64_t(x) - int64_t(y);
        s.fc = r >= 0;
        s.fv = (((x ^ y) & (x ^ uint32_t(r))) >> 23) & 1;
        set_nz(uint32_t(r) & kMask);
        return uint32_t(r) & kMask;
    };

    switch (op >> 10) {
    case 0x00: break;                                 // nop
    case 0x02: jump(far, imm, false); break;          // jmp
    case 0x03: if (s.fz) jump(far, imm, false); break;
    case 0x04: if (s.fc) jump(far, imm, false); break;
    case 0x05: if (s.fn) jump(far, imm, false); break;
    case 0x07: break;                                 // fim da leitura externa
    case 0x09: {                                      // skip pela flag
        static constexpr int kFlag[4] = {3, 2, 1, 0};
        const uint8_t flags[4] = {s.fn, s.fz, s.fc, s.fv};
        const uint8_t f = flags[kFlag[sub]];
        if (f == (op & 1)) {
            if (++s.pc == 0) s.page++;
        }
        break;
    }
    case 0x0A: jump(far, imm, true); break;           // call
    case 0x0B: if (s.fz) jump(far, imm, true); break;
    case 0x0C: if (s.fc) jump(far, imm, true); break;
    case 0x0D: if (s.fn) jump(far, imm, true); break;
    case 0x0F: {                                      // ret
        s.sp = uint8_t((s.sp - 1) & 7);
        s.page = uint16_t(s.stack[s.sp] >> 8);
        s.pc = uint8_t(s.stack[s.sp]);
        break;
    }
    case 0x10: s.ext_ptr = (s.ext_ptr + 1) & kMask; break;
    case 0x12: case 0x13: sub_flags(operand(), avar()); break;  // cmp op, A
    case 0x14: case 0x15: sub_flags(avar(), operand()); break;  // cmp A, op
    case 0x16:                                         // extensao de sinal
        if (sub == 1) s.a = uint32_t(int32_t(int8_t(s.a))) & kMask;
        else if (sub == 2) s.a = uint32_t(int32_t(int16_t(s.a))) & kMask;
        set_nz(s.a);
        break;
    case 0x18: case 0x19: {                            // mov A/ext_dta/prg_page, op
        const uint32_t v = operand();
        if (sub == 0) s.a = v & kMask;
        else if (sub == 1) s.ext_dta = v & kMask;
        else if (sub == 3) s.prg_page = uint16_t(v);
        break;
    }
    case 0x1A: case 0x1B: {                            // movb ram_dta.byte, ram[...]
        const uint32_t addr = (op & 0x0400) ? (s.ram_ptr + imm) : reg_read(imm);
        const uint32_t i = addr & 0xFFF;
        const uint8_t v = i < 0xC00 ? s.ram[i] : 0;
        const unsigned sh = (sub < 3 ? sub : 2) * 8;
        s.ram_dta = (s.ram_dta & ~(0xFFu << sh)) | (uint32_t(v) << sh);
        break;
    }
    case 0x1C: s.rom_dta = data_[reg_read(imm) & 0x3FF]; break;  // ROM de dados
    case 0x1E: case 0x1F: {                            // prg_page byte
        const uint32_t v = operand() & 0xFF;
        s.prg_page = (op & 0x0100) ? uint16_t((s.prg_page & 0x00FF) | (v << 8)) : uint16_t((s.prg_page & 0xFF00) | v);
        break;
    }
    case 0x20: case 0x21: {                            // add
        const uint32_t x = avar(), y = operand(), r = x + y;
        s.fc = r > kMask;
        s.fv = ((~(x ^ y) & (x ^ r)) >> 23) & 1;
        s.a = r & kMask;
        set_nz(s.a);
        break;
    }
    case 0x22: case 0x23: s.a = sub_flags(operand(), avar()); break;  // sub op - A
    case 0x24: case 0x25: s.a = sub_flags(avar(), operand()); break;  // sub A - op
    case 0x26: case 0x27: {                            // smul 24x24 -> 48
        auto sx = [](uint32_t v) { return int64_t(int32_t(v << 8) >> 8); };
        const int64_t p = sx(s.a) * sx(operand());
        s.ml = uint32_t(p) & kMask;
        s.mh = uint32_t(p >> 24) & kMask;
        break;
    }
    case 0x2A: case 0x2B: s.a = (avar() ^ operand()) & kMask; set_nz(s.a); break;
    case 0x2C: case 0x2D: s.a = (avar() & operand()) & kMask; set_nz(s.a); break;
    case 0x2E: case 0x2F: s.a = (avar() | operand()) & kMask; set_nz(s.a); break;
    case 0x30: case 0x31: s.a = (s.a >> (operand() & 31)) & kMask; set_nz(s.a); break;
    case 0x32: case 0x33: s.a = uint32_t(int32_t(s.a << 8) >> (8 + (operand() & 31))) & kMask; set_nz(s.a); break;
    case 0x34: case 0x35: {                            // ror de 24 bits
        const unsigned n = operand() % 24;
        s.a = ((s.a >> n) | (s.a << (24 - n))) & kMask;
        set_nz(s.a);
        break;
    }
    case 0x36: case 0x37: s.a = (s.a << (operand() & 31)) & kMask; set_nz(s.a); break;
    case 0x38: reg_write(imm, s.a); break;             // mov reg, A
    case 0x3A: case 0x3B: {                            // movb ram[...], ram_dta.byte
        const uint32_t addr = (op & 0x0400) ? (s.ram_ptr + imm) : reg_read(imm);
        const uint32_t i = addr & 0xFFF;
        const unsigned sh = (sub < 3 ? sub : 2) * 8;
        if (i < 0xC00) s.ram[i] = uint8_t(s.ram_dta >> sh);
        break;
    }
    case 0x3C: {                                       // xchg reg, A
        const uint32_t t = reg_read(imm);
        reg_write(imm, s.a);
        s.a = t & kMask;
        break;
    }
    case 0x3F: s.busy = 0; break;                      // stop
    default: break;
    }
}

} // namespace playtendo::atlas
