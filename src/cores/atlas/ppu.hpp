#pragma once
// Atlas: PPU do SNES (5C77 + 5C78). Este arquivo cuida dos registradores
// $2100-$213F, das memorias (VRAM, CGRAM, OAM) e dos contadores; o desenho
// por dot fica em ppu_render.cpp.
#include <cstdint>
#include <type_traits>
#include <vector>

namespace playtendo::atlas {

struct PpuRegs {
    // $2100-$2133
    uint8_t inidisp = 0x80, obsel = 0, bgmode = 0, mosaic = 0;
    uint8_t bgsc[4] = {}, bgnba[2] = {};
    uint8_t vmain = 0, m7sel = 0, cgadd_hi = 0, w12sel = 0, w34sel = 0, wobjsel = 0;
    uint8_t wh[4] = {}, wbglog = 0, wobjlog = 0, tm = 0, ts = 0, tmw = 0, tsw = 0;
    uint8_t cgwsel = 0, cgadsub = 0, setini = 0, pad0_ = 0;
    uint16_t bghofs[4] = {}, bgvofs[4] = {};
    uint16_t m7[6] = {};            // A B C D X Y
    uint16_t m7hofs = 0, m7vofs = 0;
    uint16_t vaddr = 0, vlatch = 0;  // endereco de palavra e buffer de leitura
    uint16_t oamadd = 0, oamaddr = 0;  // recarga ($2102/03) e endereco interno (bytes)
    uint16_t cgaddr = 0;             // endereco de byte na CGRAM
    uint16_t coldata = 0;            // cor fixa BGR555
    uint16_t hcount = 0, vcount = 0; // contadores travados ($213C/$213D)
    uint8_t scroll_prev = 0, hofs_prev = 0, m7_latch = 0, oam_latch = 0;
    uint8_t cg_latch = 0, cg_flip = 0, h_flip = 0, v_flip = 0;
    uint8_t ppu1_mdr = 0, ppu2_mdr = 0, counter_latched = 0, field = 0;
    uint8_t time_over = 0, range_over = 0, pad1_[2] = {};
};
static_assert(std::is_trivially_copyable_v<PpuRegs> && std::has_unique_object_representations_v<PpuRegs>);

struct PpuMem {
    uint16_t vram[0x8000];
    uint16_t cgram[256];
    uint8_t oam[544];
};

class Ppu {
public:
    void power();
    void reset();

    // h e v: posicao atual do feixe (h em ciclos do relogio mestre).
    uint8_t read(uint16_t reg, uint8_t cpu_mdr, uint16_t h, uint16_t v);
    void write(uint16_t reg, uint8_t value, uint16_t h, uint16_t v);

    void latch_counters(uint16_t h, uint16_t v);  // $2137 ou borda de WRIO
    void vblank_start();                           // recarga do endereco da OAM
    void set_pal(bool pal) { pal_ = pal; }
    bool overscan() const { return r.setini & 0x04; }
    bool interlace() const { return r.setini & 0x01; }
    bool forced_blank() const { return r.inidisp & 0x80; }

    PpuRegs r;
    PpuMem m;
    uint16_t vdisp_end = 225;  // primeira linha do vblank (225 ou 240)

    // Desenho (ppu_render.cpp). O core chama render_to antes de cada escrita
    // na PPU e no fim de cada linha, entao uma mudanca no meio da linha vale
    // a partir do pixel em que aconteceu.
    void frame_start();
    void render_to(uint16_t line, int x_end);
    void frame_end();
    // Imagem do ultimo quadro em XRGB8888 (256 ou 512 de largura).
    const uint32_t* frame(uint32_t& w, uint32_t& h) const {
        w = out_w_;
        h = out_h_;
        return out_.data();
    }

    struct Pixel {
        uint16_t color;  // BGR555
        uint8_t rank;    // 0 = transparente; maior fica na frente
        uint8_t math;    // participa do color math (OBJ: so paletas 4-7)
    };

private:
    void begin_line(uint16_t line);
    void evaluate_sprites(uint16_t line);
    Pixel bg_pixel(int bg, int hx, bool hires) const;
    Pixel mode7_pixel(int bg, int x) const;
    bool window(int layer, int x) const;
    uint16_t map_entry(int bg, int tx, int ty) const;
    uint8_t char_pixel(uint16_t addr, int row, int col, int bpp) const;

    uint16_t vram_translate(uint16_t a) const;
    bool vram_access(uint16_t v) const { return forced_blank() || v >= vdisp_end; }
    // Fora do vblank, do blank forcado, da linha 0 e do hblank (H < 88 ou
    // H >= 1096) a CGRAM esta com a PPU: o acesso da CPU cai no endereco que
    // a PPU esta lendo, nao em CGADD (que avanca do mesmo jeito).
    bool cgram_access(uint16_t h, uint16_t v) const {
        return forced_blank() || v == 0 || v >= vdisp_end || h < 88 || h >= 1096;
    }
    void vram_prefetch() { r.vlatch = m.vram[vram_translate(r.vaddr) & 0x7FFF]; }
    uint16_t vram_step() const;
    bool pal_ = false;

    // Estado da linha em desenho (refeito no inicio de cada linha; nao
    // entra no save state porque o core so salva entre quadros).
    struct ObjPixel { uint16_t color; uint8_t prio; uint8_t math; uint8_t on; };
    ObjPixel obj_line_[256] = {};
    uint16_t cur_line_ = 0xFFFF, mosaic_y0_ = 1;
    uint8_t cg_internal_ = 0;  // ultimo endereco da CGRAM lido pela PPU
    // Sprites da linha em renderizacao: o primeiro avaliado (rotacao de
    // prioridade) e o ultimo encontrado (o primeiro buscado depois do dot 255).
    uint8_t obj_first_ = 0, obj_last_ = 0;
    // Pixel principal anterior (ja com color math) e se ele aceitava color
    // math: no hires o pixel da subtela e misturado com ele.
    // Dots da linha em que a tela estava ligada: a avaliacao de sprites
    // (dots 0-255) e a busca dos tiles deles (272-339) da linha seguinte
    // param durante o forced blank.
    static constexpr int kLineDots = 342;
    uint8_t dot_on_[kLineDots] = {}, prev_on_[kLineDots] = {};
    uint16_t dot_line_ = 0xFFFF, dot_mark_ = 0;
    void track_blank(uint16_t h, uint16_t v);
    bool dot_on(int d) const {
        return (dot_line_ == cur_line_ && d < dot_mark_) ? dot_on_[d] != 0 : !forced_blank();
    }
    // Linha da ultima busca de cada coluna de tiles por BG: no forced blank a
    // busca nao acontece e a coluna mostra o que ficou da busca anterior.
    mutable uint16_t fetch_line_[4][33] = {};
    // OBSEL visto pela avaliacao de alcance (dots 0-255 da linha anterior,
    // antes do HDMA dela); a busca dos tiles usa o valor atual.
    uint8_t obsel_eval_ = 0;
    // Escrita em OBSEL durante a busca dos tiles (dots 270-339): ate o dot
    // dela a busca usa o valor antigo.
    uint8_t obsel_old_ = 0;
    uint16_t obsel_split_line_ = 0xFFFF, obsel_split_dot_ = 0;
    uint16_t hires_prev_main_ = 0;
    uint8_t hires_prev_math_ = 0;
    int render_x_ = 0;
    bool frame_hires_ = false, frame_interlace_ = false;
    std::vector<uint32_t> fb_ = std::vector<uint32_t>(512 * 478, 0);
    std::vector<uint32_t> out_ = std::vector<uint32_t>(256 * 224, 0);
    uint32_t out_w_ = 256, out_h_ = 224;
};

} // namespace playtendo::atlas
