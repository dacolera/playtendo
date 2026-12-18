#pragma once
// Vega: PPU 2C02, emulada pixel a pixel (um tick = um dot).
//
// Todas as buscas de memoria acontecem no dot em que o chip as faz, incluindo
// as buscas descartadas (NT extra, sprites vazios), porque mappers como o MMC3
// contam bordas da linha A12 no barramento da PPU.
#include <cstdint>

namespace playtendo::vega {

class PpuBus {
public:
    virtual ~PpuBus() = default;
    // Leitura/escrita em 0x0000-0x2FFF (CHR e nametables, sob controle do mapper).
    virtual uint8_t ppu_read(uint16_t addr) = 0;
    virtual void ppu_write(uint16_t addr, uint8_t value) = 0;
    // Endereco colocado no barramento sem leitura (ex.: escrita em $2006).
    virtual void ppu_addr_bus(uint16_t /*addr*/) {}
};

struct PpuState {
    int16_t scanline = 0;   // 0-239 visiveis, 240 pos, vblank, pre-render (261 NTSC, 311 PAL/Dendy)
    int16_t dot = 0;        // 0-340
    uint32_t frame = 0;

    uint8_t ctrl = 0, mask = 0, status = 0, oam_addr = 0;
    uint16_t v = 0, t = 0;
    uint8_t x = 0, w = 0;

    uint8_t read_buffer = 0;
    uint8_t io_latch = 0;
    uint8_t odd_frame = 0;
    uint8_t ready = 0;          // ignora escritas logo apos ligar
    uint8_t suppress_vbl = 0;   // leitura de $2002 um dot antes do VBL
    uint8_t frame_done = 0;
    uint8_t skip_dot = 0;       // decisao do pulo do quadro impar
    uint8_t nmi_out = 0;        // linha de NMI vista pela CPU (atrasada 1 dot)
    uint16_t rd_addr = 0;       // endereco da busca de $2007 ainda em andamento
    uint32_t io_refresh[8] = {}; // quadro da ultima carga de cada bit do latch

    // Fundo
    uint8_t nt_byte = 0, at_byte = 0, pt_lo = 0, pt_hi = 0;
    uint16_t bg_lo = 0, bg_hi = 0, at_lo = 0, at_hi = 0;
    uint16_t fetch_addr = 0;

    // Sprites
    uint8_t oam[256] = {};
    uint8_t sec_oam[32] = {};
    uint8_t oam_latch = 0;
    uint8_t eval_n = 0, eval_m = 0, eval_sec = 0, eval_count = 0, eval_done = 0;
    uint8_t eval_sprite0 = 0;
    uint8_t sp_lo[8] = {}, sp_hi[8] = {}, sp_attr[8] = {}, sp_x[8] = {};
    // Shifters de sprite: sp_x e o contador de X, sp_lo/sp_hi deslocam.
    // sp_counting: bit i = slot i contando (senao desenha e desloca).
    // spr_start: o dot 339 com renderizacao manda contar no dot 1 seguinte
    // (1) ou um dot depois (2, quando o ultimo dot da pre-render e pulado).
    uint8_t sp_counting = 0, sp_zero_line = 0;
    uint8_t spr_start = 0, next_zero = 0;

    uint8_t palette[32] = {};
    uint8_t rd_delay = 0;       // dots ate a busca de $2007 encher o buffer
    uint8_t oam2_addr = 0;      // endereco da OAM secundaria (5 bits)
    uint8_t oam2_ovf = 0;       // estourou: o endereco congela ate o proximo reset
    uint8_t fetch_y = 0, fetch_tile = 0; // bytes lidos da OAM2 na busca de sprites
    // Renderizacao efetiva (bits 3-4 de $2001) vista pelo fundo e pelos
    // sprites, e dots ate a escrita valer para cada um.
    uint8_t rend = 0, rend_delay = 0, rend_spr = 0, rend_spr_delay = 0;
    uint8_t v_delay = 0;
    uint8_t dbus = 0;            // ultimo valor lido nos pinos AD0-AD7
    uint8_t rd_inc = 0;          // a leitura de $2007 ainda vai incrementar v
    uint8_t oam_corrupt = 0;     // bit 7: linha da OAM a corromper (bits 0-4)
    uint8_t pad3_[6] = {};
};

// Variantes do PPU: 2C02 (NTSC), 2C07 (PAL) e o clone UMC dos Dendy.
enum class PpuTiming : uint8_t { Ntsc, Pal, Dendy };

class Ppu {
    bool warmup_ = false;
    int pre_line_ = 261;   // linha de pre-render
    int vbl_line_ = 241;   // linha em que o VBL liga
    bool odd_skip_ = true; // pulo do dot no quadro impar (so o 2C02)
    bool swap_emph_ = false; // 2C07: bits de enfase vermelho e verde trocados
    bool swap_ctrl_mask_ = false; // 2C05: $2000 e $2001 trocados
    uint8_t status_id_ = 0;       // 2C05: assinatura nos bits 4-0 de $2002 (0 = nenhuma)
    uint8_t emphasis() const {
        const uint8_t e = uint8_t(st_.mask >> 5);
        return swap_emph_ ? uint8_t((e & 4) | ((e & 1) << 1) | ((e >> 1) & 1)) : e;
    }

public:
    static constexpr int kWidth = 256, kHeight = 240;

    explicit Ppu(PpuBus& bus) : bus_(bus) {}

    // NTSC: 262 linhas, VBL na 241. PAL: 312 linhas, VBL na 241, sem pulo de
    // dot. Dendy: 312 linhas, VBL so na 291 (51 linhas depois da imagem).
    void set_timing(PpuTiming t) {
        pre_line_ = t == PpuTiming::Ntsc ? 261 : 311;
        vbl_line_ = t == PpuTiming::Dendy ? 291 : 241;
        odd_skip_ = t == PpuTiming::Ntsc;
        swap_emph_ = t == PpuTiming::Pal;
    }

    void power_on();
    void reset();
    // Modelo NES (frontal): o PPU ignora escritas no primeiro quadro depois de
    // ligar ou resetar. No Famicom o /RST do PPU fica preso em nivel alto e
    // esse periodo nao existe; muitos jogos japoneses dependem disso.
    void set_warmup(bool on) { warmup_ = on; }
    void tick();

    uint8_t read_reg(uint16_t addr);
    bool sprite_flags_clear_within(int dots) const;
    void oam2_inc();           // $2000-$2007 (ja espelhado)
    void write_reg(uint16_t addr, uint8_t v);
    void write_oam_dma(uint8_t v) { write_reg(0x2004, v); }

    bool nmi_line() const { return st_.nmi_out; }
    bool take_frame_done() { const bool d = st_.frame_done; st_.frame_done = 0; return d; }

    // Saida em indices de 9 bits (cor 6 bits + enfase 3 bits); render == false
    // pula a escrita dos pixels (Run-Ahead).
    // Vs. System, 2C05: troca $2000/$2001 e devolve uma assinatura em $2002.
    void set_2c05(bool swap, uint8_t id) {
        swap_ctrl_mask_ = swap;
        status_id_ = id;
    }
    void set_output(uint16_t* pixels) { out_ = pixels; }
    void set_render(bool on) { render_ = on; }

    PpuState& state() { return st_; }
    const PpuState& state() const { return st_; }

private:
    bool rendering() const { return st_.rend; }
    bool rendering_spr() const { return st_.rend_spr; }
    static constexpr uint8_t kRendOnDelayBg = 4, kRendOffDelayBg = 3, kRendDelaySpr = 3, kVCopyDelay = 4;
    uint8_t io_latch_read();
    void io_refresh(uint8_t mask, uint8_t value);

    uint8_t palette_read(uint16_t addr) const;
    void palette_write(uint16_t addr, uint8_t v);
    uint8_t mem_read(uint16_t addr);
    void mem_write(uint16_t addr, uint8_t v);

    void inc_coarse_x();
    void inc_y();
    void inc_v_after_access();

    void render_dot();
    void bg_fetch();
    void sprite_eval();
    void set_fetch(uint16_t addr);
    uint8_t cad_read(uint16_t addr);
    // Maquina de estados de $2007 no dot corrente: 1 = ALE, 2 = leitura.
    uint8_t sm_now_ = 0;
    bool sm_done_ = false;
    void sprite_fetch();
    void render_sprites();
    uint8_t sprite_dot(bool shift, int& slot);
    void output_pixel();

    PpuBus& bus_;
    PpuState st_;
    uint16_t* out_ = nullptr;
    bool render_ = true;
};

} // namespace playtendo::vega
