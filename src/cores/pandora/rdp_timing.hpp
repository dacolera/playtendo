#pragma once
// Tempo de execucao do RDP no hardware, em ciclos do RDP (62,5 MHz, 1,5
// ciclo da CPU cada). O desenho em si continua instantaneo no emulador; este
// modelo diz quando o hardware terminaria cada comando, para o core atrasar a
// interrupcao do SYNC_FULL, manter os bits de ocupado do DPC_STATUS e contar
// DPC_PIPEBUSY e DPC_BUFBUSY. Acompanha, na ordem dos comandos, so o estado
// que o custo precisa. Fontes e medidas em docs/pandora_rdp_timing.md.
#include <cstdint>

namespace playtendo::pandora {

struct RdpState;

class RdpTiming {
public:
    void reset() { *this = RdpTiming{}; }
    // Depois de um save state ou de uma troca de estado por fora.
    void sync_from(const RdpState& s);
    // Ciclos do RDP que o comando (palavras ja completas) ocupa.
    uint32_t cost(const uint64_t* w, uint32_t op);

private:
    uint64_t other_modes_ = 0;
    uint32_t ci_size_ = 0, ci_width_ = 1, ci_addr_ = 0, zi_addr_ = 0, ti_size_ = 0, ti_width_ = 1;
    uint32_t sc_xh_ = 0, sc_yh_ = 0, sc_xl_ = 0, sc_yl_ = 0;
    double pixel_cycles() const;  // ciclos por pixel no modo atual (1 e 2 ciclos)
    uint32_t line_cycles() const;
};

} // namespace playtendo::pandora
