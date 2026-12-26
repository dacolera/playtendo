#include "cores/pandora/cpu_jit.hpp"

#include <cstring>
#include <deque>
#include <functional>
#include <immintrin.h>
#include <vector>

#include "cores/pandora/cpu.hpp"
#include "jit/exec_memory.hpp"
#include "jit/x64.hpp"

namespace playtendo::pandora {

using namespace jit::x64;

namespace {

// Cache de codigo: quando enche, tudo e descartado e recompilado (dezenas de
// ms num Steam Deck). 256 MB cabem o codigo de varias fases de um jogo; a
// memoria so e ocupada a medida que o cache e usado.
constexpr size_t kCodeSize = 256u << 20;
constexpr uint32_t kMaxBlock = 128;

constexpr int32_t gpr_off(int r) { return int32_t(offsetof(CpuState, gpr) + 8 * size_t(r)); }
constexpr int32_t kHi = int32_t(offsetof(CpuState, hi));
constexpr int32_t kLo = int32_t(offsetof(CpuState, lo));
constexpr int32_t kPc = int32_t(offsetof(CpuState, pc));
constexpr int32_t kNpc = int32_t(offsetof(CpuState, npc));
constexpr int32_t kStatus = int32_t(offsetof(CpuState, status));
constexpr int32_t kLu = int32_t(offsetof(CpuState, lu));
constexpr int32_t kLuLd = int32_t(offsetof(CpuState, lu_ld));
constexpr int32_t kCause = int32_t(offsetof(CpuState, cause));
constexpr int32_t kEpc = int32_t(offsetof(CpuState, epc));
constexpr int32_t kLatch = int32_t(offsetof(CpuState, latch));
constexpr int32_t fpr_off(int r) { return int32_t(offsetof(CpuState, fpr) + 8 * size_t(r)); }
constexpr uint32_t kCu1 = 0x20000000, kFr = 0x04000000;
constexpr int32_t kInstrs = int32_t(offsetof(CpuJitCtx, instrs));
constexpr int32_t kPending = int32_t(offsetof(CpuJitCtx, pending));
constexpr int32_t kExit = int32_t(offsetof(CpuJitCtx, exit));
constexpr int32_t kNowTmp = int32_t(offsetof(CpuJitCtx, now_tmp));
constexpr int32_t kPostTmp = int32_t(offsetof(CpuJitCtx, post_tmp));
constexpr int32_t kRamLimit = int32_t(offsetof(CpuJitCtx, ram_limit));
constexpr int32_t kHostCsr = int32_t(offsetof(CpuJitCtx, host_csr));
constexpr int32_t kNearFp = int32_t(offsetof(CpuJitCtx, near_fp));
constexpr int32_t kFcr31 = int32_t(offsetof(CpuState, fcr31));
constexpr int32_t kCsrSlot = 0;

// Pilha do bloco: [rsp+8] condicao do desvio, [rsp+16] proximo pc.
constexpr int32_t kCondSlot = 8;
constexpr int32_t kNextSlot = 16;

bool is_branch(uint32_t op) {
    switch (op >> 26) {
    case 0x00: return (op & 0x3F) == 0x08 || (op & 0x3F) == 0x09;
    case 0x01: {
        const uint32_t rt = (op >> 16) & 31;
        return rt <= 3 || (rt >= 0x10 && rt <= 0x13);
    }
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07:
    case 0x14: case 0x15: case 0x16: case 0x17:
        return true;
    default: return false;
    }
}
bool is_cop0(uint32_t op) { return (op >> 26) == 0x10; }
// MFC0/MTC0 (e as de 64 bits) que podem ficar no meio do bloco: os registros
// que nao dependem da contagem de ciclos e instrucoes (Random, Count, Wired e
// Compare dependem; EntryHi troca o ASID e com ele a traducao do codigo).
// Dentro de uma entrada Count nao alcanca Compare (o limite para antes),
// entao Cause le o mesmo que leria passo a passo.
bool cop0_inline(uint32_t op) {
    const uint32_t rs = (op >> 21) & 31, rd = (op >> 11) & 31;
    if (rs != 0 && rs != 1 && rs != 4 && rs != 5) return false;
    return rd != 1 && rd != 6 && rd != 9 && rd != 10 && rd != 11;
}
bool is_cop1_branch(uint32_t op) { return (op >> 26) == 0x11 && ((op >> 21) & 31) == 8; }
bool fits32(uint64_t v) { return v == uint64_t(int64_t(int32_t(uint32_t(v)))); }

} // namespace

// Disputa com o RDP pela janela da CPU (Cpu::contention_at), sem chamada:
// now = ciclo do acesso; o banco vem de paddr (bank = -1) ou e constante.
// Com o RDP parado, out = 0 e segue para done; fora da janela, salta para
// call (quem chama faz a chamada a CpuJitHelpers::cont). Usa tmp.
static void cont_window(Emitter& e, Reg now, Reg paddr, int bank, uint32_t type, Reg out, Reg tmp, Label& call, Label& done) {
    Label zero, busy;
    // Linha de video com busca do VI, ou ainda sem janela: pela chamada.
    e.alu64_r_m(CMP, now, RBX, int32_t(offsetof(CpuState, vi_to)));
    e.jcc(AE, call);
    e.alu_m_imm(CMP, RBX, int32_t(offsetof(CpuState, vi_burst)), 0);
    e.jcc(NE, call);
    e.alu64_r_m(CMP, now, RBX, int32_t(offsetof(CpuState, rdp_busy_until)));
    e.jcc(B, busy);
    e.alu_m_imm(CMP, RBX, int32_t(offsetof(CpuState, rdp_loss)), 16);  // perda pendente: pode mover o fim
    e.jcc(AE, call);
    e.jmp(zero);
    e.bind(busy);
    e.alu64_r_m(CMP, now, RBX, int32_t(offsetof(CpuState, cont_from)));
    e.jcc(B, call);
    e.alu64_r_m(CMP, now, RBX, int32_t(offsetof(CpuState, cont_to)));
    e.jcc(AE, call);
    const int32_t pen = int32_t(offsetof(CpuState, cont_pen) + type * 8);
    const int32_t loss = int32_t(offsetof(CpuState, cont_loss) + type * 16);
    if (bank >= 0) {
        e.movzx16_r_m(tmp, RBX, loss + bank * 2);
        e.alu_m_r(ADD, RBX, int32_t(offsetof(CpuState, rdp_loss)), tmp);
        e.movzx8_r_m(out, RBX, pen + bank);
    } else {
        e.mov_r_r(tmp, paddr);
        e.shift_imm(SHR, tmp, 19);
        e.alu_r_imm(AND, tmp, 14);
        e.alu64_r_r(ADD, tmp, RBX);
        e.movzx16_r_m(tmp, tmp, loss);
        e.alu_m_r(ADD, RBX, int32_t(offsetof(CpuState, rdp_loss)), tmp);
        e.mov_r_r(tmp, paddr);
        e.shift_imm(SHR, tmp, 20);
        e.alu_r_imm(AND, tmp, 7);
        e.alu64_r_r(ADD, tmp, RBX);
        e.movzx8_r_m(out, tmp, pen);
    }
    e.jmp(done);
    e.bind(zero);
    e.alu_r_r(XOR, out, out);
    e.jmp(done);
}

// Ponte para o interpretador: uma instrucao com o estado que step() montaria.
struct CpuJitHelpers {
    static uint32_t exec(Cpu* c, uint32_t op, uint64_t pc) {
        CpuState& s = c->s;
        s.pc_cur = pc;
        s.delay = 0;
        s.branch = 0;
        s.pc = pc + 4;
        s.npc = pc + 8;
        c->extra_ = 0;
        c->time_base_ = c->jctx_.pending;
        c->exc_taken_ = false;
        c->execute(op);
        if (!c->exc_taken_) c->lu_mark(op);
        return c->extra_ | (c->exc_taken_ ? 0x80000000u : 0u);
    }
    // COP0 no meio do bloco (cop0_inline): depois de uma escrita, a entrada
    // termina se uma interrupcao ficou pronta (o passo a passo a tomaria na
    // instrucao seguinte) ou se Status mudou fora de IE e da mascara (modo,
    // EXL/ERL, CU, FR: o que o bloco e o despacho supoem).
    static uint32_t exec_cop0(Cpu* c, uint32_t op, uint64_t pc) {
        CpuState& s = c->s;
        const uint32_t old = uint32_t(s.status);
        const uint32_t r = exec(c, op, pc);
        if ((uint32_t(s.status) ^ old) & ~0xFF01u) c->jctx_.exit = 1;
        if ((s.status & 7) == 1 && (s.cause & s.status & 0xFF00)) c->jctx_.exit = 1;
        return r;
    }
    // Acesso a RDRAM com o RDP desenhando: os ciclos da disputa.
    static uint32_t cont(Cpu* c, uint32_t paddr, uint32_t type, uint64_t now) {
        return c->contention_at(paddr, type, now);
    }
    // Acesso sem cache a RDRAM: os ciclos que a CPU espera.
    static uint32_t bus(Cpu* c, uint32_t paddr, uint32_t write, uint64_t now) {
        return c->bus_access((write & 1) != 0, paddr, now, (write & 2) != 0);
    }
    // Falta de instrucoes com o RDP desenhando: os ciclos da disputa.
    static uint32_t icont(Cpu* c, uint32_t paddr, uint64_t now) {
        return c->contention_at(paddr, Cpu::kIlineFill, now);
    }
    // Delay slot: s.pc ja traz o destino escolhido pelo desvio.
    static uint32_t exec_delay(Cpu* c, uint32_t op, uint64_t pc) {
        CpuState& s = c->s;
        s.pc_cur = pc;
        s.delay = 1;
        s.branch = 0;
        s.npc = s.pc + 4;
        c->extra_ = 0;
        c->time_base_ = c->jctx_.pending;
        c->exc_taken_ = false;
        c->execute(op);
        if (!c->exc_taken_) c->lu_mark(op);
        return c->extra_ | (c->exc_taken_ ? 0x80000000u : 0u);
    }
};

CpuJit::CpuJit(Cpu& cpu) : cpu_(cpu) {
#if defined(__x86_64__)
    code_ = static_cast<uint8_t*>(jit::exec_alloc(kCodeSize));
    if (code_) {
        code_cap_ = kCodeSize;
        build_trampoline();
    }
#endif
}

CpuJit::~CpuJit() {
    for (auto*& t : tbl_) {
        delete[] t;
        t = nullptr;
    }
    for (uint32_t v : mused_) delete mtbl_[v];
    delete[] mtbl_;
    if (code_) jit::exec_release(code_, code_cap_);
}

void CpuJit::build_trampoline() {
    Emitter e(code_, code_cap_);
    // Entrada: rbx = estado, r12 = Cpu, r13 = RDRAM, ebp = limite de ciclos,
    // r15 = contexto, r14d = ciclos ja gastos nesta entrada; salta para r9.
    e.push(RBX); e.push(RBP); e.push(R12); e.push(R13); e.push(R14); e.push(R15);
    e.sub_rsp(24);
    e.mov_r64_r64(RBX, RDI);
    e.mov_r64_r64(R12, RSI);
    e.mov_r64_r64(R13, RDX);
    e.mov_r_r(RBP, RCX);
    e.mov_r64_r64(R15, R8);
    e.alu_r_r(XOR, R14, R14);
    e.jmp_r(R9);
    const size_t epi = e.size();
    e.add_rsp(24);
    e.pop(R15); e.pop(R14); e.pop(R13); e.pop(R12); e.pop(RBP); e.pop(RBX);
    e.ret();
    const size_t ret = e.size();
    e.mov_r_r(RAX, R14);
    e.jmp_to(code_ + epi);
    // Fim de bloco com o proximo pc conhecido: rax = pc (estendido de 32
    // bits), ecx = instrucoes do bloco. Conta, grava pc e npc (npc com a
    // conta em 32 bits, como a constante que o bloco gravaria) e despacha.
    const size_t dispn = e.size();
    e.alu_m_r(ADD, R15, kInstrs, RCX);
    e.alu_r_r(ADD, R14, RCX);
    e.alu_r_r(SUB, RBP, RCX);
    e.mov64_m_r(RBX, kPc, RAX);
    e.mov_r_r(RDX, RAX);
    e.alu_r_imm(ADD, RDX, 4);
    e.movsxd(RDX, RDX);
    e.mov64_m_r(RBX, kNpc, RDX);
    // Despacho: rax = proximo pc (s.pc e s.npc ja gravados).
    const size_t disp = e.size();
    Label fail;
    e.movsxd(RDX, RAX);
    e.cmp64_r_r(RDX, RAX);
    e.jcc(NE, fail);
    Label mapped_disp;
    e.mov_r_r(RCX, RAX);
    e.alu_r_imm(SUB, RCX, 0x80000000u);
    e.alu_r_imm(CMP, RCX, 0x40000000u);
    e.jcc(AE, mapped_disp);
    e.mov_r_r(RDX, RAX);
    e.alu_r_imm(AND, RDX, 3);
    e.jcc(NE, fail);
    e.mov_r_r(RDX, RCX);
    e.shift_imm(SHR, RDX, 29);
    e.alu_r_imm(AND, RCX, 0x1FFFFFFF);
    e.alu_r_m(CMP, RCX, R15, kRamLimit);
    e.jcc(A, fail);
    e.shift_imm(SHL, RDX, 11);
    e.mov_r_r(R8, RCX);
    e.shift_imm(SHR, R8, 12);
    e.alu_r_r(OR, RDX, R8);
    e.mov_r64_imm(R8, uint64_t(&tbl_[0]));
    e.mov64_r_mis(R8, R8, RDX, 3);
    e.test64_r_r(R8, R8);
    e.jcc(E, fail);
    e.alu_r_imm(AND, RCX, 0xFFC);
    e.mov64_r_mis(R8, R8, RCX, 1);
    e.test64_r_r(R8, R8);
    e.jcc(E, fail);
    e.jmp_r(R8);
    // kuseg: pagina virtual em mtbl_ com a etiqueta igual a traducao atual.
    e.bind(mapped_disp);
    e.test_r_r(RAX, RAX);
    e.jcc(S, fail);              // kseg2/kseg3
    e.test_r_imm(RAX, 3);
    e.jcc(NE, fail);
    if (!mtbl_) mtbl_ = new MPage*[Cpu::kVtlbPages]();
    e.mov_r_r(RDX, RAX);
    e.shift_imm(SHR, RDX, 12);
    e.mov_r64_imm(R8, uint64_t(mtbl_));
    e.mov64_r_mis(R8, R8, RDX, 3);
    e.test64_r_r(R8, R8);
    e.jcc(E, fail);
    e.mov_r_r(RCX, RDX);
    e.shift_imm(SHL, RCX, 2);
    e.mov_r64_imm(R9, uint64_t(reinterpret_cast<uintptr_t>(cpu_.vtlb())));
    e.mov_r_mi(RCX, R9, RCX);
    e.alu_r_imm(AND, RCX, ~2u);
    e.alu_r_m(CMP, RCX, R8, kMPageTag);
    e.jcc(NE, fail);
    e.mov_r_r(RCX, RAX);
    e.alu_r_imm(AND, RCX, 0xFFC);
    e.mov64_r_mis(R8, R8, RCX, 1);
    e.test64_r_r(R8, R8);
    e.jcc(E, fail);
    e.jmp_r(R8);
    e.bind(fail);
    e.jmp_to(code_ + ret);
    enter_ = reinterpret_cast<EnterFn>(code_);
    epilogue_ = code_ + epi;
    ret_ = code_ + ret;
    dispatch_ = code_ + disp;
    dispatch_n_ = code_ + dispn;
    // Saltos para os helpers: os blocos chamam por rel32 em vez de carregar
    // o endereco de 64 bits a cada chamada.
    while (e.size() & 15) e.byte(0xCC);
    thunk_exec_ = code_ + e.size();
    e.mov_r64_imm(RAX, uint64_t(reinterpret_cast<uintptr_t>(&CpuJitHelpers::exec)));
    e.jmp_r(RAX);
    while (e.size() & 15) e.byte(0xCC);
    thunk_exec_delay_ = code_ + e.size();
    e.mov_r64_imm(RAX, uint64_t(reinterpret_cast<uintptr_t>(&CpuJitHelpers::exec_delay)));
    e.jmp_r(RAX);
    while (e.size() & 15) e.byte(0xCC);
    thunk_icont_ = code_ + e.size();
    e.mov_r64_imm(RAX, uint64_t(reinterpret_cast<uintptr_t>(&CpuJitHelpers::icont)));
    e.jmp_r(RAX);
    while (e.size() & 15) e.byte(0xCC);
    thunk_exec_cop0_ = code_ + e.size();
    e.mov_r64_imm(RAX, uint64_t(reinterpret_cast<uintptr_t>(&CpuJitHelpers::exec_cop0)));
    e.jmp_r(RAX);
    tramp_end_ = (e.size() + 63) & ~size_t(63);
    tramp_base_ = tramp_end_;
    code_used_ = tramp_end_;
}

// Caminho rapido de cada load e store, compartilhado pelos blocos: o mesmo
// que o bloco faria no lugar (kseg0/kseg1 direto, kuseg pela copia da TLB,
// alinhamento, fim da RDRAM, marcas de codigo e do RDP, cache de dados e o
// ciclo do acerto), num lugar so. O codigo gerado inteiro de um quadro passa
// de muitos MB e nao cabia nos caches do processador: com o caminho num
// lugar so, cada acesso no bloco vira uma chamada curta.
// Entrada: rax = endereco virtual, r10 = valor (stores). Saida: ZF ligado no
// caminho rapido (rax = valor lido nos loads); desligado se o acesso fica
// com o interpretador, antes de qualquer mudanca de estado.
void CpuJit::build_mem_stubs(uint32_t ram_size) {
    flush();
    Emitter e(code_ + tramp_base_, code_cap_ - tramp_base_);
    auto mark_check = [&](const uint8_t* arr, Reg idx = RDX, Reg tmp = R8) {
        const int64_t d = int64_t(reinterpret_cast<intptr_t>(arr) - reinterpret_cast<intptr_t>(&cpu_));
        if (d == int64_t(int32_t(d))) {
            e.cmp8_mid_imm(R12, idx, int32_t(d), 0);
        } else {
            e.mov_r64_imm(tmp, uint64_t(arr));
            e.cmp8_mi_imm(tmp, idx, 0);
        }
    };
    constexpr int32_t kDtag = int32_t(offsetof(CpuState, dtag));
    constexpr int32_t kDdirty = int32_t(offsetof(CpuState, ddirty));
    constexpr int32_t kDdata = int32_t(offsetof(CpuState, ddata));
    // Falha no cache de dados, fora da linha (depois do ret do lento), com o
    // mesmo efeito de Cpu::dcache_access: a linha suja volta para a RDRAM e a
    // nova enche dela, pelos mesmos caminhos curtos de dline_writeback e
    // dline_fill. Qualquer guarda que falhe (marca do RDP, linha de codigo,
    // fora da RDRAM) vai para o lento antes de mudar o estado. Entrada: edx =
    // indice * 4, r8d = etiqueta nova, ecx = fisico, eax = virtual, r10 = valor;
    // usa rsi, rdi, r9, r11 e xmm0 e volta para o acerto.
    // Disputa com o RDP no ciclo CpuJitCtx::now_tmp (Cpu::contention): os
    // ciclos vao para r14/rbp e para now_tmp. Preserva rax, rcx, rdx, r8,
    // r9, r10 e rsi; usa rdi e r11.
    auto dcont = [&](Reg paddr, uint32_t type, bool charge = true) {
        Label call, got;
        e.mov64_r_m(R11, R15, kNowTmp);
        cont_window(e, R11, paddr, -1, type, R11, RDI, call, got);
        e.bind(call);
        e.push(RAX); e.push(RCX); e.push(RDX); e.push(R8); e.push(R9); e.push(R10); e.push(RSI);  // 7: pilha alinhada
        e.mov_r_r(RSI, paddr);
        e.mov_r64_r64(RDI, R12);
        e.mov_r_imm(RDX, type);
        e.mov_r64_r64(RCX, R11);
        e.mov_r64_imm(RAX, uint64_t(reinterpret_cast<uintptr_t>(&CpuJitHelpers::cont)));
        e.call_r(RAX);
        e.mov_r_r(R11, RAX);
        e.pop(RSI); e.pop(R10); e.pop(R9); e.pop(R8); e.pop(RDX); e.pop(RCX); e.pop(RAX);
        e.bind(got);
        if (!charge) return;  // so o valor, em r11d
        e.alu_r_r(ADD, R14, R11);
        e.alu_r_r(SUB, RBP, R11);
        e.mov64_r_m(RDI, R15, kNowTmp);
        e.alu64_r_r(ADD, RDI, R11);
        e.mov64_m_r(R15, kNowTmp, RDI);
    };
    auto dmiss = [&](Label& miss, Label& back, Label& slow, bool write) {
        Label no_wb;
        e.bind(miss);
        // Ciclo da falta, para a disputa com o RDP (Cpu::contention).
        e.mov64_r_m(RSI, RBX, int32_t(offsetof(CpuState, cycles)));
        e.alu64_r_r(ADD, RSI, R14);
        e.alu64_r_r(ADD, RSI, R11);
        {  // espera a escrita pendente largar o barramento (Cpu::wb_wait)
            Label no_wait;
            e.mov64_r_m(RDI, RBX, int32_t(offsetof(CpuState, wb_free)));
            e.alu64_r_r(SUB, RDI, RSI);
            e.jcc(BE, no_wait);
            e.alu_r_r(ADD, R14, RDI);
            e.alu_r_r(SUB, RBP, RDI);
            e.alu64_r_r(ADD, RSI, RDI);
            e.bind(no_wait);
        }
        e.mov64_m_r(R15, kNowTmp, RSI);
        e.alu_r_r(XOR, RDI, RDI);
        e.mov64_m_r(R15, kPostTmp, RDI);
        e.mov_r64_r64(R9, RBX);
        e.alu64_r_r(ADD, R9, RDX);
        e.mov_r_r(RSI, RCX);
        e.shift_imm(SHR, RSI, Cpu::kRdpMarkShift);
        mark_check(cpu_.rdp_ld_, RSI, R11);
        e.jcc(NE, slow);
        e.mov_r_m(RDI, R9, kDtag);
        e.test_r_imm(RDI, 1);
        e.jcc(E, no_wb);
        e.alu_m_imm(CMP, R9, kDdirty, 0);
        e.jcc(E, no_wb);
        e.mov_r_r(RSI, RDI);
        e.alu_r_imm(AND, RSI, ~0xFFFu);
        e.mov_r_r(RDI, RDX);
        e.shift_imm(SHL, RDI, 2);
        e.alu_r_imm(AND, RDI, 0xFF0);
        e.alu_r_r(OR, RSI, RDI);  // fisico da linha que sai
        e.alu_r_imm(CMP, RSI, ram_size - 16);
        e.jcc(A, slow);
        e.mov_r_r(RDI, RSI);
        e.shift_imm(SHR, RDI, kLineShift);
        mark_check(code_line_, RDI, R11);
        e.jcc(NE, slow);
        e.mov_r_r(RDI, RSI);
        e.shift_imm(SHR, RDI, Cpu::kRdpMarkShift);
        mark_check(cpu_.rdp_st_, RDI, R11);
        e.jcc(NE, slow);
        mark_check(cpu_.rdp_ld_, RDI, R11);
        e.jcc(NE, slow);
        e.mov_r_r(RDI, RDX);
        e.shift_imm(SHL, RDI, 2);
        e.mov_r64_r64(R11, RBX);
        e.alu64_r_r(ADD, R11, RDI);
        e.movdqu_x_m(0, R11, kDdata);
        e.movdqu_mi_x(R13, RSI, 0);
        // A linha suja nao segura a CPU: ocupa o barramento depois da falta
        // (Cpu::dcache_access), mais no mesmo megabyte da que entra (a
        // etiqueta antiga ainda esta em r9). post_tmp = disputa + custo.
        dcont(RSI, Cpu::kDlineWriteback, false);
        e.mov64_m_r(R15, kPostTmp, R11);
        static_assert(Cpu::kDcacheWritebackSame - Cpu::kDcacheWriteback == 16);
        e.alu_r_r(XOR, R11, R11);
        e.mov_r_m(RDI, R9, kDtag);
        e.alu_r_r(XOR, RDI, RCX);
        e.shift_imm(SHR, RDI, 20);
        e.setcc(E, R11);
        e.shift_imm(SHL, R11, 4);
        e.alu_r_imm(ADD, R11, Cpu::kDcacheWriteback);
        e.mov64_r_m(RDI, R15, kPostTmp);
        e.alu64_r_r(ADD, RDI, R11);
        e.mov64_m_r(R15, kPostTmp, RDI);
        e.bind(no_wb);
        e.mov_r_r(RDI, RDX);
        e.shift_imm(SHL, RDI, 2);
        e.mov_r64_r64(R11, RBX);
        e.alu64_r_r(ADD, R11, RDI);
        e.mov_r_r(RSI, RCX);
        e.alu_r_imm(AND, RSI, ~15u);
        e.movdqu_x_mi(0, R13, RSI);
        e.movdqu_m_x(R11, kDdata, 0);
        e.mov_m_r(R9, kDtag, R8);
        e.mov_m_imm(R9, kDdirty, 0);
        dcont(RCX, Cpu::kDlineFill);
        {  // linha suja: o barramento fica ocupado depois do fim da falta
            Label no_post;
            e.mov64_r_m(RDI, R15, kPostTmp);
            e.alu_r_r(OR, RDI, RDI);
            e.jcc(E, no_post);
            e.alu64_r_m(ADD, RDI, R15, kNowTmp);
            e.alu64_r_imm(ADD, RDI, int32_t(Cpu::kDcacheMiss));
            e.mov64_m_r(RBX, int32_t(offsetof(CpuState, wb_free)), RDI);
            e.bind(no_post);
        }
        e.alu_r_imm(ADD, R14, Cpu::kDcacheMiss + (write ? Cpu::kDcacheWriteMiss : 0));
        e.alu_r_imm(SUB, RBP, Cpu::kDcacheMiss + (write ? Cpu::kDcacheWriteMiss : 0));
        e.jmp(back);
    };
    // Com cache, o acerto le e escreve so a linha (CpuState::ddata), como no
    // interpretador (Cpu::dcache_access): a RDRAM nao muda nem e lida, entao
    // as marcas do RDP e a das linhas de codigo so importam sem cache. A
    // linha que enche ou volta para a RDRAM confere as dela (dmiss). O
    // vetor de marcas do RDP tem 128 KB e errava o cache do host a cada
    // acesso.
    auto dcheck = [&](Label& slow, Label& miss, Label& miss_back, bool write, bool wide) {
        Label uncached;
        e.mov_r_r(RDX, RAX);
        e.alu_r_imm(CMP, RDX, 0xA0000000u);
        e.jcc(AE, uncached);
        e.shift_imm(SHR, RDX, 2);
        e.alu_r_imm(AND, RDX, 0x7FC);
        e.mov_r_r(R8, RCX);
        e.alu_r_imm(AND, R8, 0x1FFFF000);
        e.alu_r_imm(OR, R8, 1);
        e.alu_r_mid(CMP, R8, RBX, RDX, int32_t(offsetof(CpuState, dtag)));
        e.jcc(NE, miss);
        e.bind(miss_back);
        if (write) e.mov_mid_imm(RBX, RDX, int32_t(offsetof(CpuState, ddirty)), 1);
        Label done;
        e.mov_r64_r64(R9, RBX);
        e.alu64_r_imm(ADD, R9, int32_t(offsetof(CpuState, ddata)));
        e.mov_r_r(RCX, RAX);
        e.alu_r_imm(AND, RCX, 0x1FFF);
        e.jmp(done);
        e.bind(uncached);
        if (write) {
            e.mov_r_r(RDX, RCX);
            e.shift_imm(SHR, RDX, kLineShift);
            mark_check(code_line_);
            e.jcc(NE, slow);
            e.mov_r_r(RDX, RCX);
            e.shift_imm(SHR, RDX, Cpu::kRdpMarkShift);
            mark_check(cpu_.rdp_st_);
            e.jcc(NE, slow);
        } else {
            e.mov_r_r(RDX, RCX);
            e.shift_imm(SHR, RDX, Cpu::kRdpMarkShift);
            mark_check(cpu_.rdp_ld_);
            e.jcc(NE, slow);
        }
        // Barramento (Cpu::bus_access). r11 = indice da instrucao no bloco
        // (mem_op): agora = s.cycles + r14 + r11, como cycles_so_far.
        e.mov64_r_m(RDX, RBX, int32_t(offsetof(CpuState, cycles)));
        e.alu64_r_r(ADD, RDX, R14);
        e.alu64_r_r(ADD, RDX, R11);
        e.push(RAX); e.push(RCX); e.push(RDX); e.push(R9); e.push(R10); e.push(R11); e.push(R11);  // 7: pilha alinhada
        e.mov_r64_r64(RDI, R12);
        e.mov_r_r(RSI, RCX);
        e.mov_r64_r64(RCX, RDX);
        e.mov_r_imm(RDX, (write ? 1 : 0) | (wide ? 2 : 0));
        e.mov_r64_imm(RAX, uint64_t(reinterpret_cast<uintptr_t>(&CpuJitHelpers::bus)));
        e.call_r(RAX);
        e.mov_r_r(R8, RAX);
        e.pop(R11); e.pop(R11); e.pop(R10); e.pop(R9); e.pop(RDX); e.pop(RCX); e.pop(RAX);
        e.alu_r_r(ADD, R14, R8);
        e.alu_r_r(SUB, RBP, R8);
        e.mov_r64_r64(R9, R13);
        e.bind(done);
    };
    static constexpr uint32_t kinds[] = {0x20, 0x21, 0x23, 0x24, 0x25, 0x27, 0x37, 0x31, 0x35,
                                         0x28, 0x29, 0x2B, 0x3F, 0x39, 0x3D};
    for (uint32_t kind : kinds) {
        while (e.size() & 15) e.byte(0xCC);
        mem_stub_[kind] = code_ + tramp_base_ + e.size();
        const bool is_store = kind == 0x28 || kind == 0x29 || kind == 0x2B || kind == 0x3F || kind == 0x39 || kind == 0x3D;
        uint32_t size;
        switch (kind) {
        case 0x20: case 0x24: case 0x28: size = 1; break;
        case 0x21: case 0x25: case 0x29: size = 2; break;
        case 0x37: case 0x3F: case 0x35: case 0x3D: size = 8; break;
        default: size = 4; break;
        }
        Label slow, mapped, translated, miss, miss_back;
        e.mov_r64_r64(RCX, RAX);
        e.alu64_r_imm(SUB, RCX, int32_t(0x80000000u));
        e.alu64_r_imm(CMP, RCX, 0x40000000);
        e.jcc(AE, mapped);
        e.bind(translated);
        if (size > 1) {
            e.test_r_imm(RAX, size - 1);
            e.jcc(NE, slow);
        }
        e.alu_r_imm(AND, RCX, 0x1FFFFFFF);
        e.alu_r_imm(CMP, RCX, ram_size - size);
        e.jcc(A, slow);
        if (is_store) {
            dcheck(slow, miss, miss_back, true, size == 8);
            e.mov_r64_r64(RAX, R10);
            switch (size) {
            case 1: e.mov_mi_r8(R9, RCX, RAX); break;
            case 2: e.rol16(RAX, 8); e.mov_mi_r16(R9, RCX, RAX); break;
            case 4: e.bswap(RAX); e.mov_mi_r(R9, RCX, RAX); break;
            default: e.bswap64(RAX); e.mov64_mi_r(R9, RCX, RAX); break;
            }
        } else {
            dcheck(slow, miss, miss_back, false, size == 8);
            switch (kind) {
            case 0x20: e.movsx8_r_mi(RAX, R9, RCX); e.movsxd(RAX, RAX); break;
            case 0x24: e.movzx8_r_mi(RAX, R9, RCX); break;
            case 0x21: e.movzx16_r_mi(RAX, R9, RCX); e.rol16(RAX, 8); e.movsx16_r_r(RAX, RAX); e.movsxd(RAX, RAX); break;
            case 0x25: e.movzx16_r_mi(RAX, R9, RCX); e.rol16(RAX, 8); e.movzx16_r_r(RAX, RAX); break;
            case 0x23: e.mov_r_mi(RAX, R9, RCX); e.bswap(RAX); e.movsxd(RAX, RAX); break;
            case 0x27: case 0x31: e.mov_r_mi(RAX, R9, RCX); e.bswap(RAX); break;
            default: e.mov64_r_mi(RAX, R9, RCX); e.bswap64(RAX); break;
            }
        }
        e.alu_r_r(XOR, RDX, RDX);  // ZF: caminho rapido
        e.ret();
        // kuseg pela copia da TLB (Cpu::vtlb): rcx = fisico, ou o lento.
        e.bind(mapped);
        e.mov_r64_r64(RDX, RAX);
        e.shift64_imm(SHR, RDX, 31);
        e.jcc(NE, slow);
        e.mov_r_r(RDX, RAX);
        e.shift_imm(SHR, RDX, 10);
        e.alu_r_imm(AND, RDX, ~3u);
        e.mov_r64_imm(R8, uint64_t(reinterpret_cast<uintptr_t>(cpu_.vtlb())));
        e.mov_r_mi(RDX, R8, RDX);
        e.test_r_imm(RDX, is_store ? 2 : 1);
        e.jcc(E, slow);
        e.alu_r_imm(AND, RDX, ~0xFFFu);
        e.mov_r_r(RCX, RAX);
        e.alu_r_imm(AND, RCX, 0xFFF);
        e.alu_r_r(OR, RCX, RDX);
        e.jmp(translated);
        e.bind(slow);
        e.alu_r_imm(OR, RDX, 1);  // ZF desligado: interpretador
        e.ret();
        dmiss(miss, miss_back, slow, is_store);
    }
    // ADD.S, SUB.S e MUL.S: o caminho nativo inteiro (ver fpu_s), com o
    // retorno empilhado (o slot do MXCSR fica 8 bytes acima).
    // Entrada: eax = fs, edx = ft. Saida: ZF ligado e rax = fd (FCR31 e os
    // ciclos ja em dia); desligado se fica com o interpretador, antes de
    // qualquer mudanca.
    for (uint32_t fn = 0; fn < 3; ++fn) {
        while (e.size() & 15) e.byte(0xCC);
        fpu_stub_[fn] = code_ + tramp_base_ + e.size();
        Label slow, normal, no_trap;
        e.mov_r_r(R10, RDX);
        e.mov_r_r(R9, RAX);  // fs para o custo no fim (r9 e rascunho nos stubs)
        auto bad_in = [&] {
            Label ok;
            e.mov_r_r(RCX, RAX);
            e.alu_r_imm(AND, RCX, 0x7FFFFFFF);
            e.alu_r_imm(CMP, RCX, 0x7F800000);
            e.jcc(A, slow);
            e.alu_r_imm(CMP, RCX, 0x00800000);
            e.jcc(AE, ok);
            e.test_r_r(RCX, RCX);
            e.jcc(NE, slow);
            e.bind(ok);
        };
        bad_in();
        e.movd_x_r(0, RAX);
        e.mov_r_r(RAX, R10);
        bad_in();
        e.movd_x_r(1, RAX);
        // Arredondamento ao mais proximo (FCR31 e host) e resultado normal
        // longe dos extremos (expoente 2 a 254: sem estouro, sem underflow e
        // sem denormal): a unica causa possivel e o inexato, e ela sai da
        // conta refeita em double, sem trocar o MXCSR (caro). O produto de
        // dois floats e exato em double; a soma tambem, com expoentes a ate
        // 24 de distancia; mais longe, com os dois diferentes de zero, o menor
        // fica abaixo de meio ulp do maior e a soma e inexata. O resto segue
        // pelo MXCSR, como antes.
        Label mxcsr, inexact1, have_inexact;
        e.mov_r_m(RDX, RBX, kFcr31);
        e.test_r_imm(RDX, 3);
        e.jcc(NE, mxcsr);
        e.cmp8_m_imm(R15, kNearFp, 0);
        e.jcc(E, mxcsr);
        e.movdqa_x_x(2, 0);
        e.sse_ss(fn == 0 ? 0x58 : fn == 1 ? 0x5C : 0x59, 2, 1);
        e.movd_r_x(RCX, 2);
        e.mov_r_r(RDX, RCX);
        e.shift_imm(SHR, RDX, 23);
        e.alu_r_imm(AND, RDX, 0xFF);
        e.alu_r_imm(SUB, RDX, 2);
        e.alu_r_imm(CMP, RDX, 252);
        e.jcc(A, mxcsr);  // expoente fora de 2..254
        e.cvtss2sd_x_x(3, 0);
        e.cvtss2sd_x_x(4, 1);
        if (fn != 2) {
            // Expoentes de fs (xmm0) e ft (r10); zero (expoente 0) soma exato.
            e.movd_r_x(R8, 0);
            e.shift_imm(SHR, R8, 23);
            e.alu_r_imm(AND, R8, 0xFF);
            e.mov_r_r(RDX, R10);
            e.shift_imm(SHR, RDX, 23);
            e.alu_r_imm(AND, RDX, 0xFF);
            e.alu_r_r(XOR, RCX, RCX);
            e.test_r_r(R8, R8);
            e.jcc(E, have_inexact);
            e.test_r_r(RDX, RDX);
            e.jcc(E, have_inexact);
            e.alu_r_r(SUB, R8, RDX);
            e.alu_r_imm(ADD, R8, 24);
            e.alu_r_imm(CMP, R8, 48);
            e.jcc(A, inexact1);  // |diferenca| > 24
        }
        e.sse_sd(fn == 0 ? 0x58 : fn == 1 ? 0x5C : 0x59, 3, 4);  // exato em double
        e.cvtss2sd_x_x(5, 2);
        e.alu_r_r(XOR, RCX, RCX);
        e.ucomisd_x_x(5, 3);
        e.setcc(NE, RCX);  // sem NaN: so ZF importa
        e.jmp(have_inexact);
        e.bind(inexact1);
        e.mov_r_imm(RCX, 1);
        e.bind(have_inexact);
        e.shift_imm(SHL, RCX, 5);  // como o bit PE do MXCSR
        e.movd_r_x(RAX, 2);
        e.jmp(normal);
        e.bind(mxcsr);
        e.mov_r_m(RAX, RBX, kFcr31);
        e.neg_r(RAX);  // FCR31 0, 1, 2, 3 -> RC 0, 3, 2, 1
        e.alu_r_imm(AND, RAX, 3);
        e.shift_imm(SHL, RAX, 13);
        e.alu_r_m(OR, RAX, R15, kHostCsr);
        e.mov_m_r(RSP, kCsrSlot + 8, RAX);
        e.ldmxcsr(RSP, kCsrSlot + 8);
        e.sse_ss(fn == 0 ? 0x58 : fn == 1 ? 0x5C : 0x59, 0, 1);
        e.stmxcsr(RSP, kCsrSlot + 8);
        e.ldmxcsr(R15, kHostCsr);
        e.mov_r_m(RCX, RSP, kCsrSlot + 8);
        e.test_r_imm(RCX, 0x1D);  // invalido, divisao por zero, overflow, underflow
        e.jcc(NE, slow);
        e.movd_r_x(RAX, 0);
        e.mov_r_r(RDX, RAX);
        e.alu_r_imm(AND, RDX, 0x7F800000);
        e.jcc(NE, normal);
        e.mov_r_r(RDX, RAX);
        e.alu_r_imm(AND, RDX, 0x007FFFFF);
        e.jcc(NE, slow);  // resultado denormal
        e.bind(normal);
        e.shift_imm(SHR, RCX, 5);
        e.alu_r_imm(AND, RCX, 1);
        // Causa = inexato (bit 12), flag no bit 2; com a excecao ligada, lento.
        e.mov_r_m(RDX, RBX, kFcr31);
        e.test_r_r(RCX, RCX);
        e.jcc(E, no_trap);
        e.test_r_imm(RDX, 0x80);
        e.jcc(NE, slow);
        e.bind(no_trap);
        e.alu_r_imm(AND, RDX, ~0x3F000u);
        e.mov_r_r(R8, RCX);
        e.shift_imm(SHL, R8, 12);
        e.alu_r_r(OR, RDX, R8);
        e.shift_imm(SHL, RCX, 2);
        e.alu_r_r(OR, RDX, RCX);
        e.mov_m_r(RBX, kFcr31, RDX);
        // Ciclos extras do interpretador: 2 na soma e na subtracao, 4 na
        // multiplicacao; 1 com operando que encurta a conta (Cpu::fpu_op_s:
        // zero ou infinito na soma, mantissa zerada na multiplicacao).
        // fs esta em r9 e ft em r10.
        const uint32_t extra = fn == 2 ? 4 : 2;
        Label fast;
        e.mov_r_r(RCX, R9);
        for (int k = 0; k < 2; ++k) {
            if (fn == 2) {
                e.test_r_imm(RCX, 0x007FFFFF);
                e.jcc(E, fast);
            } else {
                e.alu_r_imm(AND, RCX, 0x7FFFFFFF);
                e.jcc(E, fast);
                e.alu_r_imm(CMP, RCX, 0x7F800000);
                e.jcc(E, fast);
            }
            if (!k) e.mov_r_r(RCX, R10);
        }
        e.alu_r_imm(ADD, R14, extra);
        e.alu_r_imm(SUB, RBP, extra);
        e.alu_r_r(XOR, RDX, RDX);
        e.ret();
        e.bind(fast);
        e.alu_r_imm(ADD, R14, 1);
        e.alu_r_imm(SUB, RBP, 1);
        e.alu_r_r(XOR, RDX, RDX);
        e.ret();
        e.bind(slow);
        e.alu_r_imm(OR, RDX, 1);
        e.ret();
    }
    tramp_end_ = (tramp_base_ + e.size() + 63) & ~size_t(63);
    code_used_ = tramp_end_;
    stub_ram_ = ram_size;
}

void CpuJit::flush() {
    for (auto*& t : tbl_) {
        delete[] t;
        t = nullptr;
    }
    std::memset(code_line_, 0, sizeof code_line_);
    mapped_.clear();
    for (uint32_t v : mused_) {
        delete mtbl_[v];
        mtbl_[v] = nullptr;
    }
    mused_.clear();
    code_used_ = tramp_end_;
}

void CpuJit::invalidate_line(uint32_t line) {
    if (line >= kLines) return;
    const uint32_t page = line >> (12 - kLineShift);
    // Um bloco tem no maximo kMaxBlock instrucoes e nao cruza a pagina: os que
    // tocam a linha comecam nela ou ate 4 * kMaxBlock bytes antes. As entradas
    // so sao zeradas: blocos encadeados direto leem a celula do alvo, que
    // precisa continuar no mesmo lugar (so flush() libera).
    const uint32_t lo = line << kLineShift, hi = lo + (1u << kLineShift);
    const uint32_t from = std::max(lo - std::min(lo, 4 * kMaxBlock), page << 12);
    for (uint32_t k : {page, kPages + page})
        if (tbl_[k]) std::fill(tbl_[k] + ((from & 0xFFF) >> 2), tbl_[k] + (((hi - 1) & 0xFFF) >> 2) + 1, nullptr);
    for (uint32_t v : mused_) {
        MPage* m = mtbl_[v];
        if ((m->tag >> 12) == page) std::fill(m->cell + ((from & 0xFFF) >> 2), m->cell + (((hi - 1) & 0xFFF) >> 2) + 1, nullptr);
    }
    code_line_[line] = 0;
    ++page_gen_[page];  // blocos de codigo mapeado: a pagina inteira
    cpu_.jctx_.exit = 1;  // o bloco atual pode ter acabado de mudar
}

CpuJit::MPage* CpuJit::mpage(uint32_t vpage) {
    if (!mtbl_) mtbl_ = new MPage*[Cpu::kVtlbPages]();
    MPage*& m = mtbl_[vpage];
    if (!m) {
        m = new MPage{};
        mused_.push_back(vpage);
    }
    return m;
}

const uint8_t* CpuJit::find_or_compile(uint64_t pc, uint32_t paddr, bool mapped, bool cached) {
    const uint32_t page = paddr >> 12;
    const bool kuseg = mapped && pc < 0x80000000ull;
    MPage* mp = nullptr;
    if (kuseg) {
        mp = mpage(uint32_t(pc >> 12));
        const uint32_t tag = (paddr & ~0xFFFu) | (cached ? 1u : 4u);
        if (mp->tag != tag) {
            std::fill(std::begin(mp->cell), std::end(mp->cell), nullptr);
            mp->tag = tag;
        }
        if (const uint8_t* b = mp->cell[(pc & 0xFFF) >> 2]) return b;
    } else if (mapped) {
        auto it = mapped_.find(pc);
        if (it != mapped_.end() && it->second.paddr == paddr && it->second.gen == page_gen_[page]) return it->second.body;
    } else {
        const uint32_t idx = (((uint32_t(pc) >> 29) & 1) << 11) | page;
        if (tbl_[idx] && tbl_[idx][(paddr & 0xFFF) >> 2]) return tbl_[idx][(paddr & 0xFFF) >> 2];
    }
    // O codigo e lido direto da RDRAM: antes, o RDP termina o que escreve ali
    // (a leitura de cada bloco marcado espera o escritor dele).
    for (uint32_t m = page << (12 - Cpu::kRdpMarkShift); m < (page + 1) << (12 - Cpu::kRdpMarkShift); ++m)
        if (cpu_.rdp_ld_[m]) cpu_.bus_.phys_read(m << Cpu::kRdpMarkShift, 4);
    const uint8_t* body = compile(pc, paddr);
    if (!body) {
        flush();
        body = compile(pc, paddr);
        if (!body) return nullptr;
    }
    if (kuseg) {
        mp = mpage(uint32_t(pc >> 12));  // o flush acima pode ter liberado
        if (!mp->tag) mp->tag = (paddr & ~0xFFFu) | (cached ? 1u : 4u);
        mp->cell[(pc & 0xFFF) >> 2] = body;
    } else if (mapped) {
        mapped_[pc] = Mapped{body, paddr, page_gen_[page]};
    } else {
        const uint32_t idx = (((uint32_t(pc) >> 29) & 1) << 11) | page;
        if (!tbl_[idx]) tbl_[idx] = new const uint8_t*[1024]();
        tbl_[idx][(paddr & 0xFFF) >> 2] = body;
    }
    const uint32_t end = paddr + std::max(last_bytes_, 4u);
    for (uint32_t l = paddr >> kLineShift; l <= (end - 1) >> kLineShift && l < kLines; ++l) code_line_[l] = 1;
    return body;
}

uint32_t CpuJit::run(uint32_t budget, uint32_t paddr, bool mapped, bool cached) {
    const uint8_t* body = find_or_compile(cpu_.s.pc, paddr, mapped, cached);
    if (!body) return 0;
    cpu_.jctx_.instrs = 0;
    cpu_.jctx_.ram_limit = cpu_.fast_ram_size_ - 4;
#if defined(__x86_64__)
    // Sem flags e sem arredondamento o MXCSR nao muda durante a emulacao (o
    // interpretador e os blocos sempre voltam a esse valor): lido uma vez
    // por quadro (ver Cpu::new_frame).
    if (!csr_ok_) {
        const uint32_t csr = _mm_getcsr();
        cpu_.jctx_.host_csr = csr & ~0x603Fu;
        cpu_.jctx_.near_fp = (csr & 0xFFC0u) == 0x1F80u;
        csr_ok_ = true;
    }
#endif
    return enter_(&cpu_.s, &cpu_, cpu_.fast_ram_, budget, &cpu_.jctx_, body);
}

const uint8_t* CpuJit::compile(uint64_t pc0, uint32_t paddr0) {
    last_bytes_ = 0;
    const uint8_t* ram = cpu_.fast_ram_;
    const uint32_t ram_size = cpu_.fast_ram_size_;
    if (stub_ram_ != ram_size) build_mem_stubs(ram_size);
    if (!fits32(pc0) || !fits32(pc0 + 4 * kMaxBlock + 8)) return ret_;  // enderecos de 64 bits: interpretador
    const uint32_t page_end = (paddr0 | 0xFFF) + 1;
    auto word = [&](uint32_t pa) {
        const uint8_t* m = ram + pa;
        return (uint32_t(m[0]) << 24) | (uint32_t(m[1]) << 16) | (uint32_t(m[2]) << 8) | m[3];
    };

    // Tamanho do bloco: para antes do que nao pode ser compilado.
    uint32_t len = 0;
    bool branch_end = false, cop0_block = false, eret_end = false;
    // Linha valida do cache de instrucoes com conteudo diferente da RDRAM (a
    // RDRAM mudou e o cache nao foi invalidado): a CPU executa o que esta no
    // cache, e isso fica com o interpretador.
    auto stale = [&](uint64_t pc, uint32_t pa) {
        const uint32_t ii = (uint32_t(pc) >> 5) & 0x1FF;
        if (cpu_.s.itag[ii] != ((pa & ~0xFFFu) | 1)) return false;
        return std::memcmp(cpu_.s.idata + ii * 32, ram + (pa & ~31u), 32) != 0;
    };
    for (uint32_t pa = paddr0; len < kMaxBlock && pa + 4 <= page_end && pa + 4 <= ram_size; pa += 4) {
        if ((pa == paddr0 || !(pa & 31)) && stale(pc0 + 4 * len, pa)) break;
        const uint32_t op = word(pa);
        if (is_cop0(op) && cop0_inline(op)) {
            ++len;
            continue;
        }
        if (op == 0x42000018u) {
            // ERET fecha o bloco (o pc muda) e nao le Count nem Random: nao
            // precisa de entrada propria. Se ele libera uma interrupcao, a
            // volta ao Cpu::run logo depois a toma, como antes.
            ++len;
            eret_end = true;
            break;
        }
        if (is_cop0(op)) {
            // COP0 so no comeco do bloco: Count e Random ficam em dia.
            if (len == 0) {
                len = 1;
                cop0_block = true;
            }
            break;
        }
        if ((op >> 26) == 0x2F && ((op >> 16) & 3) == 0) {  // CACHE no de instrucoes: fecha o bloco
            ++len;
            break;
        }
        if (is_branch(op) || is_cop1_branch(op)) {
            if (pa + 8 > page_end || pa + 8 > ram_size) break;
            if (!((pa + 4) & 31) && stale(pc0 + 4 * (len + 1), pa + 4)) break;
            const uint32_t d = word(pa + 4);
            if (is_branch(d) || is_cop0(d) || is_cop1_branch(d)) break;
            const uint64_t dpc = pc0 + 4 * (len + 1);
            const uint64_t target = dpc + (uint64_t(int64_t(int16_t(op & 0xFFFF))) << 2);
            const uint64_t jtarget = (dpc & ~0x0FFFFFFFull) | (uint64_t(op & 0x03FFFFFF) << 2);
            if (!fits32(dpc + 4) || !fits32(target) || !fits32(jtarget) || !fits32(pc0 + 4 * (len + 2) + 4)) break;
            len += 2;
            branch_end = true;
            break;
        }
        ++len;
    }
    if (len == 0) return ret_;  // fica com o interpretador
    // Codigo sem cache: cada busca e uma leitura do barramento (Cpu::icache_fetch).
    {
        const uint32_t p32 = uint32_t(pc0);
        if (!(p32 >= 0x80000000u && p32 < 0xC0000000u ? p32 < 0xA0000000u : cpu_.tlb_cached(pc0))) return ret_;
    }

    if (code_cap_ - code_used_ < 256 * 1024) return nullptr;
    Emitter e(code_ + code_used_, code_cap_ - code_used_);

    // Registros (ver build_trampoline): r14d acumula os ciclos ja gastos nesta
    // entrada fora da contagem fixa do bloco (blocos anteriores e extras) e
    // ebp o que ainda resta do limite (limite - r14d).
    std::vector<Label> before(len), after(len), exc(len);
    // COP0 le Count e Random: so roda com a contabilidade em dia (entrada nova).
    if (cop0_block) {
        e.test_r_r(R14, R14);
        e.jcc_to(NE, ret_);
    }

    auto ld = [&](Reg r, int g) {
        if (g == 0) e.alu_r_r(XOR, r, r);
        else e.mov64_r_m(r, RBX, gpr_off(g));
    };
    auto ld32 = [&](Reg r, int g) {
        if (g == 0) e.alu_r_r(XOR, r, r);
        else e.mov_r_m(r, RBX, gpr_off(g));
    };
    auto st = [&](int g, Reg r) {
        if (g != 0) e.mov64_m_r(RBX, gpr_off(g), r);
    };
    auto st32s = [&](int g, Reg r) {  // grava sext32(r)
        if (g == 0) return;
        e.movsxd(r, r);
        e.mov64_m_r(RBX, gpr_off(g), r);
    };
    // Valor que chega tarde (CpuState::lu): a instrucao 0 confere o que a
    // entrada trouxe; dentro do bloco a instrucao anterior e conhecida. Quem
    // marca e a carga ou a conta da FPU (set_lu, ou o interpretador nos
    // helpers); quem vem logo depois sempre limpa.
    auto set_lu = [&](uint64_t m, bool fp_load = false) {
        if (m >> 31) {
            e.mov_r64_imm(RAX, m);
            e.mov64_m_r(RBX, kLu, RAX);
            if (fp_load) e.mov64_m_r(RBX, kLuLd, RAX);
            else e.mov64_m_imm(RBX, kLuLd, 0);
        } else {
            e.mov64_m_imm(RBX, kLu, int32_t(m));
        }
    };
    // Desvio (br): com a espera ele gasta 2 ciclos; se o limite acaba neles,
    // o interpretador para depois do desvio e o delay slot fica para a
    // proxima fatia. Aqui o desvio sai para o interpretador, sem mexer em nada.
    auto lu_pre = [&](uint32_t op, uint32_t i, bool br = false) {
        const uint64_t reads = Cpu::lu_reads(op);
        if (i == 0) {
            if (reads) {
                Label skip;
                e.mov_r64_imm(RAX, reads);
                e.alu64_r_m(AND, RAX, RBX, kLu);
                if (Cpu::lu_fp_arith(op)) {  // sem a parte que veio de LWC1/LDC1
                    e.mov64_r_m(RCX, RBX, kLuLd);
                    e.not64(RCX);
                    e.alu64_r_r(AND, RAX, RCX);
                }
                e.jcc(E, skip);
                if (br) {
                    e.alu_r_imm(CMP, RBP, 2);
                    e.jcc(LE, before[0]);
                }
                e.alu_r_imm(ADD, R14, 1);
                e.alu_r_imm(SUB, RBP, 1);
                e.bind(skip);
            }
            e.mov64_m_imm(RBX, kLu, 0);
            return;
        }
        const uint32_t prev_op = word(paddr0 + 4 * (i - 1));
        const uint64_t prev = Cpu::lu_sets(prev_op);
        if (!prev) return;
        if (Cpu::lu_wait(prev_op, op)) {
            if (br) {
                e.alu_r_imm(CMP, RBP, i + 2);
                e.jcc(LE, before[i]);
            }
            e.alu_r_imm(ADD, R14, 1);
            e.alu_r_imm(SUB, RBP, 1);
        }
        e.mov64_m_imm(RBX, kLu, 0);
    };

    auto cycles_so_far = [&](uint32_t i) {  // eax = ciclos antes da instrucao i
        e.mov_r_r(RAX, R14);
        if (i) e.alu_r_imm(ADD, RAX, i);
    };

    // Cache de instrucoes: o interpretador confere a etiqueta a cada busca;
    // dentro de uma linha so a primeira pode falhar, entao o bloco confere no
    // comeco dele e em cada inicio de linha (etiqueta e indice sao constantes).
    const uint32_t pc32 = uint32_t(pc0);
    const bool icached = pc32 >= 0x80000000u && pc32 < 0xC0000000u ? pc32 < 0xA0000000u : cpu_.tlb_cached(pc0);
    // Desvio (br): a falha pode esgotar o limite entre o desvio e o delay
    // slot; o interpretador entao para depois do desvio e o delay slot fica
    // para a proxima fatia. Aqui o desvio vai pelo interpretador e o bloco sai.
    std::function<void(uint32_t, uint32_t, uint64_t)> branch_alone;
    std::vector<std::function<void()>> deferred;  // codigo frio emitido no fim do bloco
    std::deque<Label> cold_labels;
    auto cold_label = [&]() -> Label& { return cold_labels.emplace_back(); };
    auto icheck = [&](uint64_t pc, uint32_t pa, bool br = false, uint32_t op = 0, uint32_t i = 0) {
        const int32_t off = int32_t(offsetof(CpuState, itag) + 4 * ((uint32_t(pc) >> 5) & 0x1FF));
        const uint32_t tag = (pa & ~0xFFFu) | 1;
        Label& miss = cold_label();
        Label& hit = cold_label();
        e.alu_m_imm(CMP, RBX, off, tag);
        e.jcc(NE, miss);
        e.bind(hit);
        // A falta (rara) fica fora da linha, no fim do bloco.
        deferred.push_back([&, off, tag, pc, pa, br, op, i] {
            e.bind(miss);
            e.mov_m_imm(RBX, off, tag);
            // A linha entra no cache: os 32 bytes da RDRAM (o bloco saiu dela).
            const int32_t doff = int32_t(offsetof(CpuState, idata) + (uint32_t(pc) & 0x3FE0));
            for (int32_t k = 0; k < 32; k += 8) {
                e.mov64_r_m(RAX, R13, int32_t(pa & ~31u) + k);
                e.mov64_m_r(RBX, doff + k, RAX);
            }
            // RDP desenhando: disputa (Cpu::icache_fetch).
            Label call, got;
            e.mov64_r_m(RDX, RBX, int32_t(offsetof(CpuState, cycles)));
            e.alu64_r_r(ADD, RDX, R14);
            if (i) e.alu64_r_imm(ADD, RDX, int32_t(i));
            {  // espera a escrita pendente largar o barramento (Cpu::wb_wait)
                Label no_wait;
                e.mov64_r_m(RCX, RBX, int32_t(offsetof(CpuState, wb_free)));
                e.alu64_r_r(SUB, RCX, RDX);
                e.jcc(BE, no_wait);
                e.alu_r_r(ADD, R14, RCX);
                e.alu_r_r(SUB, RBP, RCX);
                e.alu64_r_r(ADD, RDX, RCX);
                e.bind(no_wait);
            }
            cont_window(e, RDX, RDX, int((pa >> 20) & 7), Cpu::kIlineFill, RAX, RCX, call, got);
            e.bind(call);
            e.mov_r64_r64(RDI, R12);
            e.mov_r_imm(RSI, pa & ~31u);
            e.call_to(thunk_icont_);
            e.bind(got);
            e.alu_r_r(ADD, R14, RAX);
            e.alu_r_r(SUB, RBP, RAX);
            e.alu_r_imm(ADD, R14, Cpu::kIcacheMiss);
            e.alu_r_imm(SUB, RBP, Cpu::kIcacheMiss);
            if (br) {
                e.alu_r_imm(CMP, RBP, i + 1);
                e.jcc(G, hit);
                branch_alone(op, i, pc);
                return;
            }
            e.jmp(hit);
        });
    };

    // Instrucao pelo interpretador. delay: s.pc recebe o destino guardado na pilha.
    auto helper = [&](uint32_t op, uint32_t i, uint64_t pc, bool delay) {
        cycles_so_far(i);
        e.mov_m_r(R15, kPending, RAX);
        if (delay) {
            e.mov64_r_m(RAX, RSP, kNextSlot);
            e.mov64_m_r(RBX, kPc, RAX);
        }
        e.mov_r64_r64(RDI, R12);
        e.mov_r_imm(RSI, op);
        e.mov64_r_imm32(RDX, int32_t(uint32_t(pc)));
        e.call_to(delay ? thunk_exec_delay_ : thunk_exec_);
        e.test_r_r(RAX, RAX);
        e.jcc(S, exc[i]);
        e.alu_r_r(ADD, R14, RAX);
        e.alu_r_r(SUB, RBP, RAX);
        e.cmp8_m_imm(R15, kExit, 0);
        e.jcc(NE, after[i]);
    };
    auto helper_cop0 = [&](uint32_t op, uint32_t i, uint64_t pc) {
        cycles_so_far(i);
        e.mov_m_r(R15, kPending, RAX);
        e.mov_r64_r64(RDI, R12);
        e.mov_r_imm(RSI, op);
        e.mov64_r_imm32(RDX, int32_t(uint32_t(pc)));
        e.call_to(thunk_exec_cop0_);
        e.test_r_r(RAX, RAX);
        e.jcc(S, exc[i]);
        e.alu_r_r(ADD, R14, RAX);
        e.alu_r_r(SUB, RBP, RAX);
        e.cmp8_m_imm(R15, kExit, 0);
        e.jcc(NE, after[i]);
    };
    // MFC0 e MTC0 de Status e EPC sem o interpretador: as secoes criticas do
    // sistema (liga e desliga IE) e as trocas de thread os usam milhares de
    // vezes por quadro. Mesmo efeito de Cpu::cop0_read, Cpu::cop0_write e
    // das saidas de exec_cop0; no bloco o modo e sempre kernel (o COP0 e
    // utilizavel) e essas leituras e escritas nao custam ciclos extras.
    auto cop0_native = [&](uint32_t op, uint32_t i, uint64_t pc) {
        const uint32_t rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31;
        if ((rs != 0 && rs != 4) || (rd != 12 && rd != 14)) return false;
        if (rs == 0) {  // MFC0: sext32 do registro
            if (rt == 0) return true;
            e.mov_r_m(RAX, RBX, rd == 12 ? kStatus : kEpc);
            e.movsxd(RAX, RAX);
            e.mov64_m_r(RBX, gpr_off(int(rt)), RAX);
            set_lu(Cpu::lu_sets(op));
            return true;
        }
        e.alu_r_imm(ADD, R14, 1);  // MTC0 leva 2 ciclos (Cpu::cop0)
        e.alu_r_imm(SUB, RBP, 1);
        // MTC0: o valor estendido vai para o latch.
        ld32(RAX, int(rt));
        e.movsxd(RAX, RAX);
        e.mov64_m_r(RBX, kLatch, RAX);
        if (rd == 14) {
            e.mov64_m_r(RBX, kEpc, RAX);
            return true;
        }
        e.alu_r_imm(AND, RAX, 0xFF57FFFF);
        e.mov_r_m(RCX, RBX, kStatus);
        e.mov_m_r(RBX, kStatus, RAX);
        // Status mudou fora de IE e da mascara: a entrada termina.
        Label no_mode, no_irq;
        e.alu_r_r(XOR, RCX, RAX);
        e.alu_r_imm(AND, RCX, ~0xFF01u);
        e.jcc(E, no_mode);
        e.mov_m8_imm(R15, kExit, 1);
        e.bind(no_mode);
        // Interrupcao pronta (IE sem EXL e ERL, pedido na mascara): idem.
        e.mov_r_r(RCX, RAX);
        e.alu_r_imm(AND, RCX, 7);
        e.alu_r_imm(CMP, RCX, 1);
        e.jcc(NE, no_irq);
        e.alu_r_m(AND, RAX, RBX, kCause);
        e.alu_r_imm(AND, RAX, 0xFF00);
        e.jcc(E, no_irq);
        e.mov_m8_imm(R15, kExit, 1);
        e.bind(no_irq);
        // Saida depois da instrucao: pc e npc como o interpretador deixaria.
        Label& out = cold_label();
        e.cmp8_m_imm(R15, kExit, 0);
        e.jcc(NE, out);
        deferred.push_back([&e, &after, o = &out, pc, i] {
            e.bind(*o);
            e.mov64_r_imm32(RAX, int32_t(uint32_t(pc + 4)));
            e.mov64_m_r(RBX, kPc, RAX);
            e.mov64_r_imm32(RAX, int32_t(uint32_t(pc + 8)));
            e.mov64_m_r(RBX, kNpc, RAX);
            e.jmp(after[i]);
        });
        return true;
    };
    branch_alone = [&](uint32_t op, uint32_t i, uint64_t pc) {
        lu_pre(op, i);  // sem a saida do limite: o desvio ja vai sozinho
        helper(op, i, pc, false);
        e.jmp(after[i]);
    };

    // Caminhos lentos fora da linha: o rapido segue direto e o lento (no fim
    // do bloco) chama o interpretador e volta para depois da instrucao.
    struct Cold { Label* slow; Label* back; uint32_t op, i; uint64_t pc; bool delay; };
    std::vector<Cold> colds;
    // Acesso a kuseg pela copia da TLB (Cpu::vtlb), fora da linha: rcx = fisico
    // e volta para o caminho de kseg0; sem entrada, para o lento.
    struct MappedPath { Label* entry; Label* back; Label* slow; bool store; };
    std::vector<MappedPath> mapped_paths;
    auto cold = [&](Label& slow, uint32_t op, uint32_t i, uint64_t pc, bool delay) {
        Label& back = cold_labels.emplace_back();
        e.bind(back);
        colds.push_back({&slow, &back, op, i, pc, delay});
    };

    // COP1 utilizavel (Status.CU1); senao o interpretador toma a excecao.
    auto cu1_check = [&](Label& slow) {
        e.mov_r_m(RDX, RBX, kStatus);
        e.alu_r_imm(AND, RDX, kCu1);
        e.jcc(E, slow);
    };
    // Registros da FPU: com FR = 0 os impares sao a metade alta dos pares.
    // Usa RDX como temporario.
    auto fr_split = [&](int r, auto&& fr1, auto&& fr0) {
        if (!(r & 1)) {  // par: o mesmo lugar nos dois modos
            fr1();
            return;
        }
        Label is_fr1, out;
        e.mov_r_m(RDX, RBX, kStatus);
        e.alu_r_imm(AND, RDX, kFr);
        e.jcc(NE, is_fr1);
        fr0();
        e.jmp(out);
        e.bind(is_fr1);
        fr1();
        e.bind(out);
    };
    auto fpr_s_load = [&](Reg dst, int r) {
        fr_split(r, [&] { e.mov_r_m(dst, RBX, fpr_off(r)); }, [&] { e.mov_r_m(dst, RBX, fpr_off(r & ~1) + 4); });
    };
    auto fpr_s_store = [&](int r, Reg src) {
        fr_split(r, [&] { e.mov_m_r(RBX, fpr_off(r), src); }, [&] { e.mov_m_r(RBX, fpr_off(r & ~1) + 4, src); });
    };
    // Operacoes aritmeticas (ver Cpu::src_s/dst_s): com FR = 0 a origem fs le
    // o par (ignora o bit baixo); ft e fd sao o registro do indice, e o
    // destino tem os 32 bits de cima zerados (src chega estendido com zeros).
    auto arith_s_load = [&](Reg dst, int r) {
        fr_split(r, [&] { e.mov_r_m(dst, RBX, fpr_off(r)); }, [&] { e.mov_r_m(dst, RBX, fpr_off(r & ~1)); });
    };
    auto arith_s_store = [&](int r, Reg src) { e.mov64_m_r(RBX, fpr_off(r), src); };
    auto fpr_d_load = [&](Reg dst, int r) {
        fr_split(r, [&] { e.mov64_r_m(dst, RBX, fpr_off(r)); }, [&] { e.mov64_r_m(dst, RBX, fpr_off(r & ~1)); });
    };
    auto fpr_d_store = [&](int r, Reg src) {
        fr_split(r, [&] { e.mov64_m_r(RBX, fpr_off(r), src); }, [&] { e.mov64_m_r(RBX, fpr_off(r & ~1), src); });
    };

    // Contas da FPU mais comuns (ADD/SUB/MUL/MOV/TRUNC.W/C.cond em precisao
    // simples e CVT.S.W). O caminho nativo cobre o caso comum, em que a unica
    // causa possivel e o inexato com a excecao dele desligada; todo o resto
    // volta ao interpretador antes de qualquer mudanca de estado.
    auto fpu_s = [&](uint32_t op, uint32_t i, uint64_t pc, bool delay) {
        const int ft = (op >> 16) & 31, fs = (op >> 11) & 31, fd = (op >> 6) & 31;
        const uint32_t fmt = (op >> 21) & 31, fn = op & 0x3F;
        Label& slow = cold_label();
        cu1_check(slow);
        // Expoente 255 (NaN, e infinito se inf_ruim) ou denormal: lento.
        auto bad_in = [&](Reg r, bool inf_bad, bool den_bad) {
            Label ok;
            e.mov_r_r(RCX, r);
            e.alu_r_imm(AND, RCX, 0x7FFFFFFF);
            e.alu_r_imm(CMP, RCX, 0x7F800000);
            e.jcc(inf_bad ? AE : A, slow);
            if (den_bad) {
                e.alu_r_imm(CMP, RCX, 0x00800000);
                e.jcc(AE, ok);
                e.test_r_r(RCX, RCX);
                e.jcc(NE, slow);
            }
            e.bind(ok);
        };
        // Conta no modo de arredondamento do FCR31; RCX = MXCSR depois dela.
        auto with_round = [&](auto&& emit_op) {
            e.mov_r_m(RAX, RBX, kFcr31);
            e.neg_r(RAX);  // FCR31 0, 1, 2, 3 -> RC 0, 3, 2, 1
            e.alu_r_imm(AND, RAX, 3);
            e.shift_imm(SHL, RAX, 13);
            e.alu_r_m(OR, RAX, R15, kHostCsr);
            e.mov_m_r(RSP, kCsrSlot, RAX);
            e.ldmxcsr(RSP, kCsrSlot);
            emit_op();
            e.stmxcsr(RSP, kCsrSlot);
            e.ldmxcsr(R15, kHostCsr);
            e.mov_r_m(RCX, RSP, kCsrSlot);
        };
        // fpu_check com causa = RCX (0 ou 1, o inexato): causa no bit 12,
        // flag no bit 2; inexato com a excecao ligada vai para o lento.
        auto check_inexact = [&] {
            e.mov_r_m(RDX, RBX, kFcr31);
            Label no_trap;
            e.test_r_r(RCX, RCX);
            e.jcc(E, no_trap);
            e.test_r_imm(RDX, 0x80);
            e.jcc(NE, slow);
            e.bind(no_trap);
            e.alu_r_imm(AND, RDX, ~0x3F000u);
            e.mov_r_r(R8, RCX);
            e.shift_imm(SHL, R8, 12);
            e.alu_r_r(OR, RDX, R8);
            e.shift_imm(SHL, RCX, 2);
            e.alu_r_r(OR, RDX, RCX);
            e.mov_m_r(RBX, kFcr31, RDX);
        };
        if (fmt == 0x14) {  // CVT.S.W: so o inexato e possivel
            arith_s_load(RAX, fs);
            e.mov_m_r(RSP, kCsrSlot + 4, RAX);
            with_round([&] {
                e.mov_r_m(RAX, RSP, kCsrSlot + 4);
                e.cvtsi2ss_x_r(0, RAX);
            });
            e.shift_imm(SHR, RCX, 5);
            e.alu_r_imm(AND, RCX, 1);
            check_inexact();
            e.movd_r_x(RAX, 0);
            arith_s_store(fd, RAX);
            // Como Cpu::fpu_op_int (console: 7 ciclos com o uso; o inteiro
            // zero, guardado no slot, encurta a conversao).
            Label zero_in, charged;
            e.mov_r_m(RCX, RSP, kCsrSlot + 4);
            e.test_r_r(RCX, RCX);
            e.jcc(E, zero_in);
            e.alu_r_imm(ADD, R14, 4);
            e.alu_r_imm(SUB, RBP, 4);
            e.jmp(charged);
            e.bind(zero_in);
            e.alu_r_imm(ADD, R14, 1);
            e.alu_r_imm(SUB, RBP, 1);
            e.bind(charged);
        } else if (fn == 6) {  // MOV.S: copia os 64 bits (de fs, o par com FR = 0)
            fr_split(fs, [&] { e.mov64_r_m(RAX, RBX, fpr_off(fs)); }, [&] { e.mov64_r_m(RAX, RBX, fpr_off(fs & ~1)); });
            e.mov64_m_r(RBX, fpr_off(fd), RAX);
        } else if (fn >= 0x30) {  // C.cond.S sem NaN: causa 0, so o bit C muda
            const uint32_t c = fn & 15;
            arith_s_load(RAX, fs);
            bad_in(RAX, false, false);
            e.movd_x_r(0, RAX);
            e.mov_r_m(RAX, RBX, fpr_off(ft));  // ft: indice cru
            bad_in(RAX, false, false);
            e.movd_x_r(1, RAX);
            e.mov_r_m(RDX, RBX, kFcr31);
            e.alu_r_imm(AND, RDX, ~(0x3F000u | 0x800000u));
            if (c & 6) {
                e.alu_r_r(XOR, RCX, RCX);
                e.ucomiss_x_x(0, 1);
                e.setcc((c & 6) == 6 ? BE : (c & 2) ? E : B, RCX);
                e.shift_imm(SHL, RCX, 23);
                e.alu_r_r(OR, RDX, RCX);
            }
            e.mov_m_r(RBX, kFcr31, RDX);
        } else if (fn == 0x0D) {  // TRUNC.W.S com |x| < 2^31
            arith_s_load(RAX, fs);
            bad_in(RAX, true, true);
            e.alu_r_imm(CMP, RCX, 0x4F000000);
            e.jcc(AE, slow);
            e.movd_x_r(0, RAX);
            e.cvttss2si_r_x(RAX, 0);
            e.cvtsi2ss_x_r(1, RAX);  // exato: o valor truncado cabe num float
            e.alu_r_r(XOR, RCX, RCX);
            e.ucomiss_x_x(0, 1);
            e.setcc(NE, RCX);  // inexato se mudou (sem NaN nao ha PF)
            e.mov_m_r(RSP, kCsrSlot + 4, RAX);
            check_inexact();
            e.mov_r_m(RAX, RSP, kCsrSlot + 4);
            arith_s_store(fd, RAX);
            e.alu_r_imm(ADD, R14, 4);  // como Cpu::fpu_op_s
            e.alu_r_imm(SUB, RBP, 4);
        } else {  // ADD.S, SUB.S, MUL.S: o caminho nativo fica no stub (build_mem_stubs)
            arith_s_load(RAX, fs);
            e.mov_r_m(RDX, RBX, fpr_off(ft));  // ft: indice cru
            e.call_to(fpu_stub_[fn]);
            e.jcc(NE, slow);
            arith_s_store(fd, RAX);
        }
        cold(slow, op, i, pc, delay);
        if (const uint64_t m = Cpu::lu_sets(op)) set_lu(m);
    };

    // Load/store: o caminho rapido fica nos stubs (build_mem_stubs); o lento,
    // no interpretador.
    auto mem_op = [&](uint32_t op, uint32_t i, uint64_t pc, bool delay) {
        const uint32_t kind = op >> 26;
        const int rs = (op >> 21) & 31, rt = (op >> 16) & 31;
        const int32_t imm = int32_t(int16_t(op & 0xFFFF));
        const bool is_store = kind == 0x28 || kind == 0x29 || kind == 0x2B || kind == 0x3F || kind == 0x39 || kind == 0x3D;
        const bool fpu = kind == 0x31 || kind == 0x35 || kind == 0x39 || kind == 0x3D;
        Label& slow = cold_label();
        if (fpu) cu1_check(slow);
        if (is_store) {
            if (kind == 0x39) fpr_s_load(R10, rt);
            else if (kind == 0x3D) fpr_d_load(R10, rt);
            else ld(R10, rt);
        }
        ld(RAX, rs);
        if (imm) e.alu64_r_imm(ADD, RAX, imm);
        e.mov_r_imm(R11, i);  // para o buffer de escrita (dcheck)
        e.call_to(mem_stub_[kind]);  // ver build_mem_stubs
        e.jcc(NE, slow);
        if (kind == 0x31) fpr_s_store(rt, RAX);
        else if (kind == 0x35) fpr_d_store(rt, RAX);
        else if (!is_store) st(rt, RAX);
        cold(slow, op, i, pc, delay);
        set_lu(Cpu::lu_sets(op), fpu && !is_store);
    };

    // Instrucao que nao e desvio.
    auto plain = [&](uint32_t op, uint32_t i, uint64_t pc, bool delay) {
        const int rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31, sa = (op >> 6) & 31;
        const int32_t imm = int32_t(int16_t(op & 0xFFFF));
        const uint32_t uimm = op & 0xFFFF;
        switch (op >> 26) {
        case 0x00:
            switch (op & 0x3F) {
            case 0x00: case 0x02:
                if (rd == 0) return;
                ld32(RAX, rt);
                if (sa) e.shift_imm((op & 0x3F) == 0 ? SHL : SHR, RAX, uint8_t(sa));
                st32s(rd, RAX);
                return;
            case 0x03:
                if (rd == 0) return;
                ld(RAX, rt);
                if (sa) e.shift64_imm(SAR, RAX, uint8_t(sa));
                st32s(rd, RAX);
                return;
            case 0x04: case 0x06:
                if (rd == 0) return;
                ld32(RCX, rs);
                ld32(RAX, rt);
                e.shift_cl((op & 0x3F) == 4 ? SHL : SHR, RAX);
                st32s(rd, RAX);
                return;
            case 0x07:
                if (rd == 0) return;
                ld32(RCX, rs);
                e.alu_r_imm(AND, RCX, 31);
                ld(RAX, rt);
                e.shift64_cl(SAR, RAX);
                st32s(rd, RAX);
                return;
            case 0x0F: return;  // SYNC
            case 0x10: case 0x12:
                if (rd == 0) return;
                e.mov64_r_m(RAX, RBX, (op & 0x3F) == 0x10 ? kHi : kLo);
                st(rd, RAX);
                return;
            case 0x11: case 0x13:
                ld(RAX, rs);
                e.mov64_m_r(RBX, (op & 0x3F) == 0x11 ? kHi : kLo, RAX);
                return;
            case 0x14: case 0x16: case 0x17:
                if (rd == 0) return;
                ld32(RCX, rs);
                ld(RAX, rt);
                e.shift64_cl((op & 0x3F) == 0x14 ? SHL : (op & 0x3F) == 0x16 ? SHR : SAR, RAX);
                st(rd, RAX);
                return;
            case 0x20: case 0x22: case 0x2C: case 0x2E: {  // ADD, SUB, DADD, DSUB: excecao em overflow
                const uint32_t f = op & 0x3F;
                const bool dw = f >= 0x2C;
                Label& slow = cold_label();
                if (dw) {
                    ld(RAX, rs);
                    ld(RCX, rt);
                    e.alu64_r_r((f & 2) ? SUB : ADD, RAX, RCX);
                } else {
                    ld32(RAX, rs);
                    ld32(RCX, rt);
                    e.alu_r_r((f & 2) ? SUB : ADD, RAX, RCX);
                }
                e.jcc(O, slow);
                if (dw) st(rd, RAX);
                else st32s(rd, RAX);
                cold(slow, op, i, pc, delay);
                return;
            }
            case 0x21: case 0x23:
                if (rd == 0) return;
                ld32(RAX, rs);
                ld32(RCX, rt);
                e.alu_r_r((op & 0x3F) == 0x21 ? ADD : SUB, RAX, RCX);
                st32s(rd, RAX);
                return;
            case 0x24: case 0x25: case 0x26: case 0x27: case 0x2D: case 0x2F: {
                if (rd == 0) return;
                const uint32_t f = op & 0x3F;
                ld(RAX, rs);
                ld(RCX, rt);
                const Alu a = f == 0x24 ? AND : f == 0x26 ? XOR : f == 0x2D ? ADD : f == 0x2F ? SUB : OR;
                e.alu64_r_r(a, RAX, RCX);
                if (f == 0x27) e.not64(RAX);
                st(rd, RAX);
                return;
            }
            case 0x2A: case 0x2B:
                if (rd == 0) return;
                ld(RAX, rs);
                ld(RCX, rt);
                e.alu_r_r(XOR, RDX, RDX);
                e.cmp64_r_r(RAX, RCX);
                e.setcc((op & 0x3F) == 0x2A ? L : B, RDX);
                st(rd, RDX);
                return;
            case 0x38: case 0x3A: case 0x3B: case 0x3C: case 0x3E: case 0x3F: {
                if (rd == 0) return;
                const uint32_t f = op & 0x3F;
                const uint8_t n = uint8_t(sa + (f >= 0x3C ? 32 : 0));
                ld(RAX, rt);
                const Shift k = (f & 3) == 0 ? SHL : (f & 3) == 2 ? SHR : SAR;
                if (n) e.shift64_imm(k, RAX, n);
                st(rd, RAX);
                return;
            }
            default:
                helper(op, i, pc, delay);
                return;
            }
        case 0x08: case 0x18: {  // ADDI, DADDI: excecao em overflow
            Label& slow = cold_label();
            if ((op >> 26) == 0x08) {
                ld32(RAX, rs);
                e.alu_r_imm(ADD, RAX, uint32_t(imm));
            } else {
                ld(RAX, rs);
                e.alu64_r_imm(ADD, RAX, imm);
            }
            e.jcc(O, slow);
            if ((op >> 26) == 0x08) st32s(rt, RAX);
            else st(rt, RAX);
            cold(slow, op, i, pc, delay);
            return;
        }
        case 0x11: {  // COP1: transferencias e as contas simples de precisao simples
            const uint32_t fmt = (op >> 21) & 31;
            const uint32_t fn = op & 0x3F;
            if ((fmt == 0x10 && (fn <= 2 || fn == 6 || fn == 0x0D || fn >= 0x30)) || (fmt == 0x14 && fn == 0x20)) {
                fpu_s(op, i, pc, delay);
                return;
            }
            if (fmt != 0 && fmt != 1 && fmt != 4 && fmt != 5) {
                helper(op, i, pc, delay);
                return;
            }
            Label& slow = cold_label();
            cu1_check(slow);
            switch (fmt) {
            case 0:  // MFC1
                if (rt != 0) {
                    fpr_s_load(RAX, rd);
                    st32s(rt, RAX);
                }
                break;
            case 1:  // DMFC1
                if (rt != 0) {
                    fpr_d_load(RAX, rd);
                    st(rt, RAX);
                }
                break;
            case 4:  // MTC1
                ld32(RAX, rt);
                fpr_s_store(rd, RAX);
                break;
            default:  // DMTC1
                ld(RAX, rt);
                fpr_d_store(rd, RAX);
                break;
            }
            cold(slow, op, i, pc, delay);
            return;
        }
        case 0x09:
            if (rt == 0) return;
            ld32(RAX, rs);
            if (imm) e.alu_r_imm(ADD, RAX, uint32_t(imm));
            st32s(rt, RAX);
            return;
        case 0x19:
            if (rt == 0) return;
            ld(RAX, rs);
            if (imm) e.alu64_r_imm(ADD, RAX, imm);
            st(rt, RAX);
            return;
        case 0x0A: case 0x0B:
            if (rt == 0) return;
            ld(RAX, rs);
            e.alu_r_r(XOR, RCX, RCX);
            e.alu64_r_imm(CMP, RAX, imm);
            e.setcc((op >> 26) == 0x0A ? L : B, RCX);
            st(rt, RCX);
            return;
        case 0x0C: case 0x0D: case 0x0E:
            if (rt == 0) return;
            ld(RAX, rs);
            if ((op >> 26) == 0x0C) e.alu64_r_imm(AND, RAX, int32_t(uimm));
            else if (uimm) e.alu64_r_imm((op >> 26) == 0x0D ? OR : XOR, RAX, int32_t(uimm));
            st(rt, RAX);
            return;
        case 0x0F:
            if (rt == 0) return;
            e.mov64_m_imm(RBX, gpr_off(rt), int32_t(uimm << 16));
            return;
        case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x27: case 0x37:
        case 0x28: case 0x29: case 0x2B: case 0x3F:
        case 0x31: case 0x35: case 0x39: case 0x3D:
            mem_op(op, i, pc, delay);
            return;
        default:
            helper(op, i, pc, delay);
            return;
        }
    };

    auto chain = [&](uint32_t n) {  // rax = proximo pc: segue para o bloco seguinte
        e.alu_m_imm(ADD, R15, kInstrs, n);
        e.alu_r_imm(ADD, R14, n);
        e.alu_r_imm(SUB, RBP, n);
        e.jmp_to(dispatch_);
    };
    // Proximo pc conhecido na compilacao: o despacho comum (dispatch_n_) conta
    // as instrucoes, grava pc e npc e segue para o bloco daquele pc. Antes
    // cada saida trazia a propria busca na tabela; o codigo gerado de um
    // quadro passava de muitos MB e nao cabia nos caches do processador.
    auto to_next = [&](uint32_t n, uint64_t next) {
        e.mov64_r_imm32(RAX, int32_t(uint32_t(next)));
        e.mov_r_imm(RCX, n);
        e.jmp_to(dispatch_n_);
    };

    if (icached) {
        // Mesma condicao de entrada da instrucao 0 (ver o laco abaixo).
        e.alu_r_imm(CMP, RBP, branch_end && len == 2 ? 1 : 0);
        e.jcc(LE, before[0]);
        icheck(pc0, paddr0, branch_end && len == 2, word(paddr0), 0);
    }

    bool idle = false;
    // Laco ocioso (desvio incondicional para si mesmo com nop no delay slot):
    // cada volta so gasta 2 ciclos e 2 instrucoes, entao as voltas que cabem
    // no limite sao contadas de uma vez; a ultima checagem sai como antes.
    if (len == 2 && branch_end && !cop0_block && word(paddr0 + 4) == 0) {
        const uint32_t op = word(paddr0);
        const bool self_b = op == 0x1000FFFFu;  // beq zero, zero, .
        const bool self_j = (op >> 26) == 0x02 && (op & 0x03FFFFFF) == ((uint32_t(pc0) >> 2) & 0x03FFFFFF) &&
                            ((pc0 + 4) & ~0x0FFFFFFFull) == (pc0 & ~0x0FFFFFFFull);
        // Com o delay slot em outra linha do cache a primeira volta pode
        // falhar duas vezes: o laco segue o caminho comum (raro).
        const bool split = icached && !((uint32_t(pc0) + 4) & 31);
        if ((self_b || self_j) && !split) {
            idle = true;
            Label skip;
            e.alu_r_imm(CMP, RBP, 1);
            e.jcc(LE, skip);
            e.mov_r_r(RAX, RBP);
            e.shift_imm(SHR, RAX, 1);
            e.alu_r_r(ADD, RAX, RAX);
            e.alu_m_r(ADD, R15, kInstrs, RAX);
            e.alu_r_r(ADD, R14, RAX);
            e.alu_r_r(SUB, RBP, RAX);
            e.bind(skip);
        }
    }

    Label likely_skip;
    bool likely_used = false;
    uint64_t pc = pc0;
    for (uint32_t i = 0; i < len; ++i, pc += 4) {
        const uint32_t op = word(paddr0 + 4 * i);
        const bool br = branch_end && i + 2 == len;
        // Limite: o desvio so entra com espaco para ele e o delay slot. ebp
        // guarda o que resta do limite (limite - r14d), com sinal: extras do
        // interpretador podem passar do limite.
        if (i || !icached || idle) {  // com cache, a instrucao 0 ja passou pela conferencia (antes da etiqueta)
            e.alu_r_imm(CMP, RBP, br ? i + 1 : i);
            e.jcc(LE, before[i]);
        }
        if (icached && i && !(uint32_t(pc) & 31)) icheck(pc, paddr0 + 4 * i, br, op, i);
        lu_pre(op, i, br);
        if (cop0_block || (eret_end && i + 1 == len)) {
            helper(op, i, pc, false);
            e.jmp(after[i]);  // o pc pode ter mudado (ERET)
            break;
        }
        if (!br) {
            if (is_cop0(op)) {
                if (!cop0_native(op, i, pc)) helper_cop0(op, i, pc);
            }
            else plain(op, i, pc, false);
            continue;
        }
        const int rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31;
        const uint64_t dpc = pc + 4;
        const uint64_t link = pc + 8;
        const uint64_t target = dpc + (uint64_t(int64_t(int16_t(op & 0xFFFF))) << 2);
        const uint64_t jtarget = (dpc & ~0x0FFFFFFFull) | (uint64_t(op & 0x03FFFFFF) << 2);
        bool likely = false;
        // Condicao em al (com os registros de antes do delay slot).
        auto cond = [&](Cond c, bool vs_rt) {
            ld(RAX, rs);
            if (vs_rt && rt != 0) e.alu64_r_m(CMP, RAX, RBX, gpr_off(rt));
            else e.alu64_r_imm(CMP, RAX, 0);
            e.setcc(c, RAX);
            e.mov8_m_r(RSP, kCondSlot, RAX);
            e.mov64_r_imm32(RCX, int32_t(uint32_t(dpc + 4)));
            e.mov64_r_imm32(RDX, int32_t(uint32_t(target)));
            e.cmp8_m_imm(RSP, kCondSlot, 0);
            e.cmov64(NE, RCX, RDX);
            e.mov64_m_r(RSP, kNextSlot, RCX);
        };
        switch (op >> 26) {
        case 0x00:
            ld(RAX, rs);
            e.mov64_m_r(RSP, kNextSlot, RAX);
            if ((op & 0x3F) == 0x09 && rd != 0) e.mov64_m_imm(RBX, gpr_off(rd), int32_t(uint32_t(link)));
            break;
        case 0x01: {
            const uint32_t k = rt & 3;
            cond((k & 1) ? GE : L, false);
            if (rt & 0x10) e.mov64_m_imm(RBX, gpr_off(31), int32_t(uint32_t(link)));
            likely = k >= 2;
            break;
        }
        case 0x02: case 0x03:
            e.mov64_m_imm(RSP, kNextSlot, int32_t(uint32_t(jtarget)));
            if ((op >> 26) == 0x03) e.mov64_m_imm(RBX, gpr_off(31), int32_t(uint32_t(link)));
            break;
        case 0x11: {  // BC1F/BC1T/BC1FL/BC1TL: com COP1 desligado o interpretador toma a excecao
            cu1_check(before[i]);
            e.mov_r_m(RAX, RBX, kFcr31);
            e.test_r_imm(RAX, 0x00800000);
            e.setcc((rt & 1) ? NE : E, RAX);
            e.mov8_m_r(RSP, kCondSlot, RAX);
            e.mov64_r_imm32(RCX, int32_t(uint32_t(dpc + 4)));
            e.mov64_r_imm32(RDX, int32_t(uint32_t(target)));
            e.cmp8_m_imm(RSP, kCondSlot, 0);
            e.cmov64(NE, RCX, RDX);
            e.mov64_m_r(RSP, kNextSlot, RCX);
            likely = rt & 2;
            break;
        }
        case 0x04: case 0x14: cond(E, true); likely = (op >> 26) == 0x14; break;
        case 0x05: case 0x15: cond(NE, true); likely = (op >> 26) == 0x15; break;
        case 0x06: case 0x16: cond(LE, false); likely = (op >> 26) == 0x16; break;
        case 0x07: case 0x17: cond(G, false); likely = (op >> 26) == 0x17; break;
        default: break;
        }
        if (likely) {
            e.cmp8_m_imm(RSP, kCondSlot, 0);
            e.jcc(E, likely_skip);
            likely_used = true;
        }
        // Delay slot.
        ++i;
        pc += 4;
        // O indice entra no ciclo da falta (disputa com o RDP).
        if (icached && !(uint32_t(pc) & 31)) icheck(pc, paddr0 + 4 * i, false, 0, i);
        lu_pre(word(paddr0 + 4 * i), i);
        plain(word(paddr0 + 4 * i), i, pc, true);
        auto to_const = [&](uint32_t n, uint64_t next) { to_next(n, next); };
        const uint32_t kind = op >> 26;
        if (kind == 0x02 || kind == 0x03) {  // J, JAL: destino fixo
            to_const(len, jtarget);
        } else if (kind != 0x00) {  // desvios condicionais: os dois destinos sao fixos
            Label not_taken;
            e.cmp8_m_imm(RSP, kCondSlot, 0);
            e.jcc(E, not_taken);
            to_const(len, target);
            e.bind(not_taken);
            to_const(len, dpc + 4);
        } else {  // JR, JALR
            e.mov64_r_m(RAX, RSP, kNextSlot);
            e.mov64_m_r(RBX, kPc, RAX);
            e.mov64_r_m(RCX, RSP, kNextSlot);
            e.alu64_r_imm(ADD, RCX, 4);
            e.mov64_m_r(RBX, kNpc, RCX);
            chain(len);
        }
        if (likely_used) {
            // Desvio "likely" nao tomado: o delay slot e anulado, mas ainda
            // ocupa um ciclo (Cpu::branch).
            e.bind(likely_skip);
            e.alu_r_imm(ADD, R14, 1);
            e.alu_r_imm(SUB, RBP, 1);
            to_const(len - 1, dpc + 4);
        }
    }
    if (!branch_end && !cop0_block) to_next(len, pc0 + 4 * uint64_t(len));
    for (const MappedPath& m : mapped_paths) {
        e.bind(*m.entry);
        e.mov_r64_r64(RDX, RAX);
        e.shift64_imm(SHR, RDX, 31);
        e.jcc(NE, *m.slow);           // fora dos primeiros 2 GB
        e.mov_r_r(RDX, RAX);
        e.shift_imm(SHR, RDX, 10);
        e.alu_r_imm(AND, RDX, ~3u);   // (va >> 12) * 4
        e.mov_r64_imm(R8, uint64_t(reinterpret_cast<uintptr_t>(cpu_.vtlb())));
        e.mov_r_mi(RDX, R8, RDX);
        e.test_r_imm(RDX, m.store ? 2 : 1);
        e.jcc(E, *m.slow);
        e.alu_r_imm(AND, RDX, ~0xFFFu);
        e.mov_r_r(RCX, RAX);
        e.alu_r_imm(AND, RCX, 0xFFF);
        e.alu_r_r(OR, RCX, RDX);
        e.jmp(*m.back);
    }
    for (const Cold& c : colds) {
        e.bind(*c.slow);
        helper(c.op, c.i, c.pc, c.delay);
        e.jmp(*c.back);
    }
    for (auto& d : deferred) d();
    // Saidas: cada instrucao so poe o seu indice em eax e salta para a cauda
    // comum do bloco, que monta pc/npc e volta ao C++.
    Label common_before, common_finish;
    bool any_before = false, any_finish = false;
    for (uint32_t i = 0; i < len; ++i) {
        if (before[i].pending()) {
            e.bind(before[i]);
            e.mov_r_imm(RAX, i);
            e.jmp(common_before);
            any_before = true;
        }
        if (exc[i].pending()) {
            e.bind(exc[i]);
            e.alu_r_imm(AND, RAX, 0x7FFFFFFF);
            e.alu_r_r(ADD, R14, RAX);
            e.jmp(after[i]);
        }
        if (after[i].pending()) {
            e.bind(after[i]);
            e.mov_r_imm(RAX, i + 1);
            e.jmp(common_finish);
            any_finish = true;
        }
    }
    if (any_before) {
        // pc = pc0 + 4 * eax (o bloco inteiro cabe em 32 bits com sinal).
        e.bind(common_before);
        e.mov_r_r(RCX, RAX);
        e.shift_imm(SHL, RCX, 2);
        e.alu_r_imm(ADD, RCX, uint32_t(pc0));
        e.movsxd(RDX, RCX);
        e.mov64_m_r(RBX, kPc, RDX);
        e.alu_r_imm(ADD, RCX, 4);
        e.movsxd(RDX, RCX);
        e.mov64_m_r(RBX, kNpc, RDX);
    }
    if (any_before || any_finish) {
        e.bind(common_finish);
        e.alu_m_r(ADD, R15, kInstrs, RAX);
        e.alu_r_r(ADD, RAX, R14);
        e.jmp_to(epilogue_);
    }
    if (e.overflow()) return nullptr;
    const uint8_t* body = code_ + code_used_;
    code_used_ += (e.size() + 15) & ~size_t(15);
    last_bytes_ = 4 * len;
    return body;
}

} // namespace playtendo::pandora
