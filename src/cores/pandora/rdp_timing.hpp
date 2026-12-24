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
    // Atraso do RDP parado ate o primeiro comando de uma lista.
    static constexpr uint32_t kStartLatency = 54;
    // Trafego na RDRAM do ultimo comando, para a disputa com a CPU: 0 nenhum,
    // 1 so escrita (fill, copy, desenho sem Z nem leitura da imagem), 2
    // leitura e escrita (Z, leitura da imagem, cargas da TMEM); mask = bancos
    // de 1 MB tocados (bit n = banco n).
    uint8_t traffic() const { return traffic_; }
    uint8_t banks() const { return banks_; }
    // Imagem de cor dos comandos ja lidos (thread principal).
    uint32_t ci_addr() const { return ci_addr_; }

private:
    uint64_t other_modes_ = 0;
    uint32_t ci_size_ = 0, ci_width_ = 1, ci_addr_ = 0, zi_addr_ = 0, ti_size_ = 0, ti_width_ = 1, ti_addr_ = 0;
    uint8_t traffic_ = 0, banks_ = 0;
    void draw_traffic();
    uint32_t sc_xh_ = 0, sc_yh_ = 0, sc_xl_ = 0, sc_yl_ = 0;
    double frac_ = 0;  // fracao de ciclo que sobra entre comandos
    uint32_t fill_page_ = ~0u;  // pagina de 2 KB da RDRAM da ultima linha do fill
    // Custo de uma linha de px pixels no modo atual (spans de 1 e 2 ciclos,
    // fill e copy).
    double line(double px, bool rect) const;
    uint32_t whole(double c);
};

} // namespace playtendo::pandora
