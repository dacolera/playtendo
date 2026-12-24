#include "pandora_core.hpp"
#include "save_db.hpp"

#include <array>
#include <algorithm>
#include <cstring>
#include <thread>
#include <mutex>

namespace playtendo::pandora {
namespace {

// Bits do MI_INTR.
enum : uint8_t { kFlashIdle, kFlashErase, kFlashWrite, kFlashRead, kFlashStatus };

// Posicao do endereco do PI na SRAM: 32 KiB por banco, banco nos bits 18 e 19.
uint32_t sram_offset(uint32_t a) { return ((a >> 18) & 3) * 0x8000 + (a & 0x7FFF); }

constexpr uint32_t kIntSp = 1, kIntSi = 2, kIntAi = 4, kIntVi = 8, kIntPi = 16, kIntDp = 32;

// Relogios (Hz): CPU 93,75 MHz; RCP 62,5 MHz; VI NTSC 48,681812 MHz.
constexpr double kCpuHz = 93750000.0;
constexpr double kViHzNtsc = 48681812.0;
constexpr double kViHzPal = 49656530.0;
constexpr uint32_t kAudioRate = 48000;
constexpr uint64_t kPiWriteCycles = 200;  // IO ocupado depois de uma escrita da CPU no cartucho

inline uint32_t be32(const uint8_t* p) { return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]; }
inline void put_be32(uint8_t* p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16); p[2] = uint8_t(v >> 8); p[3] = uint8_t(v);
}
inline uint32_t rol32(uint32_t v, uint32_t n) { n &= 31; return n ? (v << n) | (v >> (32 - n)) : v; }

// Soma de verificacao que o IPL3 confere no primeiro 1 MB do jogo depois do
// boot (n64brew, "IPL3"). Cada CIC tem semente e combinacao final proprias:
// a que bater com o header identifica o CIC do cartucho.
bool ipl3_checksum(const std::vector<uint8_t>& rom, Cic cic, uint32_t& c1, uint32_t& c2) {
    if (rom.size() < 0x101000) return false;
    uint32_t seed;
    switch (cic) {
    case Cic::C6101: case Cic::C6102: seed = 0xF8CA4DDC; break;
    case Cic::C6103: seed = 0xA3886759; break;
    case Cic::C6105: seed = 0xDF26F436; break;
    case Cic::C6106: seed = 0x1FEA617A; break;
    default: return false;
    }
    uint32_t t1 = seed, t2 = seed, t3 = seed, t4 = seed, t5 = seed, t6 = seed;
    for (uint32_t i = 0x1000; i < 0x101000; i += 4) {
        const uint32_t d = be32(&rom[i]);
        if (t6 + d < t6) ++t4;
        t6 += d;
        t3 ^= d;
        const uint32_t r = rol32(d, d & 0x1F);
        t5 += r;
        if (t2 > d) t2 ^= r;
        else t2 ^= t6 ^ d;
        if (cic == Cic::C6105) t1 += be32(&rom[0x0750 + (i & 0xFF)]) ^ d;
        else t1 += t5 ^ d;
    }
    switch (cic) {
    case Cic::C6103: c1 = (t6 ^ t4) + t3; c2 = (t5 ^ t2) + t1; break;
    case Cic::C6106: c1 = (t6 * t4) + t3; c2 = (t5 * t2) + t1; break;
    default: c1 = t6 ^ t4 ^ t3; c2 = t5 ^ t2 ^ t1; break;
    }
    return true;
}

} // namespace

PandoraCore::PandoraCore() : cpu_(*this), rsp_(*this) {
    vi_job_ = std::make_unique<ViJob>();
    std::memset(eeprom_, 0xFF, sizeof eeprom_);
    std::memset(cart_save_, 0xFF, sizeof cart_save_);
    std::memset(mempak_, 0, sizeof mempak_);
    // Threads auxiliares para os pixels do RDP sem passar do que a maquina
    // tem: com 8 ou mais, 5 (a emulacao, a thread do RDP e as 5 deixam folga
    // para o frontend); com menos, ate 3. O resultado nao depende do numero.
    const unsigned hw = std::thread::hardware_concurrency();
    rdp_.set_threads(hw >= 8 ? 5u : hw > 1 ? std::min(3u, hw - 1) : 0u);
}
PandoraCore::~PandoraCore() {
    set_vi_async(false);
    rdp_.set_async(false, nullptr, nullptr, 0);
}

void PandoraCore::set_firmware(Firmware id, std::span<const uint8_t> data) {
    if (id == Firmware::N64Pif && data.size() >= 0x7C0) pif_rom_.assign(data.begin(), data.begin() + 0x7C0);
}

bool PandoraCore::load_rom(std::span<const uint8_t> data) {
    if (data.size() < 0x1000) return false;
    rom_.assign(data.begin(), data.end());
    const uint32_t magic = be32(rom_.data());
    if (magic == 0x37804012) {  // .v64: pares de bytes trocados
        for (size_t i = 0; i + 1 < rom_.size(); i += 2) std::swap(rom_[i], rom_[i + 1]);
    } else if (magic == 0x40123780) {  // .n64: palavras em little-endian
        for (size_t i = 0; i + 3 < rom_.size(); i += 4) {
            std::swap(rom_[i], rom_[i + 3]);
            std::swap(rom_[i + 1], rom_[i + 2]);
        }
    }
    // Regiao pelo codigo de pais do header (byte 0x3E): os cartuchos europeus
    // (e os de paises PAL) rodam como PAL, os americanos, japoneses e asiaticos
    // como NTSC; codigo desconhecido segue a dica da plataforma. Jogos PAL
    // conferem o tipo de TV que o IPL3 publica e ficam com a tela apagada
    // quando ele diz NTSC.
    switch (rom_[0x3E]) {
    case 'D': case 'F': case 'H': case 'I': case 'L': case 'P': case 'S': case 'U': case 'W': case 'X': case 'Y':
        region_ = Region::PAL;
        break;
    case 'A': case 'B': case 'C': case 'E': case 'G': case 'J': case 'K': case 'N': case '7':
        region_ = Region::NTSC;
        break;
    default: region_ = region_hint_; break;
    }
    cic_ = Cic::C6102;
    const uint32_t h1 = be32(&rom_[0x10]), h2 = be32(&rom_[0x14]);
    for (Cic c : {Cic::C6102, Cic::C6105, Cic::C6103, Cic::C6106}) {
        uint32_t c1, c2;
        if (ipl3_checksum(rom_, c, c1, c2) && c1 == h1 && c2 == h2) {
            cic_ = c;
            break;
        }
    }
    switch (cic_) {
    case Cic::C6103: cic_seed_ = 0x78; break;
    case Cic::C6105: cic_seed_ = 0x91; break;
    case Cic::C6106: cic_seed_ = 0x85; break;
    default: cic_seed_ = 0x3F; break;
    }
    eeprom_kbit_ = eeprom_forced_ >= 0 ? eeprom_forced_ : eeprom_kbit_for(&rom_[0x3B]);
    cart_kind_ = cart_forced_ >= 0 ? CartSave(cart_forced_) : cart_save_for(&rom_[0x3B]);
    reset(true);
    return true;
}

void PandoraCore::power_on() {
    rdp_.set_async(false, nullptr, nullptr, 0);  // a thread do RDP para antes de a RDRAM mudar
    rdram_.assign(rdram_size_, 0);
    cpu_.set_fast_ram(rdram_.data(), uint32_t(rdram_.size()));
    cpu_.set_irq_regs(&mi_.intr, &mi_.mask);
    std::memset(spmem_, 0, sizeof spmem_);
    std::memset(pif_ram_, 0, sizeof pif_ram_);
    joy_frame_ = false;
    flash_ = FlashState{};
    flash_.is_flash = cart_kind_ == CartSave::Flash;
    cart_stats_ = CartStats{};
    std::memset(rdram_regs_, 0, sizeof rdram_regs_);
    mi_ = MiRegs{};
    vi_ = ViRegs{};
    ai_ = AiRegs{};
    pi_ = PiRegs{};
    si_ = SiRegs{};
    sp_ = SpRegs{};
    dp_ = DpRegs{};
    rdp_.bind(rdram_.data(), uint32_t(rdram_.size()), spmem_, PageAlloc<uint8_t>::capacity_bytes(rdram_.size()));
    rdp_.power_on();
    rdp_async();
    ri_ = RiRegs{};
    sys_ = SysState{};
    sys_.next_line = vi_line_cycles();
    cpu_.power_on();
    rsp_.power_on();
    // O PIF deixa na sua RAM o tipo de CIC e a semente que o IPL3 usa.
    pif_ram_[0x24] = 0x00;
    pif_ram_[0x25] = 0x02;
    pif_ram_[0x26] = cic_seed_;
    pif_ram_[0x27] = cic_seed_;
    // RDRAM ja dimensionada. O IPL3 descobre os chips calibrando a corrente
    // de saida de cada um (le de volta um padrao enquanto varre o registrador
    // Mode), um efeito analogico que nao da para reproduzir: sem ele a
    // calibracao nunca acha chip e o tamanho fica 0, o que derruba jogos que
    // olham osMemSize. Deixa o RI como o IPL3 o deixa depois de dimensionar
    // (RI_SELECT diferente de zero faz o IPL3 pular a calibracao) e grava o
    // tamanho onde cada IPL3 o publica: 0x318 (6102 e familia) e 0x3F0 (6105).
    const uint32_t chips2mb = uint32_t(rdram_.size() >> 21);
    ri_.r[0] = 0x0E;                                            // RI_MODE
    ri_.r[1] = 0x40;                                            // RI_CONFIG
    ri_.r[3] = 0x14;                                            // RI_SELECT
    ri_.r[4] = 0x00063634u | (((1u << chips2mb) - 1) << 19);   // RI_REFRESH
    put_be32(&rdram_[0x318], uint32_t(rdram_.size()));
    put_be32(&rdram_[0x3F0], uint32_t(rdram_.size()));
}

void PandoraCore::reset(bool /*hard_reset*/) {
    power_on();
    if (!pif_rom_.empty()) return;  // LLE: a CPU comeca em $BFC00000 no IPL1
    simulated_boot();
}

// Sem o dump do PIF: faz o que o IPL1 e o IPL2 deixam pronto e entra no IPL3
// do cartucho, que roda na CPU como no console (inicializa a RDRAM, copia o
// jogo e confere a soma de verificacao).
void PandoraCore::simulated_boot() {
    std::memcpy(spmem_, rom_.data(), 0x1000);  // header + IPL3 na DMEM
    // O IPL2 configura o dominio 1 do PI com a primeira palavra do header.
    pi_.dom[0][0] = rom_[3];
    pi_.dom[0][1] = rom_[2];
    pi_.dom[0][2] = rom_[1] & 0x0F;
    pi_.dom[0][3] = (rom_[1] >> 4) & 3;
    CpuState& s = cpu_.s;
    auto sx = [](uint32_t v) { return uint64_t(int64_t(int32_t(v))); };
    s.gpr[11] = sx(0xA4000040);          // t3: entrada do IPL3
    s.gpr[19] = 0;                       // s3: cartucho
    s.gpr[20] = region_ == Region::PAL ? 0 : 1;  // s4: tipo de TV
    s.gpr[21] = 0;                       // s5: reset frio
    s.gpr[22] = cic_seed_;               // s6: semente do CIC
    s.gpr[23] = 0;                       // s7: versao
    s.gpr[29] = sx(0xA4001FF0);          // sp
    s.gpr[31] = sx(0xA4001550);          // ra
    s.status = 0x34000000;  // como o IPL2 entrega (CU1, CU0, FR): o n64-systemtest confere no console
    s.pc = sx(0xA4000040);
    s.npc = s.pc + 4;    // O IPL3 do 6105 monta na IMEM, com XOR sobre o IPL2 que o PIF deixou ali,
    // um programa do RSP que copia 24 linhas de 8 bytes do proprio IPL3 (do
    // trecho que a CPU levou para 0x1E8 da RDRAM) para 0x2FB1F0 em diante, com
    // passo 0xFF0, e jogos da Rare conferem esse resto. Sem o PIF a IMEM nao
    // tem o IPL2 e o programa sai errado: grava direto o que ele deixaria.
    if (cic_ == Cic::C6105)
        for (uint32_t k = 0; k < 24; ++k) std::memcpy(&rdram_[0x2FB1F0 + k * 0xFF0], &rom_[0x738 + 8 * k], 8);
}

AvInfo PandoraCore::av_info() const {
    AvInfo a;
    const double vi_hz = region_ == Region::PAL ? kViHzPal : kViHzNtsc;
    const double line = double((vi_.h_sync & 0xFFF) ? (vi_.h_sync & 0xFFF) + 1 : 3094);
    a.fps = vi_hz / (line * double(vi_lines()));
    a.sample_rate = kAudioRate;
    a.max_width = 640;
    a.max_height = 480;
    a.region = region_;
    return a;
}

// ---------------------------------------------------------------- tempo

uint32_t PandoraCore::vi_line_cycles() const {
    const double vi_hz = region_ == Region::PAL ? kViHzPal : kViHzNtsc;
    const uint32_t h = (vi_.h_sync & 0xFFF) ? (vi_.h_sync & 0xFFF) + 1 : (region_ == Region::PAL ? 3178 : 3094);
    return uint32_t(double(h) * kCpuHz / vi_hz + 0.5);
}

// Linhas do campo atual. VI_V_SYNC (V_TOTAL) e o total de meias-linhas menos
// 1. Com um total impar (entrelacado: 524 no NTSC, 624 no PAL) o campo 0
// tem uma linha a mais: V_CURRENT vai de 0x000 a 0x20C no campo 0 e de
// 0x001 a 0x20B no campo 1 (n64brew, "Video Interface").
uint32_t PandoraCore::vi_lines() const {
    const uint32_t vs = (vi_.v_sync & 0x3FF) ? (vi_.v_sync & 0x3FF) : (region_ == Region::PAL ? 625 : 525);
    const uint32_t half = vs + 1;
    return (half & 1) && vi_.field ? half / 2 : (half + 1) / 2;
}

void PandoraCore::vi_line() {
    ++vi_.line;
    if (vi_.line >= vi_lines()) {
        vi_.line = 0;
        if (vi_.ctrl & 0x40) vi_.field ^= 1;  // entrelacado
        else vi_.field = 0;
        if (render_) render_field();
        // VI em outra thread: o quadro termina meio campo depois, e a
        // montagem corre junto com a emulacao desse trecho (com um quarto, um
        // campo de 640x480 nao ficava pronto a tempo no Steam Deck).
        if (vi_async_ && render_) vi_end_line_ = std::max(1u, vi_lines() / 2);
        else sys_.frame_done = 1;
    } else if (vi_.line == vi_end_line_) {
        vi_end_line_ = 0;
        sys_.frame_done = 1;
    }
    vi_.v_current = (vi_.line << 1) | vi_.field;
    if ((vi_.v_current & ~1u) == (vi_.v_intr & 0x3FE)) raise(kIntVi);
}

// A busca de pixels do VI disputa a RDRAM com o RDP: nas linhas visiveis o
// RDP anda mais devagar, conforme o filtro e a largura. Medido no console
// com o hwsuite vigeo (execucao 28: o mesmo quadro desenhado em 26 modos de
// video, sempre a partir da mesma linha; divot, gamma e dither nao mudam
// nada, e com metade das linhas visiveis o efeito cai na mesma proporcao).
// Fracao do tempo que o RDP perde numa linha visivel, por pixels buscados
// por linha (160, 320, 640; entre os pontos a reta) e modo do filtro (bits 8
// e 9 de VI_CTRL), com a linha de origem inteira ou fracionaria (a escala
// vertical cai entre duas linhas da imagem, como no entrelacado com meio
// ponto de deslocamento: o filtro busca mais uma linha):
//   modo 0 (AA e reamostragem, busca sempre):  0,069 0,119 0,273 | 0,103 0,177 0,381
//   modo 1 (AA e reamostragem, busca se preciso): 0,059 0,101 0,213 | 0,102 0,175 0,377
//   modo 2 (so reamostragem):                  0,012 0,025 0,041 | 0,028 0,056 0,120
//   modo 3 (nenhum):                           0,008 0,016 0,046 | os mesmos
// Medidos: modo 0 em tudo menos 160 fracionario; modos 1 a 3 em 320 e 640
// inteiros e 640 fracionario. O resto segue a proporcao do modo 0. Com a
// origem do VI no mesmo megabyte da imagem de cor soma 0,024. O video
// desligado nao tira nada (execucao 25: o desenho sai 2% mais rapido; o
// modelo nao adianta o RDP nesse caso).
double PandoraCore::vi_fetch_fraction() const {
    if (!(vi_.ctrl & 3)) return 0.0;
    static constexpr double kPx[3] = {160, 320, 640};
    static constexpr double kS[4][2][3] = {
        {{0.069, 0.119, 0.273}, {0.103, 0.177, 0.381}},
        {{0.059, 0.101, 0.213}, {0.102, 0.175, 0.377}},
        {{0.012, 0.025, 0.041}, {0.028, 0.056, 0.120}},
        {{0.008, 0.016, 0.046}, {0.008, 0.016, 0.046}},
    };
    const uint32_t h0 = (vi_.h_video >> 16) & 0x3FF, h1 = vi_.h_video & 0x3FF;
    const double px = h1 > h0 ? double(h1 - h0) * double(vi_.x_scale & 0xFFF) / 1024.0 : 0.0;
    if (px <= 0.0) return 0.0;
    // Parte das linhas de saida cuja linha de origem e fracionaria.
    const uint32_t ys = vi_.y_scale & 0xFFF, yo = (vi_.y_scale >> 16) & 0xFFF;
    uint32_t frac = 0;
    for (uint32_t n = 0; n < 32; ++n) frac += ((yo + n * ys) & 0x3FF) != 0;
    const double pf = frac / 32.0;
    const uint32_t mode = (vi_.ctrl >> 8) & 3;
    auto at = [&](const double* t) {
        if (px <= kPx[0]) return t[0] * px / kPx[0];
        const int i = px <= kPx[1] ? 0 : 1;
        return t[i] + (t[i + 1] - t[i]) * (px - kPx[i]) / (kPx[i + 1] - kPx[i]);
    };
    return at(kS[mode][0]) * (1.0 - pf) + at(kS[mode][1]) * pf;
}

double PandoraCore::vi_steal_fraction() const {
    double f = vi_fetch_fraction();
    if (f <= 0.0) return 0.0;
    if (((vi_.origin >> 20) & 7) == ((rdp_.timing_ci_addr() >> 20) & 7)) f += 0.024;
    // Os custos do RdpTiming foram todos medidos com o video da ROM de
    // testes ligado (modo 3, 320 pixels): os 0,016 dele ja estao la dentro.
    // So o que passa disso atrasa o RDP.
    f = 1.0 - (1.0 - std::min(f, 0.6)) / (1.0 - 0.016);
    return std::max(f, 0.0);
}

// A busca do VI tambem atrasa a CPU (Cpu::vi_wait). Console, hwsuite cpuvi
// (execucao 29): leitura e escrita sem cache e faltas de cache em tres modos
// de video, com lacos longos e curtos na area visivel e no vblank. Um laco
// de leituras sem cache perde 0,7% do tempo no modo 3 em 320 pixels, 10,8%
// no modo 0 em 320 e 35,4% no modo 0 em 640 entrelacado: 0,939 x a fracao
// que o RDP perde menos 0,004. Com isso leitura e escrita batem em 1,5% nos
// tres modos e a falta de cache em 320; em 640 entrelacado a falta sai 7%
// mais lenta que no console. A duracao da rajada nao sai das medidas (de 6 a
// 25 ciclos o resultado e o mesmo): fica em 12 ciclos.
// Janela da linha que cobre o ciclo `at`: a atual ou, se o lote passou do
// fim dela, a seguinte (o resultado nao depende de onde o lote acaba).
void PandoraCore::vi_window(uint64_t at) {
    CpuState& c = cpu_.s;
    const uint64_t h = uint64_t(int64_t(at) + cpu_off_);
    uint64_t from = sys_.line_start, to = sys_.next_line;
    uint32_t line = vi_.line;
    if (h >= to) {
        from = to;
        to += vi_line_cycles();
        if (++line >= vi_lines()) line = 0;
    }
    c.vi_from = uint64_t(int64_t(from) - cpu_off_);
    c.vi_to = uint64_t(int64_t(std::max(to, h + 1)) - cpu_off_);
    c.vi_period = 1;
    c.vi_burst = 0;
    const uint32_t v0 = (vi_.v_video >> 16) & 0x3FF, v1 = vi_.v_video & 0x3FF;
    if ((line << 1) < v0 || (line << 1) >= v1) return;
    const double share = 0.939 * vi_fetch_fraction() - 0.004;
    if (share < 0.002) return;
    const uint32_t burst = 12;
    c.vi_burst = burst;
    c.vi_period = std::max(burst + 1, uint32_t(double(burst) / std::min(share, 0.6) + 0.5));
}

// Na linha visivel [from, to) o RDP so anda (1 - f) do tempo: o que ele
// ainda tem a fazer atrasa f vezes o trecho em que esteve ocupado.
void PandoraCore::vi_steal(uint64_t from, uint64_t to) {
    rdp_loss_apply();  // o fim do RDP ja com a perda que a CPU causou (ver dp_delay)
    if (sys_.dp_until <= from) return;
    const uint32_t v0 = (vi_.v_video >> 16) & 0x3FF, v1 = vi_.v_video & 0x3FF;
    const uint32_t half = vi_.line << 1;
    if (half < v0 || half >= v1) return;
    const uint64_t a = std::max(from, sys_.dp_from), b = std::min(to, sys_.dp_until);
    if (b <= a) return;
    const uint64_t d = uint64_t(double(b - a) * vi_steal_fraction()) & ~1ull;
    if (d) dp_delay(a, d);
}

void PandoraCore::run_frame(const InputFrame& input, bool render_video) {
    input_ = input;
    render_ = render_video;
    audio_.clear();
    sys_.frame_done = 0;
    cpu_.new_frame();
    // Limite de seguranca: dois quadros sem vsync (VI desligado conta linhas igual).
    const uint64_t limit = sys_.now + uint64_t(vi_line_cycles()) * vi_lines() * 2 + 1;
    while (!sys_.frame_done && sys_.now < limit) {
        // A CPU roda em lotes que terminam no proximo evento; um acesso dela a
        // registros no meio do lote sincroniza o relogio (sync_cpu) e encerra o lote.
        const uint32_t budget = cycles_to_event(limit);
        batch_base_ = cpu_.s.cycles;
        batch_synced_ = 0;
        const int64_t off = int64_t(sys_.now) - int64_t(cpu_.s.cycles);
        const bool moved = off != cpu_off_;
        cpu_off_ = off;
        cpu_rdp_window(moved);
        in_batch_ = true;
        const uint32_t used = cpu_.run(budget);
        in_batch_ = false;
        const uint32_t c = used - batch_synced_;
        sys_.now += c;
        rdp_loss_apply();
        // O RSP fica para tras e alcanca a CPU em lotes: quando a janela enche
        // ou antes de a CPU tocar em algo que ele enxerga (ver phys_read/phys_write).
        sys_.rsp_debt += int32_t(c * 2);
        if (sys_.rsp_debt >= int32_t(kRspWindow * 2)) rsp_catch_up();
        ai_tick(c);
        if (sys_.now >= sys_.next_line) {
            const uint64_t line_from = 2 * sys_.next_line;
            sys_.line_start = sys_.next_line;
            sys_.next_line += vi_line_cycles();
            vi_line();
            vi_steal(line_from, 2 * sys_.next_line);
        }
        if (sys_.now >= sys_.pi_done) {
            sys_.pi_done = ~0ull;
            pi_.status &= ~3u;
            pi_.status |= 8;
            raise(kIntPi);
        }
        if (sys_.now >= sys_.si_done) {
            sys_.si_done = ~0ull;
            si_.status &= ~3u;
            si_.status |= 0x1000;
            raise(kIntSi);
        }
        if (sys_.now >= sys_.dp_irq[0]) {
            std::copy(sys_.dp_irq + 1, sys_.dp_irq + 4, sys_.dp_irq);
            sys_.dp_irq[3] = ~0ull;
            raise(kIntDp);
        }
    }
    // As amostras de saida ate aqui entram no audio deste quadro.
    if (sys_.ai_pend) {
        ai_run(sys_.ai_pend);
        sys_.ai_pend = 0;
    }
}

// Ciclos ate o primeiro evento: cada um dispara quando o total gasto chega
// no seu limite, entao o lote para exatamente onde o passo a passo pararia.
uint32_t PandoraCore::cycles_to_event(uint64_t limit) const {
    uint64_t b = limit > sys_.now ? limit - sys_.now : 1;
    auto cap = [&](uint64_t at) {
        const uint64_t d = at > sys_.now ? at - sys_.now : 1;
        if (d < b) b = d;
    };
    cap(sys_.next_line);
    if (sys_.pi_done != ~0ull) cap(sys_.pi_done);
    if (sys_.si_done != ~0ull) cap(sys_.si_done);
    if (sys_.dp_irq[0] != ~0ull) cap(sys_.dp_irq[0]);
    // Com o RSP parado a janela nao importa: alcancar so reduz a divida modulo
    // 3, o mesmo resultado com lotes de qualquer tamanho, e ele so volta a
    // andar por uma escrita da CPU, que antes o poe em dia (phys_write).
    if (!(sp_.status & 1)) {
        const uint32_t window = kRspWindow * 2;
        const int64_t debt = sys_.rsp_debt;
        const uint64_t rsp = debt >= int64_t(window) ? 1 : uint64_t(int64_t(window) - debt + 1) / 2;
        if (rsp < b) b = rsp;
    }
    const uint64_t ai = sys_.ai_wait ? sys_.ai_wait : 1;
    if (ai < b) b = ai;
    return uint32_t(b > 0x10000000 ? 0x10000000 : b);
}

// A CPU vai tocar no barramento no meio de um lote: entrega os ciclos ja
// gastos (nenhum evento cai aqui, o lote termina antes do primeiro) e pede
// para a CPU sair depois desta instrucao, que pode criar eventos novos.
void PandoraCore::sync_cpu() {
    if (!in_batch_) return;
    const uint32_t done = uint32_t(cpu_.s.cycles + cpu_.pending_cycles() - batch_base_);
    const uint32_t d = done - batch_synced_;
    if (d) {
        sys_.now += d;
        sys_.rsp_debt += int32_t(d * 2);
        ai_tick(d);
        batch_synced_ = done;
    }
    cpu_.request_exit();
}

// ---------------------------------------------------------------- RSP

// O RSP anda a 62,5 MHz: 2 ciclos para cada 3 da CPU, uma instrucao por ciclo.
// Cada emissao comeca se sobra pelo menos um ciclo do RSP na divida e gasta
// os ciclos dela inteiros (paradas incluidas): a divida pode ficar negativa.
// Parado, o resto que nao forma um ciclo se perde.
void PandoraCore::rsp_catch_up() {
    // O DMA do SP anda mesmo com o RSP parado (n64brew: HALT nao pausa o DMA).
    auto halted = [&] {
        if (sys_.rsp_debt > 0) sys_.rsp_debt %= 3;
        sp_dma_advance(rsp_time());
    };
    if (sp_.status & 1) {
        halted();
        return;
    }
    while (sys_.rsp_debt >= 3) {
        // Linhas do DMA que ja acabaram entram antes da proxima emissao, e a
        // rodada para antes da proxima: uma emissao comeca se a hora dela
        // ainda e anterior ao fim da linha.
        const uint64_t t = rsp_time();
        sp_dma_advance(t);
        uint32_t lim = uint32_t(sys_.rsp_debt / 3);
        if (sys_.sp_dma_at != ~0ull) lim = uint32_t(std::min<uint64_t>(lim, (sys_.sp_dma_at - t + 2) / 3));
        if (!(sp_.status & 0x20)) {
            const uint32_t n = rsp_.run_jit(lim);
            if (n) {
                sys_.rsp_debt -= int32_t(n * 3);
                if (sp_.status & 1) {
                    halted();
                    break;
                }
                continue;
            }
        }
        sys_.rsp_debt -= int32_t(rsp_.step() * 3);
        if (sp_.status & 0x20) sp_.status |= 1;  // passo a passo: para depois de uma emissao
        if (sp_.status & 1) {
            halted();
            return;
        }
    }
    sp_dma_advance(rsp_time());
}

// A hora do RSP no acesso: a da rodada mais os ciclos ja gastos nela.
uint32_t PandoraCore::rsp_cop0_read(int reg) {
    io_time_ = rsp_time() + 3ull * rsp_.s.cop0_at;
    const uint32_t v = read_word(reg < 8 ? 0x04040000u + uint32_t(reg) * 4 : 0x04100000u + uint32_t(reg - 8) * 4);
    io_time_ = ~0ull;
    return v;
}

void PandoraCore::rsp_cop0_write(int reg, uint32_t v) {
    io_time_ = rsp_time() + 3ull * rsp_.s.cop0_at;
    write_word(reg < 8 ? 0x04040000u + uint32_t(reg) * 4 : 0x04100000u + uint32_t(reg - 8) * 4, v, 0xFFFFFFFF);
    io_time_ = ~0ull;
}

// ---------------------------------------------------------------- tempo do RDP

// Comandos lidos agora (at, em meios ciclos da CPU): o desenho emulado ja
// aconteceu, mas no hardware o RDP leva o tempo de RdpTiming, depois do que
// ja tinha na fila. Cada SYNC_FULL interrompe quando o desenho chega nele.
// new_list: um DPC_START estava pendente (START_VALID). So ele fica pendente
// ate a lista anterior acabar; um DPC_END que so estende a lista atual (o
// anel de comandos dos microcodigos com FIFO) nao liga START_VALID.
void PandoraCore::dp_submit(uint64_t at, bool new_list) {
    rdp_loss_apply();  // a perda ate aqui vem antes da lista nova
    const uint64_t cost = rdp_.take_timing(dp_syncs_, dp_segs_);
    // PIPE_BUSY e START_GCLK ligam em toda escrita do DPC_END, mesmo sem
    // comando novo, e so um SYNC_FULL desliga (console: depois de uma lista
    // sem SYNC_FULL o DPC_STATUS fica em 0xA8).
    if (!cost) {
        if (new_list) sys_.dp_list_begin = std::max(at, sys_.dp_until);
        if (at >= sys_.dp_run_until) sys_.dp_run_until = ~0ull;
        return;
    }
    uint64_t begin = std::max(at, sys_.dp_until);
    if (begin > sys_.dp_until) {  // estava parado: fecha o trecho ocupado anterior
        sys_.dp_acc += sys_.dp_until - sys_.dp_from;
        sys_.dp_from = begin;
        begin += RdpTiming::kStartLatency * 3;  // e demora a comecar a lista
    }
    sys_.dp_until = begin + cost * 3;
    if (new_list) sys_.dp_list_begin = begin;
    sys_.dp_run_until = (!dp_syncs_.empty() && dp_syncs_.back() >= cost) ? sys_.dp_until : ~0ull;
    // Trechos de trafego: tira os que ja passaram e poe os novos (fila cheia:
    // o novo se junta ao ultimo).
    uint32_t keep = 0;
    for (uint32_t k = 0; k < sys_.dp_seg_n; ++k) {
        if (sys_.dp_seg_to[k] <= at) continue;
        sys_.dp_seg_from[keep] = sys_.dp_seg_from[k];
        sys_.dp_seg_to[keep] = sys_.dp_seg_to[k];
        sys_.dp_seg_kind[keep] = sys_.dp_seg_kind[k];
        sys_.dp_seg_banks[keep] = sys_.dp_seg_banks[k];
        ++keep;
    }
    sys_.dp_seg_n = keep;
    uint64_t prev = 0;
    for (const Rdp::TrafficSeg& g : dp_segs_) {
        const uint64_t from = begin + prev * 3, to = begin + g.end * 3;
        prev = g.end;
        if (!g.kind || to <= from) continue;
        uint32_t& n = sys_.dp_seg_n;
        if (n == SysState::kDpSegs) {
            sys_.dp_seg_to[n - 1] = to;
            sys_.dp_seg_kind[n - 1] = std::max(sys_.dp_seg_kind[n - 1], g.kind);
            sys_.dp_seg_banks[n - 1] |= g.banks;
            continue;
        }
        sys_.dp_seg_from[n] = from;
        sys_.dp_seg_to[n] = to;
        sys_.dp_seg_kind[n] = g.kind;
        sys_.dp_seg_banks[n] = g.banks;
        ++n;
    }
    cpu_rdp_window(true);
    for (const uint64_t c : dp_syncs_) {
        const uint64_t t = (begin + c * 3 + 1) / 2;  // ciclo da CPU
        uint64_t* slot = std::find(sys_.dp_irq, sys_.dp_irq + 4, ~0ull);
        if (slot == sys_.dp_irq + 4) slot = sys_.dp_irq + 3;  // fila cheia: as duas ultimas viram uma
        *slot = t;
    }
}

// Disputa da RDRAM entre a CPU e o RDP, medida no console com
// tools/hwtest/hwsuite (docs/pandora_cpu_timing.md). Ciclos a mais da CPU
// por acesso, pelo tipo (Cpu::Rdram), banco de 1 MB (outro, o mesmo que o
// RDP usa) e trafego do RDP (so escrita: fill; leitura e escrita: Z). A
// falta de instrucoes no mesmo banco nao foi medida: a do outro banco mais
// a diferenca entre os bancos na falta de dados.
namespace {
constexpr uint8_t kRdramPenalty[5][2][2] = {
    {{1, 5}, {18, 14}},    // leitura sem cache
    {{13, 13}, {28, 21}},  // escrita sem cache (o buffer de escrita demora mais)
    {{1, 3}, {16, 14}},    // falta de dados
    {{8, 10}, {24, 17}},   // linha suja de volta
    {{12, 11}, {27, 23}},  // falta de instrucoes
};
// O RDP perde, por ciclo de disputa da CPU, kRdpLoss / 16 ciclos da CPU
// [leitura, escrita][fill, Z]. Leitura ajustada para a CPU lendo sem cache
// no banco do RDP o tempo todo: Z 838624 -> 1066913 ciclos do RCP, fill
// 361536 -> 630103. Escrita ainda sem medida: os RDPTest CPU e RSP do
// PeterLemon (texto escrito sem cache no banco do fill) leem o DPC_STATUS
// parado no console, o que pede menos de 17; fica 8 ate a medida do hwsuite.
constexpr uint32_t kRdpLoss[2][2] = {{28, 18}, {8, 8}};
// Faltas de cache e write-back atrasam o RDP mesmo quando a CPU quase nao
// espera (outro banco): ciclos da CPU por acesso, em 1/16, pelo tipo
// (Cpu::Rdram). hwsuite load2 no console, com o RDP do quadro do Fox Sports
// e a CPU num outro banco, de 500 a 2000 ticks entre os acessos: falta de
// leitura 8 a 10 ticks do COUNT (~18 ciclos), falta com a linha suja de volta
// 10 a 14 (~26: 8 do write-back). A falta de instrucoes nao foi medida: a de
// dados mais os 16 bytes a mais da linha (0,234 ciclo por byte, como na DMA).
constexpr uint32_t kRdpLossFixed[5] = {0, 0, 18 * 16, 8 * 16, 22 * 16};
} // namespace

// Janela de disputa da CPU no ciclo `at` (Cpu::contention_at): entrega antes
// a perda do RDP que a CPU acumulou e monta os custos do trecho que cobre
// `at`; entre trechos, uma janela sem custo ate o proximo.
void PandoraCore::rdram_window(uint64_t at) {
    const uint64_t h = 2 * uint64_t(int64_t(at) + cpu_off_);
    rdp_loss_apply();
    loss_h_ = h;  // janela vazia: nada a perder ate a proxima
    CpuState& c = cpu_.s;
    auto cpu_at = [&](uint64_t half) { return uint64_t(int64_t((half + 1) / 2) - cpu_off_); };
    uint64_t next = sys_.dp_until;
    const uint32_t n = sys_.dp_seg_n;
    for (uint32_t j = 0; j < n; ++j) {
        const uint32_t k = (seg_hint_ + j) % n;
        if (h >= sys_.dp_seg_to[k]) continue;
        if (h < sys_.dp_seg_from[k]) {
            next = std::min(next, sys_.dp_seg_from[k]);
            continue;
        }
        seg_hint_ = k;
        loss_h_ = sys_.dp_seg_from[k];
        const uint32_t kind = sys_.dp_seg_kind[k] - 1u;
        for (uint32_t t = 0; t < 5; ++t) {
            const bool write = t == Cpu::kUncachedWrite || t == Cpu::kDlineWriteback;
            for (uint32_t b = 0; b < 8; ++b) {
                const uint32_t pen = kRdramPenalty[t][(sys_.dp_seg_banks[k] >> b) & 1][kind];
                c.cont_pen[t * 8 + b] = uint8_t(pen);
                c.cont_loss[t * 8 + b] = uint16_t(kRdpLossFixed[t] ? kRdpLossFixed[t] : pen * kRdpLoss[write][kind]);
            }
        }
        c.cont_from = cpu_at(sys_.dp_seg_from[k]);
        c.cont_to = cpu_at(sys_.dp_seg_to[k]);
        return;
    }
    std::memset(c.cont_pen, 0, sizeof c.cont_pen);
    std::memset(c.cont_loss, 0, sizeof c.cont_loss);
    c.cont_from = at;
    c.cont_to = std::max(at + 1, cpu_at(next));
}

// A perda acumulada na janela atual atrasa o RDP a partir do comeco do
// trecho dela (loss_h_): o resultado nao depende de quando ela e entregue
// (fim de lote, troca de janela, lista nova), entao o JIT, que encerra lotes
// em outros pontos, fica igual ao interpretador.
void PandoraCore::rdp_loss_apply() {
    const uint32_t d = cpu_.s.rdp_loss / 16;
    if (!d) return;
    cpu_.s.rdp_loss %= 16;
    dp_shift(loss_h_, 2ull * d);
}

// Atraso vindo de fora da CPU (DMA do SP, busca do VI). A perda que a CPU
// ja causou entra antes: o atraso so vale com o RDP ainda desenhando, e o
// fim dele nao pode depender de quando a perda foi entregue (o JIT entrega
// em outros pontos que o interpretador).
void PandoraCore::dp_delay(uint64_t h, uint64_t d) {
    rdp_loss_apply();
    dp_shift(h, d);
}

// O RDP atrasa d meios ciclos a partir de h: o que ainda vem depois anda.
void PandoraCore::dp_shift(uint64_t h, uint64_t d) {
    if (sys_.dp_until <= h) return;
    sys_.dp_until += d;
    if (sys_.dp_list_begin > h) sys_.dp_list_begin += d;
    for (uint64_t& t : sys_.dp_irq)
        if (t != ~0ull && 2 * t > h) t += d / 2;
    // Trechos em ordem: so os do fim ainda nao acabaram em h.
    for (uint32_t k = sys_.dp_seg_n; k-- > 0;) {
        if (sys_.dp_seg_to[k] <= h) break;
        sys_.dp_seg_to[k] += d;
        if (sys_.dp_seg_from[k] > h) sys_.dp_seg_from[k] += d;
    }
    // A janela da CPU anda com o trecho dela (d par: d / 2 ciclos da CPU).
    CpuState& c = cpu_.s;
    const uint64_t hc = uint64_t(int64_t((h + 1) / 2) - cpu_off_);  // como cpu_at em rdram_window
    if (c.cont_to > hc) c.cont_to += d / 2;
    if (c.cont_from > hc) c.cont_from += d / 2;
    cpu_rdp_window(false);
}

// Ate quando o RDP desenha, no relogio da CPU (0: parado). invalidate: os
// trechos mudaram e a CPU pede a janela de novo.
void PandoraCore::cpu_rdp_window(bool invalidate) {
    const uint64_t end = sys_.dp_seg_n ? sys_.dp_seg_to[sys_.dp_seg_n - 1] : 0;  // trechos em ordem
    cpu_.s.rdp_busy_until = end > 2 * sys_.now ? uint64_t(int64_t((end + 1) / 2) - cpu_off_) : 0;
    if (invalidate) cpu_.s.cont_from = cpu_.s.cont_to = cpu_.s.vi_from = cpu_.s.vi_to = 0;
}

uint64_t PandoraCore::dp_busy_total(uint64_t at) const {
    const uint64_t t = std::min(std::max(at, sys_.dp_from), sys_.dp_until);
    return sys_.dp_acc + (t - sys_.dp_from);
}

void PandoraCore::rsp_break() {
    sp_.status |= 3;  // halt e broke
    if (sp_.status & 0x40) raise(kIntSp);
}

// ---------------------------------------------------------------- VI

// Tudo o que a montagem de um campo precisa, tirado no vblank: registros do
// VI ja decodificados e uma copia das linhas da RDRAM (e dos bits ocultos)
// que o VI le. Com a copia, a montagem pode rodar em outra thread enquanto a
// emulacao segue e o jogo mexe na RDRAM, com o mesmo resultado.
struct PandoraCore::ViJob {
    bool blank = false;
    uint32_t scr_w = 640, scr_h = 480, w = 0, h = 0, type = 0;
    bool interlaced = false;
    int32_t vis_start = 0, vis_line = 0;
    uint32_t blank_l = 0, blank_r = 0;
    uint32_t fb_w = 0, origin = 0, xs = 0, ys = 0, x_off = 0, y_off = 0, bpp = 2;
    bool aa_on = false, divot_on = false, dither_on = false, lerp = true, synth = false;
    uint32_t gamma_mode = 0, noise_seed = 0, src_rows = 0, own_par = 0, other_origin = 0;
    // Copia de [lo, lo + ram.size()) da RDRAM e dos bits ocultos [lo / 2, ...).
    uint32_t lo = 0, rdram_size = 0;
    std::vector<uint8_t> ram, hid;
};

void PandoraCore::render_field() {
    ViJob& j = *vi_job_;
    const uint32_t type = vi_.ctrl & 3;
    const uint32_t h_start = (vi_.h_video >> 16) & 0x3FF, h_end = vi_.h_video & 0x3FF;
    const uint32_t v_start = (vi_.v_video >> 16) & 0x3FF, v_end = vi_.v_video & 0x3FF;
    const uint32_t w = h_end > h_start ? h_end - h_start : 0;   // janela, em pixels da tela
    const uint32_t h = v_end > v_start ? (v_end - v_start) / 2 : 0;  // e em linhas
    const bool interlaced = vi_.ctrl & 0x40;
    // A imagem e a area visivel inteira da TV: 640 pixels que comecam 108
    // ciclos de pixel depois do sincronismo horizontal (128 no PAL,
    // reconhecido por mais de 550 meias linhas) e 240 linhas a partir da meia
    // linha 34 (288 a partir da 44 no PAL), o dobro no entrelacado. A janela
    // do VI entra na posicao dela e o resto fica preto.
    const bool pal = (vi_.v_sync & 0x3FF) > 550;
    // O campo anterior ainda montando usa o pedido: espera antes de reescrever.
    vi_collect();
    j.scr_w = 640;
    j.scr_h = (pal ? 288u : 240u) * (interlaced ? 2u : 1u);
    j.blank = type < 2 || w == 0 || h == 0;
    if (j.blank || !interlaced) vi_prev_par_ = 2;
    if (j.blank) {
        vi_submit();
        return;
    }
    j.type = type;
    j.w = w;
    j.h = h;
    j.interlaced = interlaced;
    j.vis_start = int32_t(h_start) - (pal ? 128 : 108);
    j.vis_line = (int32_t(v_start) - (pal ? 44 : 34)) / 2;
    // Guarda do VI: uma janela que comeca dentro da area visivel perde os 8
    // primeiros pixels e uma que nao passa do fim (terminar junto conta) perde
    // os 7 ultimos.
    j.blank_l = j.vis_start >= 0 ? 8 : 0;
    j.blank_r = j.vis_start + int32_t(w) <= 640 ? 7 : 0;
    const uint32_t fb_w = vi_.width & 0xFFF;
    const uint32_t origin = vi_.origin & 0xFFFFFF;
    const uint32_t ys = vi_.y_scale & 0xFFF, y_off = (vi_.y_scale >> 16) & 0xFFF;
    const uint32_t bpp = type == 3 ? 4 : 2;
    j.fb_w = fb_w;
    j.origin = origin;
    j.xs = vi_.x_scale & 0xFFF;
    j.ys = ys;
    j.x_off = (vi_.x_scale >> 16) & 0xFFF;
    j.y_off = y_off;
    j.bpp = bpp;
    // O quadro lido nao pode estar com desenho pendente do RDP (com folga de
    // duas linhas, que os filtros e a interpolacao leem, e de dois pixels).
    {
        const uint64_t fy_last = (uint64_t(y_off) + uint64_t(h) * ys) >> 10;
        const uint64_t len = ((fy_last + 3) * fb_w) * bpp;
        // Uma linha a mais de cada lado: as do outro campo podem vir dali.
        const uint32_t row_b = fb_w * bpp, start = origin >= row_b ? origin - row_b : 0;
        rdp_touch(start, uint32_t(std::min<uint64_t>(len + 2ull * row_b, 0x1000000)), false);
    }
    // Filtros do VI sobre o quadro de origem: antialiasing nos pixels de
    // cobertura parcial (modos 0 e 1), divot (mediana de 3 na horizontal
    // onde ha borda) e o filtro que desfaz o dither nos de cobertura cheia.
    j.aa_on = ((vi_.ctrl >> 8) & 3) <= 1;
    j.divot_on = j.aa_on && (vi_.ctrl & 0x10);
    j.dither_on = vi_.ctrl & 0x10000;
    // Modos 0 a 2 reamostram com interpolacao bilinear (fracao de 5
    // bits); o modo 3 repete o pixel.
    j.lerp = ((vi_.ctrl >> 8) & 3) != 3;
    // Gamma (bit 3) e gamma dither (bit 2) no fim de tudo: cada canal vira
    // 2 * raiz inteira de (c * 64), com ruido de 6 bits somado antes da raiz
    // quando os dois estao ligados; so o dither soma 0 ou 1 abaixo de 255.
    j.gamma_mode = (vi_.ctrl >> 2) & 3;
    j.noise_seed = uint32_t(sys_.now) ^ uint32_t(sys_.now >> 32);
    j.src_rows = uint32_t(std::min<uint64_t>(((uint64_t(y_off) + uint64_t(h - 1) * ys) >> 10) + 3,
                                             fb_w ? (rdram_.size() - std::min<size_t>(origin, rdram_.size())) / (uint64_t(fb_w) * bpp) : 0));
    // Entrelacado: o quadro mostrado junta as linhas dos dois campos, e o
    // campo que le o buffer mais abaixo fica nas linhas de baixo (impares).
    // Se o campo anterior leu o mesmo buffer (mesma origem ou uma linha de
    // diferenca), a posicao de leitura dos dois (origem mais y_off) decide a
    // ordem e as linhas dele ficam. O inicio da janela (V_START, em meias
    // linhas, que no entrelacado valem uma linha do quadro) desconta: um
    // campo que comeca uma linha do campo abaixo e le uma linha abaixo no
    // buffer mostra as mesmas linhas no mesmo lugar (Killer Instinct Gold
    // alterna V_START 0x23 e 0x25 com a origem uma linha abaixo no segundo,
    // e o de 0x23 e o de baixo). Se leu outro buffer, o jogo desenha uma
    // imagem por campo e juntar as duas criaria listras em tudo que se move:
    // as linhas do outro campo saem do buffer atual, uma linha acima ou
    // abaixo, como o proprio jogo faz; ai o campo 0 e o de baixo (os jogos o
    // apontam uma linha abaixo do campo 1). A saida de cada campo e a mesma;
    // muda so o que fica nas linhas do outro.
    const uint32_t stride = fb_w * bpp;
    const uint32_t odiff = origin > vi_prev_origin_ ? origin - vi_prev_origin_ : vi_prev_origin_ - origin;
    // Linha do outro campo no buffer: meio avanco de linha de saida (largura
    // vezes escala vertical) quando isso da ao menos uma linha mostrada. Com
    // escala 2 e uma linha do buffer (Rev B do Killer Instinct Gold, largura
    // 640); a revisao original declara largura 1280 com escala 1 e os campos
    // ficam a meia largura (0x500 bytes). A linha mostrada e o que a escala
    // horizontal le do buffer: a tela de titulo do Indiana Jones declara
    // largura 1024 com escala 0,8 (512 pixels por linha) e os campos a meia
    // largura (0x400 bytes). Senao, uma linha do buffer.
    const uint64_t half_adv = uint64_t(stride) * ys;
    const uint64_t shown = (uint64_t(j.x_off) + uint64_t(w) * j.xs) >> 10;
    const uint32_t line_step = half_adv % 2048 == 0 && half_adv / 2048 >= shown * bpp ? uint32_t(half_adv / 2048) : stride;
    const bool same_buf = odiff == 0 || odiff == stride || odiff == line_step;
    j.synth = interlaced && !same_buf;
    // Paridade das linhas deste campo. Na TV os campos se alternam sempre:
    // depois de um campo entrelacado, este fica nas linhas do outro (a fase
    // que a posicao de leitura decidiu continua quando o buffer troca).
    uint32_t own_par = vi_.field ? 0u : 1u;
    if (interlaced && vi_prev_par_ < 2) own_par = vi_prev_par_ ^ 1u;
    // Buffer novo com V_START diferente do campo anterior: a fase sai da
    // geometria, como no mesmo buffer (o campo que comeca acima, com a
    // origem uma linha acima no buffer dele, fica nas linhas de baixo). Sem
    // isso um jogo que troca de buffer a cada campo (tela de continue do
    // Killer Instinct Gold) ficava com a fase do bit de campo, a errada.
    if (interlaced && !same_buf && vi_prev_par_ < 2 && v_start != vi_prev_vstart_) own_par = v_start < vi_prev_vstart_ ? 1u : 0u;
    if (interlaced && same_buf) {
        const int64_t d = (origin == vi_prev_origin_ ? 0 : origin > vi_prev_origin_ ? 1024 : -1024) + int64_t(y_off) - int64_t(vi_prev_yoff_) -
                          (int64_t(v_start) - int64_t(vi_prev_vstart_)) * 1024;
        if (d > 0) own_par = 1;
        else if (d < 0) own_par = 0;
    }
    vi_prev_origin_ = origin;
    vi_prev_yoff_ = y_off;
    vi_prev_vstart_ = v_start;
    vi_prev_par_ = interlaced ? own_par : 2u;
    j.own_par = own_par;
    j.other_origin = own_par ? (origin >= line_step ? origin - line_step : origin) : origin + line_step;
    // Copia do que a montagem pode ler: as linhas de origem a partir da origem
    // (e da do outro campo, quando sintetizado), sem passar do fim da RDRAM.
    j.rdram_size = uint32_t(rdram_.size());
    j.ram.clear();
    j.hid.clear();
    j.lo = 0;
    if (fb_w && j.src_rows) {
        const uint32_t b0 = j.synth ? std::min(origin, j.other_origin) : origin;
        const uint32_t b1 = j.synth ? std::max(origin, j.other_origin) : origin;
        const uint32_t hi = uint32_t(std::min<uint64_t>(rdram_.size(), uint64_t(b1) + uint64_t(j.src_rows) * stride));
        j.lo = std::min(b0, hi);
        j.ram.assign(rdram_.begin() + j.lo, rdram_.begin() + hi);
        if (bpp == 2) {
            const uint8_t* hid = rdp_.hidden();
            j.hid.assign(hid + (j.lo >> 1), hid + ((hi + 1) >> 1));
        }
    }
    vi_submit();
}

// Monta o campo do pedido em out (scr_w x scr_h, com o campo anterior nas
// linhas que este nao escreve). Le so o pedido: roda em qualquer thread.
void PandoraCore::vi_render(const ViJob& j, std::vector<uint32_t>& frame, uint32_t& frame_w, uint32_t& frame_h, bool parallel) {
    const uint32_t scr_w = j.scr_w, scr_h = j.scr_h;
    if (frame_w != scr_w || frame_h != scr_h || frame.size() != size_t(scr_w) * scr_h) {
        frame_w = scr_w;
        frame_h = scr_h;
        frame.assign(size_t(scr_w) * scr_h, 0);
    }
    if (j.blank) {
        std::fill(frame.begin(), frame.end(), 0u);
        return;
    }
    const uint32_t w = j.w, h = j.h, fb_w = j.fb_w, origin = j.origin, bpp = j.bpp;
    const uint32_t xs = j.xs, ys = j.ys, x_off = j.x_off, y_off = j.y_off;
    const bool interlaced = j.interlaced, aa_on = j.aa_on, divot_on = j.divot_on, dither_on = j.dither_on;
    const int32_t vis_start = j.vis_start, vis_line = j.vis_line;
    const uint32_t src_rows = j.src_rows, gamma_mode = j.gamma_mode, noise_seed = j.noise_seed;
    const uint32_t blank_l = j.blank_l, blank_r = j.blank_r;
    // Linhas da tela fora da janela ficam pretas. No entrelacado so as deste
    // campo: as do outro sao dele e ficam (com V_START diferente entre os
    // campos, apagar as duas fazia a primeira e a ultima linha piscarem).
    {
        const int32_t lines = int32_t(scr_h >> (interlaced ? 1 : 0));
        const int32_t top = std::clamp(vis_line, 0, lines), bot = std::clamp(vis_line + int32_t(h), 0, lines);
        if (!interlaced) {
            std::fill(frame.begin(), frame.begin() + size_t(top) * scr_w, 0u);
            std::fill(frame.begin() + size_t(bot) * scr_w, frame.end(), 0u);
        } else {
            for (int32_t l = 0; l < lines; ++l) {
                if (l >= top && l < bot) continue;
                const size_t r = size_t(l) * 2 + j.own_par;
                if (r < scr_h) std::fill_n(frame.begin() + r * scr_w, scr_w, 0u);
            }
        }
    }
    static const std::array<uint8_t, 16384> gamma_tab = [] {
        std::array<uint8_t, 16384> t{};
        uint32_t r = 0;
        for (uint32_t i = 0; i < t.size(); ++i) {
            while ((r + 1) * (r + 1) <= i) ++r;
            t[i] = uint8_t(2 * r);
        }
        return t;
    }();
    // Linha de origem decodificada: cor 0xRRGGBB (16 bits: 5 bits << 3) e
    // cobertura de 3 bits (16 bits: o bit do pixel e os 2 ocultos), com 2
    // pixels de margem de cada lado repetindo a borda.
    struct SrcRow { std::vector<uint32_t> c; std::vector<uint8_t> v; };
    const uint8_t* const ram = j.ram.data();
    const uint8_t* const hid = j.hid.data();
    const uint32_t lo = j.lo, hlo = j.lo >> 1;
    auto decode = [&](uint32_t base, int32_t sy, SrcRow& r) {
        sy = std::clamp<int32_t>(sy, 0, int32_t(src_rows) - 1);
        r.c.resize(fb_w + 4);
        r.v.resize(fb_w + 4);
        uint32_t a0 = base + uint32_t(sy) * fb_w * bpp;
        if (a0 + fb_w * bpp > j.rdram_size) a0 = origin + uint32_t(sy) * fb_w * bpp;
        const uint8_t* const row = ram + (a0 - lo);
        if (bpp == 4) {
            for (uint32_t x = 0; x < fb_w; ++x) {
                const uint32_t p = be32(row + x * 4);
                r.c[x + 2] = p >> 8;
                r.v[x + 2] = uint8_t((p >> 5) & 7);
            }
        } else {
            for (uint32_t x = 0; x < fb_w; ++x) {
                const uint32_t a = a0 + x * 2;
                const uint32_t p = (uint32_t(row[x * 2]) << 8) | row[x * 2 + 1];
                r.c[x + 2] = (((p >> 11) & 31) << 19) | (((p >> 6) & 31) << 11) | (((p >> 1) & 31) << 3);
                r.v[x + 2] = uint8_t(((p & 1) << 2) | hid[(a >> 1) - hlo]);
            }
        }
        r.c[0] = r.c[1] = r.c[2];
        r.v[0] = r.v[1] = r.v[2];
        r.c[fb_w + 3] = r.c[fb_w + 2] = r.c[fb_w + 1];
        r.v[fb_w + 3] = r.v[fb_w + 2] = r.v[fb_w + 1];
    };
    // Cor filtrada (AA ou dither) do pixel x da linha m, com as vizinhas u e d.
    auto filtered = [&](const SrcRow& u, const SrcRow& m, const SrcRow& d, uint32_t x) -> uint32_t {
        const uint32_t i = x + 2;
        const uint32_t midc = m.c[i], cvg = m.v[i];
        auto ch = [](uint32_t c, int k) { return (c >> (16 - 8 * k)) & 0xFF; };
        if (cvg != 7 && aa_on) {
            // Fundo estimado pelo segundo menor e segundo maior de cada canal
            // entre os vizinhos de cobertura cheia (com o proprio pixel).
            const SrcRow* rows[6] = {&u, &u, &m, &m, &d, &d};
            const uint32_t cols[6] = {i - 1, i + 1, i - 2, i + 2, i - 1, i + 1};
            uint32_t out = 0;
            for (int k = 0; k < 3; ++k) {
                const uint32_t mid = ch(midc, k);
                uint32_t lo = mid, hi = mid, lo2 = mid, hi2 = mid;
                for (int n = 0; n < 6; ++n) {
                    if (rows[n]->v[cols[n]] != 7) continue;
                    const uint32_t nv = ch(rows[n]->c[cols[n]], k);
                    lo2 = std::min(lo2, std::max(nv, lo));
                    hi2 = std::max(hi2, std::min(nv, hi));
                    lo = std::min(nv, lo);
                    hi = std::max(nv, hi);
                }
                const uint32_t off = lo2 + hi2 - (mid << 1);
                out |= ((mid + ((off * (7 - cvg) + 4) >> 3)) & 0xFF) << (16 - 8 * k);
            }
            return out;
        }
        if (!dither_on) return midc;
        const uint32_t nb[8] = {u.c[i - 1], u.c[i], u.c[i + 1], m.c[i - 1], m.c[i + 1], d.c[i - 1], d.c[i], d.c[i + 1]};
        uint32_t out = 0;
        for (int k = 0; k < 3; ++k) {
            const int32_t mid = int32_t(ch(midc, k));
            const int32_t t = mid >> 3;
            int32_t acc = 0;
            for (uint32_t n : nb) acc += std::clamp(int32_t(ch(n, k) >> 3) - t, -1, 1);
            out |= uint32_t(std::clamp((mid & 0xF8) + acc, 0, 255)) << (16 - 8 * k);
        }
        return out;
    };
    const bool filters = fb_w > 0 && src_rows > 0;
    const bool synth = j.synth;
    const uint32_t own_par = j.own_par, other_origin = j.other_origin;
    // Linhas de origem decodificadas e filtradas ficam num cache por thread:
    // linhas de saida vizinhas usam quase as mesmas (3 ou 4 cada), e cada
    // thread pega blocos de linhas seguidas. A chave inclui um numero unico
    // por campo (de todos os cores do processo), entao nada vaza de um campo
    // para outro.
    static std::atomic<uint64_t> vi_serial{0};
    const uint64_t gen = vi_serial.fetch_add(1, std::memory_order_relaxed) + 1;
    struct CacheRow { uint64_t gen = 0, used = 0; uint32_t base = 0; int32_t sy = 0; };
    struct DecEntry : CacheRow { SrcRow r; };
    struct ProcEntry : CacheRow { std::vector<uint32_t> v; };
    // Entrada mais antiga a ser trocada (as recem-usadas nunca saem).
    auto victim = [](auto& tab) -> auto& {
        auto* e = &tab[0];
        for (auto& t : tab) if (t.used < e->used) e = &t;
        return *e;
    };
    auto decoded = [&](uint32_t b, int32_t sy) -> const SrcRow& {
        thread_local DecEntry tab[8];
        thread_local uint64_t clock = 0;
        sy = std::clamp<int32_t>(sy, 0, int32_t(src_rows) - 1);
        for (auto& t : tab)
            if (t.gen == gen && t.base == b && t.sy == sy) { t.used = ++clock; return t.r; }
        auto& e = victim(tab);
        decode(b, sy, e.r);
        e.gen = gen; e.base = b; e.sy = sy; e.used = ++clock;
        return e.r;
    };
    // Linha de origem sy filtrada e com o divot (mediana com os vizinhos
    // filtrados onde algum dos tres tem cobertura parcial).
    auto processed = [&](uint32_t b, int32_t sy) -> const std::vector<uint32_t>& {
        thread_local ProcEntry tab[6];
        thread_local uint64_t clock = 0;
        thread_local std::vector<uint32_t> line;
        for (auto& t : tab)
            if (t.gen == gen && t.base == b && t.sy == sy) { t.used = ++clock; return t.v; }
        auto& e = victim(tab);
        e.gen = 0;
        const SrcRow& u = decoded(b, sy - 1);
        const SrcRow& m = decoded(b, sy);
        const SrcRow& d = decoded(b, sy + 1);
        line.resize(fb_w);
        e.v.resize(fb_w);
        for (uint32_t x = 0; x < fb_w; ++x) line[x] = filtered(u, m, d, x);
        const uint8_t* lcvg = m.v.data() + 2;
        for (uint32_t x = 0; x < fb_w; ++x) {
            uint32_t c = line[x];
            if (divot_on && x > 0 && x + 1 < fb_w && (lcvg[x - 1] & lcvg[x] & lcvg[x + 1]) != 7) {
                auto med = [](uint32_t a, uint32_t b, uint32_t d) { return std::max(std::min(a, b), std::min(std::max(a, b), d)); };
                uint32_t r = 0;
                for (int sh = 16; sh >= 0; sh -= 8)
                    r |= med((line[x - 1] >> sh) & 0xFF, (c >> sh) & 0xFF, (line[x + 1] >> sh) & 0xFF) << sh;
                c = r;
            }
            e.v[x] = c;
        }
        e.gen = gen; e.base = b; e.sy = sy; e.used = ++clock;
        return e.v;
    };
    // Cada linha so le a RDRAM e grava a sua linha do quadro; as linhas vao
    // em blocos de 8 seguidas, para o cache acima valer.
    const int out_rows = int(synth ? h * 2 : h);
    constexpr int kBlock = 8;
    auto one_row = [&](int yi) {
        uint32_t y, row, base = origin;
        if (synth) {
            row = uint32_t(yi);
            y = row >> 1;
            if ((row & 1) != own_par) {
                base = other_origin;
                // Linha do outro campo acima da primeira ou abaixo da ultima
                // deste: fica com o que o outro campo deixou.
                if (row < own_par || row > 2 * h - 2 + own_par) return;
            }
        } else {
            y = uint32_t(yi);
            row = interlaced ? y * 2 + own_par : y;
        }
        // Linha da tela: a da janela deslocada pela posicao dela.
        const int64_t srow = int64_t(row) + int64_t(vis_line) * (interlaced ? 2 : 1);
        if (srow < 0 || srow >= int64_t(scr_h)) return;
        uint32_t* const scr = &frame[size_t(srow) * scr_w];
        thread_local std::vector<uint32_t> win;
        win.assign(w, 0u);
        uint32_t* const out = win.data();
        // Copia a parte visivel da janela para a linha da tela.
        auto put = [&] {
            for (int32_t sx = 0; sx < int32_t(scr_w); ++sx) {
                const int32_t x = sx - vis_start;
                scr[sx] = x >= 0 && x < int32_t(w) ? out[x] : 0u;
            }
        };
        const int64_t pos = int64_t(y_off) + int64_t(y) * ys;
        const uint32_t fy = uint32_t(pos >> 10);
        if (!filters || fy >= src_rows) {
            put();
            return;
        }
        const bool lerp = j.lerp;
        const uint32_t yfrac = lerp ? uint32_t(pos >> 5) & 31 : 0;
        const std::vector<uint32_t>& rowa = processed(base, int32_t(fy));
        const std::vector<uint32_t>& rowb = yfrac ? processed(base, int32_t(fy) + 1) : rowa;
        auto mix = [](uint32_t a, uint32_t b, uint32_t l) {
            uint32_t r = 0;
            for (int sh = 16; sh >= 0; sh -= 8) {
                const uint32_t ca = (a >> sh) & 0xFF, cb = (b >> sh) & 0xFF;
                r |= ((ca + (((cb - ca) * l + 16) >> 5)) & 0xFF) << sh;
            }
            return r;
        };
        for (uint32_t x = 0; x < w; ++x) {
            const uint32_t sx = x_off + x * xs;
            const uint32_t fx = std::min<uint32_t>(sx >> 10, fb_w - 1);
            const uint32_t fx1 = std::min<uint32_t>(fx + 1, fb_w - 1);
            uint32_t c0 = rowa[fx], c1 = rowa[fx1];
            if (yfrac) {
                c0 = mix(c0, rowb[fx], yfrac);
                c1 = mix(c1, rowb[fx1], yfrac);
            }
            const uint32_t xfrac = lerp ? (sx >> 5) & 31 : 0;
            out[x] = xfrac ? mix(c0, c1, xfrac) : c0;
        }
        if (gamma_mode) {
            for (uint32_t x = 0; x < w; ++x) {
                // Ruido por pixel sem estado compartilhado (as linhas rodam em paralelo).
                uint32_t n = (uint32_t(yi) * 0x85EBCA6Bu) ^ (x * 0xC2B2AE35u) ^ noise_seed;
                n ^= n >> 15; n *= 0x2C1B3C6Du; n ^= n >> 12;
                uint32_t c = out[x], r = 0;
                for (int sh = 16; sh >= 0; sh -= 8, n >>= 6) {
                    uint32_t v = (c >> sh) & 0xFF;
                    if (gamma_mode == 3) v = gamma_tab[v * 64 + (n & 63)];
                    else if (gamma_mode == 2) v = gamma_tab[v * 64];
                    else if (v < 255) v += n & 1;
                    r |= v << sh;
                }
                out[x] = r;
            }
        }
        // Pixels cortados pela guarda do VI saem pretos.
        for (uint32_t x = 0; x < blank_l && x < w; ++x) out[x] = 0;
        for (uint32_t x = w > blank_r ? w - blank_r : 0; x < w; ++x) out[x] = 0;
        put();
    };
    auto block = [&](int blk) {
        for (int yi = blk * kBlock, ye = std::min(out_rows, yi + kBlock); yi < ye; ++yi) one_row(yi);
    };
    const int blocks = (out_rows + kBlock - 1) / kBlock;
    if (parallel) rdp_.for_rows(blocks, block);
    else
        for (int b = 0; b < blocks; ++b) block(b);
}

// Pedido pronto: monta ja (modo normal) ou entrega a thread do VI.
void PandoraCore::vi_submit() {
    if (!vi_async_) {
        vi_render(*vi_job_, frame_, frame_w_, frame_h_, true);
        return;
    }
    {
        std::lock_guard<std::mutex> lk(vi_mu_);
        vi_state_ = ViState::Queued;
    }
    vi_cv_.notify_all();
}

// Espera a thread do VI terminar o campo pedido e passa ele para a frente.
void PandoraCore::vi_collect() {
    if (!vi_thread_.joinable()) return;
    std::unique_lock<std::mutex> lk(vi_mu_);
    vi_cv_.wait(lk, [&] { return vi_state_ != ViState::Queued; });
    if (vi_state_ == ViState::Done) {
        frame_.swap(vi_back_);
        std::swap(frame_w_, vi_back_w_);
        std::swap(frame_h_, vi_back_h_);
        vi_state_ = ViState::Idle;
    }
}

void PandoraCore::vi_loop() {
    std::unique_lock<std::mutex> lk(vi_mu_);
    for (;;) {
        vi_cv_.wait(lk, [&] { return vi_quit_ || vi_state_ == ViState::Queued; });
        if (vi_state_ != ViState::Queued) return;
        lk.unlock();
        // Comeca do quadro mostrado: no entrelacado as linhas do outro campo ficam.
        vi_back_ = frame_;
        vi_back_w_ = frame_w_;
        vi_back_h_ = frame_h_;
        vi_render(*vi_job_, vi_back_, vi_back_w_, vi_back_h_, false);
        lk.lock();
        vi_state_ = ViState::Done;
        vi_cv_.notify_all();
    }
}

void PandoraCore::set_vi_async(bool on) {
    if (on == vi_async_) return;
    if (!on) {
        vi_collect();
        {
            std::lock_guard<std::mutex> lk(vi_mu_);
            vi_quit_ = true;
        }
        vi_cv_.notify_all();
        if (vi_thread_.joinable()) vi_thread_.join();
        vi_quit_ = false;
        vi_end_line_ = 0;
    } else {
        vi_thread_ = std::thread([this] { vi_loop(); });
    }
    vi_async_ = on;
}

const uint32_t* PandoraCore::get_framebuffer(uint32_t& width, uint32_t& height) const {
    const_cast<PandoraCore*>(this)->vi_collect();
    width = frame_w_;
    height = frame_h_;
    return frame_.empty() ? nullptr : frame_.data();
}

// ---------------------------------------------------------------- AI

void PandoraCore::ai_push() {
    if (ai_.fifo_count >= 2) return;
    ai_.fifo_addr[ai_.fifo_count] = ai_.dram_addr & 0xFFFFF8;
    ai_.fifo_len[ai_.fifo_count] = ai_.len & 0x3FFF8;
    ++ai_.fifo_count;
    if (ai_.fifo_count == 1 && ai_.cur_left == 0) ai_start_next();
}

// O AI avisa (interrupcao) quando um buffer comeca a tocar e libera a fila.
void PandoraCore::ai_start_next() {
    if (ai_.fifo_count == 0) return;
    ai_.cur_addr = ai_.fifo_addr[0];
    ai_.cur_left = ai_.fifo_len[0];
    ai_.fifo_addr[0] = ai_.fifo_addr[1];
    ai_.fifo_len[0] = ai_.fifo_len[1];
    --ai_.fifo_count;
    raise(kIntAi);
}

// O AI so muda de estado em eventos (amostra de saida em 48 kHz ou amostra do
// DAC): os ciclos entre eventos se acumulam e sao entregues de uma vez no
// passo em que o proximo evento cai, ou antes de a CPU tocar nos registros.
void PandoraCore::ai_tick(uint32_t cycles) {
    if (cycles < sys_.ai_wait) {
        sys_.ai_wait -= cycles;
        sys_.ai_pend += cycles;
        return;
    }
    ai_run(uint64_t(sys_.ai_pend) + cycles);
    sys_.ai_pend = 0;
    // A CPU so enxerga o AI pelos registros (que antes chamam ai_flush) e pela
    // interrupcao do fim do buffer: o proximo evento e o fim do buffer atual.
    // Parado, o AI nao muda nada que a CPU veja.
    uint64_t wait = 0x10000000;
    if ((ai_.control & 1) && ai_.cur_left && (ai_.dacrate & 0x3FFF)) {
        const double vi_hz = region_ == Region::PAL ? kViHzPal : kViHzNtsc;
        const uint64_t cps = uint64_t(kCpuHz / (vi_hz / double((ai_.dacrate & 0x3FFF) + 1)));
        wait = std::min<uint64_t>(sys_.ai_done, cps) + uint64_t(ai_.cur_left / 4 - 1) * cps;
    }
    sys_.ai_wait = uint32_t(std::clamp<uint64_t>(wait, 1, 0x10000000));
}

void PandoraCore::ai_flush() {
    if (sys_.ai_pend) ai_run(sys_.ai_pend);
    sys_.ai_pend = 0;
    sys_.ai_wait = 0;
}

// Entrega um trecho longo ao AI em pedacos que terminam nos eventos dele
// (amostra de saida em 48 kHz e amostra do DAC): a mesma sequencia que se
// os lotes da CPU parassem em cada evento, sem que eles precisem parar.
void PandoraCore::ai_run(uint64_t cycles) {
    const uint64_t per_out = uint64_t(kCpuHz);
    while (cycles) {
        uint64_t d = (per_out - sys_.audio_accum + kAudioRate - 1) / kAudioRate;
        if ((ai_.control & 1) && ai_.cur_left && (ai_.dacrate & 0x3FFF) && sys_.ai_done < d) d = sys_.ai_done;
        d = std::clamp<uint64_t>(d, 1, cycles);
        ai_step(d);
        cycles -= d;
    }
}

// Um pedaco sem evento do AI no meio (no maximo um, no fim).
void PandoraCore::ai_step(uint64_t cycles) {
    // Amostras de saida em 48 kHz: pega a amostra do AI no instante certo.
    const double vi_hz = region_ == Region::PAL ? kViHzPal : kViHzNtsc;
    const double dac_hz = vi_hz / double((ai_.dacrate & 0x3FFF) + 1);
    const bool running = (ai_.control & 1) && ai_.cur_left && (ai_.dacrate & 0x3FFF);
    const uint64_t cyc_per_sample = uint64_t(kCpuHz / dac_hz);
    sys_.audio_accum += cycles * kAudioRate;
    const uint64_t per_out = uint64_t(kCpuHz);
    if (sys_.audio_accum >= per_out && !running) {
        // DAC parado segura a ultima amostra: o historico tambem.
        for (int i = 0; i < 3; ++i) { ai_.hist_l[i] = ai_.last_l; ai_.hist_r[i] = ai_.last_r; }
    }
    // Saida em 48 kHz reconstruida das amostras do DAC por interpolacao
    // cubica (Catmull-Rom) entre as duas do meio das quatro ultimas, na
    // posicao do instante de saida (atraso de duas amostras do DAC). Segurar
    // cada amostra ate a proxima deixa copias do espectro acima da metade da
    // taxa do DAC, agudos que nao existem no som.
    auto cubic = [](int y0, int y1, int y2, int y3, double t) {
        const double a = 0.5 * (-y0 + 3 * y1 - 3 * y2 + y3), b = y0 - 2.5 * y1 + 2 * y2 - 0.5 * y3, c = 0.5 * (y2 - y0);
        const double v = ((a * t + b) * t + c) * t + y1;
        return int16_t(std::clamp(v, -32768.0, 32767.0));
    };
    while (sys_.audio_accum >= per_out) {
        sys_.audio_accum -= per_out;
        double t = 1.0;
        if (running && cyc_per_sample) {
            // Instante desta saida dentro do trecho e, dali, quanto falta
            // para a proxima amostra do DAC (ai_done conta do inicio do trecho).
            const uint64_t at = cycles - std::min<uint64_t>(cycles, sys_.audio_accum / kAudioRate);
            const uint64_t left = sys_.ai_done > at ? std::min<uint64_t>(sys_.ai_done - at, cyc_per_sample) : 0;
            t = 1.0 - double(left) / double(cyc_per_sample);
        }
        audio_.push_back(cubic(ai_.hist_l[0], ai_.hist_l[1], ai_.hist_l[2], ai_.last_l, t));
        audio_.push_back(cubic(ai_.hist_r[0], ai_.hist_r[1], ai_.hist_r[2], ai_.last_r, t));
    }
    if (!running) return;
    // Consome amostras do buffer no ritmo do DAC (ciclos da CPU por amostra).
    // ai_done: ciclos ate a proxima amostra do DAC.
    if (sys_.ai_done > cyc_per_sample) sys_.ai_done = cyc_per_sample;
    uint64_t budget = cycles;
    while (budget && ai_.cur_left) {
        if (sys_.ai_done > budget) {
            sys_.ai_done -= budget;
            break;
        }
        budget -= sys_.ai_done;
        sys_.ai_done = cyc_per_sample;
        const uint32_t a = ai_.cur_addr & (uint32_t(rdram_.size()) - 1);
        rdp_touch(a, 4, false);
        ai_.hist_l[0] = ai_.hist_l[1]; ai_.hist_l[1] = ai_.hist_l[2]; ai_.hist_l[2] = ai_.last_l;
        ai_.hist_r[0] = ai_.hist_r[1]; ai_.hist_r[1] = ai_.hist_r[2]; ai_.hist_r[2] = ai_.last_r;
        if (a + 4 <= rdram_.size()) {
            ai_.last_l = int16_t((rdram_[a] << 8) | rdram_[a + 1]);
            ai_.last_r = int16_t((rdram_[a + 2] << 8) | rdram_[a + 3]);
        }
        ai_.cur_addr += 4;
        ai_.cur_left -= 4;
        if (ai_.cur_left == 0) ai_start_next();
    }
}

// ---------------------------------------------------------------- DMA

// Regras conferidas com o teste DMAAlignment-PI do PeterLemon (capturas de
// console): o PI copia em blocos de ate 128 bytes que terminam em fronteira de
// 8 na RDRAM; num bloco que comeca desalinhado os primeiros (RDRAM & 7) bytes
// se perdem. No fim a RDRAM avanca arredondada para 8 e o cartucho para 2.
void PandoraCore::pi_dma(bool to_rdram) {
    const uint32_t len = ((to_rdram ? pi_.wr_len : pi_.rd_len) & 0xFFFFFF) + 1;
    const uint32_t dram0 = pi_.dram_addr & 0xFFFFFE;
    const uint32_t cart0 = pi_.cart_addr & ~1u;
    uint32_t dram = dram0, cart = cart0;
    if (to_rdram) {
        // Cartucho -> RDRAM em blocos de ate 128 bytes no buffer do PI, sem
        // cruzar a linha de 2 KB da RDRAM. O cartucho anda de meia em meia
        // palavra; o bloco sai na RDRAM a partir do endereco desalinhado, mas
        // perde no fim os bytes do desalinhamento (dram & 7). So o primeiro
        // bloco, se for curto, grava byte a byte; os outros, aos pares. Depois
        // de cada bloco o endereco da RDRAM sobe para o multiplo de 8.
        // Comportamento medido pelo n64-systemtest (cart_memory).
        rdp_touch(dram, len + 128, true);
        if (cart0 >= 0x08000000 && cart0 < 0x10000000 && !flash_.is_flash) ++cart_stats_.sram_reads;
        int32_t left = int32_t(len);
        int32_t max_blk = 128;
        bool first = true;
        uint8_t buf[128];
        while (left > 0) {
            const int32_t mis = int32_t(dram & 7);
            const int32_t to_row = 0x800 - int32_t(dram & 0x7FF);
            const int32_t blk = std::min(max_blk - mis, to_row);
            const int32_t cur = std::min(left, blk);
            for (int32_t i = 0; i < cur; i += 2) {
                const uint32_t w = cart_word(cart & ~3u);
                const uint16_t h = uint16_t((cart & 2) ? w : w >> 16);
                buf[i] = uint8_t(h >> 8);
                buf[i + 1] = uint8_t(h);
                cart += 2;
                left -= 2;
            }
            int32_t n = cur - mis;
            if (!(first && cur < 127 - mis)) n = (n + 1) & ~1;  // aos pares
            for (int32_t i = 0; i < n; ++i, ++dram)
                if (dram < rdram_.size()) rdram_[dram] = buf[i];
            dram = (dram + 7) & ~7u;
            first = false;
            max_blk = to_row < 8 ? 128 - mis : 128;
        }
        cpu_.invalidate_ram(dram0, uint32_t(dram - dram0) + 8);
        pi_.dram_addr = dram & 0xFFFFFF;
        pi_.cart_addr = cart;
    } else {
        // RDRAM -> cartucho: so a SRAM e o buffer de pagina da FlashRAM guardam.
        if (cart0 >= 0x08000000 && cart0 < 0x10000000) cart_save_dma_write(cart0, dram0, len);
        pi_.dram_addr = (dram0 + len + 7) & 0xFFFFF8;
        pi_.cart_addr = (cart0 + len + 1) & ~1u;
    }
    const uint32_t cart_start = cart0;
    // Tempo: latencia por pagina e pulso + recuperacao por meia palavra, em
    // ciclos do RCP (n64brew, "PI"), convertidos para a CPU (x1,5).
    const int d = (cart_start >= 0x08000000 && cart_start < 0x10000000) || (cart_start >= 0x05000000 && cart_start < 0x06000000) ? 1 : 0;
    const uint32_t lat = pi_.dom[d][0] & 0xFF, pwd = pi_.dom[d][1] & 0xFF;
    const uint32_t pgs = pi_.dom[d][2] & 0xF, rls = pi_.dom[d][3] & 3;
    const uint32_t page = 1u << (pgs + 2);
    const uint32_t pages = (len + page - 1) / page;
    const uint64_t rcp = uint64_t(pages) * (lat + 1) + uint64_t((len + 1) / 2) * (pwd + 1 + rls + 1);
    pi_.status |= 1;
    sys_.pi_done = sys_.now + rcp * 3 / 2;
}

void PandoraCore::si_dma(bool to_pif) {
    const uint32_t dram = si_.dram_addr & 0xFFFFF8;
    rdp_touch(dram, 64, !to_pif);
    if (to_pif) {
        for (int i = 0; i < 64; ++i) pif_ram_[i] = dram + i < rdram_.size() ? rdram_[dram + i] : 0;
        joybus();
    } else {
        if (pif_ram_[63] & 0x02) cic_challenge();
        joybus_run();
        for (int i = 0; i < 64; ++i)
            if (dram + i < rdram_.size()) rdram_[dram + i] = pif_ram_[i];
        cpu_.invalidate_ram(dram, 64);
    }
    si_.status |= 1;
    sys_.si_done = sys_.now + 6000;  // ~64 us: a troca com o PIF e lenta
}

// DMA do SP: uma transferencia em curso e uma pendente (n64brew, "RSP
// Interface"). Escrever RD_LEN/WR_LEN com a fila cheia troca a pendente.
// Cada linha leva 1,25 ciclo do RSP a cada 8 bytes e e copiada quando acaba;
// o salto (skip) entra entre as linhas e so vale na RDRAM. O relogio e o do
// RSP: quem observa (o RSP rodando, a CPU lendo os registros, que antes poe
// o RSP em dia) processa as linhas que ja terminaram.
namespace {
// Console (hwsuite rsp2, execucao 29, DMAs de 8 a 4096 bytes cronometradas
// pelo DPC_CLOCK): 0,157 ciclo do RCP por byte, o mesmo 0,234 ciclo da CPU
// por byte que o RDP perde (abaixo), mais uma partida fixa, maior na leitura
// da RDRAM que na escrita.
uint64_t sp_dma_row_cost(uint32_t len) { return (uint64_t((len & 0xFF8) + 8) * 15 + 16) / 32; }
constexpr uint64_t kSpDmaStart[2] = {39, 21};  // meios ciclos: para o SP, para a RDRAM
// Atraso do RDP por linha de DMA do SP (meios ciclos): o RDP perde 0,234
// ciclo da CPU por byte, em qualquer banco, sem custo fixo (hwsuite load2 no
// console: 256 B, 1 KB e 4 KB custam 30, 118 e 480 ticks do COUNT, iguais
// com pausas de 0 a 8000 ticks entre as DMAs). E a duracao da linha.
uint64_t sp_dma_rdp_stall(uint32_t len) { return uint64_t((len & 0xFF8) + 8) * 15 / 32; }
} // namespace

void PandoraCore::sp_dma(bool to_sp, uint32_t reg) {
    sp_.p_mem = sp_.mem_addr & 0x1FF8;
    sp_.p_dram = sp_.dram_addr & 0xFFFFF8;
    sp_.p_len = reg;
    sp_.p_dir = to_sp ? 1 : 2;
    sp_.status |= 8;  // pendente (DMA_FULL)
    if (!(sp_.status & 4)) sp_dma_start(io_time());
}

// A pendente vira a transferencia em curso a partir da hora t.
void PandoraCore::sp_dma_start(uint64_t t) {
    sp_.status = (sp_.status & ~8u) | 4;  // DMA_BUSY
    sp_.dir = sp_.p_dir;
    sp_.cur_mem = sp_.p_mem;
    sp_.cur_dram = sp_.p_dram;
    sp_.len = sp_.p_len & ~7u;
    sys_.sp_dma_at = t + kSpDmaStart[sp_.dir == 1 ? 0 : 1] + sp_dma_row_cost(sp_.len);
    dp_delay(t, sp_dma_rdp_stall(sp_.len));
}

// Copia a linha em curso e avanca os enderecos.
void PandoraCore::sp_dma_row() {
    const bool to_sp = sp_.dir == 1;
    const uint32_t len = (sp_.len & 0xFF8) + 8;
    const uint32_t mem = sp_.cur_mem, dram = sp_.cur_dram;
    rdp_touch(dram, len, !to_sp);
    if ((mem & 0xFFF) + len <= 0x1000 && uint64_t(dram) + len <= rdram_.size()) {
        // Linha sem dar a volta na memoria do SP e toda dentro da RDRAM.
        if (to_sp) std::memcpy(&spmem_[mem], &rdram_[dram], len);
        else std::memcpy(&rdram_[dram], &spmem_[mem], len);
    } else {
        for (uint32_t i = 0; i < len; ++i) {
            const uint32_t m = (mem & 0x1000) | ((mem + i) & 0xFFF);
            if (to_sp) spmem_[m] = dram + i < rdram_.size() ? rdram_[dram + i] : 0;
            else if (dram + i < rdram_.size()) rdram_[dram + i] = spmem_[m];
        }
    }
    if (!to_sp) cpu_.invalidate_ram(dram, len);
    // Depois da copia: o JIT do RSP compara com o que ficou na IMEM.
    if (to_sp && (mem & 0x1000)) {
        if ((mem & 0xFFF) + len <= 0x1000) rsp_.invalidate_imem(mem & 0xFFF, len);
        else rsp_.invalidate_imem(0, 0x1000);
    }
    sp_.cur_mem = (mem & 0x1000) | ((mem + len) & 0xFFF);
    sp_.cur_dram = (dram + len) & 0xFFFFF8;
}

// Processa as linhas que terminam ate a hora t.
void PandoraCore::sp_dma_advance(uint64_t t) {
    while (sys_.sp_dma_at <= t) {
        const uint64_t at = sys_.sp_dma_at;
        sp_dma_row();
        const uint32_t count = (sp_.len >> 12) & 0xFF;
        if (count) {
            sp_.len = (sp_.len & ~0xFF000u) | ((count - 1) << 12);
            sp_.cur_dram = (sp_.cur_dram + (sp_.len >> 20)) & 0xFFFFF8;
            sys_.sp_dma_at = at + sp_dma_row_cost(sp_.len);
            dp_delay(at, sp_dma_rdp_stall(sp_.len));
            continue;
        }
        sp_.len = (sp_.len & 0xFFF00000) | 0xFF8;  // contador esgotado: len = -8, count = 0
        sp_.dir = 0;
        sp_.status &= ~4u;
        sys_.sp_dma_at = ~0ull;
        if (sp_.status & 8) sp_dma_start(at);
    }
}

// ---------------------------------------------------------------- PIF

// Comando 0x02 do PIF: os 15 bytes em 0x30..0x3E vao ao CIC como 30 nibbles
// (o alto de cada byte primeiro) e a resposta volta no mesmo lugar. So o
// 6105 (e o 7105) responde de verdade; os outros devolvem o desafio com os
// bits invertidos. O PIF desliga o bit do comando ao terminar.
//
// O algoritmo do 6105 vem do UltraCIC_C (https://github.com/jago85/UltraCIC_C),
// reimplementacao do CIC por Jan Goldacker, sob a licenca MIT:
//
//   Copyright (c) 2019 Jan Goldacker
//
//   Permission is hereby granted, free of charge, to any person obtaining a
//   copy of this software and associated documentation files (the
//   "Software"), to deal in the Software without restriction, including
//   without limitation the rights to use, copy, modify, merge, publish,
//   distribute, sublicense, and/or sell copies of the Software, and to permit
//   persons to whom the Software is furnished to do so, subject to the
//   following conditions:
//
//   The above copyright notice and this permission notice shall be included
//   in all copies or substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
//   OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
//   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN
//   NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
//   DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
//   OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
//   USE OR OTHER DEALINGS IN THE SOFTWARE.
void PandoraCore::cic_challenge() {
    uint8_t n[30];
    for (int i = 0; i < 15; ++i) {
        n[2 * i] = pif_ram_[0x30 + i] >> 4;
        n[2 * i + 1] = pif_ram_[0x30 + i] & 0xF;
    }
    if (cic_ == Cic::C6105) {
        // Cada nibble sai de uma conta de 4 bits encadeada pelo acumulador e
        // pelo vai-um da anterior.
        unsigned acc = 5, carry = 1;
        for (uint8_t& x : n) {
            if (!(x & 1)) acc += 8;
            if (!(acc & 2)) acc += 4;
            acc = (acc + x) & 0xF;
            x = uint8_t(acc);
            if (!carry) acc += 7;
            acc = (acc + x) & 0xF;
            acc += x + carry;
            carry = acc >= 0x10;
            acc &= 0xF;
            acc = ~acc & 0xF;
            x = uint8_t(acc);
        }
    } else {
        for (uint8_t& x : n) x = ~x & 0xF;
    }
    for (int i = 0; i < 15; ++i) pif_ram_[0x30 + i] = uint8_t((n[2 * i] << 4) | n[2 * i + 1]);
    pif_ram_[63] &= ~0x02;
}


// ------------------------------------------------------------ Controller Pak

namespace {

// CRC dos 32 bytes de dados de uma leitura ou escrita no acessorio: CRC-8 com
// polinomio 0x85, sem reflexao e valor inicial 0.
uint8_t pak_crc(const uint8_t* d) {
    uint8_t crc = 0;
    for (int i = 0; i < 32; ++i) {
        crc ^= d[i];
        for (int b = 0; b < 8; ++b) crc = uint8_t((crc & 0x80) ? (crc << 1) ^ 0x85 : crc << 1);
    }
    return crc;
}

// Os 5 bits baixos do endereco conferem os 11 de cima: cada bit ligado de 15
// a 5 contribui com um valor fixo (tabela da documentacao do joybus).
bool pak_addr_ok(uint16_t a) {
    static constexpr uint8_t kTap[11] = {0x01, 0x1A, 0x0D, 0x1C, 0x0E, 0x07, 0x19, 0x16, 0x0B, 0x1F, 0x15};
    uint8_t c = 0;
    for (int i = 0; i < 11; ++i)
        if (a & (0x8000 >> i)) c ^= kTap[i];
    return c == (a & 0x1F);
}

} // namespace

void PandoraCore::format_controller_pak(std::span<uint8_t> p) {
    std::fill(p.begin(), p.end(), uint8_t(0));
    if (p.size() < 0x500) return;
    // Pagina 0: bloco de identificacao em 0x20, com copias em 0x60, 0x80 e 0xC0.
    uint8_t id[32] = {};
    for (int i = 0; i < 24; ++i) id[i] = uint8_t(0x50 + i * 7);  // numero de serie
    id[0x19] = 0x01;  // controller pak
    id[0x1A] = 0x01;  // um banco
    uint16_t sum = 0;
    for (int i = 0; i < 28; i += 2) sum = uint16_t(sum + ((id[i] << 8) | id[i + 1]));
    const uint16_t inv = uint16_t(0xFFF2 - sum);
    id[0x1C] = uint8_t(sum >> 8); id[0x1D] = uint8_t(sum);
    id[0x1E] = uint8_t(inv >> 8); id[0x1F] = uint8_t(inv);
    for (uint32_t off : {0x20u, 0x60u, 0x80u, 0xC0u}) std::memcpy(&p[off], id, 32);
    // Paginas 1 e 2: tabela de paginas (e copia). Paginas 0 a 4 do sistema,
    // 5 a 127 livres (valor 3); o byte 1 soma os bytes de 2 a 255.
    for (uint32_t base : {0x100u, 0x200u}) {
        uint32_t s = 0;
        for (int pg = 5; pg < 128; ++pg) { p[base + pg * 2 + 1] = 3; s += 3; }
        p[base + 1] = uint8_t(s);
    }
    // Paginas 3 e 4: tabela de notas vazia (zeros).
}

void PandoraCore::set_controller_pak(int port, bool on) {
    port &= 3;
    if (on && !pak_on_[port]) format_controller_pak(controller_pak(port));
    pak_on_[port] = on;
}

void PandoraCore::joybus() {
    uint8_t* r = pif_ram_;
    if (r[63] & 0x08) r[63] &= ~0x08;  // fim do boot: o PIF para de vigiar
    // O IPL2 entrega ao PIF a soma do IPL3 (0x30..0x37) com o bit 0x20 e
    // espera o bit 0x80 para seguir. O PIF repassa a soma ao CIC; com o CIC
    // detectado pelo proprio IPL3, a conferencia sempre bate.
    if (r[63] & 0x20) r[63] = uint8_t((r[63] & ~0x20) | 0x80);
    // Bit 0: o PIF so interpreta o quadro e apaga o bit; a troca com os
    // dispositivos acontece a cada leitura do PIF por DMA (joybus_run). Um
    // jogo pode gravar o quadro uma vez e ler varias vezes, recebendo dados
    // novos do controle em cada leitura (a libultra faz isso quando repete o
    // mesmo comando).
    if (!(r[63] & 0x01)) return;
    r[63] &= ~0x01;
    joy_frame_ = true;
}

void PandoraCore::joybus_run() {
    if (!joy_frame_) return;
    uint8_t* r = pif_ram_;
    int ch = 0;
    for (int i = 0; i < 63 && ch < 6;) {
        const uint8_t tx = r[i];
        if (tx == 0xFE) break;
        if (tx == 0xFF || tx == 0xFD) { ++i; continue; }
        if (tx == 0) { ++ch; ++i; continue; }
        if (i + 1 >= 63) break;
        const int t = tx & 0x3F, rx = r[i + 1] & 0x3F;
        uint8_t* cmd = &r[i + 2];
        uint8_t* res = cmd + t;
        if (i + 2 + t + rx > 63) break;
        bool ok = false;
        if (ch < 4) {
            const bool present = ch == 0;  // por enquanto so o controle 1
            if (present && t >= 1) {
                switch (cmd[0]) {
                case 0x00: case 0xFF:
                    // Terceiro byte: 1 com acessorio no controle, 2 sem.
                    if (rx >= 3) { res[0] = 0x05; res[1] = 0x00; res[2] = pak_on_[ch] ? 0x01 : 0x02; ok = true; }
                    break;
                case 0x02:  // le 32 bytes do acessorio + CRC
                    if (t >= 3 && rx >= 33) {
                        const uint16_t a = uint16_t((cmd[1] << 8) | cmd[2]);
                        const uint32_t addr = a & 0xFFE0u;
                        const bool valid = pak_on_[ch] && pak_addr_ok(a);
                        // De 0x8000 em diante o Controller Pak le zeros.
                        if (valid && addr < 0x8000) std::memcpy(res, &mempak_[ch][addr], 32);
                        else std::memset(res, 0, 32);
                        res[32] = uint8_t(pak_crc(res) ^ (valid ? 0x00 : 0xFF));
                        ok = true;
                    }
                    break;
                case 0x03:  // grava 32 bytes no acessorio; responde o CRC deles
                    if (t >= 35 && rx >= 1) {
                        const uint16_t a = uint16_t((cmd[1] << 8) | cmd[2]);
                        const uint32_t addr = a & 0xFFE0u;
                        const bool valid = pak_on_[ch] && pak_addr_ok(a);
                        if (valid && addr < 0x8000) std::memcpy(&mempak_[ch][addr], &cmd[3], 32);
                        res[0] = uint8_t(pak_crc(&cmd[3]) ^ (valid ? 0x00 : 0xFF));
                        ok = true;
                    }
                    break;
                case 0x01:
                    if (rx >= 4) {
                        const InputState& in = input_.port[size_t(ch)];
                        const uint32_t b = in.buttons;
                        res[0] = uint8_t(((b & BTN_A) ? 0x80 : 0) | ((b & BTN_B) ? 0x40 : 0) | ((b & BTN_Z) ? 0x20 : 0) |
                                         ((b & BTN_START) ? 0x10 : 0) | ((b & BTN_UP) ? 0x08 : 0) |
                                         ((b & BTN_DOWN) ? 0x04 : 0) | ((b & BTN_LEFT) ? 0x02 : 0) |
                                         ((b & BTN_RIGHT) ? 0x01 : 0));
                        res[1] = uint8_t(((b & BTN_L) ? 0x20 : 0) | ((b & BTN_R) ? 0x10 : 0) |
                                         ((b & BTN_C_UP) ? 0x08 : 0) | ((b & BTN_C_DOWN) ? 0x04 : 0) |
                                         ((b & BTN_C_LEFT) ? 0x02 : 0) | ((b & BTN_C_RIGHT) ? 0x01 : 0));
                        res[2] = uint8_t(int8_t(in.analog_x / 400));
                        res[3] = uint8_t(int8_t(-in.analog_y / 400));
                        ok = true;
                    }
                    break;
                default: break;
                }
            }
        }
        if (ch == 4 && t >= 1 && eeprom_kbit_) {
            // A de 4 Kbit tem 64 blocos de 8 bytes; o numero do bloco da a volta.
            const uint32_t blk = (eeprom_kbit_ == 16 ? cmd[1] : cmd[1] & 63u) * 8u;
            switch (cmd[0]) {
            case 0x00: case 0xFF:  // identifica: tipo 0x8000 (4 Kbit) ou 0xC000 (16 Kbit)
                ++eep_stats_.ident;
                if (rx >= 3) { res[0] = 0x00; res[1] = eeprom_kbit_ == 16 ? 0xC0 : 0x80; res[2] = 0x00; ok = true; }
                break;
            case 0x04:  // le o bloco de 8 bytes
                ++eep_stats_.reads;
                if (t >= 2 && rx >= 8) { std::memcpy(res, &eeprom_[blk], 8); ok = true; }
                break;
            case 0x05:  // grava o bloco de 8 bytes
                ++eep_stats_.writes;
                if (t >= 10) {
                    std::memcpy(&eeprom_[blk], &cmd[2], 8);
                    if (rx >= 1) res[0] = 0x00;
                    ok = true;
                }
                break;
            default: break;
            }
        }
        if (!ok) r[i + 1] |= 0x80;  // sem resposta do dispositivo
        i += 2 + t + rx;
        ++ch;
    }
}

// ---------------------------------------------------------------- barramento

std::span<uint8_t> PandoraCore::battery_ram() {
    switch (cart_kind_) {
    case CartSave::Sram: return {cart_save_, 0x8000};
    case CartSave::Flash: return {cart_save_, sizeof cart_save_};
    default: return {eeprom_, eeprom_kbit_ == 16 ? 2048u : eeprom_kbit_ == 4 ? 512u : 0u};
    }
}

// Escrita da CPU no save do PI. Na SRAM grava a palavra. Na FlashRAM, a
// palavra em 0x08000000 e o status (somente leitura) e as outras sao o
// registrador de comando: o byte alto e o comando e os 16 bits baixos, o
// argumento (numero da pagina de 128 bytes). Comandos e valores de status
// do chip Macronix (silicon id 00C2 001D), conferidos com a ares.
void PandoraCore::cart_save_write(uint32_t a, uint32_t v) {
    if (!flash_.is_flash && a == 0x08010000) flash_.is_flash = 1;
    if (!flash_.is_flash) {
        const uint32_t o = sram_offset(a);
        for (int i = 0; i < 4; ++i) cart_save_[o + uint32_t(i)] = uint8_t(v >> (24 - 8 * i));
        ++cart_stats_.sram_writes;
        return;
    }
    if ((a & 0x1FFFC) == 0) return;
    ++cart_stats_.flash_cmds;
    const uint32_t page = (v & 0x3FF) * 128;
    switch (v >> 24) {
    case 0x4B: flash_.offset = page; break;  // pagina a apagar
    case 0x78:  // apagar
        flash_.mode = kFlashErase;
        flash_.status = 0x1111800800C2001Dull;
        break;
    case 0xA5:  // pagina a gravar
        flash_.offset = page;
        flash_.status = 0x1111800400C2001Dull;
        break;
    case 0xB4: flash_.mode = kFlashWrite; break;  // DMA enche o buffer da pagina
    case 0xD2:  // executa o apagamento ou a gravacao pendente
        if (flash_.mode == kFlashErase) std::memset(&cart_save_[flash_.offset], 0xFF, 128);
        if (flash_.mode == kFlashWrite) std::memcpy(&cart_save_[flash_.offset], flash_.page, 128);
        break;
    case 0xE1:  // status
        flash_.mode = kFlashStatus;
        flash_.status = 0x1111800100C2001Dull;
        break;
    case 0xF0:  // leitura
        flash_.mode = kFlashRead;
        flash_.status = 0x11118004F000001Dull;
        break;
    default: break;
    }
}

// DMA da RDRAM para o save do PI: grava na SRAM ou enche o buffer da pagina
// da FlashRAM (no modo de gravacao; nos outros a FlashRAM ignora).
void PandoraCore::cart_save_dma_write(uint32_t cart, uint32_t dram, uint32_t len) {
    rdp_touch(dram, len, false);
    auto byte = [&](uint32_t i) { return dram + i < rdram_.size() ? rdram_[dram + i] : uint8_t(0); };
    if (flash_.is_flash) {
        if (flash_.mode == kFlashWrite)
            for (uint32_t i = 0; i < len; ++i) flash_.page[(cart + i) & 127] = byte(i);
        return;
    }
    for (uint32_t i = 0; i < len; ++i) cart_save_[sram_offset(cart + i)] = byte(i);
    ++cart_stats_.sram_writes;
}

uint32_t PandoraCore::cart_word(uint32_t a) const {
    if (a >= 0x10000000 && a < 0x1FC00000) {
        const uint32_t off = a - 0x10000000;
        if (off + 4 <= rom_.size()) return be32(&rom_[off]);
    }
    if (a >= 0x08000000 && a < 0x10000000) {
        if (!flash_.is_flash) return be32(&cart_save_[sram_offset(a)]);
        // FlashRAM: no modo de leitura, os dados; nos outros, o status (64 bits).
        if (flash_.mode == kFlashRead) return be32(&cart_save_[a & 0x1FFFC]);
        return uint32_t(a & 4 ? flash_.status : flash_.status >> 32);
    }
    // Endereco sem nada no PI: o barramento devolve a metade baixa do endereco.
    return ((a & 0xFFFF) << 16) | (a & 0xFFFF);
}

void PandoraCore::rdp_async() {
    const uint32_t pages = std::min<uint32_t>(uint32_t(rdram_.size()), CpuJit::kPages * 4096) >> Cpu::kRdpMarkShift;
    rdp_.set_async(rdp_.threads() > 0, cpu_.rdp_ld_marks(), cpu_.rdp_st_marks(), pages);
}

// O lado da CPU, do RSP ou de um DMA vai ler (ou escrever) [a, a + len) da
// RDRAM: se o RDP assincrono ainda mexe ali, espera ele terminar.
void PandoraCore::rdp_touch(uint32_t a, uint32_t len, bool write) {
    if (!len) return;
    const uint8_t* m = write ? cpu_.rdp_st_marks() : cpu_.rdp_ld_marks();
    const uint32_t last = std::min<uint64_t>(uint64_t(a) + len - 1, CpuJit::kPages * 4096ull - 1) >> Cpu::kRdpMarkShift;
    for (uint32_t p = a >> Cpu::kRdpMarkShift; p <= last; ++p)
        if (m[p]) {
            rdp_.sync();
            return;
        }
}

uint32_t PandoraCore::rdram_word(uint32_t addr) const {
    const_cast<Rdp&>(rdp_).sync();
    addr &= ~3u;
    return addr + 4 <= rdram_.size() ? be32(&rdram_[addr]) : 0;
}

uint32_t PandoraCore::read_word(uint32_t a) {
    if (a < 0x03F00000) {
        if (a < CpuJit::kPages * 4096 && cpu_.rdp_ld_marks()[a >> Cpu::kRdpMarkShift]) rdp_.sync_load(a >> Cpu::kRdpMarkShift);
        return a + 4 <= rdram_.size() ? be32(&rdram_[a]) : 0;
    }
    if (a < 0x04000000) return rdram_regs_[(a >> 2) & 0xFF];
    if (a < 0x04040000) return be32(&spmem_[a & 0x1FFC]);
    if (a < 0x04080000) {
        switch (a & 0x1F) {
        case 0x00: return sp_.cur_mem;
        case 0x04: return sp_.cur_dram;
        case 0x08: case 0x0C: return sp_.len;
        case 0x10: return sp_.status;
        case 0x14: return (sp_.status >> 3) & 1;
        case 0x18: return (sp_.status >> 2) & 1;
        case 0x1C: { const uint32_t v = sp_.semaphore; sp_.semaphore = 1; return v; }
        }
    }
    if (a < 0x04100000) return (a & 0xFFFF) == 0 ? rsp_.s.pc : 0;
    if (a < 0x04200000) {
        switch (a & 0x1F) {
        case 0x00: return dp_.start;
        case 0x04: return dp_.end;
        // DPC_CURRENT segue a busca dos comandos (DMA para a fila interna do
        // RDP), nao a execucao: chega no fim bem antes do desenho acabar
        // (n64brew; a captura do RDPTest mostra o fim com o fill ainda
        // correndo). A fila ainda nao e modelada: chega na hora.
        case 0x08: return dp_.current;
        // Desenhando (no tempo do hardware): pipe e buffer de comandos
        // ocupados e o relogio do RDP ligado.
        // A lista nova so comeca quando a anterior acaba: ate la o START
        // continua pendente.
        case 0x0C: {
            const uint64_t t = io_time();
            return dp_.status | (t < sys_.dp_until ? 0x68u : 0u) | (t < sys_.dp_run_until ? 0x28u : 0u) | (t < sys_.dp_list_begin ? 0x400u : 0u);
        }
        // DPC_CLOCK: ciclos do RCP (2/3 do relogio da CPU) desde o ultimo
        // clear, em 24 bits. Antes do primeiro clear le 0: a captura de
        // console do RDPTest (PeterLemon), que nunca zera, mostra 0 depois de
        // uma lista inteira. Ja os jogos da Acclaim (All-Star Baseball 99,
        // WWF, NBA Jam, ECW) zeram os contadores, medem a carga do RDP e
        // dividem pelo DPC_CLOCK: com 0 caem na tela de erro (0/0).
        case 0x10: return dp_.clock_at == ~0ull ? 0 : uint32_t((io_time() - dp_.clock_at) / 3) & 0xFFFFFF;
        // DPC_BUFBUSY e DPC_PIPEBUSY: ciclos do RDP ocupado desde o ultimo
        // clear, em 24 bits (o tempo de RdpTiming). Como o DPC_CLOCK, leem 0
        // antes do primeiro clear (a mesma captura do RDPTest). DPC_TMEM fica em 0.
        case 0x14: return sys_.dp_buf_base == ~0ull ? 0 : uint32_t((dp_busy_total(io_time()) - sys_.dp_buf_base) / 3) & 0xFFFFFF;
        case 0x18: return sys_.dp_pipe_base == ~0ull ? 0 : uint32_t((dp_busy_total(io_time()) - sys_.dp_pipe_base) / 3) & 0xFFFFFF;
        default: return 0;
        }
    }
    if (a < 0x04300000) return 0;
    if (a < 0x04400000) {
        switch (a & 0xF) {
        case 0x0: return mi_.mode;
        case 0x4: return 0x02020102;
        case 0x8: return mi_.intr;
        default: return mi_.mask;
        }
    }
    if (a < 0x04500000) {
        switch ((a >> 2) & 0xF) {
        case 0: return vi_.ctrl;
        case 1: return vi_.origin;
        case 2: return vi_.width;
        case 3: return vi_.v_intr;
        case 4: return vi_.v_current;
        case 5: return vi_.burst;
        case 6: return vi_.v_sync;
        case 7: return vi_.h_sync;
        case 8: return vi_.leap;
        case 9: return vi_.h_video;
        case 10: return vi_.v_video;
        case 11: return vi_.v_burst;
        case 12: return vi_.x_scale;
        case 13: return vi_.y_scale;
        default: return 0;
        }
    }
    if (a < 0x04600000) {
        switch (a & 0x1F) {
        case 0x04: return ai_.cur_left;
        case 0x0C: {
            const bool full = ai_.fifo_count >= 2 || (ai_.fifo_count >= 1 && ai_.cur_left);
            const bool busy = ai_.cur_left != 0;
            return (full ? 0x80000001u : 0) | (busy ? 0x40000000u : 0) | 0x01100000u;
        }
        default: return ai_.cur_left;
        }
    }
    if (a < 0x04700000) {
        switch ((a >> 2) & 0xF) {
        case 0: return pi_.dram_addr;
        case 1: return pi_.cart_addr;
        case 2: case 3: return 0x7F;  // os comprimentos nao se leem de volta
        case 4: return pi_.status | (sys_.now < sys_.pi_io_until ? 2u : 0u);
        case 5: return pi_.dom[0][0];
        case 6: return pi_.dom[0][1];
        case 7: return pi_.dom[0][2];
        case 8: return pi_.dom[0][3];
        case 9: return pi_.dom[1][0];
        case 10: return pi_.dom[1][1];
        case 11: return pi_.dom[1][2];
        case 12: return pi_.dom[1][3];
        default: return 0;
        }
    }
    if (a < 0x04800000) return ri_.r[(a >> 2) & 7];
    if (a < 0x04900000) {
        switch (a & 0x1F) {
        case 0x00: return si_.dram_addr;
        case 0x18: return si_.status | ((mi_.intr & kIntSi) ? 0x1000 : 0);
        default: return 0;
        }
    }
    if (a >= 0x1FC00000 && a < 0x1FC007C0) {
        const uint32_t off = a - 0x1FC00000;
        return off + 4 <= pif_rom_.size() ? be32(&pif_rom_[off]) : 0;
    }
    if (a >= 0x1FC007C0 && a < 0x1FC00800) return be32(&pif_ram_[a & 0x3C]);
    if (a >= 0x05000000 && a < 0x1FC00000) {
        pi_.cart_addr = a + 4;  // a leitura direta passa pelo mesmo contador do PI
        if (a >= 0x10000000 && sys_.now < sys_.pi_io_until) {
            // Logo depois de uma escrita a leitura devolve o valor escrito e encerra o IO.
            sys_.pi_io_until = 0;
            return pi_.latch;
        }
        return cart_word(a);
    }
    return 0;
}

void PandoraCore::write_word(uint32_t a, uint32_t v, uint32_t mask) {
    if (a < 0x03F00000) {
        if (a < CpuJit::kPages * 4096 && cpu_.rdp_st_marks()[a >> Cpu::kRdpMarkShift]) rdp_.sync_store(a >> Cpu::kRdpMarkShift);
        if (a + 4 <= rdram_.size()) {
            const uint32_t old = be32(&rdram_[a]);
            put_be32(&rdram_[a], (old & ~mask) | (v & mask));
        }
        return;
    }
    if (a < 0x04000000) { rdram_regs_[(a >> 2) & 0xFF] = v; return; }
    if (a < 0x04040000) {
        uint8_t* p = &spmem_[a & 0x1FFC];
        put_be32(p, (be32(p) & ~mask) | (v & mask));
        if (a & 0x1000) rsp_.invalidate_imem(a & 0xFFC, 4);  // depois da escrita
        return;
    }
    if (a < 0x04080000) {
        switch (a & 0x1F) {
        case 0x00: sp_.mem_addr = v & 0x1FF8; break;
        case 0x04: sp_.dram_addr = v & 0xFFFFF8; break;
        case 0x08: sp_dma(true, v); break;
        case 0x0C: sp_dma(false, v); break;
        case 0x10: {
            uint32_t& st = sp_.status;
            // Em cada par, set e clear juntos nao mudam nada (n64brew, "MIPS
            // Interface"; n64-systemtest, SP Set/Clear).
            auto pair = [&](int clr_bit, int set_bit, uint32_t flag) {
                const bool c = (v >> clr_bit) & 1, t = (v >> set_bit) & 1;
                if (c && !t) st &= ~flag;
                if (t && !c) st |= flag;
            };
            pair(0, 1, 0x001);   // halt
            if (v & 4) st &= ~0x002u;  // broke
            if ((v & 24) == 8) clear(kIntSp);
            if ((v & 24) == 16) raise(kIntSp);
            pair(5, 6, 0x020);   // single step
            pair(7, 8, 0x040);   // interrupcao no break
            for (int i = 0; i < 8; ++i) pair(9 + 2 * i, 10 + 2 * i, 0x80u << i);
            break;
        }
        case 0x1C: sp_.semaphore = 0; break;
        }
        return;
    }
    if (a < 0x04100000) {
        if ((a & 0xFFFF) == 0 && (sp_.status & 1)) rsp_.set_pc(v);  // so com o RSP parado
        return;
    }
    if (a < 0x04200000) {
        switch (a & 0x1F) {
        case 0x00: rdp_.write_start(dp_, v); break;
        case 0x04: {
            const bool new_list = dp_.status & 0x400;
            rdp_.write_end(dp_, v);
            dp_submit(io_time(), new_list);
            break;
        }
        case 0x0C: {
            uint32_t& st = dp_.status;
            const bool was_frozen = st & 0x002u;
            if (v & 0x001) st &= ~0x001u;  // XBUS
            if (v & 0x002) st |= 0x001u;
            if (v & 0x004) st &= ~0x002u;  // freeze
            if (v & 0x008) st |= 0x002u;
            if (v & 0x010) st &= ~0x004u;  // flush
            if (v & 0x020) st |= 0x004u;
            if (v & 0x200) dp_.clock_at = io_time();
            if (v & 0x080) sys_.dp_pipe_base = dp_busy_total(io_time());
            if (v & 0x100) sys_.dp_buf_base = dp_busy_total(io_time());
            // Descongelado com lista pendente: o RDP retoma de onde parou.
            if (was_frozen && !(st & 0x002u) && dp_.current < dp_.end) {
                rdp_.write_end(dp_, dp_.end);
                dp_submit(io_time(), false);
            }
            break;
        }
        }
        return;
    }
    if (a < 0x04300000) return;
    if (a < 0x04400000) {
        switch (a & 0xF) {
        case 0x0:
        {
            // Pares set/clear: os dois juntos nao mudam nada.
            auto pair = [&](uint32_t& r, int clr_bit, uint32_t flag) {
                const uint32_t b = (v >> clr_bit) & 3;
                if (b == 1) r &= ~flag;
                if (b == 2) r |= flag;
            };
            mi_.mode = (mi_.mode & ~0x7Fu) | (v & 0x7F);
            pair(mi_.mode, 7, 0x080);    // repeat
            cpu_.set_slow_mem(mi_.mode & 0x080);
            if (mi_.mode & 0x080) cpu_.request_exit();  // o proximo store nao pode ir pelo JIT
            pair(mi_.mode, 9, 0x100);    // ebus
            if (v & 0x0800) clear(kIntDp);
            pair(mi_.mode, 12, 0x200);   // upper
            break;
        }
        case 0xC:
            for (int i = 0; i < 6; ++i) {
                const uint32_t b = (v >> (2 * i)) & 3;
                if (b == 1) mi_.mask &= ~(1u << i);
                if (b == 2) mi_.mask |= 1u << i;
            }
            break;
        }
        return;
    }
    if (a < 0x04500000) {
        cpu_.s.vi_from = cpu_.s.vi_to = 0;  // a busca do VI muda com o modo (vi_window)
        switch ((a >> 2) & 0xF) {
        case 0: vi_.ctrl = v; break;
        case 1: vi_.origin = v & 0xFFFFFF; break;
        case 2: vi_.width = v & 0xFFF; break;
        case 3: vi_.v_intr = v & 0x3FF; break;
        case 4: clear(kIntVi); break;
        case 5: vi_.burst = v; break;
        case 6: vi_.v_sync = v & 0x3FF; break;
        case 7: vi_.h_sync = v; break;
        case 8: vi_.leap = v; break;
        case 9: vi_.h_video = v; break;
        case 10: vi_.v_video = v; break;
        case 11: vi_.v_burst = v; break;
        case 12: vi_.x_scale = v; break;
        case 13: vi_.y_scale = v; break;
        }
        return;
    }
    if (a < 0x04600000) {
        switch (a & 0x1F) {
        case 0x00: ai_.dram_addr = v & 0xFFFFF8; break;
        case 0x04: ai_.len = v & 0x3FFF8; ai_push(); break;
        case 0x08: ai_.control = v & 1; break;
        case 0x0C: clear(kIntAi); break;
        case 0x10: ai_.dacrate = v & 0x3FFF; break;
        case 0x14: ai_.bitrate = v & 0xF; break;
        }
        return;
    }
    if (a < 0x04700000) {
        switch ((a >> 2) & 0xF) {
        case 0: pi_.dram_addr = v & 0xFFFFFE; break;
        case 1: pi_.cart_addr = v & ~1u; break;
        case 2: pi_.rd_len = v & 0xFFFFFF; pi_dma(false); break;
        case 3: pi_.wr_len = v & 0xFFFFFF; pi_dma(true); break;
        case 4:
            if (v & 1) { pi_.status = 0; sys_.pi_done = ~0ull; }
            if (v & 2) { pi_.status &= ~8u; clear(kIntPi); }
            break;
        case 5: pi_.dom[0][0] = v & 0xFF; break;
        case 6: pi_.dom[0][1] = v & 0xFF; break;
        case 7: pi_.dom[0][2] = v & 0xF; break;
        case 8: pi_.dom[0][3] = v & 3; break;
        case 9: pi_.dom[1][0] = v & 0xFF; break;
        case 10: pi_.dom[1][1] = v & 0xFF; break;
        case 11: pi_.dom[1][2] = v & 0xF; break;
        case 12: pi_.dom[1][3] = v & 3; break;
        }
        return;
    }
    if (a < 0x04800000) { ri_.r[(a >> 2) & 7] = v; return; }
    if (a < 0x04900000) {
        switch (a & 0x1F) {
        case 0x00: si_.dram_addr = v & 0xFFFFF8; break;
        case 0x04: si_dma(false); break;  // PIF -> RDRAM
        case 0x10: si_dma(true); break;   // RDRAM -> PIF
        case 0x18: si_.status &= ~0x1000u; clear(kIntSi); break;
        }
        return;
    }
    if (a >= 0x1FC007C0 && a < 0x1FC00800) {
        uint8_t* p = &pif_ram_[a & 0x3C];
        put_be32(p, (be32(p) & ~mask) | (v & mask));
        if ((a & 0x3C) == 0x3C) joybus();
        return;
    }
    // Cartucho (ROM) e o resto: escritas ignoradas por enquanto.
}

uint64_t PandoraCore::phys_read(uint32_t a, int size) {
    a &= 0x1FFFFFFF;
    if (a >= 0x03F00000) sync_cpu();
    if (a - 0x04000000u < 0x400000u) rsp_catch_up();  // SP, DP e MI: o RSP precisa estar em dia
    else if (a - 0x04500000u < 0x100000u) ai_flush();
    // Leituras de 8 e 16 bits no barramento do PI pegam a meia palavra
    // seguinte quando o endereco tem o bit 1 ligado (teste DMAAlignment-PI).
    if (size < 4 && a >= 0x10000000 && a < 0x1FC00000 && sys_.now < sys_.pi_io_until) {
        // Valor da escrita ainda no barramento: leituras menores pegam os bits altos.
        sys_.pi_io_until = 0;
        return pi_.latch >> (32 - 8 * size);
    }
    if (size < 4 && a >= 0x05000000 && a < 0x1FC00000) a += a & 2;
    if (size == 8) return (uint64_t(read_word(a)) << 32) | read_word(a + 4);
    const uint32_t w = read_word(a & ~3u);
    if (size == 4) return w;
    if (size == 2) return (w >> (8 * (2 - (a & 2)))) & 0xFFFF;
    return (w >> (8 * (3 - (a & 3)))) & 0xFF;
}

void PandoraCore::phys_write(uint32_t a, uint64_t v, int size) {
    a &= 0x1FFFFFFF;
    if (a >= 0x03F00000) sync_cpu();
    else cpu_.invalidate_ram(a, uint32_t(size));
    if (a - 0x04000000u < 0x400000u) rsp_catch_up();
    else if (a - 0x04500000u < 0x100000u) ai_flush();
    if ((mi_.mode & 0x080) && a < rdram_.size()) {
        // Modo repeat do MI: a escrita vira um padrao de (contagem + 1) bytes
        // a partir do endereco, menos o desalinhamento dentro dos 8 bytes, dando
        // a volta na linha de 2 KB. O padrao e o valor de 64 bits; escritas
        // menores repetem a palavra de 32 bits com o registrador deslocado para
        // a faixa. O modo desliga depois de uma escrita. Regras do n64-systemtest
        // (mi/repeat) e do n64brew ("MIPS Interface").
        mi_.mode &= ~0x080u;
        cpu_.set_slow_mem(false);
        const uint32_t sh = size == 1 ? 8 * (3 - (a & 3)) : size == 2 ? 8 * (2 - (a & 2)) : 0;
        const uint32_t w = uint32_t(v) << sh;
        const uint64_t pat = size == 8 ? v : (uint64_t(w) << 32) | w;
        const int32_t n = int32_t((mi_.mode & 0x7F) + 1) - int32_t(a & 7);
        const uint32_t row = a & ~0x7FFu;
        rdp_touch(row, 0x800, true);
        for (int32_t k = 0; k < n; ++k) {
            const uint32_t ad = row | ((a + uint32_t(k)) & 0x7FF);
            if (ad < rdram_.size()) rdram_[ad] = uint8_t(pat >> (56 - 8 * (ad & 7)));
        }
        cpu_.invalidate_ram(row, 0x800);
        return;
    }
    if (a >= 0x08000000 && a < 0x10000000) {
        const uint32_t sh = size == 1 ? 8 * (3 - (a & 3)) : size == 2 ? 8 * (2 - (a & 2)) : 0;
        cart_save_write(a & ~3u, size == 8 ? uint32_t(v >> 32) : uint32_t(v << sh));
        return;
    }
    if (a >= 0x10000000 && a < 0x1FC00000) {
        // Escrita na ROM do cartucho: nada muda, mas o valor fica no barramento
        // do PI (IO ocupado) e a proxima leitura do cartucho o devolve. Com o
        // IO ocupado as escritas seguintes se perdem. 8 bytes usam a metade
        // alta; 1 e 2 bytes levam o registrador deslocado para a faixa (com
        // zeros abaixo). O tempo vem do n64-systemtest: o valor ainda aparece
        // depois de 10 voltas de um laco de 3 instrucoes e some antes de 110.
        if (sys_.now >= sys_.pi_io_until) {
            const uint32_t sh = size == 1 ? 8 * (3 - (a & 3)) : size == 2 ? 8 * (2 - (a & 2)) : 0;
            pi_.latch = size == 8 ? uint32_t(v >> 32) : uint32_t(v << sh);
            sys_.pi_io_until = sys_.now + kPiWriteCycles;
        }
        return;
    }
    const uint32_t sh = size == 2 ? 8 * (2 - (a & 2)) : 8 * (3 - (a & 3));
    if ((a >= 0x03F00000 && a < 0x05000000) || a >= 0x1FC00000) {
        // Barramento de 32 bits do RCP e do PIF (registradores, SPMEM, PIF RAM):
        // nao ha mascara de bytes. Escritas de 1 e 2 bytes gravam a palavra
        // inteira com o registrador deslocado para a faixa (zeros abaixo);
        // 8 bytes gravam so a metade alta no endereco. Regras do n64-systemtest
        // (spmem e pifram, escritas parciais).
        if (size == 8) write_word(a, uint32_t(v >> 32), 0xFFFFFFFF);
        else write_word(a & ~3u, size == 4 ? uint32_t(v) : uint32_t(v) << sh, 0xFFFFFFFF);
        return;
    }
    if (size == 8) {
        write_word(a, uint32_t(v >> 32), 0xFFFFFFFF);
        write_word(a + 4, uint32_t(v), 0xFFFFFFFF);
        return;
    }
    if (size == 4) { write_word(a, uint32_t(v), 0xFFFFFFFF); return; }
    const uint32_t m = (size == 2 ? 0xFFFFu : 0xFFu) << sh;
    write_word(a & ~3u, uint32_t(v) << sh, m);
}

// ---------------------------------------------------------------- estado

size_t PandoraCore::state_size() const {
    return sizeof(CpuState) + sizeof(RspState) + sizeof(RdpState) + rdram_.size() + rdp_.hidden_packed_size() + sizeof spmem_ + sizeof pif_ram_ + sizeof joy_frame_ + sizeof eeprom_ + sizeof mempak_ + sizeof cart_save_ + sizeof flash_ + sizeof pak_on_ + sizeof rdram_regs_ + sizeof mi_ +
           sizeof vi_ + sizeof ai_ + sizeof pi_ + sizeof si_ + sizeof sp_ + sizeof dp_ + sizeof ri_ + sizeof sys_;
}

bool PandoraCore::serialize(std::span<uint8_t> buf) const {
    if (buf.size() < state_size()) return false;
    const_cast<Rdp&>(rdp_).sync();
    uint8_t* p = buf.data();
    auto put = [&](const void* src, size_t n) { std::memcpy(p, src, n); p += n; };
    put(&cpu_.s, sizeof(CpuState));
    put(&rsp_.s, sizeof(RspState));
    put(&rdp_.s, sizeof(RdpState));
    put(rdram_.data(), rdram_.size());
    rdp_.save_hidden(p);
    p += rdp_.hidden_packed_size();
    put(spmem_, sizeof spmem_);
    put(pif_ram_, sizeof pif_ram_);
    put(&joy_frame_, sizeof joy_frame_);
    put(eeprom_, sizeof eeprom_);
    put(mempak_, sizeof mempak_);
    put(cart_save_, sizeof cart_save_);
    put(&flash_, sizeof flash_);
    put(pak_on_, sizeof pak_on_);
    put(rdram_regs_, sizeof rdram_regs_);
    put(&mi_, sizeof mi_); put(&vi_, sizeof vi_); put(&ai_, sizeof ai_); put(&pi_, sizeof pi_);
    put(&si_, sizeof si_); put(&sp_, sizeof sp_); put(&dp_, sizeof dp_); put(&ri_, sizeof ri_);
    put(&sys_, sizeof sys_);
    return true;
}

bool PandoraCore::unserialize(std::span<const uint8_t> buf) {
    if (buf.size() < state_size()) return false;
    rdp_.sync();
    const uint8_t* p = buf.data();
    auto get = [&](void* dst, size_t n) { std::memcpy(dst, p, n); p += n; };
    get(&cpu_.s, sizeof(CpuState));
    get(&rsp_.s, sizeof(RspState));
    get(&rdp_.s, sizeof(RdpState));
    rdp_.state_changed();
    get(rdram_.data(), rdram_.size());
    rdp_.load_hidden(p);
    p += rdp_.hidden_packed_size();
    cpu_.jit_flush();
    get(spmem_, sizeof spmem_);
    rsp_.invalidate_imem(0, 0x1000);
    get(pif_ram_, sizeof pif_ram_);
    get(&joy_frame_, sizeof joy_frame_);
    get(eeprom_, sizeof eeprom_);
    get(mempak_, sizeof mempak_);
    get(cart_save_, sizeof cart_save_);
    get(&flash_, sizeof flash_);
    get(pak_on_, sizeof pak_on_);
    get(rdram_regs_, sizeof rdram_regs_);
    get(&mi_, sizeof mi_); get(&vi_, sizeof vi_); get(&ai_, sizeof ai_); get(&pi_, sizeof pi_);
    cpu_.set_slow_mem(mi_.mode & 0x080);
    get(&si_, sizeof si_); get(&sp_, sizeof sp_); get(&dp_, sizeof dp_); get(&ri_, sizeof ri_);
    get(&sys_, sizeof sys_);
    return true;
}

} // namespace playtendo::pandora
