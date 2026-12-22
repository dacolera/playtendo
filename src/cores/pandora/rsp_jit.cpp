#include "cores/pandora/rsp_jit.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>

#include "cores/pandora/rsp.hpp"
#include "jit/exec_memory.hpp"
#include "jit/x64.hpp"

namespace playtendo::pandora {

using namespace jit::x64;

namespace {

constexpr size_t kCodeSize = 16u << 20;
constexpr uint32_t kMaxBlock = 128;

constexpr int32_t gpr_off(int r) { return int32_t(offsetof(RspState, gpr) + 4 * size_t(r)); }
constexpr int32_t kPc = int32_t(offsetof(RspState, pc));
constexpr int32_t kNpc = int32_t(offsetof(RspState, npc));
constexpr int32_t vr_off(int r, int byte) { return int32_t(offsetof(RspState, vr) + 16 * size_t(r) + size_t(byte)); }

bool is_branch(uint32_t op) {
    switch (op >> 26) {
    case 0x00: return (op & 0x3F) == 0x08 || (op & 0x3F) == 0x09;
    case 0x01: {
        const uint32_t rt = (op >> 16) & 31;
        return rt == 0x00 || rt == 0x01 || rt == 0x10 || rt == 0x11;
    }
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: return true;
    default: return false;
    }
}

bool ends_block(uint32_t op) {
    if ((op >> 26) == 0x00 && (op & 0x3F) == 0x0D) return true;           // BREAK
    // MTC0 pode parar o RSP, comecar um DMA (que pode carregar a IMEM e muda
    // o limite da rodada) ou mexer no RDP. Os enderecos do proximo DMA (0 e 1)
    // e o semaforo (7) so guardam um valor.
    if ((op >> 26) == 0x10 && ((op >> 21) & 31) == 4) {
        const uint32_t rd = (op >> 11) & 15;
        return rd != 0 && rd != 1 && rd != 7;
    }
    return false;
}

} // namespace

// Ponte para o interpretador: executa uma instrucao que nao e desvio.
struct RspJitHelpers {
    static void exec(Rsp* r, uint32_t op) {
        r->execute(op);
        r->s.gpr[0] = 0;
    }
    static void cop2(Rsp* r, uint32_t op) {
        r->cop2(op);
        r->s.gpr[0] = 0;
    }
    static void lwc2(Rsp* r, uint32_t op) { r->lwc2(op); }
    static void swc2(Rsp* r, uint32_t op) { r->swc2(op); }
};

RspJit::RspJit(Rsp& rsp) : rsp_(rsp) {
#if defined(__x86_64__)
    code_ = static_cast<uint8_t*>(jit::exec_alloc(kCodeSize));
    if (code_) code_cap_ = kCodeSize;
#endif
}

RspJit::~RspJit() {
    if (code_) jit::exec_release(code_, code_cap_);
}

void RspJit::flush() {
    blocks_.clear();
    words_.clear();
    for (auto& c : cand_) c.clear();
    std::memset(active_, 0, sizeof active_);
    code_used_ = 0;
    max_span_ = 0;
}

// Chamado depois da escrita: um bloco que cobre a faixa so sai se alguma das
// suas palavras mudou (reescrever o mesmo microcodigo, o caso comum, nao o
// derruba; lookup acharia o mesmo bloco). So os que comecam ate max_span_
// antes da faixa podem alcanca-la.
void RspJit::invalidate(uint32_t offset, uint32_t size) {
    const uint32_t lo = offset & 0xFFF, hi = lo + size;
    const uint32_t first = lo > max_span_ ? (lo - max_span_) >> 2 : 0;
    for (uint32_t i = first; i < 1024 && 4 * i < hi; ++i)
        for (auto& a : active_[i]) {
            if (!a) continue;
            const uint32_t e = a->pc + 4 * (a->len ? a->len : 1) + 8;
            if (lo < e && !words_match(*a)) a = nullptr;
        }
}

uint32_t RspJit::imem_word(uint32_t pc) const {
    const uint8_t* m = rsp_.mem_ + 0x1000 + (pc & 0xFFC);
    return (uint32_t(m[0]) << 24) | (uint32_t(m[1]) << 16) | (uint32_t(m[2]) << 8) | m[3];
}

bool RspJit::matches(const Block& b) const { return b.entry == rsp_.s.pipe && words_match(b); }

bool RspJit::words_match(const Block& b) const {
    // Bytes crus da IMEM (a mesma ordem guardada na compilacao), sem passar
    // do fim dela.
    const uint32_t n = std::min((b.len ? b.len : 1) + 2, (0x1000 - b.pc) / 4);
    return std::memcmp(&words_[b.words_at], rsp_.mem_ + 0x1000 + b.pc, 4 * size_t(n)) == 0;
}

RspJit::Block* RspJit::lookup(uint32_t pc) {
    Block* found = nullptr;
    for (Block* b : cand_[pc >> 2])
        if (matches(*b)) {
            found = b;
            break;
        }
    if (!found) {
        found = compile(pc);
        if (!found) {
            flush();
            found = compile(pc);
        }
    }
    Block** ways = active_[pc >> 2];
    ways[1] = ways[0];
    ways[0] = found;
    return found;
}

uint32_t RspJit::run(uint32_t max_cycles) {
    if (!code_) return 0;
    const uint32_t pc = rsp_.s.pc & 0xFFC;
    Block** ways = active_[pc >> 2];
    Block* b = ways[0];
    if (!b || !(b->entry == rsp_.s.pipe)) {
        b = ways[1];
        if (b && b->entry == rsp_.s.pipe) std::swap(ways[0], ways[1]);
        else b = lookup(pc);
    }
    if (!b || !b->fn) return 0;
    return b->fn(&rsp_.s, &rsp_, rsp_.mem_, max_cycles);
}

RspJit::Block* RspJit::compile(uint32_t start) {
    // Divide o trecho em emissoes, como o interpretador faria a partir do
    // estado atual do pipeline: o custo de cada uma fica fixo no bloco, so o
    // ciclo do desvio tomado e decidido na hora.
    struct Group {
        uint32_t i0, n, cost, before;  // primeira instrucao, tamanho, ciclos, ciclos antes dela
        RspPipe pipe;                   // estado antes dela
    };
    std::vector<Group> groups;
    RspPipe p = rsp_.s.pipe;
    const RspPipe entry = p;
    uint32_t len = 0, total = 0;
    bool branch_end = false, stop_end = false;
    auto add = [&](uint32_t i0, uint32_t n) {
        RspOpInfo info[2];
        for (uint32_t k = 0; k < n; ++k) info[k] = rsp_op_info(imem_word(start + 4 * (i0 + k)));
        Group g{i0, n, 0, total, p};
        g.cost = rsp_pipe_issue(p, info, int(n));
        total += g.cost;
        groups.push_back(g);
        len = i0 + n;
    };
    for (uint32_t pc = start; len < kMaxBlock; pc = start + 4 * len) {
        const uint32_t op0 = imem_word(pc);
        if (is_branch(op0)) {
            // Desvio no ultimo endereco ou com desvio no delay slot: interpretador.
            if (pc + 4 >= 0x1000 || is_branch(imem_word(pc + 4))) break;
            add(len, 1);
            add(len, 1);
            branch_end = true;
            stop_end = ends_block(imem_word(pc + 4));  // MTC0 ou BREAK no delay slot
            break;
        }
        uint32_t n = 1;
        if (!p.single && pc + 4 < 0x1000 && rsp_can_pair(rsp_op_info(op0), rsp_op_info(imem_word(pc + 4)))) n = 2;
        const uint32_t op1 = n == 2 ? imem_word(pc + 4) : 0;
        if (n == 2 && is_branch(op1)) {
            if (pc + 8 >= 0x1000 || is_branch(imem_word(pc + 8))) break;
            add(len, 2);
            add(len, 1);
            branch_end = true;
            stop_end = ends_block(imem_word(pc + 8));
            break;
        }
        add(len, n);
        if (ends_block(op0) || (n == 2 && ends_block(op1))) {
            stop_end = true;
            break;
        }
        if (start + 4 * len >= 0x1000) break;
    }

    auto blk = std::make_unique<Block>();
    blk->entry = entry;
    blk->pc = start;
    blk->len = len;
    blk->words_at = uint32_t(words_.size());
    const uint32_t n = len ? len : 1;
    for (uint32_t i = 0; i < n + 2; ++i) {
        uint32_t w = 0;  // bytes crus da IMEM, como words_match compara
        if (start + 4 * i < 0x1000) std::memcpy(&w, rsp_.mem_ + 0x1000 + start + 4 * i, 4);
        words_.push_back(w);
    }
    max_span_ = std::max(max_span_, 4 * n + 8);

    if (len == 0) {
        Block* raw = blk.get();
        blocks_.push_back(std::move(blk));
        cand_[start >> 2].push_back(raw);
        return raw;
    }

    if (code_cap_ - code_used_ < 64 * 1024) return nullptr;
    Emitter e(code_ + code_used_, code_cap_ - code_used_);

    // Prologo: rbx = estado, r12 = Rsp, r13 = memoria do SP, ebp = limite.
    e.push(RBX); e.push(RBP); e.push(R12); e.push(R13); e.push(R14); e.push(R15);
    e.sub_rsp(8);
    e.mov_r64_r64(RBX, RDI);
    e.mov_r64_r64(R12, RSI);
    e.mov_r64_r64(R13, RDX);
    e.mov_r_r(RBP, RCX);
    e.mov_m_imm(RSP, 0, 0);  // [rsp] = instrucoes dos blocos anteriores desta entrada
    const size_t body_off = e.size();
    Label body;
    e.bind(body);

    Label epilogue;

    auto load = [&](Reg r, int g) {
        if (g == 0) e.alu_r_r(XOR, r, r);
        else e.mov_r_m(r, RBX, gpr_off(g));
    };
    auto store = [&](int g, Reg r) {
        if (g != 0) e.mov_m_r(RBX, gpr_off(g), r);
    };
    auto call_with = [&](void (*fn)(Rsp*, uint32_t), uint32_t op) {
        e.mov_r64_r64(RDI, R12);
        e.mov_r_imm(RSI, op);
        e.call(reinterpret_cast<const void*>(fn));
    };
    auto call_exec = [&](uint32_t op) { call_with(&RspJitHelpers::exec, op); };
    // Endereco da DMEM em eax (ja limitado a 12 bits).
    auto dmem_addr = [&](int rs, uint32_t imm) {
        load(RAX, rs);
        if (imm) e.alu_r_imm(ADD, RAX, imm);
        e.alu_r_imm(AND, RAX, 0xFFF);
    };
    // Load/store escalar: caminho rapido quando nao cruza o fim da DMEM.
    auto emit_mem = [&](uint32_t op) {
        const int rs = (op >> 21) & 31, rt = (op >> 16) & 31;
        const uint32_t imm = uint32_t(int32_t(int16_t(op & 0xFFFF)));
        const uint32_t kind = op >> 26;
        const bool store_op = kind >= 0x28;
        if (!store_op && rt == 0) return;
        const uint32_t width = (kind & 3) == 0 ? 1 : (kind & 3) == 1 ? 2 : 4;
        dmem_addr(rs, imm);
        Label slow, done;
        if (width > 1) {
            e.alu_r_imm(CMP, RAX, 0x1000 - width);
            e.jcc(A, slow);
        }
        if (store_op) {
            load(RCX, rt);
            if (width == 1) e.mov_mi_r8(R13, RAX, RCX);
            else if (width == 2) { e.rol16(RCX, 8); e.mov_mi_r16(R13, RAX, RCX); }
            else { e.bswap(RCX); e.mov_mi_r(R13, RAX, RCX); }
        } else {
            switch (kind) {
            case 0x20: e.movsx8_r_mi(RCX, R13, RAX); break;
            case 0x24: e.movzx8_r_mi(RCX, R13, RAX); break;
            case 0x21: e.movzx16_r_mi(RCX, R13, RAX); e.rol16(RCX, 8); e.movsx16_r_r(RCX, RCX); break;
            case 0x25: e.movzx16_r_mi(RCX, R13, RAX); e.rol16(RCX, 8); e.movzx16_r_r(RCX, RCX); break;
            default: e.mov_r_mi(RCX, R13, RAX); e.bswap(RCX); break;
            }
            store(rt, RCX);
        }
        if (width > 1) {
            e.jmp(done);
            e.bind(slow);
            call_exec(op);
            e.bind(done);
        }
    };

    // Emite uma instrucao que nao e desvio.
    uint32_t cur_before = 0;  // ciclos antes da emissao sendo gerada
    const uint32_t* sp_status = rsp_.bus_.rsp_sp_status();
    auto emit_plain = [&](uint32_t op) {
        if ((op >> 21) == 0x200 && sp_status) {
            // MFC0 de SP_STATUS, SP_DMA_FULL e SP_DMA_BUSY: leitura sem efeito
            // colateral de um valor que nao muda durante a rodada.
            const int crd = (op >> 11) & 15, crt = (op >> 16) & 31;
            if (crd >= 4 && crd <= 6) {
                if (crt == 0) return;
                e.mov_r64_imm(RAX, uint64_t(reinterpret_cast<uintptr_t>(sp_status)));
                e.mov_r_m(RAX, RAX, 0);
                if (crd != 4) {
                    e.shift_imm(SHR, RAX, crd == 5 ? 3 : 2);
                    e.alu_r_imm(AND, RAX, 1);
                }
                e.mov_m_r(RBX, gpr_off(crt), RAX);
                return;
            }
        }
        if ((op >> 26) == 0x10) {
            // COP0 ve os registros do SP na hora exata: ciclos dos blocos
            // anteriores desta entrada ([rsp]) mais os da emissao.
            e.mov_r_m(RAX, RSP, 0);
            if (cur_before) e.alu_r_imm(ADD, RAX, cur_before);
            e.mov_m_r(RBX, int32_t(offsetof(RspState, cop0_at)), RAX);
        }
        const int rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31, sa = (op >> 6) & 31;
        const uint32_t imm = uint32_t(int32_t(int16_t(op & 0xFFFF)));
        const uint32_t uimm = op & 0xFFFF;
        switch (op >> 26) {
        case 0x00:
            switch (op & 0x3F) {
            case 0x00: case 0x02: case 0x03:
                if (rd == 0) return;
                load(RAX, rt);
                if (sa) e.shift_imm((op & 0x3F) == 0 ? SHL : (op & 0x3F) == 2 ? SHR : SAR, RAX, uint8_t(sa));
                store(rd, RAX);
                return;
            case 0x04: case 0x06: case 0x07:
                if (rd == 0) return;
                load(RCX, rs);
                load(RAX, rt);
                e.shift_cl((op & 0x3F) == 4 ? SHL : (op & 0x3F) == 6 ? SHR : SAR, RAX);
                store(rd, RAX);
                return;
            case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27: {
                if (rd == 0) return;
                const uint32_t f = op & 0x3F;
                load(RAX, rs);
                if (rt != 0) {
                    const Alu a = f <= 0x21 ? ADD : f <= 0x23 ? SUB : f == 0x24 ? AND : f == 0x26 ? XOR : OR;
                    e.alu_r_m(a, RAX, RBX, gpr_off(rt));
                } else if (f == 0x24) {
                    e.alu_r_r(XOR, RAX, RAX);
                }
                if (f == 0x27) e.not_r(RAX);
                store(rd, RAX);
                return;
            }
            case 0x2A: case 0x2B:
                if (rd == 0) return;
                load(RAX, rs);
                e.alu_r_r(XOR, RCX, RCX);
                if (rt != 0) e.alu_r_m(CMP, RAX, RBX, gpr_off(rt));
                else e.alu_r_imm(CMP, RAX, 0);
                e.setcc((op & 0x3F) == 0x2A ? L : B, RCX);
                store(rd, RCX);
                return;
            case 0x0D:
                call_exec(op);  // BREAK
                return;
            default:
                return;  // sem efeito no RSP
            }
        case 0x08: case 0x09:
            if (rt == 0) return;
            load(RAX, rs);
            if (imm) e.alu_r_imm(ADD, RAX, imm);
            store(rt, RAX);
            return;
        case 0x0A: case 0x0B:
            if (rt == 0) return;
            load(RAX, rs);
            e.alu_r_r(XOR, RCX, RCX);
            e.alu_r_imm(CMP, RAX, imm);
            e.setcc((op >> 26) == 0x0A ? L : B, RCX);
            store(rt, RCX);
            return;
        case 0x0C: case 0x0D: case 0x0E:
            if (rt == 0) return;
            load(RAX, rs);
            if ((op >> 26) == 0x0C) {
                if (uimm <= 0x7F) e.alu_r_imm(AND, RAX, uimm);
                else { e.mov_r_imm(RCX, uimm); e.alu_r_r(AND, RAX, RCX); }
            } else if (uimm) {
                const Alu a = (op >> 26) == 0x0D ? OR : XOR;
                if (uimm <= 0x7F) e.alu_r_imm(a, RAX, uimm);
                else { e.mov_r_imm(RCX, uimm); e.alu_r_r(a, RAX, RCX); }
            }
            store(rt, RAX);
            return;
        case 0x0F:
            if (rt == 0) return;
            e.mov_m_imm(RBX, gpr_off(rt), uimm << 16);
            return;
        case 0x12:
            if (op & (1u << 25)) call_with(Rsp::vector_fn(op & 0x3F), op);
            else call_with(&RspJitHelpers::cop2, op);
            return;
        case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x27:
        case 0x28: case 0x29: case 0x2B:
            emit_mem(op);
            return;
        case 0x32: case 0x3A: {
            // LSV/LLV/LDV e SSV/SLV/SDV com elemento par: os bytes caem em
            // elementos inteiros do registro (u16 little-endian no host).
            const uint32_t type = (op >> 11) & 31, el = (op >> 7) & 15;
            const uint32_t size = 1u << type;
            if (type == 4 && el == 0) {
                // LQV/SQV com elemento 0 e endereco alinhado: os 16 bytes de uma vez.
                const int vt = (op >> 16) & 31;
                const int32_t off = int32_t(op << 25) >> 25;
                dmem_addr(rs, uint32_t(off * 16));
                Label slow, done;
                e.test_r_imm(RAX, 15);
                e.jcc(NE, slow);
                if ((op >> 26) == 0x32) {
                    e.movdqu_x_mi(0, R13, RAX);
                    e.swap16_x(0, 1);
                    e.movdqu_m_x(RBX, vr_off(vt, 0), 0);
                } else {
                    e.movdqu_x_m(0, RBX, vr_off(vt, 0));
                    e.swap16_x(0, 1);
                    e.movdqu_mi_x(R13, RAX, 0);
                }
                e.jmp(done);
                e.bind(slow);
                call_with((op >> 26) == 0x32 ? &RspJitHelpers::lwc2 : &RspJitHelpers::swc2, op);
                e.bind(done);
                return;
            }
            if (type < 1 || type > 3 || (el & 1) || el + size > 16) {
                call_with((op >> 26) == 0x32 ? &RspJitHelpers::lwc2 : &RspJitHelpers::swc2, op);
                return;
            }
            const int vt = (op >> 16) & 31;
            const int32_t off = int32_t(op << 25) >> 25;
            dmem_addr(rs, uint32_t(off * int32_t(size)));
            Label slow, done;
            e.alu_r_imm(CMP, RAX, 0x1000 - size);
            e.jcc(A, slow);
            if ((op >> 26) == 0x32) {
                if (size == 2) {
                    e.movzx16_r_mi(RCX, R13, RAX);
                    e.rol16(RCX, 8);
                    e.mov16_m_r(RBX, vr_off(vt, int(el)), RCX);
                } else {
                    for (uint32_t k = 0; k < size; k += 4) {
                        if (k) e.alu_r_imm(ADD, RAX, 4);
                        e.mov_r_mi(RCX, R13, RAX);
                        e.bswap(RCX);
                        e.shift_imm(ROL, RCX, 16);
                        e.mov_m_r(RBX, vr_off(vt, int(el + k)), RCX);
                    }
                }
            } else {
                if (size == 2) {
                    e.movzx16_r_m(RCX, RBX, vr_off(vt, int(el)));
                    e.rol16(RCX, 8);
                    e.mov_mi_r16(R13, RAX, RCX);
                } else {
                    for (uint32_t k = 0; k < size; k += 4) {
                        if (k) e.alu_r_imm(ADD, RAX, 4);
                        e.mov_r_m(RCX, RBX, vr_off(vt, int(el + k)));
                        e.shift_imm(ROL, RCX, 16);
                        e.bswap(RCX);
                        e.mov_mi_r(R13, RAX, RCX);
                    }
                }
            }
            e.jmp(done);
            e.bind(slow);
            call_with((op >> 26) == 0x32 ? &RspJitHelpers::lwc2 : &RspJitHelpers::swc2, op);
            e.bind(done);
            return;
        }
        default:
            call_exec(op);  // COP0 e o que sobrar
            return;
        }
    };

    // Estado do pipeline no fim do bloco (ou numa saida).
    constexpr int32_t kPipe = int32_t(offsetof(RspState, pipe));
    auto write_pipe = [&](const RspPipe& q) {
        uint32_t w[8];
        std::memcpy(w, &q, sizeof w);
        for (int k = 0; k < 8; ++k) e.mov_m_imm(RBX, kPipe + 4 * k, w[k]);
    };
    // Fim do bloco com eax = proximo pc e o estado ja gravado: desconta do
    // limite os ciclos deste bloco (ecx) e segue direto para o bloco ativo
    // desse pc se ele foi compilado para o mesmo estado do pipeline. Blocos
    // que podem parar o RSP ou trocar a IMEM (BREAK, MTC0) voltam ao C++.
    auto chain = [&]() {
        if (stop_end) {
            e.mov_r_r(RAX, RCX);
            e.jmp(epilogue);
            return;
        }
        Label to_c;
        e.alu_r_r(SUB, RBP, RCX);
        e.alu_m_r(ADD, RSP, 0, RCX);
        // active_[pc >> 2][via]: pc * 4 bytes, mais 8 na via 1.
        e.mov_r64_imm(R8, uint64_t(reinterpret_cast<uintptr_t>(&active_[0][0])));
        e.mov_r_r(RDX, RAX);
        e.shift_imm(SHL, RDX, 2);
        e.alu64_r_r(ADD, R8, RDX);
        for (int way = 0; way < 2; ++way) {
            Label next_way;
            Label& miss = way == 0 ? next_way : to_c;
            e.mov64_r_m(RCX, R8, 8 * way);
            e.test64_r_r(RCX, RCX);
            e.jcc(E, miss);
            for (int k = 0; k < 4; ++k) {
                e.mov64_r_m(RDX, RBX, kPipe + 8 * k);
                e.alu64_r_m(CMP, RDX, RCX, int32_t(offsetof(Block, entry)) + 8 * k);
                e.jcc(NE, miss);
            }
            e.mov64_r_m(RCX, RCX, int32_t(offsetof(Block, body)));
            e.test64_r_r(RCX, RCX);
            e.jcc(E, to_c);
            e.jmp_r(RCX);
            if (way == 0) e.bind(next_way);
        }
        e.bind(to_c);
        e.alu_r_r(XOR, RAX, RAX);
        e.jmp(epilogue);
    };

    std::vector<Label> gexits(groups.size());
    for (size_t g = 0; g < groups.size(); ++g) {
        const Group& grp = groups[g];
        const uint32_t pc = start + 4 * grp.i0;
        const uint32_t op0 = imem_word(pc);
        const uint32_t last_op = imem_word(pc + 4 * (grp.n - 1));
        const bool br = is_branch(last_op);
        cur_before = grp.before;
        // Limite: a emissao comeca se sobra ciclo; o desvio so entra se o
        // delay slot tambem couber (o par nunca e partido aqui).
        e.alu_r_imm(CMP, RBP, br ? grp.before + grp.cost : grp.before);
        e.jcc(LE, gexits[g]);  // com sinal: a emissao anterior pode ter passado do limite
        if (!br) {
            for (uint32_t k = 0; k < grp.n; ++k) emit_plain(imem_word(pc + 4 * k));
            continue;
        }
        if (grp.n == 2) emit_plain(op0);
        const uint32_t bpc = pc + 4 * (grp.n - 1);
        const uint32_t op = last_op;
        const int rs = (op >> 21) & 31, rt = (op >> 16) & 31, rd = (op >> 11) & 31;
        const uint32_t imm = uint32_t(int32_t(int16_t(op & 0xFFFF)));
        const uint32_t link = (bpc + 8) & 0xFFC;
        uint32_t target = (bpc + 4 + (imm << 2)) & 0xFFC;
        bool reg_target = false;
        // Condicao em r14d (0/1) com os registros de antes do delay slot.
        auto cond = [&](Cond c, bool vs_rt) {
            load(RAX, rs);
            e.alu_r_r(XOR, R14, R14);
            if (vs_rt && rt != 0) e.alu_r_m(CMP, RAX, RBX, gpr_off(rt));
            else e.alu_r_imm(CMP, RAX, 0);
            e.setcc(c, R14);
        };
        switch (op >> 26) {
        case 0x00:
            load(R15, rs);
            e.alu_r_imm(AND, R15, 0xFFC);
            e.mov_r_imm(R14, 1);
            reg_target = true;
            if ((op & 0x3F) == 0x09 && rd != 0) e.mov_m_imm(RBX, gpr_off(rd), link);
            break;
        case 0x01:
            cond(((rt & 1) ? GE : L), false);
            if (rt & 0x10) e.mov_m_imm(RBX, gpr_off(31), link);
            break;
        case 0x02: case 0x03:
            target = (op & 0x3FF) << 2;
            e.mov_r_imm(R14, 1);
            if ((op >> 26) == 0x03) e.mov_m_imm(RBX, gpr_off(31), link);
            break;
        case 0x04: cond(E, true); break;
        case 0x05: cond(NE, true); break;
        case 0x06: cond(LE, false); break;
        case 0x07: cond(G, false); break;
        default: break;
        }
        // Delay slot: a emissao seguinte, sempre sozinha.
        ++g;
        cur_before = groups[g].before;
        const uint32_t dpc = bpc + 4;
        emit_plain(imem_word(dpc));
        // Estado e custo: nao tomado como esta; tomado com um ciclo a mais e,
        // se o destino tem pc & 4, a proxima emissao sozinha.
        const RspPipe p_nt = p;
        RspPipe p_t0 = p, p_t1 = p;
        rsp_pipe_taken(p_t0, 0);
        rsp_pipe_taken(p_t1, 4);
        Label taken, done;
        e.mov_r_imm(RAX, (dpc + 4) & 0xFFC);
        e.test_r_r(R14, R14);
        e.jcc(NE, taken);
        write_pipe(p_nt);
        e.mov_r_imm(RCX, total);
        e.jmp(done);
        e.bind(taken);
        if (reg_target) e.mov_r_r(RAX, R15);
        else e.mov_r_imm(RAX, target);
        if (reg_target) {
            Label four;
            e.test_r_imm(RAX, 4);
            e.jcc(NE, four);
            write_pipe(p_t0);
            e.mov_r_imm(RCX, total + 1);
            e.jmp(done);
            e.bind(four);
            write_pipe(p_t1);
        } else {
            const RspPipe& pt = (target & 4) ? p_t1 : p_t0;
            if (target == start && pt == entry && !stop_end) {
                // Laco para o proprio inicio com o mesmo estado do pipeline: a
                // memoria ja tem esse estado (a entrada confere), entao so
                // desconta os ciclos e volta ao corpo, sem procurar o bloco.
                e.alu_r_imm(SUB, RBP, total + 1);
                e.alu_m_imm(ADD, RSP, 0, total + 1);
                e.jmp(body);
            } else {
                write_pipe(pt);
            }
        }
        e.mov_r_imm(RCX, total + 1);
        e.bind(done);
        e.mov_m_r(RBX, kPc, RAX);
        e.mov_r_r(RDX, RAX);
        e.alu_r_imm(ADD, RDX, 4);
        e.alu_r_imm(AND, RDX, 0xFFC);
        e.mov_m_r(RBX, kNpc, RDX);
        chain();
    }
    if (!branch_end) {
        const uint32_t next = (start + 4 * len) & 0xFFC;
        write_pipe(p);
        e.mov_m_imm(RBX, kPc, next);
        e.mov_m_imm(RBX, kNpc, (next + 4) & 0xFFC);
        e.mov_r_imm(RAX, next);
        e.mov_r_imm(RCX, total);
        chain();
    }
    // Saidas por limite: param antes da emissao g, com o estado de antes dela.
    for (size_t g = 0; g < groups.size(); ++g) {
        if (!gexits[g].pending()) continue;
        e.bind(gexits[g]);
        const uint32_t at = (start + 4 * groups[g].i0) & 0xFFC;
        write_pipe(groups[g].pipe);
        e.mov_m_imm(RBX, kPc, at);
        e.mov_m_imm(RBX, kNpc, (at + 4) & 0xFFC);
        e.mov_r_imm(RAX, groups[g].before);
        e.jmp(epilogue);
    }
    e.bind(epilogue);
    e.alu_r_m(ADD, RAX, RSP, 0);
    e.add_rsp(8);
    e.pop(R15); e.pop(R14); e.pop(R13); e.pop(R12); e.pop(RBP); e.pop(RBX);
    e.ret();

    if (e.overflow()) return nullptr;
    blk->fn = reinterpret_cast<BlockFn>(code_ + code_used_);
    blk->body = code_ + code_used_ + body_off;
    code_used_ += (e.size() + 15) & ~size_t(15);
    Block* raw = blk.get();
    blocks_.push_back(std::move(blk));
    cand_[start >> 2].push_back(raw);
    return raw;
}

} // namespace playtendo::pandora
