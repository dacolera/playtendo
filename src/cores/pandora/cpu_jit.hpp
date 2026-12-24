#pragma once
// Recompilador da VR4300 para x86-64. Traduz trechos de codigo na RDRAM (kseg0,
// kseg1 e enderecos mapeados pela TLB) em blocos nativos. Cada bloco recebe um limite de ciclos e
// para exatamente onde o interpretador pararia; ALU inteira, desvios e
// loads/stores na RDRAM sao nativos, o resto chama o interpretador para
// aquela instrucao. Excecoes, acessos fora da RDRAM e escritas em paginas
// com codigo encerram o bloco logo depois da instrucao.
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace playtendo::pandora {

class Cpu;
struct CpuState;

// Estado compartilhado entre os blocos e o resto do emulador.
struct CpuJitCtx {
    uint32_t instrs = 0;     // instrucoes executadas pela ultima entrada no codigo nativo
    uint32_t pending = 0;    // ciclos ja gastos nela (para sincronizar o barramento)
    uint32_t ram_limit = 0;  // ultimo endereco fisico de onde um bloco pode comecar
    uint32_t host_csr = 0;   // MXCSR do host sem os flags (restaurado depois das contas da FPU)
    uint8_t exit = 0;        // pedido para sair do bloco depois da instrucao atual
    uint8_t near_fp = 0;     // MXCSR do host no padrao (arredondamento ao mais proximo, sem FTZ/DAZ, excecoes mascaradas)
    uint8_t pad_[2] = {};
    uint64_t now_tmp = 0;    // ciclo da falta de dados em curso (disputa com o RDP, dmiss)
    uint64_t post_tmp = 0;   // ciclos que a linha suja da falta em curso ocupa o barramento depois dela
};

class CpuJit {
public:
    static constexpr uint32_t kPages = 2048;  // paginas de 4 KB em 8 MB de RDRAM
    static constexpr uint32_t kLineShift = 8;  // codigo marcado por linha de 256 bytes
    static constexpr uint32_t kLines = kPages << (12 - kLineShift);

    explicit CpuJit(Cpu& cpu);
    ~CpuJit();
    CpuJit(const CpuJit&) = delete;
    CpuJit& operator=(const CpuJit&) = delete;

    void new_frame() { csr_ok_ = false; }
    bool available() const { return code_ != nullptr; }
    // Roda a partir de s.pc, que o chamador ja traduziu para `paddr` (mapped:
    // o pc passou pela TLB); devolve os ciclos gastos, 0 quando esse ponto
    // fica com o interpretador. Um ponto de retomada (bloco que parou no meio
    // no fim do orcamento) ganha bloco proprio na primeira visita: no Indiana
    // Jones eles sao milhares por quadro, e o interpretador ate o proximo
    // desvio custava mais que o codigo.
    // cached: o codigo mapeado esta em pagina com cache (a traducao ja diz).
    uint32_t run(uint32_t budget, uint32_t paddr, bool mapped, bool cached);
    // A linha de 256 bytes foi escrita: descarta os blocos que podem cobri-la.
    void invalidate_line(uint32_t line);
    void flush();
    const uint8_t* code_lines() const { return code_line_; }

private:
    // Trampolim de entrada: salva registros, monta o contexto e salta para o bloco.
    using EnterFn = uint32_t (*)(CpuState* s, Cpu* cpu, const uint8_t* ram, uint32_t budget, CpuJitCtx* ctx,
                                 const void* body);

    void build_trampoline();
    void build_mem_stubs(uint32_t ram_size);
    const uint8_t* compile(uint64_t pc, uint32_t paddr);  // nullptr: sem espaco
    const uint8_t* find_or_compile(uint64_t pc, uint32_t paddr, bool mapped, bool cached);

    Cpu& cpu_;
    uint8_t* code_ = nullptr;
    size_t code_cap_ = 0, code_used_ = 0, tramp_end_ = 0;
    // Loads e stores (indice: opcode): o caminho rapido de cada tipo fica num
    // so lugar, e o bloco so chama (ver build_mem_stubs). Dependem do tamanho
    // da RDRAM, entao vao depois dos trampolins e refazem com ele.
    const uint8_t* mem_stub_[64] = {};
    const uint8_t* fpu_stub_[3] = {};  // ADD.S, SUB.S, MUL.S
    uint32_t stub_ram_ = 0;
    size_t tramp_base_ = 0;
    EnterFn enter_ = nullptr;
    const uint8_t* epilogue_ = nullptr;  // eax = ciclos; restaura e volta
    const uint8_t* ret_ = nullptr;       // volta com os ciclos ja acumulados (r14d)
    const uint8_t* thunk_icont_ = nullptr;       // CpuJitHelpers::icont (disputa da falta de instrucoes)
    const uint8_t* thunk_exec_ = nullptr;        // salto para CpuJitHelpers::exec (alcancavel por rel32)
    const uint8_t* thunk_exec_delay_ = nullptr;
    const uint8_t* thunk_exec_cop0_ = nullptr;
    const uint8_t* dispatch_ = nullptr;  // rax = proximo pc: salta para o bloco dele ou volta
    // rax = proximo pc, ecx = instrucoes do bloco: conta, grava pc/npc e despacha.
    const uint8_t* dispatch_n_ = nullptr;
    uint8_t code_line_[kLines] = {};
    uint32_t last_bytes_ = 0;  // tamanho do ultimo bloco compilado
    // Blocos por [kseg0/kseg1][pagina] -> 1024 entradas (uma por instrucao).
    const uint8_t** tbl_[2 * kPages] = {};
    // Codigo em enderecos mapeados pela TLB: por endereco virtual, valido
    // enquanto a traducao e a versao da pagina fisica forem as mesmas.
    // So kseg2/kseg3 (raro); kuseg usa mtbl_.
    struct Mapped {
        const uint8_t* body;
        uint32_t paddr, gen;
    };
    std::unordered_map<uint64_t, Mapped> mapped_;
    uint32_t page_gen_[kPages] = {};
    // Codigo em kuseg: por pagina virtual, 1024 entradas e a etiqueta da
    // traducao para a qual foram compiladas, no formato de Cpu::vtlb sem o bit
    // de gravavel (fisico | 1 com cache, fisico | 4 sem). O encadeamento e o
    // despacho comparam com a copia da TLB, entao uma pagina remapeada (ou
    // sem cache) nunca segue para um bloco velho.
    struct MPage {
        const uint8_t* cell[1024];
        uint32_t tag;
    };
    static constexpr int32_t kMPageTag = int32_t(offsetof(MPage, tag));
    MPage* mpage(uint32_t vpage);  // aloca se preciso
    MPage** mtbl_ = nullptr;       // [Cpu::kVtlbPages]
    std::vector<uint32_t> mused_;  // paginas virtuais alocadas
    bool csr_ok_ = false;  // jctx.host_csr lido neste quadro
    // Pontos de retomada (pc, por hash) e quantas vezes apareceram: o
    // orcamento acaba em qualquer instrucao, e compilar cada ponto criaria um
    // bloco quase sem uso por instrucao de cada laco quente, ate encher o
    // cache de codigo (o flush custa dezenas de ms).
};

} // namespace playtendo::pandora
