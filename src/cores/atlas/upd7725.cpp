#include "upd7725.hpp"


namespace playtendo::atlas {

namespace {
constexpr int64_t kChipHz = 7600000, kChipHz96050 = 11000000;
constexpr uint32_t kJrqmSelf = 0x97C000;  // JRQM com BRCH 0BEh, sem o endereco
}

// O programa vem antes dos dados. Procura "JRQM $" (salto para si mesmo)
// nas quatro primeiras palavras para saber a ordem dos bytes; sem achar,
// usa little endian, o formato mais comum.
bool Upd7725::load(std::span<const uint8_t> fw) {
    loaded_ = false;
    if (fw.size() < 2048 * 3 + 1024 * 2) return false;
    big_ = fw.size() >= 16384 * 3 + 2048 * 2;
    const unsigned nprog = big_ ? 16384 : 2048, ndata = big_ ? 2048 : 1024;
    bool big = false;
    for (unsigned i = 0; i < 4; ++i) {
        const uint32_t be = (uint32_t(fw[i * 3]) << 16) | (fw[i * 3 + 1] << 8) | fw[i * 3 + 2];
        if ((be & 0xFFC003) == kJrqmSelf && ((be >> 2) & 0x7FF) == i) big = true;
    }
    for (unsigned i = 0; i < nprog; ++i) {
        const uint8_t* p = &fw[i * 3];
        prog_[i] = big ? (uint32_t(p[0]) << 16) | (p[1] << 8) | p[2] : (uint32_t(p[2]) << 16) | (p[1] << 8) | p[0];
    }
    for (unsigned i = 0; i < ndata; ++i) {
        const uint8_t* p = &fw[nprog * 3 + i * 2];
        data_[i] = big ? uint16_t((p[0] << 8) | p[1]) : uint16_t(p[0] | (p[1] << 8));
    }
    loaded_ = true;
    return true;
}

void Upd7725::power() {
    s = Upd7725State{};
    s.rp = rp_mask();
}

void Upd7725::run(uint32_t master_delta, int64_t master_hz) {
    if (!loaded_) return;
    s.debt += int64_t(master_delta) * (big_ ? kChipHz96050 : kChipHz);
    while (s.debt >= master_hz) {
        s.debt -= master_hz;
        step();
    }
}

// ---------------------------------------------------------------- lado SNES

// O SR aparece pelo byte alto. O DR troca 8 ou 16 bits (DRC); em 16 bits o
// byte baixo vem primeiro e DRS marca a metade pendente. Completar a troca
// limpa RQM, liberando o chip.
uint8_t Upd7725::read(bool sr_sel) {
    if (sr_sel) return uint8_t(s.sr >> 8);
    if (s.sr & kDrc) {
        s.sr &= uint16_t(~kRqm);
        return uint8_t(s.dr);
    }
    if (!(s.sr & kDrs)) {
        s.sr |= kDrs;
        return uint8_t(s.dr);
    }
    s.sr &= uint16_t(~(kDrs | kRqm));
    return uint8_t(s.dr >> 8);
}

void Upd7725::write(bool sr_sel, uint8_t v) {
    if (sr_sel) return;
    if (s.sr & kDrc) {
        s.dr = uint16_t((s.dr & 0xFF00) | v);
        s.sr &= uint16_t(~kRqm);
        return;
    }
    if (!(s.sr & kDrs)) {
        s.dr = uint16_t((s.dr & 0xFF00) | v);
        s.sr |= kDrs;
        return;
    }
    s.dr = uint16_t((s.dr & 0x00FF) | (v << 8));
    s.sr &= uint16_t(~(kDrs | kRqm));
}

// ---------------------------------------------------------------- execucao

// O multiplicador calcula K*L*2 com sinal a cada instrucao: M recebe a
// metade alta e N a baixa.
void Upd7725::multiply() {
    const int32_t p = int32_t(int16_t(s.k)) * int16_t(s.l);
    const uint32_t d = uint32_t(p) << 1;
    s.m = uint16_t(d >> 16);
    s.n = uint16_t(d);
}

void Upd7725::step() {
    const uint32_t op = prog_[s.pc & pc_mask()];
    s.pc = uint16_t((s.pc + 1) & pc_mask());
    switch (op >> 22) {
    case 0: case 1: exec_alu(op); break;
    case 2: exec_jp(op); break;
    default: store(op & 15, uint16_t(op >> 6)); break;  // LD
    }
    multiply();
}

void Upd7725::store(unsigned dst, uint16_t v) {
    switch (dst) {
    case 0x0: break;
    case 0x1: s.a = v; break;
    case 0x2: s.b = v; break;
    case 0x3: s.tr = v; break;
    case 0x4: s.dp = uint16_t(v & dp_mask()); break;
    case 0x5: s.rp = uint16_t(v & rp_mask()); break;
    case 0x6:  // DR: dado pronto para o lado SNES
        s.dr = v;
        s.sr = uint16_t((s.sr | kRqm) & ~kDrs);
        break;
    case 0x7: s.sr = uint16_t((s.sr & 0x907C) | (v & ~0x907C)); break;
    case 0x8: s.so = v; break;  // SOL/SOM: E/S serial sem ligacao no cartucho
    case 0x9: s.so = v; break;
    case 0xA: s.k = v; break;
    case 0xB: s.k = v; s.l = data_[s.rp & rp_mask()]; break;          // KLR
    case 0xC: s.l = v; s.k = rd(s.dp | 0x40); break; // KLM
    case 0xD: s.l = v; break;
    case 0xE: s.trb = v; break;
    case 0xF: wr(s.dp, v); break;
    }
}

// Ordem dentro da instrucao: le a fonte para o barramento interno, a ALU
// opera sobre o acumulador, o barramento grava o destino e por fim DP e RP
// sao ajustados e o RT retorna.
void Upd7725::exec_alu(uint32_t op) {
    const unsigned psel = (op >> 20) & 3, fn = (op >> 16) & 15, asl = (op >> 15) & 1;
    const unsigned dpl = (op >> 13) & 3, dph = (op >> 9) & 15, rpdec = (op >> 8) & 1;
    const unsigned src = (op >> 4) & 15, dst = op & 15;

    uint16_t idb = 0;
    switch (src) {
    case 0x0: idb = s.trb; break;
    case 0x1: idb = s.a; break;
    case 0x2: idb = s.b; break;
    case 0x3: idb = s.tr; break;
    case 0x4: idb = s.dp; break;
    case 0x5: idb = s.rp; break;
    case 0x6: idb = data_[s.rp & rp_mask()]; break;
    case 0x7: idb = (s.flaga & kS1) ? 0x7FFF : 0x8000; break;  // SGN: saturacao
    case 0x8:  // DR: o chip consumiu o dado e pede o proximo
        idb = s.dr;
        s.sr |= kRqm;
        break;
    case 0x9: idb = s.dr; break;
    case 0xA: idb = s.sr; break;
    case 0xB: case 0xC: idb = s.si; break;
    case 0xD: idb = s.k; break;
    case 0xE: idb = s.l; break;
    case 0xF: idb = rd(s.dp); break;
    }

    if (fn) {
        uint16_t p = 0;
        switch (psel) {
        case 0: p = rd(s.dp); break;
        case 1: p = idb; break;
        case 2: p = s.m; break;
        case 3: p = s.n; break;
        }
        uint16_t& acc = asl ? s.b : s.a;
        uint8_t& fl = asl ? s.flagb : s.flaga;
        const unsigned other_c = ((asl ? s.flaga : s.flagb) & kC) ? 1 : 0;
        const uint32_t q = acc;
        uint32_t r = 0;
        bool arith = false;
        unsigned c = 0;
        switch (fn) {
        case 0x1: r = q | p; break;
        case 0x2: r = q & p; break;
        case 0x3: r = q ^ p; break;
        case 0x4: r = q - p; arith = true; break;
        case 0x5: r = q + p; arith = true; break;
        case 0x6: r = q - p - other_c; arith = true; break;
        case 0x7: r = q + p + other_c; arith = true; break;
        case 0x8: r = q - 1; p = 1; arith = true; break;
        case 0x9: r = q + 1; p = 1; arith = true; break;
        case 0xA: r = q ^ 0xFFFF; break;
        case 0xB: r = (q >> 1) | (q & 0x8000); c = q & 1; break;
        case 0xC: r = (q << 1) | other_c; c = (q >> 15) & 1; break;
        case 0xD: r = (q << 2) | 3; break;
        case 0xE: r = (q << 4) | 15; break;
        case 0xF: r = ((q << 8) | (q >> 8)) & 0xFFFF; break;
        }
        const uint16_t res = uint16_t(r);
        uint8_t f = uint8_t(fl & (kS1 | kOv1));
        if (res & 0x8000) f |= kS0;
        if (!res) f |= kZ;
        if (arith) {
            const bool sub = fn == 0x4 || fn == 0x6 || fn == 0x8;
            if (r > 0xFFFF) f |= kC;
            const bool ov = sub ? (((q ^ p) & (q ^ res)) & 0x8000) : ((~(q ^ p) & (q ^ res)) & 0x8000);
            if (ov) {
                f |= kOv0;
                f = uint8_t((f & ~kS1) | ((res & 0x8000) ? kS1 : 0));
                f ^= kOv1;
            }
        } else {
            // Funcoes logicas e deslocamentos: C so nos de 1 bit, OV zerados,
            // S1 acompanha o sinal (um jogo depende disso).
            f = uint8_t((f & ~(kS1 | kOv1)) | ((res & 0x8000) ? kS1 : 0) | (c ? kC : 0));
        }
        fl = f;
        acc = res;
    }

    store(dst, idb);

    switch (dpl) {
    case 1: s.dp = uint16_t((s.dp & ~0x0F) | ((s.dp + 1) & 0x0F)); break;
    case 2: s.dp = uint16_t((s.dp & ~0x0F) | ((s.dp - 1) & 0x0F)); break;
    case 3: s.dp = uint16_t(s.dp & ~0x0F); break;
    default: break;
    }
    s.dp = uint16_t(s.dp ^ (dph << 4));
    if (rpdec) s.rp = uint16_t((s.rp - 1) & rp_mask());
    if (op & 0x400000) {  // RT
        s.sp = uint8_t((s.sp - 1) & (big_ ? 7 : 3));
        s.pc = s.stack[s.sp];
    }
}

void Upd7725::exec_jp(uint32_t op) {
    const unsigned brch = (op >> 13) & 0x1FF;
    // No uPD96050 os bits 1-0 da instrucao estendem o endereco (bits 12-11)
    // e JMP/CALL 101h/141h vao para a metade de cima (bit 13). Desvios
    // condicionais mantem o bit 13 do PC.
    const uint16_t na = uint16_t(((op >> 2) & 0x7FF) | (big_ ? (op & 3) << 11 : 0));
    uint16_t target = uint16_t((s.pc & 0x2000) | na);
    bool take = false;
    switch (brch) {
    case 0x000:  // JMPSO, so no uPD96050
        target = s.so;
        take = big_;
        break;
    case 0x100: case 0x101:
        target = uint16_t(na | ((brch & 1) ? 0x2000 : 0));
        take = big_ || brch == 0x100;
        break;
    case 0x140: case 0x141:
        if (!big_ && brch == 0x141) break;
        s.stack[s.sp] = s.pc;
        s.sp = uint8_t((s.sp + 1) & (big_ ? 7 : 3));
        target = uint16_t(na | ((brch & 1) ? 0x2000 : 0));
        take = true;
        break;
    case 0x080: take = !(s.flaga & kC); break;
    case 0x082: take = s.flaga & kC; break;
    case 0x084: take = !(s.flagb & kC); break;
    case 0x086: take = s.flagb & kC; break;
    case 0x088: take = !(s.flaga & kZ); break;
    case 0x08A: take = s.flaga & kZ; break;
    case 0x08C: take = !(s.flagb & kZ); break;
    case 0x08E: take = s.flagb & kZ; break;
    case 0x090: take = !(s.flaga & kOv0); break;
    case 0x092: take = s.flaga & kOv0; break;
    case 0x094: take = !(s.flagb & kOv0); break;
    case 0x096: take = s.flagb & kOv0; break;
    case 0x098: take = !(s.flaga & kOv1); break;
    case 0x09A: take = s.flaga & kOv1; break;
    case 0x09C: take = !(s.flagb & kOv1); break;
    case 0x09E: take = s.flagb & kOv1; break;
    case 0x0A0: take = !(s.flaga & kS0); break;
    case 0x0A2: take = s.flaga & kS0; break;
    case 0x0A4: take = !(s.flagb & kS0); break;
    case 0x0A6: take = s.flagb & kS0; break;
    case 0x0A8: take = !(s.flaga & kS1); break;
    case 0x0AA: take = s.flaga & kS1; break;
    case 0x0AC: take = !(s.flagb & kS1); break;
    case 0x0AE: take = s.flagb & kS1; break;
    case 0x0B0: take = (s.dp & 0x0F) == 0x00; break;
    case 0x0B1: take = (s.dp & 0x0F) != 0x00; break;
    case 0x0B2: take = (s.dp & 0x0F) == 0x0F; break;
    case 0x0B3: take = (s.dp & 0x0F) != 0x0F; break;
    // E/S serial sem ligacao: nenhum ACK chega.
    case 0x0B4: take = true; break;
    case 0x0B6: take = false; break;
    case 0x0B8: take = true; break;
    case 0x0BA: take = false; break;
    case 0x0BC: take = !(s.sr & kRqm); break;
    case 0x0BE: take = s.sr & kRqm; break;
    default: break;
    }
    if (take) s.pc = uint16_t(target & pc_mask());
}

} // namespace playtendo::atlas
