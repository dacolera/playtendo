// Estatisticas de quadros dos players (PANDORA_STATS e PLAYTENDO_STATS).
// A media de uma janela esconde as quedas: aqui ficam tambem o minimo e o
// maximo, medidos em blocos de 60 quadros (cerca de 1 s) para o numero nao
// ser o ruido de um quadro so, e o quadro mais demorado da janela.
// Cadencia: o desvio padrao do intervalo entre dois quadros entregues e
// quantos intervalos ficaram acima de 20 ms ou abaixo de 13 ms (numa tela
// de 60 Hz, cada um desses e um quadro repetido ou um quadro pulado).
// - tela: quadros que o player entregou por segundo de relogio;
// - jogo: quadros novos que o jogo mostrou por segundo (so quando o core
//   informa: troca da imagem exibida), o que o jogador percebe como fluidez.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace playtendo::tools {

struct MinMax {
    double sum = 0, lo = 1e30, hi = 0;
    int n = 0;
    void add(double v) { sum += v; lo = std::min(lo, v); hi = std::max(hi, v); ++n; }
    double mean() const { return n ? sum / n : 0; }
    void reset() { *this = MinMax{}; }
    void merge(const MinMax& o) {
        if (!o.n) return;
        sum += o.sum; n += o.n; lo = std::min(lo, o.lo); hi = std::max(hi, o.hi);
    }
};

class FpsStats {
public:
    static constexpr int kBlock = 60;
    // Uma vez por quadro do player. `shown` muda quando o jogo mostra um
    // quadro novo (0 fixo: o core nao informa); emu_s: tempo de emulacao.
    void frame(double now, double emu_s, uint64_t shown = 0, bool has_game = false) {
        has_game_ = has_game;
        emu_max_ = std::max(emu_max_, emu_s);
        if (last_ > 0) {
            const double d = now - last_;
            slow_ = std::max(slow_, d);
            cad_.add(d);
        }
        last_ = now;
        if (has_game && shown != shown_) ++flips_;
        shown_ = shown;
        if (block_t0_ <= 0) { block_t0_ = now; return; }
        if (++block_n_ < kBlock) return;
        const double dt = now - block_t0_;
        if (dt > 0) {
            screen_.add(block_n_ / dt);
            if (has_game) game_.add(flips_ / dt);
        }
        block_t0_ = now;
        block_n_ = flips_ = 0;
    }
    // Texto da janela (comeca com virgula) e zera a janela.
    std::string window() {
        std::string s = text(screen_, game_, emu_max_, slow_, cad_);
        all_screen_.merge(screen_); all_game_.merge(game_); all_cad_.merge(cad_);
        cad_ = Cadence{};
        all_emu_max_ = std::max(all_emu_max_, emu_max_); all_slow_ = std::max(all_slow_, slow_);
        screen_.reset(); game_.reset();
        emu_max_ = slow_ = 0;
        return s;
    }
    // Resumo da sessao inteira.
    std::string total() {
        window();
        return text(all_screen_, all_game_, all_emu_max_, all_slow_, all_cad_);
    }

private:
    struct Cadence {
        double sum = 0, sq = 0;
        int n = 0, late = 0, early = 0;
        void add(double d) { sum += d; sq += d * d; ++n; late += d > 0.020; early += d < 0.013; }
        void merge(const Cadence& o) { sum += o.sum; sq += o.sq; n += o.n; late += o.late; early += o.early; }
        double dev() const {
            if (n < 2) return 0;
            const double m = sum / n;
            return std::sqrt(std::max(sq / n - m * m, 0.0));
        }
    };
    std::string text(const MinMax& sc, const MinMax& gm, double emu_max, double slow, const Cadence& cd) const {
        char b[384];
        int k = std::snprintf(b, sizeof b, ", emulacao max %.2f ms, quadro mais lento %.2f ms", emu_max * 1000, slow * 1000);
        k += std::snprintf(b + k, sizeof b - size_t(k), ", cadencia: desvio %.2f ms, %d acima de 20 ms, %d abaixo de 13 ms", cd.dev() * 1000, cd.late, cd.early);
        if (sc.n) k += std::snprintf(b + k, sizeof b - size_t(k), ", fps da tela %.1f (min %.1f, max %.1f)", sc.mean(), sc.lo, sc.hi);
        if (has_game_ && gm.n) std::snprintf(b + k, sizeof b - size_t(k), ", fps do jogo %.1f (min %.1f, max %.1f)", gm.mean(), gm.lo, gm.hi);
        return b;
    }
    MinMax screen_, game_, all_screen_, all_game_;
    Cadence cad_, all_cad_;
    double emu_max_ = 0, slow_ = 0, all_emu_max_ = 0, all_slow_ = 0, last_ = 0, block_t0_ = 0;
    uint64_t shown_ = 0;
    int block_n_ = 0, flips_ = 0;
    bool has_game_ = false;
};

}  // namespace playtendo::tools
