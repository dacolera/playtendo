#pragma once
// Emissor x86-64 minimo para os recompiladores. Escreve bytes num buffer
// executavel; cobre so o que os blocos usam: aritmetica de 32 bits entre
// registros, memoria em [base + desloc] e [base + indice], desvios com
// rotulos e chamadas absolutas. Codificacao pelo manual da Intel (volume 2).
#include <cstdint>
#include <cstring>
#include <vector>

namespace playtendo::jit::x64 {

enum Reg : uint8_t { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15 };

enum Cond : uint8_t { O, NO, B, AE, E, NE, BE, A, S, NS, P, NP, L, GE, LE, G };

enum Alu : uint8_t { ADD = 0, OR = 1, AND = 4, SUB = 5, XOR = 6, CMP = 7 };

enum Shift : uint8_t { ROL = 0, ROR = 1, SHL = 4, SHR = 5, SAR = 7 };

// Rotulo: as primeiras referencias ficam no proprio objeto (sem alocar), o
// resto num vetor.
struct Label {
    int32_t pos = -1;
    uint32_t n = 0;  // referencias pendentes
    int32_t inl[4];
    std::vector<int32_t> more;
    bool pending() const { return n != 0; }
    void add(int32_t at) {
        if (n < 4) inl[n] = at;
        else more.push_back(at);
        ++n;
    }
};

class Emitter {
public:
    Emitter(uint8_t* buf, size_t cap) : buf_(buf), cap_(cap) {}

    size_t size() const { return pos_; }
    bool overflow() const { return overflow_; }
    uint8_t* at(size_t p) const { return buf_ + p; }

    void byte(uint8_t b) {
        if (pos_ < cap_) buf_[pos_] = b;
        else overflow_ = true;
        ++pos_;
    }
    // Little-endian, como o x86 le.
    void u32(uint32_t v) { raw(&v, 4); }
    void u64(uint64_t v) { raw(&v, 8); }
    void raw(const void* p, size_t k) {
        if (pos_ + k <= cap_) std::memcpy(buf_ + pos_, p, k);
        else overflow_ = true;
        pos_ += k;
    }

    // ---- prefixos e ModRM
    void rex(bool w, int reg, int index, int base, bool force = false) {
        const uint8_t r = uint8_t(0x40 | (w << 3) | ((reg >> 3) << 2) | ((index >> 3) << 1) | (base >> 3));
        if (r != 0x40 || force) byte(r);
    }
    // [base + disp]; RSP e R12 como base levam o byte SIB.
    void mem(int reg, int base, int32_t disp) {
        const bool sib = (base & 7) == 4;
        if (disp >= -128 && disp <= 127) {
            byte(uint8_t(0x40 | ((reg & 7) << 3) | (base & 7)));
            if (sib) byte(0x24);
            byte(uint8_t(disp));
        } else {
            byte(uint8_t(0x80 | ((reg & 7) << 3) | (base & 7)));
            if (sib) byte(0x24);
            u32(uint32_t(disp));
        }
    }
    // [base + index] com SIB, escala 1; base pode ser R13 (usa disp8 = 0).
    void mem_idx(int reg, int base, int index) {
        byte(uint8_t(0x44 | ((reg & 7) << 3)));
        byte(uint8_t(((index & 7) << 3) | (base & 7)));
        byte(0);
    }
    // [base + index + disp32].
    void mem_idx_d(int reg, int base, int index, int32_t disp) {
        byte(uint8_t(0x84 | ((reg & 7) << 3)));
        byte(uint8_t(((index & 7) << 3) | (base & 7)));
        u32(uint32_t(disp));
    }
    void modrm_rr(int reg, int rm) { byte(uint8_t(0xC0 | ((reg & 7) << 3) | (rm & 7))); }

    // ---- movimentos de 32 bits
    void mov_r_m(Reg r, Reg base, int32_t d) { rex(false, r, 0, base); byte(0x8B); mem(r, base, d); }
    void mov_m_r(Reg base, int32_t d, Reg r) { rex(false, r, 0, base); byte(0x89); mem(r, base, d); }
    void mov_m_imm(Reg base, int32_t d, uint32_t imm) { rex(false, 0, 0, base); byte(0xC7); mem(0, base, d); u32(imm); }
    void mov_m8_imm(Reg base, int32_t d, uint8_t imm) { rex(false, 0, 0, base); byte(0xC6); mem(0, base, d); byte(imm); }
    void mov_r_r(Reg dst, Reg src) { rex(false, src, 0, dst); byte(0x89); modrm_rr(src, dst); }
    void mov_r_imm(Reg r, uint32_t imm) { rex(false, 0, 0, r); byte(uint8_t(0xB8 + (r & 7))); u32(imm); }
    void mov_r64_imm(Reg r, uint64_t imm) { rex(true, 0, 0, r); byte(uint8_t(0xB8 + (r & 7))); u64(imm); }
    void mov_r64_r64(Reg dst, Reg src) { rex(true, src, 0, dst); byte(0x89); modrm_rr(src, dst); }

    // [base + index] (index de 64 bits, ja limpo)
    void mov_r_mi(Reg r, Reg base, Reg index) { rex(false, r, index, base); byte(0x8B); mem_idx(r, base, index); }
    void movzx8_r_mi(Reg r, Reg base, Reg index) { rex(false, r, index, base); byte(0x0F); byte(0xB6); mem_idx(r, base, index); }
    void movzx16_r_mi(Reg r, Reg base, Reg index) { rex(false, r, index, base); byte(0x0F); byte(0xB7); mem_idx(r, base, index); }
    void movsx8_r_mi(Reg r, Reg base, Reg index) { rex(false, r, index, base); byte(0x0F); byte(0xBE); mem_idx(r, base, index); }
    void mov_mi_r(Reg base, Reg index, Reg r) { rex(false, r, index, base); byte(0x89); mem_idx(r, base, index); }
    void mov_mi_r16(Reg base, Reg index, Reg r) { byte(0x66); rex(false, r, index, base); byte(0x89); mem_idx(r, base, index); }
    void mov_mi_r8(Reg base, Reg index, Reg r) { rex(false, r, index, base, r >= 4); byte(0x88); mem_idx(r, base, index); }

    // ---- 64 bits
    void mov64_r_m(Reg r, Reg base, int32_t d) { rex(true, r, 0, base); byte(0x8B); mem(r, base, d); }
    void mov64_m_r(Reg base, int32_t d, Reg r) { rex(true, r, 0, base); byte(0x89); mem(r, base, d); }
    void mov64_m_imm(Reg base, int32_t d, int32_t imm) { rex(true, 0, 0, base); byte(0xC7); mem(0, base, d); u32(uint32_t(imm)); }
    void mov64_r_imm32(Reg r, int32_t imm) { rex(true, 0, 0, r); byte(0xC7); modrm_rr(0, r); u32(uint32_t(imm)); }
    void alu64_r_r(Alu op, Reg dst, Reg src) { rex(true, src, 0, dst); byte(uint8_t(op * 8 + 1)); modrm_rr(src, dst); }
    void alu64_r_m(Alu op, Reg r, Reg base, int32_t d) { rex(true, r, 0, base); byte(uint8_t(op * 8 + 3)); mem(r, base, d); }
    void alu64_r_imm(Alu op, Reg dst, int32_t imm) {
        rex(true, 0, 0, dst);
        if (imm >= -128 && imm <= 127) { byte(0x83); modrm_rr(op, dst); byte(uint8_t(imm)); }
        else { byte(0x81); modrm_rr(op, dst); u32(uint32_t(imm)); }
    }
    void shift64_imm(Shift op, Reg r, uint8_t n) { rex(true, 0, 0, r); byte(0xC1); modrm_rr(op, r); byte(n); }
    void shift64_cl(Shift op, Reg r) { rex(true, 0, 0, r); byte(0xD3); modrm_rr(op, r); }
    void not64(Reg r) { rex(true, 0, 0, r); byte(0xF7); modrm_rr(2, r); }
    void movsxd(Reg dst, Reg src) { rex(true, dst, 0, src); byte(0x63); modrm_rr(dst, src); }
    void bswap64(Reg r) { rex(true, 0, 0, r); byte(0x0F); byte(uint8_t(0xC8 + (r & 7))); }
    void mov64_r_mi(Reg r, Reg base, Reg index) { rex(true, r, index, base); byte(0x8B); mem_idx(r, base, index); }
    void mov64_mi_r(Reg base, Reg index, Reg r) { rex(true, r, index, base); byte(0x89); mem_idx(r, base, index); }
    void movsx16_r_mi(Reg r, Reg base, Reg index) { rex(false, r, index, base); byte(0x0F); byte(0xBF); mem_idx(r, base, index); }
    void cmp8_mi_imm(Reg base, Reg index, uint8_t imm) { rex(false, 0, index, base); byte(0x80); mem_idx(7, base, index); byte(imm); }
    void cmp8_mid_imm(Reg base, Reg index, int32_t d, uint8_t imm) { rex(false, 0, index, base); byte(0x80); mem_idx_d(7, base, index, d); byte(imm); }
    // 32 bits com [base + index + disp32].
    void alu_r_mid(Alu op, Reg r, Reg base, Reg index, int32_t d) { rex(false, r, index, base); byte(uint8_t(op * 8 + 3)); mem_idx_d(r, base, index, d); }
    void mov_mid_imm(Reg base, Reg index, int32_t d, uint32_t imm) { rex(false, 0, index, base); byte(0xC7); mem_idx_d(0, base, index, d); u32(imm); }
    void cmp8_m_imm(Reg base, int32_t d, uint8_t imm) { rex(false, 0, 0, base); byte(0x80); mem(7, base, d); byte(imm); }
    void mov8_m_r(Reg base, int32_t d, Reg r) { rex(false, r, 0, base, r >= 4); byte(0x88); mem(r, base, d); }
    void movzx16_r_m(Reg r, Reg base, int32_t d) { rex(false, r, 0, base); byte(0x0F); byte(0xB7); mem(r, base, d); }
    void mov16_m_r(Reg base, int32_t d, Reg r) { byte(0x66); rex(false, r, 0, base); byte(0x89); mem(r, base, d); }
    void movzx8_r_m(Reg r, Reg base, int32_t d) { rex(false, r, 0, base); byte(0x0F); byte(0xB6); mem(r, base, d); }
    void cmp64_r_r(Reg a, Reg b) { alu64_r_r(CMP, a, b); }
    void test64_r_r(Reg a, Reg b) { rex(true, b, 0, a); byte(0x85); modrm_rr(b, a); }

    // ---- aritmetica de 32 bits
    void alu_r_r(Alu op, Reg dst, Reg src) { rex(false, src, 0, dst); byte(uint8_t(op * 8 + 1)); modrm_rr(src, dst); }
    void alu_r_imm(Alu op, Reg dst, uint32_t imm) {
        rex(false, 0, 0, dst);
        if (int32_t(imm) >= -128 && int32_t(imm) <= 127) { byte(0x83); modrm_rr(op, dst); byte(uint8_t(imm)); }
        else { byte(0x81); modrm_rr(op, dst); u32(imm); }
    }
    void alu_r_m(Alu op, Reg r, Reg base, int32_t d) { rex(false, r, 0, base); byte(uint8_t(op * 8 + 3)); mem(r, base, d); }
    void shift_imm(Shift op, Reg r, uint8_t n) { rex(false, 0, 0, r); byte(0xC1); modrm_rr(op, r); byte(n); }
    void shift_cl(Shift op, Reg r) { rex(false, 0, 0, r); byte(0xD3); modrm_rr(op, r); }
    void not_r(Reg r) { rex(false, 0, 0, r); byte(0xF7); modrm_rr(2, r); }
    void neg_r(Reg r) { rex(false, 0, 0, r); byte(0xF7); modrm_rr(3, r); }
    void test_r_imm(Reg r, uint32_t imm) { rex(false, 0, 0, r); byte(0xF7); modrm_rr(0, r); u32(imm); }
    void test_r_r(Reg a, Reg b) { rex(false, b, 0, a); byte(0x85); modrm_rr(b, a); }
    void setcc(Cond c, Reg r) { rex(false, 0, 0, r, r >= 4); byte(0x0F); byte(uint8_t(0x90 + c)); modrm_rr(0, r); }
    void movzx8_r_r(Reg dst, Reg src) { rex(false, dst, 0, src, src >= 4); byte(0x0F); byte(0xB6); modrm_rr(dst, src); }
    void movsx8_r_r(Reg dst, Reg src) { rex(false, dst, 0, src, src >= 4); byte(0x0F); byte(0xBE); modrm_rr(dst, src); }
    void movsx16_r_r(Reg dst, Reg src) { rex(false, dst, 0, src); byte(0x0F); byte(0xBF); modrm_rr(dst, src); }
    void movzx16_r_r(Reg dst, Reg src) { rex(false, dst, 0, src); byte(0x0F); byte(0xB7); modrm_rr(dst, src); }
    void cmov64(Cond c, Reg dst, Reg src) { rex(true, dst, 0, src); byte(0x0F); byte(uint8_t(0x40 + c)); modrm_rr(dst, src); }
    void cmov(Cond c, Reg dst, Reg src) { rex(false, dst, 0, src); byte(0x0F); byte(uint8_t(0x40 + c)); modrm_rr(dst, src); }
    void bswap(Reg r) { rex(false, 0, 0, r); byte(0x0F); byte(uint8_t(0xC8 + (r & 7))); }
    void rol16(Reg r, uint8_t n) { byte(0x66); rex(false, 0, 0, r); byte(0xC1); modrm_rr(0, r); byte(n); }

    // ---- pilha, chamadas e desvios
    void push(Reg r) { rex(false, 0, 0, r); byte(uint8_t(0x50 + (r & 7))); }
    void pop(Reg r) { rex(false, 0, 0, r); byte(uint8_t(0x58 + (r & 7))); }
    void ret() { byte(0xC3); }
    void sub_rsp(uint8_t n) { byte(0x48); byte(0x83); byte(0xEC); byte(n); }
    void add_rsp(uint8_t n) { byte(0x48); byte(0x83); byte(0xC4); byte(n); }
    void call_r(Reg r) { rex(false, 0, 0, r); byte(0xFF); modrm_rr(2, r); }
    void call(const void* fn) { mov_r64_imm(RAX, uint64_t(fn)); byte(0xFF); byte(0xD0); }
    // ---- SSE escalar (registros xmm 0 a 7)
    void ldmxcsr(Reg base, int32_t d) { rex(false, 0, 0, base); byte(0x0F); byte(0xAE); mem(2, base, d); }
    void stmxcsr(Reg base, int32_t d) { rex(false, 0, 0, base); byte(0x0F); byte(0xAE); mem(3, base, d); }
    void movd_x_r(int x, Reg r) { byte(0x66); rex(false, x, 0, r); byte(0x0F); byte(0x6E); modrm_rr(x, r); }
    void movd_r_x(Reg r, int x) { byte(0x66); rex(false, x, 0, r); byte(0x0F); byte(0x7E); modrm_rr(x, r); }
    void cvtsi2ss_x_r(int x, Reg r) { byte(0xF3); rex(false, x, 0, r); byte(0x0F); byte(0x2A); modrm_rr(x, r); }
    void cvttss2si_r_x(Reg r, int x) { byte(0xF3); rex(false, r, 0, x); byte(0x0F); byte(0x2C); modrm_rr(r, x); }
    void ucomiss_x_x(int a, int b) { rex(false, a, 0, b); byte(0x0F); byte(0x2E); modrm_rr(a, b); }
    // 128 bits: movdqu de/para [base + index] e [base + disp], troca de bytes por u16.
    void movdqu_x_mi(int x, Reg base, Reg index) { byte(0xF3); rex(false, x, index, base); byte(0x0F); byte(0x6F); mem_idx(x, base, index); }
    void movdqu_mi_x(Reg base, Reg index, int x) { byte(0xF3); rex(false, x, index, base); byte(0x0F); byte(0x7F); mem_idx(x, base, index); }
    void movdqu_x_m(int x, Reg base, int32_t d) { byte(0xF3); rex(false, x, 0, base); byte(0x0F); byte(0x6F); mem(x, base, d); }
    void movdqu_m_x(Reg base, int32_t d, int x) { byte(0xF3); rex(false, x, 0, base); byte(0x0F); byte(0x7F); mem(x, base, d); }
    void movdqa_x_x(int dst, int src) { byte(0x66); rex(false, dst, 0, src); byte(0x0F); byte(0x6F); modrm_rr(dst, src); }
    void psllw_x(int x, uint8_t n) { byte(0x66); rex(false, 0, 0, x); byte(0x0F); byte(0x71); modrm_rr(6, x); byte(n); }
    void psrlw_x(int x, uint8_t n) { byte(0x66); rex(false, 0, 0, x); byte(0x0F); byte(0x71); modrm_rr(2, x); byte(n); }
    void por_x_x(int dst, int src) { byte(0x66); rex(false, dst, 0, src); byte(0x0F); byte(0xEB); modrm_rr(dst, src); }
    void swap16_x(int x, int tmp) { movdqa_x_x(tmp, x); psllw_x(x, 8); psrlw_x(tmp, 8); por_x_x(x, tmp); }
    // op: 0x58 add, 0x59 mul, 0x5C sub, 0x5E div
    void sse_ss(uint8_t op, int dst, int src) { byte(0xF3); rex(false, dst, 0, src); byte(0x0F); byte(op); modrm_rr(dst, src); }
    void sse_sd(uint8_t op, int dst, int src) { byte(0xF2); rex(false, dst, 0, src); byte(0x0F); byte(op); modrm_rr(dst, src); }
    void cvtss2sd_x_x(int dst, int src) { sse_ss(0x5A, dst, src); }
    void ucomisd_x_x(int a, int b) { byte(0x66); rex(false, a, 0, b); byte(0x0F); byte(0x2E); modrm_rr(a, b); }

    // Chamada rel32 para um endereco do mesmo buffer executavel.
    void call_to(const void* target) {
        byte(0xE8);
        rel_to(target);
    }
    void alu_m_r(Alu op, Reg base, int32_t d, Reg r) { rex(false, r, 0, base); byte(uint8_t(op * 8 + 1)); mem(r, base, d); }

    // Endereco absoluto dentro do mesmo buffer executavel (rel32).
    void jmp_to(const void* target) {
        byte(0xE9);
        rel_to(target);
    }
    void jcc_to(Cond c, const void* target) {
        byte(0x0F);
        byte(uint8_t(0x80 + c));
        rel_to(target);
    }
    void jmp_r(Reg r) { rex(false, 0, 0, r); byte(0xFF); modrm_rr(4, r); }
    void alu_m_imm(Alu op, Reg base, int32_t d, uint32_t imm) {
        rex(false, 0, 0, base);
        if (int32_t(imm) >= -128 && int32_t(imm) <= 127) { byte(0x83); mem(op, base, d); byte(uint8_t(imm)); }
        else { byte(0x81); mem(op, base, d); u32(imm); }
    }
    // r = [base + index << scale] (64 bits); base nao pode ser RBP/R13.
    void mov64_r_mis(Reg r, Reg base, Reg index, uint8_t scale) {
        rex(true, r, index, base);
        byte(0x8B);
        byte(uint8_t(0x04 | ((r & 7) << 3)));
        byte(uint8_t((scale << 6) | ((index & 7) << 3) | (base & 7)));
    }

    void bind(Label& l) {
        l.pos = int32_t(pos_);
        for (uint32_t k = 0; k < l.n && k < 4; ++k) patch(l.inl[k], l.pos);
        for (int32_t f : l.more) patch(f, l.pos);
        l.more.clear();
        l.n = 0;
    }
    void jmp(Label& l) { byte(0xE9); ref(l); }
    void jcc(Cond c, Label& l) { byte(0x0F); byte(uint8_t(0x80 + c)); ref(l); }

private:
    void rel_to(const void* target) {
        const int64_t next = int64_t(reinterpret_cast<intptr_t>(buf_ + pos_ + 4));
        u32(uint32_t(int32_t(int64_t(reinterpret_cast<intptr_t>(target)) - next)));
    }
    void ref(Label& l) {
        const int32_t at = int32_t(pos_);
        u32(0);
        if (l.pos >= 0) patch(at, l.pos);
        else l.add(at);
    }
    void patch(int32_t at, int32_t target) {
        if (size_t(at) + 4 > cap_) return;
        const int32_t rel = target - (at + 4);
        std::memcpy(buf_ + at, &rel, 4);
    }

    uint8_t* buf_;
    size_t cap_;
    size_t pos_ = 0;
    bool overflow_ = false;
};

} // namespace playtendo::jit::x64
