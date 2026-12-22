#pragma once
// Recompilador do RSP para x86-64. Traduz trechos da IMEM em blocos de
// codigo nativo; cada bloco recebe o numero maximo de instrucoes que pode
// executar e para exatamente nesse limite, entao a contagem de instrucoes
// (e o entrelacamento com a CPU) fica identica a do interpretador.
// Operacoes escalares e desvios sao nativos; o resto chama o interpretador
// direto, sem buscar nem decodificar a instrucao a cada passo.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "cores/pandora/rsp.hpp"

namespace playtendo::pandora {

class Rsp;
struct RspState;

class RspJit {
public:
    explicit RspJit(Rsp& rsp);
    ~RspJit();
    RspJit(const RspJit&) = delete;
    RspJit& operator=(const RspJit&) = delete;

    bool available() const { return code_ != nullptr; }
    // Executa emissoes a partir de s.pc enquanto sobrar limite (em ciclos do
    // RSP); devolve os ciclos gastos (0 quando o ponto atual precisa do
    // interpretador). Cada bloco vale para um estado de entrada do pipeline.
    uint32_t run(uint32_t max_cycles);
    // A IMEM foi escrita em [offset, offset + size) (bytes, relativos a IMEM);
    // chamar depois da escrita.
    void invalidate(uint32_t offset, uint32_t size);
    void flush();

private:
    using BlockFn = uint32_t (*)(RspState* s, Rsp* rsp, uint8_t* mem, uint32_t budget);
    struct Block {
        RspPipe entry;             // estado do pipeline para o qual foi compilado (primeiro campo)
        BlockFn fn = nullptr;      // nullptr: o ponto e interpretado
        const uint8_t* body = nullptr;  // entrada depois do prologo, para o encadeamento
        uint32_t pc = 0, len = 0;  // len em instrucoes (inclui o delay slot)
        uint32_t words_at = 0;     // indice em words_ das palavras usadas na compilacao (bytes crus)
    };

    Block* lookup(uint32_t pc);
    Block* compile(uint32_t pc);
    bool matches(const Block& b) const;
    bool words_match(const Block& b) const;  // as palavras da compilacao ainda estao na IMEM
    uint32_t imem_word(uint32_t pc) const;

    Rsp& rsp_;
    uint8_t* code_ = nullptr;
    size_t code_cap_ = 0, code_used_ = 0;
    uint32_t max_span_ = 0;  // maior faixa de IMEM (bytes) conferida por um bloco
    std::vector<std::unique_ptr<Block>> blocks_;
    std::vector<uint32_t> words_;
    std::vector<Block*> cand_[1024];  // versoes ja compiladas por endereco
    // Versoes validas para a IMEM atual, duas por pc (a mais recente na via 0):
    // um laco costuma chegar ao mesmo pc com dois estados do pipeline.
    Block* active_[1024][2] = {};
};

} // namespace playtendo::pandora
