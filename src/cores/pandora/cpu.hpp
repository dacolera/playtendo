#pragma once
// VR4300: CPU MIPS III do N64 (93,75 MHz). Interpretador com COP0 (TLB de 32
// entradas, excecoes, Count/Compare) e COP1 (FPU). Base: manual do VR4300
// (NEC, "VR4300 User's Manual") e as notas de hardware do n64brew.
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <memory>
#include <type_traits>
#include <vector>

#include "cores/pandora/cpu_jit.hpp"

namespace playtendo::pandora {

// Acesso fisico ao barramento. size = 1, 2, 4 ou 8 bytes, endereco alinhado.
class CpuBus {
public:
    virtual ~CpuBus() = default;
    virtual uint64_t phys_read(uint32_t paddr, int size) = 0;
    virtual void phys_write(uint32_t paddr, uint64_t value, int size) = 0;
    // Linha de interrupcao externa do RCP (MI): vai para IP2.
    virtual bool rcp_irq() const = 0;
    // Disputa da RDRAM com o RDP: a CPU, no ciclo `at` (antes de
    // CpuState::rdp_busy_until) e fora da janela cont_from..cont_to, pede a
    // janela que cobre `at` (custos por tipo e banco em cont_pen e
    // cont_loss) e entrega a perda do RDP acumulada em rdp_loss.
    virtual void rdram_window(uint64_t) {}
    // Linha de video que cobre o ciclo dado: preenche CpuState::vi_from, vi_to,
    // vi_period e vi_burst (a busca de pixels do VI, que tambem usa a RDRAM).
    virtual void vi_window(uint64_t) {}
};

struct TlbEntry {
    uint64_t entry_hi = 0;   // VPN2, R e ASID (G guardado a parte)
    uint32_t page_mask = 0;
    uint32_t lo0 = 0, lo1 = 0;
    uint8_t global = 0, pad_[3] = {};
};
static_assert(std::has_unique_object_representations_v<TlbEntry>);

struct CpuState {
    uint64_t gpr[32] = {};
    uint64_t hi = 0, lo = 0;
    uint64_t pc = 0, npc = 0;
    uint64_t pc_cur = 0;           // endereco da instrucao em execucao
    uint64_t cop2_latch = 0;       // o COP2 do VR4300 so tem este latch de 64 bits
    uint64_t fpr[32] = {};
    // Registro escrito pela instrucao anterior quando o valor so chega no fim
    // do pipeline (carga, resultado da FPU): bits 0 a 31 = GPR, 32 a 63 = FPR.
    // A instrucao seguinte que le esse registro espera 1 ciclo.
    uint64_t lu = 0;
    uint64_t lu_ld = 0;  // a parte de lu que veio de LWC1/LDC1 (ver Cpu::lu_wait)
    // COP0
    uint64_t entry_lo0 = 0, entry_lo1 = 0, context = 0, entry_hi = 0;
    uint64_t bad_vaddr = 0, epc = 0, xcontext = 0, error_epc = 0;
    uint64_t latch = 0;            // ultimo valor escrito em qualquer registro do COP0
    uint64_t cycles = 0;           // ciclos da CPU desde que ligou
    uint64_t wb_free = 0;          // ciclo em que a escrita pendente (sem cache, ou linha suja do cache) larga o barramento
    // Barramento do RCP (Cpu::bus_access), em meios ciclos da CPU: quando
    // aceita outra leitura, outra escrita, e o inicio da ultima escrita.
    uint64_t bus_fr = 0, bus_fw = 0, bus_qs = 0;
    uint64_t rdp_busy_until = 0;   // ate quando o RDP desenha (ciclo da CPU; o core atualiza)
    // Janela de disputa (CpuBus::rdram_window), em ciclos da CPU: ciclos a
    // mais da CPU e perda do RDP (1/16 de ciclo) por [tipo * 8 + banco].
    uint64_t cont_from = 0, cont_to = 0;
    // Busca do VI na linha [vi_from, vi_to), em ciclos da CPU: uma rajada de
    // vi_burst ciclos a cada vi_period (0: linha sem busca). Ver Cpu::vi_wait.
    uint64_t vi_from = 0, vi_to = 0;
    uint32_t vi_period = 0, vi_burst = 0;
    uint32_t rdp_loss = 0;         // perda do RDP ainda nao entregue, em 1/16 de ciclo da CPU
    uint32_t cont_pad_ = 0;
    uint8_t cont_pen[40] = {};
    uint16_t cont_loss[40] = {};
    uint32_t index = 0, random = 31, page_mask = 0, wired = 0;
    uint32_t count = 0, compare = 0, status = 0, cause = 0;
    uint32_t config = 0, ll_addr = 0, watch_lo = 0, watch_hi = 0;
    uint32_t tag_lo = 0, parity = 0;
    uint32_t fcr31 = 0;
    uint8_t ll_bit = 0;
    uint8_t delay = 0;             // a instrucao atual esta no delay slot
    uint8_t branch = 0;            // a instrucao anterior foi desvio: a proxima e delay slot
    uint8_t count_half = 0;        // Count anda a cada 2 ciclos
    TlbEntry tlb[32];
    // Caches. Etiqueta = endereco fisico & ~0xFFF, | 1 quando valida. Os dados
    // ficam na ordem da RDRAM (big-endian), na posicao do indice virtual: a
    // linha i ocupa [i * tamanho, (i + 1) * tamanho), ou seja, o byte do
    // endereco va esta em va & 0x1FFF (dados) ou va & 0x3FFF (instrucoes).
    uint32_t itag[512] = {};   // instrucoes: 16 KB, linhas de 32 bytes
    uint32_t dtag[512] = {};   // dados: 8 KB, linhas de 16 bytes
    uint32_t ddirty[512] = {}; // linha de dados escrita desde que entrou
    uint8_t idata[16384] = {};
    uint8_t ddata[8192] = {};
};
static_assert(std::has_unique_object_representations_v<CpuState>);

class Cpu {
public:
    explicit Cpu(CpuBus& bus);
    ~Cpu();

    void power_on();
    // Executa uma instrucao (ou toma uma excecao); devolve os ciclos gastos.
    uint32_t step();
    // Executa ate gastar pelo menos `budget` ciclos ou ate request_exit();
    // devolve os ciclos gastos. Usa o recompilador quando pode.
    uint32_t run(uint32_t budget);
    void new_frame();  // comeco de quadro: estado do host relido na proxima entrada do JIT
    // O barramento pede para a CPU parar depois da instrucao atual.
    void request_exit() { jctx_.exit = 1; }
    // Ciclos ja gastos no bloco nativo em andamento (0 fora dele).
    uint32_t pending_cycles() const { return jctx_.pending; }
    void set_jit_enabled(bool on);
    // Toda escrita precisa passar pelo barramento (modo repeat do MI armado):
    // so o interpretador, ate desligar.
    void set_slow_mem(bool on) { slow_mem_ = on; }
    // Depuracao (desligada por padrao, como no hardware): as extensoes de
    // emulador do COP0 (XDETECT e XLOG, funcoes 0x20 e 0x25 do CO) que o
    // homebrew usa para mandar texto. Sem destino elas seguem NOP.
    using DebugLog = void (*)(void* ctx, const char* text, size_t len);
    void set_debug_log(DebugLog fn, void* ctx) { debug_log_ = fn; debug_ctx_ = ctx; }
    // A RDRAM mudou em [paddr, paddr + size): descarta os blocos daquelas linhas.
    void invalidate_ram(uint32_t paddr, uint32_t size) {
        if (!code_lines_ || size == 0) return;
        const uint32_t last = (paddr + size - 1) >> CpuJit::kLineShift;
        for (uint32_t l = paddr >> CpuJit::kLineShift; l <= last && l < CpuJit::kLines; ++l)
            if (code_lines_[l]) jit_->invalidate_line(l);
    }
    void jit_flush();
    // Paginas da RDRAM presas pelo trabalho pendente do RDP assincrono: com
    // rdp_ld marcada a CPU nao le nem escreve direto, com rdp_st nao escreve;
    // o acesso vai pelo barramento, que espera o RDP.
    static constexpr uint32_t kRdpMarkShift = 6;  // blocos de 64 bytes
    static constexpr uint32_t kRdpMarks = CpuJit::kPages << (12 - kRdpMarkShift);
    uint8_t* rdp_ld_marks() { return rdp_ld_; }
    uint8_t* rdp_st_marks() { return rdp_st_; }

    void set_trace(std::FILE* out, uint64_t from, uint64_t count) {
        trace_ = out;
        trace_from_ = from;
        trace_count_ = count;
    }
    uint64_t instructions() const { return instr_; }

    // Atalhos sem chamada virtual: a RDRAM (para buscar instrucoes em kseg0 e
    // kseg1) e os registros de interrupcao do MI (pedido = intr & mask).
    void set_fast_ram(const uint8_t* ram, uint32_t size) {
        fast_ram_ = ram;
        fast_ram_size_ = size > CpuJit::kPages * 4096 ? CpuJit::kPages * 4096 : size;
        jit_flush();
    }
    void set_irq_regs(const uint32_t* intr, const uint32_t* mask) {
        irq_intr_ = intr;
        irq_mask_ = mask;
    }

    // O endereco virtual (ja mapeado pela TLB) usa cache? Para o JIT.
    bool tlb_cached(uint64_t vaddr) const;
    // Copia da TLB para o JIT, uma entrada por pagina de 4 KB de kuseg (os
    // primeiros 2 GB, que traduzem igual em qualquer modo e largura): fisico
    // da pagina | 1 (valida, com cache, abaixo de 512 MB) | 2 (gravavel), ou 0
    // quando o acesso tem de ir pelo interpretador (falha, invalida, sem cache).
    // Refeita a cada escrita na TLB, troca de ASID e restauracao do estado.
    static constexpr uint32_t kVtlbPages = 1u << 19;
    const uint32_t* vtlb() const { return vtlb_.get(); }
    void vtlb_rebuild();
    // Refaz so as paginas [p0, p1) a partir da TLB atual.
    void vtlb_fill(uint32_t p0, uint32_t p1);
    // Paginas de 4 KB que a entrada i pode cobrir na vtlb (vazio se nenhuma).
    void vtlb_range(int i, uint32_t& p0, uint32_t& p1) const;
    // Leitura virtual sem efeito colateral (ferramentas); false se nao mapeia.
    bool debug_translate(uint64_t vaddr, uint32_t& paddr);

    CpuState s;

private:
    friend class CpuJit;
    friend struct CpuJitHelpers;

    void advance(uint32_t instrs, uint32_t cycles);

    enum Exc : uint32_t {
        kInt = 0, kMod = 1, kTlbl = 2, kTlbs = 3, kAdel = 4, kAdes = 5, kIbe = 6, kDbe = 7,
        kSys = 8, kBp = 9, kRi = 10, kCpu = 11, kOv = 12, kTr = 13, kFpe = 15, kWatch = 23,
    };
    enum class Access { Fetch, Load, Store };

    void exception(uint32_t code, uint32_t ce = 0, bool tlb_refill = false, bool xtlb = false);
    void cop2(uint32_t op);
    bool flush_ok() const;
    uint32_t flush_s(uint32_t r) const;
    uint64_t flush_d(uint64_t r) const;
    void tlb_exception(uint64_t vaddr, Access acc, bool miss, bool modified, bool xtlb);
    void fault_regs(uint64_t vaddr);
    void address_error(uint64_t vaddr, Access acc);
    // Traduz; em erro toma a excecao e devolve false.
    bool translate(uint64_t vaddr, Access acc, uint32_t& paddr);
    bool tlb_lookup(uint64_t vaddr, Access acc, uint32_t& paddr, bool raise);

    // Tempo da memoria. Acesso sem cache: bus_access (modelo do barramento
    // do RCP). O resto foi medido no console
    // (tools/hwtest/hwsuite, 22/12/2026), em ciclos
    // alem do da instrucao: falta de dados 35, linha suja de volta para a
    // RDRAM 14, falta de instrucoes 45; a
    // instrucao CACHE de dados custa 4 a mais. No console (suite cpu) o
    // acerto de leitura nao custa nada e o de escrita custa 1; a instrucao
    // logo depois de uma carga que le o registro carregado espera 1 ciclo
    // (CpuState::lu, lu_reads e lu_sets).
    // Registros que a instrucao le (mascara como CpuState::lu).
    static uint64_t lu_reads(uint32_t op) {
        const uint32_t rs = (op >> 21) & 31, rt = (op >> 16) & 31;
        const uint64_t gs = 1ull << rs, gt = 1ull << rt;
        const uint64_t ft = 1ull << (32 + rt), fs = 1ull << (32 + ((op >> 11) & 31));
        uint64_t m = 0;
        switch (op >> 26) {
        case 0x00: {
            const uint32_t fn = op & 0x3F;
            if (fn < 4 || fn >= 0x38) m = gt;                           // deslocamentos por constante
            else if (fn == 8 || fn == 9 || fn == 0x11 || fn == 0x13) m = gs;  // JR, JALR, MTHI, MTLO
            else if (fn == 0x0C || fn == 0x0D || fn == 0x0F || fn == 0x10 || fn == 0x12) m = 0;
            else m = gs | gt;
            break;
        }
        case 0x02: case 0x03: case 0x0F: case 0x12: break;
        case 0x04: case 0x05: case 0x14: case 0x15: m = gs | gt; break;
        case 0x10: if (rs < 2 || rs == 4 || rs == 5) m = gt; break;      // MFC0 compara o campo rt (console)
        case 0x11:
            if (rs == 0 || rs == 1) m = fs;
            else if (rs == 4 || rs == 5 || rs == 6) m = gt;
            else if (rs >= 0x10) m = fs | ft;                           // o campo ft conta mesmo sem uso (console)
            break;
        case 0x1A: case 0x1B: case 0x22: case 0x26:                    // LDL, LDR, LWL, LWR: juntam com rt
        case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x38: case 0x3C: case 0x3F:
            m = gs | gt;
            break;
        case 0x31: case 0x35: case 0x39: case 0x3D: m = gs | ft; break;  // LWC1, LDC1, SWC1, SDC1
        case 0x20: case 0x21: case 0x23: case 0x24: case 0x25: case 0x27: case 0x30: case 0x34: case 0x37:
            m = gs | gt;                                               // cargas: o campo rt conta (console)
            break;
        default: m = gs; break;
        }
        return (m & ~1ull) | (lu_mem(op) ? 1ull : 0ull);
    }
    // Acesso ao cache de dados (carga ou escrita): espera 1 ciclo quando vem
    // logo depois de uma escrita (bit 0 da marca).
    static bool lu_mem(uint32_t op) {
        const uint32_t k = op >> 26;
        return k == 0x1A || k == 0x1B || (k >= 0x20 && k <= 0x2E) || k == 0x30 || k == 0x31 || k == 0x34 || k == 0x35 || k >= 0x37;
    }
    void lu_mark(uint32_t op) {
        s.lu = lu_sets(op);
        s.lu_ld = lu_fp_load(op) ? s.lu : 0;
    }
    static bool lu_fp_load(uint32_t op) { return (op >> 26) == 0x31 || (op >> 26) == 0x35; }
    // ADD, SUB, MUL, DIV e SQRT da FPU nao esperam o operando que acabou de
    // ser carregado (console: LWC1 + ADD.S, 4 ciclos; LWC1 + MOV.S, 3).
    static bool lu_fp_arith(uint32_t op) {
        const uint32_t rs = (op >> 21) & 31;
        return (op >> 26) == 0x11 && (rs == 0x10 || rs == 0x11) && (op & 0x3F) <= 4;
    }
    static bool lu_wait(uint32_t prev, uint32_t op) {
        return (lu_sets(prev) & lu_reads(op)) && !(lu_fp_load(prev) && lu_fp_arith(op));
    }
    // Registro que a instrucao entrega tarde (mascara como CpuState::lu):
    // cargas e as contas da FPU medidas no console (soma, subtracao,
    // multiplicacao, divisao, raiz, TRUNC.W.S e CVT.S.W).
    static uint64_t lu_sets(uint32_t op) {
        const uint32_t rs = (op >> 21) & 31, rt = (op >> 16) & 31;
        switch (op >> 26) {
        case 0x1A: case 0x1B: case 0x20: case 0x21: case 0x22: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
        case 0x30: case 0x34: case 0x37:
            return (1ull << rt) & ~1ull;
        case 0x31: case 0x35: return 1ull << (32 + rt);
        case 0x10: return rs < 2 ? (1ull << rt) & ~1ull : 0;           // MFC0, DMFC0
        case 0x11: {
            const uint32_t fn = op & 0x3F;
            const uint64_t fd = 1ull << (32 + ((op >> 6) & 31));
            if ((rs == 0x10 || rs == 0x11 || rs == 0x14 || rs == 0x15) && fn < 0x30) return fd;
            return 0;
        }
        case 0x28: case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2D: case 0x2E: case 0x39: case 0x3D: case 0x3F:
            return 1;                                                  // escrita: o cache de dados fica ocupado
        default: return 0;
        }
    }
    static constexpr uint32_t kDcacheWriteMiss = 5, kDcacheMiss = 35, kDcacheWriteback = 20, kDcacheWritebackSame = 36, kCacheOpWriteback = 14, kIcacheMiss = 45;
    static constexpr uint32_t kCacheOpD = 4;
    // Acessos sem cache pela CPU (hwsuite cpu3, execucao 32, e cpuwr,
    // execucao 28). O barramento do RCP anda no relogio dele, 1,5 ciclo da
    // CPU: todo acesso comeca num multiplo de 3 meios ciclos e a CPU volta
    // num ciclo inteiro dela. A leitura segura a CPU ate o dado chegar. A
    // escrita nao: fica pendente, e a CPU so espera se a escrita anterior
    // ainda nao tiver comecado (uma vaga). Depois do inicio de uma escrita
    // o barramento so aceita outra escrita ou uma leitura passados os
    // tempos abaixo. RDRAM, DMEM/IMEM e registros dividem o barramento.
    // Tempos em meios ciclos: duracao da leitura, e da escrita ate outra
    // escrita e ate uma leitura (0: escrita sem custo, nao medida).
    struct BusDev { uint32_t rd, ww, wr; };
    // Registros (lote 9): a escrita ocupa o barramento como a da DMEM (duas
    // escritas seguidas no VI ou no SP levam 10,5 ciclos cada), a do MI 2
    // ciclos. A PIF fica atras do barramento serial do SI: 354 ciclos por
    // leitura da ROM dela e 2977 da RAM (escrita nao medida).
    static constexpr BusDev kBusRdram{60, 33, 24}, kBusSpMem{52, 20, 10}, kBusMi{18, 4, 0}, kBusReg{40, 20, 10};
    static constexpr BusDev kBusPifRom{702, 0, 0}, kBusPifRam{5949, 0, 0};
    static constexpr uint32_t kBusReadBack = 3, kBusReadGap = 6, kBusWriteLead = 1, kBusWide = 3;
    // Cartucho, em meios ciclos: 212 ciclos de leitura. Com uma leitura da
    // RDRAM, dos registros ou outra do cartucho ao lado o par bate com o
    // console em 0,4 ciclo; com uma escrita sem cache antes ou depois, que
    // saia 9 ciclos barata, em 0,5. A folga de 0 e a de 3 dao o mesmo.
    static constexpr uint32_t kBusCartRead = 424, kBusCartGap = 3;
    static const BusDev* bus_dev(uint32_t paddr) {
        if (paddr < 0x03F00000) return &kBusRdram;
        if (paddr >= 0x04000000 && paddr < 0x04002000) return &kBusSpMem;
        if (paddr >= 0x04300000 && paddr < 0x04400000) return &kBusMi;
        if (paddr < 0x05000000) return &kBusReg;
        if (paddr >= 0x1FC00000 && paddr < 0x1FC007C0) return &kBusPifRom;
        if (paddr >= 0x1FC007C0 && paddr < 0x1FC00800) return &kBusPifRam;
        return nullptr;
    }
    uint32_t bus_access(bool write, uint32_t paddr, uint64_t now, bool wide = false);
    uint8_t* dcache_access(uint64_t vaddr, uint32_t paddr, bool write, bool wide = false);
    const uint8_t* icache_fetch(uint64_t vaddr, uint32_t paddr);
    void dline_writeback(uint32_t idx);
    void dline_fill(uint32_t idx, uint32_t paddr);
    void iline_fill(uint32_t idx, uint32_t paddr);
    uint8_t debug_peek(uint64_t vaddr);
    void cache_op(uint32_t op);
    bool cached_ = false;  // a ultima traducao caiu em regiao com cache
    bool load(uint64_t vaddr, int size, uint64_t& out);
    bool store(uint64_t vaddr, int size, uint64_t value);

    void execute(uint32_t op);
    void special(uint32_t op);
    void regimm(uint32_t op);
    void cop0(uint32_t op);
    void cop1(uint32_t op);
    bool cop1_usable();

    void branch(bool taken, uint64_t target, bool likely, bool link_ra);
    void set_rd(int r, uint64_t v) { if (r) s.gpr[r] = v; }

    uint64_t cop0_read(int reg) const;
    void cop0_write(int reg, uint64_t v);
    void tick_count(uint32_t cycles);
    bool kernel_mode() const;
    bool reverse_endian() const;
    bool mode64_kernel() const { return s.status & 0x80; }

    // FPU
    uint32_t fpr_s(int r) const;
    void set_fpr_s(int r, uint32_t v);
    uint64_t fpr_d(int r) const;
    void set_fpr_d(int r, uint64_t v);
    uint32_t src_s(int r) const;
    void dst_s(int r, uint32_t v);
    void dst_d(int r, uint64_t v);
    bool fpu_check(uint32_t cause_bits);  // grava causa e flags; true se a excecao deve ser tomada
    void fpu_op_s(uint32_t op);
    void fpu_op_d(uint32_t op);
    void fpu_op_int(uint32_t op, bool is_long);

    CpuBus& bus_;
    uint64_t instr_ = 0;
    bool exc_taken_ = false;
    uint32_t extra_ = 0;  // ciclos extras desta instrucao (multiplicacao, divisao)
    // Ciclos do bloco nativo antes desta instrucao, quando ela vem do JIT
    // (CpuJitHelpers); 0 no passo a passo. Agora = s.cycles + time_base_ + extra_.
    uint32_t time_base_ = 0;
public:
    // Tipos de acesso a RDRAM (indice de CpuState::cont_pen).
    enum Rdram : uint32_t { kUncachedRead, kUncachedWrite, kDlineFill, kDlineWriteback, kIlineFill };
private:
    // Disputa com o RDP no ciclo atual (0 com o RDP parado).
    // Espera o que ainda ocupa o barramento da RDRAM (escrita sem cache ou
    // linha suja que saiu do cache de dados) acabar.
    void wb_wait() {
        const uint64_t now = s.cycles + time_base_ + extra_;
        if (s.wb_free > now) extra_ += uint32_t(s.wb_free - now);
    }
    uint32_t contention(uint32_t paddr, uint32_t type) { return contention_at(paddr, type, s.cycles + time_base_ + extra_); }
    uint32_t contention_rdp(uint32_t paddr, uint32_t type, uint64_t now) {
        // Depois do fim do RDP so com perda pendente (rdp_loss): entregue, o
        // fim anda e o acesso pode cair nele. Assim o resultado nao depende
        // de quando a perda foi entregue (o JIT encerra lotes em outros pontos).
        if (now >= s.rdp_busy_until && s.rdp_loss < 16) return 0;
        if (now >= s.rdp_busy_until || now < s.cont_from || now >= s.cont_to) {
            bus_.rdram_window(now);
            if (now >= s.rdp_busy_until || now < s.cont_from || now >= s.cont_to) return 0;
        }
        const uint32_t i = type * 8 + ((paddr >> 20) & 7);
        s.rdp_loss += s.cont_loss[i];
        return s.cont_pen[i];
    }
    // Disputa com o RDP mais a espera pela busca do VI.
    uint32_t contention_at(uint32_t paddr, uint32_t type, uint64_t now) {
        uint32_t r = contention_rdp(paddr, type, now);
        if (now >= s.vi_to || now < s.vi_from) bus_.vi_window(now);
        if (s.vi_burst) r += vi_wait(type, now);
        return r;
    }
    // Console (hwsuite cpuvi, execucao 29): nas linhas visiveis os acessos da
    // CPU a RDRAM demoram mais; nada muda no vblank nem em lacos sem acesso.
    // O acesso espera a rajada em curso acabar e para de novo a cada rajada
    // que comeca durante ele (periodo e rajada em PandoraCore::vi_window).
    uint32_t vi_wait(uint32_t type, uint64_t now) const {
        static constexpr uint32_t kLen[5] = {34, 17, 35, 17, 45};  // duracao do acesso, na ordem de Rdram
        const uint32_t ph = uint32_t((now - s.vi_from) % s.vi_period);
        // Cada rajada que comeca durante o acesso o estica; esticado, ele pode
        // alcancar a seguinte (o periodo e maior que a rajada: converge).
        uint32_t w = ph < s.vi_burst ? s.vi_burst - ph : 0;
        for (uint32_t n = 0;;) {
            const uint32_t k = (ph + w + kLen[type]) / s.vi_period;
            if (k == n) break;
            w += (k - n) * s.vi_burst;
            n = k;
        }
        return (type == kUncachedWrite || type == kDlineWriteback) ? (w * 5 + 2) / 4 : w;  // a escrita perde 1,25 vez mais
    }
    uint32_t dline_paddr(uint32_t idx) const { return (s.dtag[idx] & ~0xFFFu) | ((idx << 4) & 0xFF0); }
    std::FILE* trace_ = nullptr;
    uint64_t trace_from_ = 0, trace_count_ = 0;
    uint8_t rdp_ld_[kRdpMarks] = {};
    uint8_t rdp_st_[kRdpMarks] = {};
    std::unique_ptr<uint32_t[]> vtlb_ = std::make_unique<uint32_t[]>(kVtlbPages);
    std::vector<uint32_t> vtlb_used_;  // paginas com entrada, para limpar rapido
    const uint8_t* fast_ram_ = nullptr;
    uint32_t fast_ram_size_ = 0;
    const uint32_t* irq_intr_ = nullptr;
    const uint32_t* irq_mask_ = nullptr;
    CpuJitCtx jctx_;
    std::unique_ptr<CpuJit> jit_;
    DebugLog debug_log_ = nullptr;
    void* debug_ctx_ = nullptr;
    void emux(uint32_t op);
    const uint8_t* code_lines_ = nullptr;
    bool jit_on_ = true;
    bool slow_mem_ = false;
};

} // namespace playtendo::pandora
