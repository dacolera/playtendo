#pragma once
// Atlas: MSU-1, coprocessador de streaming (especificacao revisao 2). Le um
// arquivo de dados (.msu) por uma porta com auto-incremento e toca faixas PCM
// de 44,1 kHz, 16 bits, estereo ("MSU1" + ponto de loop em amostras).
// Registradores em $00-3F/$80-BF:2000-2007.
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "core_interface/icore.hpp"

namespace playtendo::atlas {

struct Msu1State {
    uint32_t data_offset = 0, seek_latch = 0;
    uint32_t audio_pos = 0;     // amostra estereo atual (sem o cabecalho)
    uint32_t loop_point = 0;
    uint32_t frac = 0;          // fracao da reamostragem 44100 -> 32000 (16.16)
    uint16_t track = 0, track_latch = 0;
    uint8_t volume = 0, playing = 0, repeat = 0, missing = 0;
    uint8_t pad_[4] = {};
};

class Msu1 {
public:
    // Liga se houver arquivo de dados; sem ele o jogo ve o barramento aberto.
    bool attach(MediaProvider* media);
    bool present() const { return data_ != nullptr; }
    void power();

    uint8_t read(uint16_t addr);
    void write(uint16_t addr, uint8_t v);
    // Mistura n amostras estereo de 32 kHz no buffer intercalado do DSP.
    void mix(int16_t* out, size_t frames);

    Msu1State& state() { return st_; }
    const Msu1State& state() const { return st_; }
    void after_load();  // reabre a faixa do estado carregado

private:
    void open_track();
    bool sample(uint32_t index, int16_t& l, int16_t& r);
    uint8_t data_byte(uint32_t offset);

    MediaProvider* media_ = nullptr;
    std::unique_ptr<MediaFile> data_, pcm_;
    uint16_t pcm_track_ = 0xFFFF;
    uint32_t pcm_samples_ = 0;
    // Caches de leitura (fora do estado).
    std::vector<uint8_t> data_cache_, pcm_cache_;
    uint64_t data_cache_base_ = ~0ull, pcm_cache_base_ = ~0ull;
    Msu1State st_;
};

} // namespace playtendo::atlas
