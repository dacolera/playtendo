#pragma once
// Atlas: S-DSP (oito vozes BRR, envelopes ADSR/GAIN, ruido, modulacao de
// pitch, eco com FIR de 8 taps e mixagem). Emulado por amostra: a cada 32
// ciclos do SMP sai uma amostra estereo de 32 kHz.
#include <cstdint>
#include <type_traits>
#include <vector>

namespace playtendo::atlas {

struct DspVoice {
    int16_t ring[12];        // amostras BRR decodificadas (15 bits com sinal)
    uint16_t addr;           // bloco BRR atual
    uint16_t pos;            // posicao de interpolacao (4.12)
    int16_t env;             // envelope de 11 bits
    int16_t out;             // ultima saida apos o envelope (15 bits)
    uint8_t group;           // grupo de 4 amostras dentro do bloco (0-3)
    uint8_t w;               // proxima escrita no ring
    uint8_t mode;            // 0 attack, 1 decay, 2 sustain, 3 release
    uint8_t kon_delay;       // amostras de espera depois do key-on
    uint8_t header;          // cabecalho do bloco atual
    uint8_t pad_;
};
static_assert(std::has_unique_object_representations_v<DspVoice>);

struct DspState {
    uint8_t regs[128];
    DspVoice v[8];
    int16_t fir[2][8];       // historico do FIR por canal
    uint32_t phase;          // ciclo do SMP dentro da amostra (0-31)
    uint16_t counter;        // contador global das taxas
    uint16_t noise;          // LFSR de 15 bits
    uint16_t echo_idx;       // entrada atual do buffer de eco
    uint16_t echo_len;       // entradas do buffer (EDL lido na volta do indice)
    uint8_t fir_pos, kon_latch, poll, pad_;
};
static_assert(std::has_unique_object_representations_v<DspState>);

class Dsp {
public:
    explicit Dsp(uint8_t* aram) : ram_(aram) {}
    void power();
    void reset();
    uint8_t read(uint8_t addr) const { return s.regs[addr & 0x7F]; }
    void write(uint8_t addr, uint8_t value);
    void clock() {
        if (++s.phase == 32) {
            s.phase = 0;
            sample();
        }
    }

    DspState s{};
    std::vector<int16_t> out;  // amostras geradas (L, R intercaladas)

private:
    void sample();
    bool fires(unsigned rate) const;
    void key_poll();
    void decode_group(DspVoice& v, int n);
    int voice_output(int n, int prev_out);
    void envelope(DspVoice& v, int n);

    uint8_t* ram_;
};

} // namespace playtendo::atlas
