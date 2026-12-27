// Ritmo dos quadros dos players, com o audio como relogio.
// A fila de som do SDL esvazia em blocos (1024 amostras, 21,3 ms a 48 kHz):
// esperar ate caber o trecho do quadro, olhando so o tamanho da fila, solta
// os quadros no ritmo dos blocos e nao no do jogo (medido num Steam Deck:
// mais da metade dos intervalos acima de 20 ms e um quarto abaixo de 13 ms,
// com a emulacao folgada). Aqui cada quadro tem uma hora marcada no relogio
// do sistema, a do quadro anterior mais a duracao do som dele, e a fila so
// corrige essa hora devagar (a diferenca entre os dois relogios e de partes
// por milhao): a media da fila fica no alvo e os quadros saem regulares.
// - quadro atrasado: a hora marcada nao anda, e os seguintes saem assim que
//   ficam prontos ate recuperar o atraso todo: o atraso em relacao a hora
//   marcada e o som que falta na fila, e a folga do som vale mais que a
//   regularidade (em cena pesada quem dita o intervalo e a emulacao). So
//   se esquece o atraso que passa da fila inteira: esse som ja faltou.
//   Com o limite em dois blocos, a fila ficava 20 ms mais baixa em cena
//   pesada e esvaziou numa demo que antes passava com folga;
// - fila baixa: o quadro sai na hora, sem esperar (prioridade para o som);
// - fila acima do teto: espera caber, como antes (a latencia tem limite).
// O ritmo pelo relogio precisa da espera acordada: num Steam Deck, dormindo
// nas cenas leves, o nucleo caia para 2,4 GHz e os primeiros quadros de uma
// cena pesada levavam 30 ms em vez de 21, o bastante para esvaziar a fila.
// O player do N64 usa o relogio com a espera sempre acordada; o de NES e
// SNES segue pela fila. PLAYTENDO_PACER=clock ou queue troca.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace playtendo::tools {

class FramePacer {
public:
    // latency: fila maxima em regime (s); block: bloco do dispositivo (s).
    FramePacer(double latency, double block, bool by_clock) : latency_(latency), block_(block), clock_(by_clock) {
        if (const char* e = std::getenv("PLAYTENDO_PACER")) clock_ = !std::strcmp(e, "clock");
    }
    bool by_clock() const { return clock_; }

    // Espera a hora do quadro cujo som dura `chunk` segundos. fill() devolve
    // a fila em segundos, now() o relogio, busy gira em vez de dormir.
    // Devolve a fila na hora da saida.
    template <class Fill, class Now>
    double wait(double chunk, bool busy, Fill&& fill, Now&& now) {
        if (!clock_) {
            // Ritmo antigo: espera caber o trecho na fila.
            for (;;) {
                const double f = fill();
                if (f + chunk <= latency_) return f;
                if (busy) {
                    for (int n = 0; n < 64; ++n) __builtin_ia32_pause();
                } else {
                    struct timespec ts{0, long(std::clamp(f + chunk - latency_, 0.0002, 0.01) * 1e9)};
                    nanosleep(&ts, nullptr);
                }
            }
        }
        // O ritmo antigo soltava o quadro logo depois de um bloco sair, com
        // a fila entre latency - chunk - block e latency - chunk e um bloco
        // inteiro ainda no dispositivo. Aqui a saida cai em qualquer ponto
        // do bloco (em media meio bloco ja tocou): para guardar o mesmo som,
        // a media da fila fica meio bloco acima, em latency - chunk.
        const double target = latency_ - chunk;
        const double low = target - block_ / 2 - 0.010, cap = latency_ + block_ / 2 + 0.008;
        double t = now();
        double f = fill();
        if (due_ == 0) { due_ = t; avg_ = f; }
        due_ += chunk + (avg_ - target) * kGain;
        if (due_ < t - (target + block_)) due_ = t - (target + block_);  // fila vazia: som perdido
        if (f < low) due_ = t;
        for (;;) {
            double rest = due_ - t;
            if (f + chunk > cap) rest = std::max(rest, f + chunk - cap);
            if (rest <= 0) break;
            if (busy) {
                for (int n = 0; n < 64; ++n) __builtin_ia32_pause();
            } else {
                struct timespec ts{0, long(std::clamp(rest, 0.0001, 0.01) * 1e9)};
                nanosleep(&ts, nullptr);
            }
            t = now();
            f = fill();
        }
        avg_ += (f - avg_) / kAvg;
        return f;
    }

private:
    static constexpr double kGain = 0.02;  // por quadro, sobre o erro medio
    static constexpr double kAvg = 16;     // quadros da media da fila
    double latency_, block_, due_ = 0, avg_ = 0;
    bool clock_ = false;
};

}  // namespace playtendo::tools
