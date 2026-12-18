// Atlas: registradores do MSU-1 com arquivos em memoria. Confere a
// identificacao, a busca e a leitura com auto-incremento, o bit de faixa
// ausente, o volume, o loop no ponto do cabecalho e o fim sem repeticao.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "cores/atlas/msu1.hpp"

using namespace playtendo;

namespace {

int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok" : "FALHOU", what);
    if (!ok) ++failures;
}

struct MemFile final : MediaFile {
    std::vector<uint8_t> d;
    explicit MemFile(std::vector<uint8_t> v) : d(std::move(v)) {}
    uint64_t size() const override { return d.size(); }
    size_t read(uint64_t off, uint8_t* dst, size_t n) override {
        if (off >= d.size()) return 0;
        n = std::min(n, size_t(d.size() - off));
        std::memcpy(dst, d.data() + off, n);
        return n;
    }
};

struct MemMedia final : MediaProvider {
    std::vector<uint8_t> data, pcm;
    std::unique_ptr<MediaFile> open(std::string_view s) override {
        if (s == ".msu") return std::make_unique<MemFile>(data);
        if (s == "-1.pcm") return std::make_unique<MemFile>(pcm);
        return nullptr;
    }
};

} // namespace

int main() {
    MemMedia media;
    for (int i = 0; i < 200000; ++i) media.data.push_back(uint8_t(i * 7));
    // Faixa 1: 1000 amostras estereo com valor = indice (L) e -indice (R), loop em 600.
    media.pcm = {'M', 'S', 'U', '1', 0x58, 0x02, 0, 0};
    for (int i = 0; i < 1000; ++i) {
        const int16_t l = int16_t(i * 10), r = int16_t(-i * 10);
        media.pcm.push_back(uint8_t(l)); media.pcm.push_back(uint8_t(l >> 8));
        media.pcm.push_back(uint8_t(r)); media.pcm.push_back(uint8_t(r >> 8));
    }

    atlas::Msu1 msu;
    check(msu.attach(&media), "liga com o arquivo .msu presente");
    msu.power();
    std::string id;
    for (int a = 2; a < 8; ++a) id += char(msu.read(uint16_t(0x2000 + a)));
    check(id == "S-MSU1", "identificacao S-MSU1");
    check((msu.read(0x2000) & 7) == 1, "revisao 1, sem bits de ocupado");

    // Busca em 0x012345: so a escrita em $2003 dispara.
    msu.write(0x2000, 0x45); msu.write(0x2001, 0x23); msu.write(0x2002, 0x01);
    msu.write(0x2003, 0x00);
    bool seq = true;
    for (uint32_t i = 0; i < 70000; ++i) seq &= msu.read(0x2001) == uint8_t((0x12345 + i) * 7);
    check(seq, "leitura sequencial com auto-incremento atravessa o cache");

    msu.write(0x2004, 9); msu.write(0x2005, 0);
    check((msu.read(0x2000) & 0x08) != 0, "faixa inexistente liga o bit de ausente");
    msu.write(0x2007, 1);
    check((msu.read(0x2000) & 0x10) == 0, "controle ignorado com a faixa ausente");

    msu.write(0x2004, 1); msu.write(0x2005, 0);
    check((msu.read(0x2000) & 0x18) == 0, "faixa 1 encontrada e parada");
    msu.write(0x2006, 255);
    msu.write(0x2007, 3);
    check((msu.read(0x2000) & 0x30) == 0x30, "tocando com repeticao");
    std::vector<int16_t> buf(2 * 2000, 0);
    msu.mix(buf.data(), 2000);
    // 1000 amostras a 44,1 kHz duram ~725 a 32 kHz; depois volta ao ponto 600.
    check(buf[0] == 0 && buf[1] == 0, "comeca na amostra 0");
    check(buf[2 * 100] > 1300 && buf[2 * 100] < 1400, "reamostragem 44,1 -> 32 kHz (amostra 100 ~ 137,8)");
    check(std::abs(buf[2 * 100 + 1] + buf[2 * 100]) <= 1, "canal direito independente");
    bool looped = buf[2 * 800] >= 6000 && buf[2 * 800] < 10000;
    check(looped, "repete a partir do ponto de loop");

    msu.write(0x2007, 1);
    msu.write(0x2006, 0);
    std::vector<int16_t> s(2 * 100, 0);
    msu.mix(s.data(), 100);
    bool silent = true;
    for (auto v : s) silent &= v == 0;
    check(silent, "volume 0 silencia");

    msu.write(0x2006, 255);
    std::vector<int16_t> e(2 * 2000, 0);
    msu.mix(e.data(), 2000);
    check((msu.read(0x2000) & 0x10) == 0, "sem repeticao para no fim do arquivo");

    atlas::Msu1 none;
    struct NoData final : MediaProvider {
        std::unique_ptr<MediaFile> open(std::string_view) override { return nullptr; }
    } nodata;
    check(!none.attach(&nodata), "sem .msu o chip fica desligado");
    return failures ? 1 : 0;
}
