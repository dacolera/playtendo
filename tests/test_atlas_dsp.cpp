// Atlas: S-DSP com sinais controlados. Monta na ARAM uma onda quadrada BRR
// em loop e confere o periodo pelo pitch, o tempo do envelope e o atraso do
// eco.
#include <cstdio>
#include <cstring>
#include <vector>

#include "cores/atlas/dsp.hpp"

using playtendo::atlas::Dsp;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FALHOU", what);
    if (!ok) ++failures;
}

struct Rig {
    uint8_t ram[0x10000] = {};
    Dsp dsp{ram};

    Rig() {
        dsp.power();
        // Diretorio em $0200: amostra 0 comeca e faz loop em $0300.
        ram[0x200] = 0x00; ram[0x201] = 0x03; ram[0x202] = 0x00; ram[0x203] = 0x03;
        // Um bloco com loop: 8 amostras altas e 8 baixas (filtro 0, shift 12).
        // As baixas sao -7 e nao -8: tres amostras -8 seguidas estouram a
        // soma gaussiana (ver test_gauss_overflow).
        ram[0x300] = 0xC3;
        for (int i = 0; i < 4; ++i) ram[0x301 + i] = 0x77;
        for (int i = 0; i < 4; ++i) ram[0x305 + i] = 0x99;
        w(0x5D, 0x02);  // DIR
        w(0x6C, 0x20);  // FLG: tira reset e mudo, eco sem escrita
        w(0x0C, 127); w(0x1C, 127);
        w(0x00, 127); w(0x01, 127);
        w(0x04, 0);
    }
    void w(uint8_t a, uint8_t v) { dsp.write(a, v); }
    void run(int samples) {
        for (int i = 0; i < samples * 32; ++i) dsp.clock();
    }
};

// Conta as trocas de sinal do canal esquerdo a partir da amostra `from`.
int crossings(const std::vector<int16_t>& out, size_t from) {
    int n = 0;
    for (size_t i = from * 2 + 2; i < out.size(); i += 2)
        if ((out[i] >= 0) != (out[i - 2] >= 0)) ++n;
    return n;
}

// Documentado no hardware: os pesos de cada grupo da tabela gaussiana somam
// ate $801, entao uma sequencia de amostras -$4000 (nibble -8, shift 12)
// estoura a soma e parte da saida sai positiva (+$3FF8) em vez de -$4000.
void test_gauss_overflow() {
    Rig r;
    for (int i = 0; i < 8; ++i) r.ram[0x301 + i] = 0x88;
    r.w(0x02, 0x00); r.w(0x03, 0x01);  // pitch baixo: passa por todos os indices
    r.w(0x07, 0x7F);
    r.w(0x05, 0x00);
    r.w(0x4C, 0x01);
    r.run(64);
    r.dsp.out.clear();
    r.run(2000);
    int pos = 0, neg = 0;
    for (size_t i = 0; i < r.dsp.out.size(); i += 2) (r.dsp.out[i] > 0 ? pos : neg)++;
    char what[80];
    std::snprintf(what, sizeof what, "estouro gaussiano com -$4000: %d positivas, %d negativas", pos, neg);
    check(pos > 0 && neg > pos, what);
}

void test_pitch() {
    for (unsigned pitch : {0x1000u, 0x0800u, 0x2000u}) {
        Rig r;
        r.w(0x02, uint8_t(pitch)); r.w(0x03, uint8_t(pitch >> 8));
        r.w(0x07, 0x7F);  // GAIN direto no maximo
        r.w(0x05, 0x00);
        r.w(0x4C, 0x01);
        r.run(64);  // espera o key-on e o primeiro bloco
        r.dsp.out.clear();
        r.run(3200);
        // Onda de 16 amostras da fonte: periodo de saida = 16 * $1000 / pitch.
        const double period = 16.0 * 0x1000 / pitch;
        const int expect = int(3200 / period * 2);
        const int got = crossings(r.dsp.out, 0);
        char what[64];
        std::snprintf(what, sizeof what, "pitch $%04X: %d trocas (esperado ~%d)", pitch, got, expect);
        check(got >= expect - 2 && got <= expect + 2, what);
    }
}

void test_envelope() {
    Rig r;
    r.w(0x02, 0x00); r.w(0x03, 0x10);
    r.w(0x05, 0x8F);  // ADSR, attack 15 (+1024 por amostra), decay 0
    r.w(0x06, 0xE0);  // sustain nivel 7, taxa 0
    r.w(0x4C, 0x01);
    r.run(12);
    check(r.dsp.read(0x08) >= 0x7E, "attack 15 chega ao topo em poucas amostras");

    Rig g;
    g.w(0x02, 0x00); g.w(0x03, 0x10);
    g.w(0x05, 0x00);
    g.w(0x07, 0xDF);  // GAIN linear crescente, taxa 31 (+32 por amostra)
    g.w(0x4C, 0x01);
    g.run(8);         // key-on lido + 5 amostras de espera
    const int e0 = g.dsp.read(0x08);
    g.run(16);
    const int e1 = g.dsp.read(0x08);
    check(e1 - e0 == 32, "GAIN linear +32 por amostra (ENVX +2 por amostra)");

    g.w(0x5C, 0x01);  // KOFF: release de -8 por amostra
    g.run(4);
    const int e2 = g.dsp.read(0x08);
    g.run(64);
    const int e3 = g.dsp.read(0x08);
    check(e2 - e3 == 32, "release -8 por amostra");
}

void test_echo() {
    Rig r;
    r.w(0x6D, 0x80);  // ESA
    r.w(0x7D, 0x01);  // EDL: 512 amostras
    r.w(0x0F, 127);   // FIR0 identidade
    r.w(0x2C, 127); r.w(0x3C, 127);
    r.w(0x4D, 0x01);  // EON voz 0
    r.w(0x6C, 0x00);  // escrita do eco ligada
    r.run(1100);      // o tamanho do buffer so vale na volta do indice
    r.w(0x0C, 0); r.w(0x1C, 0);  // so o eco na saida
    r.w(0x02, 0x00); r.w(0x03, 0x10);
    r.w(0x07, 0x7F);
    r.w(0x4C, 0x01);
    r.run(4);
    r.dsp.out.clear();
    r.run(300);
    r.w(0x5C, 0x01);
    r.w(0x07, 0x00);  // GAIN direto 0: a voz para de uma vez
    r.run(2000);
    // Saida direta zerada: so o eco aparece, ~512 amostras depois da voz.
    size_t first = 0;
    for (size_t i = 0; i < r.dsp.out.size(); i += 2)
        if (r.dsp.out[i] != 0) { first = i / 2; break; }
    char what[64];
    std::snprintf(what, sizeof what, "eco aparece na amostra %zu (esperado ~512)", first);
    check(first >= 500 && first <= 530, what);
}

} // namespace

int main() {
    test_pitch();
    test_gauss_overflow();
    test_envelope();
    test_echo();
    return failures ? 1 : 0;
}
