#pragma once
// Vega: APU do 2A03 (2 pulsos, triangulo, ruido, DMC, frame counter).
// Avanca 1 ciclo de CPU por tick. Estado POD.
#include "pod_state.hpp"
#include <cstddef>
#include <cstdint>

namespace playtendo::vega {

struct ApuEnvelope {
    uint8_t start = 0, divider = 0, decay = 0, period = 0, loop = 0, constant = 0;
};

struct ApuPulse {
    uint8_t enabled = 0, duty = 0, step = 0, length = 0, halt = 0;
    uint8_t sweep_enabled = 0, sweep_period = 0, sweep_negate = 0, sweep_shift = 0;
    uint8_t sweep_reload = 0, sweep_divider = 0;
    uint8_t pad_ = 0;
    uint16_t period = 0, timer = 0;
    ApuEnvelope env;
};

struct ApuTriangle {
    uint8_t enabled = 0, length = 0, halt = 0;   // halt = flag de controle do contador linear
    uint8_t linear = 0, linear_reload_value = 0, linear_reload = 0, step = 0;
    uint8_t pad_ = 0;
    uint16_t period = 0, timer = 0;
};

struct ApuNoise {
    uint8_t enabled = 0, length = 0, halt = 0, mode = 0, period_index = 0;
    uint8_t pad_ = 0;
    uint16_t lfsr = 1, timer = 0;
    ApuEnvelope env;
};

struct ApuDmc {
    uint8_t irq_enabled = 0, loop = 0, rate_index = 0, output = 0;
    uint8_t buffer = 0, buffer_full = 0, shift = 0, bits_left = 8, silence = 1;
    uint8_t irq_flag = 0, dma_pending = 0, enable_delay = 0;
    uint16_t sample_addr = 0xC000, sample_len = 1, cur_addr = 0xC000, bytes_left = 0;
    uint16_t timer = 0;
};

struct ApuState {
    ApuPulse pulse[2];
    ApuTriangle tri;
    ApuNoise noise;
    ApuDmc dmc;
    uint8_t dmc_stop_age = 0;  // ciclos desde a escrita que desligou o DMC (0 = nenhuma)
    uint8_t dmc_abort = 0;     // a DMA pedida para a CPU um ciclo e nao busca nada
    uint32_t fc_cycle = 0;        // ciclos desde o ultimo reset do frame counter
    uint8_t fc_mode5 = 0, fc_irq_inhibit = 0, fc_irq = 0;
    uint8_t fc_pending = 0, fc_pending_value = 0, fc_pending_delay = 0;
    uint8_t odd_cycle = 0;
    // Mudancas feitas no mesmo ciclo de um clock de meio quadro (ver write).
    uint8_t len_reload_pending[4] = {}, len_reload_value[4] = {};
    uint8_t halt_pending[4] = {}, halt_value[4] = {};
    uint8_t fc_irq_clear = 0;     // leitura de $4015: limpa o flag no proximo ciclo get
    uint8_t dmc_stop_implicit = 0; // a parada foi o fim de uma amostra sem loop
    uint8_t dmc_fill_fresh = 0;    // byte da DMA entregue no ciclo anterior
    uint8_t pad1_[2] = {};
    // Saida: media por amostra + filtros do circuito de saida do console.
    double acc = 0.0;
    uint32_t acc_count = 0;
    uint32_t pad2_ = 0;
    double sample_phase = 0.0;
    double hp1_prev_in = 0.0, hp1_prev_out = 0.0;
    double hp2_prev_in = 0.0, hp2_prev_out = 0.0;
    double lp_prev = 0.0;
};
// ApuState tem double, e o trait de pod_state.hpp nao vale para ponto
// flutuante: confere os canais pelo trait e o todo pela soma dos membros.
// Um membro novo muda o sizeof e obriga a atualizar a soma.
static_assert(kPodStateOk<ApuPulse> && kPodStateOk<ApuTriangle> && kPodStateOk<ApuNoise> && kPodStateOk<ApuDmc>,
              "canal da APU com padding (pod_state.hpp)");
static_assert(sizeof(ApuState) == 2 * sizeof(ApuPulse) + sizeof(ApuTriangle) + sizeof(ApuNoise) + sizeof(ApuDmc) +
                                      2 + 4 + 7 + 4 * 4 + 5 + 8 + 4 + 4 + 6 * 8,
              "ApuState com padding ou membro fora da soma (pod_state.hpp)");


class ApuDmaBus {
public:
    virtual ~ApuDmaBus() = default;
    virtual void request_dmc_dma() = 0;
};

struct ApuTimingTable {
    uint16_t noise[16];
    uint16_t dmc[16];
    uint32_t step1, step2, step3, step4a, step4b, step4c, step5, step5_end;
};

class Apu {
public:
    explicit Apu(ApuDmaBus& bus) : bus_(bus) { set_pal(false); }

    // 2A07 (PAL) tem outros periodos de ruido, DMC e frame counter.
    void set_pal(bool pal);
    void power_on();
    void reset();
    void tick(double expansion = 0.0);   // 1 ciclo de CPU; expansion = som do cartucho
    void write(uint16_t addr, uint8_t v);
    uint8_t read_status(uint8_t open_bus);  // $4015
    uint8_t peek_status() const;
    bool irq() const { return (st_.fc_irq && !st_.fc_irq_inhibit) || st_.dmc.irq_flag; }

    // DMA do DMC: endereco a buscar e entrega do byte lido.
    uint16_t dmc_dma_addr() const { return st_.dmc.cur_addr; }
    bool dmc_dma_aborted() const { return st_.dmc_abort; }
    void dmc_dma_cancel() { st_.dmc.dma_pending = 0; st_.dmc_abort = 0; }
    void dmc_dma_complete(uint8_t value);

    // Amostras estereo int16 geradas desde o ultimo take.
    void set_output(int16_t* buf, size_t capacity_frames, double cpu_hz, double sample_rate);
    size_t take_samples();

    ApuState& state() { return st_; }
    const ApuState& state() const { return st_; }

private:
    void quarter_frame();
    void half_frame();
    void clock_envelope(ApuEnvelope& e);
    void clock_sweep(ApuPulse& p, int channel);
    uint16_t sweep_target(const ApuPulse& p, int channel) const;
    void clock_timers();
    void dmc_clock();
    void dmc_start_if_needed();
    double mix() const;
    void emit(double v);

    ApuDmaBus& bus_;
    const ApuTimingTable* tt_ = nullptr;
    ApuState st_;
    int16_t* out_ = nullptr;
    size_t out_cap_ = 0, out_count_ = 0;
    double cycles_per_sample_ = 37.287;
    double hp1_a_ = 0, hp2_a_ = 0, lp_a_ = 0;
};

} // namespace playtendo::vega
