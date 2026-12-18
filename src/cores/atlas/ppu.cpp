#include <algorithm>
#include "ppu.hpp"

#include <cstring>

namespace playtendo::atlas {

void Ppu::power() {
    r = PpuRegs{};
    std::memset(&m, 0, sizeof m);
}

void Ppu::reset() {
    r.inidisp = 0x80;
    r.counter_latched = 0;
    r.h_flip = r.v_flip = 0;
}

// Remapeamento do endereco de VRAM ($2115 bits 2-3): gira os 3 bits baixos
// para cima de um bloco de 8, 9 ou 10 bits (facilita gravar tiles de 2/4/8 bpp).
uint16_t Ppu::vram_translate(uint16_t a) const {
    switch ((r.vmain >> 2) & 3) {
    case 1: return uint16_t((a & 0xFF00) | ((a & 0x001F) << 3) | ((a >> 5) & 7));
    case 2: return uint16_t((a & 0xFE00) | ((a & 0x003F) << 3) | ((a >> 6) & 7));
    case 3: return uint16_t((a & 0xFC00) | ((a & 0x007F) << 3) | ((a >> 7) & 7));
    default: return a;
    }
}

uint16_t Ppu::vram_step() const {
    switch (r.vmain & 3) {
    case 0: return 1;
    case 1: return 32;
    default: return 128;
    }
}

void Ppu::latch_counters(uint16_t h, uint16_t v) {
    r.hcount = uint16_t(h >> 2);
    r.vcount = v;
    r.counter_latched = 1;
}

void Ppu::vblank_start() {
    if (!forced_blank()) r.oamaddr = uint16_t((r.oamadd & 0x1FF) << 1);
}

uint8_t Ppu::read(uint16_t reg, uint8_t cpu_mdr, uint16_t h, uint16_t v) {
    switch (reg & 0x3F) {
    // Registros so de escrita na faixa da PPU1 devolvem o ultimo valor lido dela.
    case 0x04: case 0x05: case 0x06: case 0x08: case 0x09: case 0x0A:
    case 0x14: case 0x15: case 0x16: case 0x18: case 0x19: case 0x1A:
    case 0x24: case 0x25: case 0x26: case 0x28: case 0x29: case 0x2A:
        return r.ppu1_mdr;
    case 0x34: case 0x35: case 0x36: {
        const int32_t prod = int32_t(int16_t(r.m7[0])) * int8_t(r.m7[1] >> 8);
        r.ppu1_mdr = uint8_t(prod >> (((reg & 0x3F) - 0x34) * 8));
        return r.ppu1_mdr;
    }
    case 0x37:
        latch_counters(h, v);
        return cpu_mdr;
    case 0x38: {
        const uint16_t a = r.oamaddr & 0x3FF;
        r.ppu1_mdr = a < 0x200 ? m.oam[a] : m.oam[0x200 | (a & 0x1F)];
        r.oamaddr = uint16_t((r.oamaddr + 1) & 0x3FF);
        return r.ppu1_mdr;
    }
    case 0x39: {
        r.ppu1_mdr = uint8_t(r.vlatch);
        if (!(r.vmain & 0x80)) {
            vram_prefetch();
            r.vaddr = uint16_t(r.vaddr + vram_step());
        }
        return r.ppu1_mdr;
    }
    case 0x3A: {
        r.ppu1_mdr = uint8_t(r.vlatch >> 8);
        if (r.vmain & 0x80) {
            vram_prefetch();
            r.vaddr = uint16_t(r.vaddr + vram_step());
        }
        return r.ppu1_mdr;
    }
    case 0x3B: {
        const uint16_t w = m.cgram[cgram_access(h, v) ? ((r.cgaddr >> 1) & 0xFF) : cg_internal_];
        if (!(r.cgaddr & 1)) r.ppu2_mdr = uint8_t(w);
        else r.ppu2_mdr = uint8_t((r.ppu2_mdr & 0x80) | ((w >> 8) & 0x7F));
        r.cgaddr = uint16_t((r.cgaddr + 1) & 0x1FF);
        return r.ppu2_mdr;
    }
    case 0x3C: {
        if (!r.h_flip) r.ppu2_mdr = uint8_t(r.hcount);
        else r.ppu2_mdr = uint8_t((r.ppu2_mdr & 0xFE) | ((r.hcount >> 8) & 1));
        r.h_flip ^= 1;
        return r.ppu2_mdr;
    }
    case 0x3D: {
        if (!r.v_flip) r.ppu2_mdr = uint8_t(r.vcount);
        else r.ppu2_mdr = uint8_t((r.ppu2_mdr & 0xFE) | ((r.vcount >> 8) & 1));
        r.v_flip ^= 1;
        return r.ppu2_mdr;
    }
    case 0x3E:
        r.ppu1_mdr = uint8_t((r.time_over ? 0x80 : 0) | (r.range_over ? 0x40 : 0) | (r.ppu1_mdr & 0x10) | 0x01);
        return r.ppu1_mdr;
    case 0x3F: {
        r.ppu2_mdr = uint8_t((r.field ? 0x80 : 0) | (r.counter_latched ? 0x40 : 0) | (r.ppu2_mdr & 0x20) |
                             (pal_ ? 0x10 : 0) | 0x03);
        r.counter_latched = 0;
        r.h_flip = r.v_flip = 0;
        return r.ppu2_mdr;
    }
    default:
        return cpu_mdr;
    }
}

// Marca os dots da linha v ate H com o estado atual do forced blank (chamado
// antes de cada escrita em INIDISP).
void Ppu::track_blank(uint16_t h, uint16_t v) {
    const uint8_t on = !forced_blank();
    if (v != dot_line_) {
        if (dot_mark_ < kLineDots && dot_line_ != 0xFFFF) std::memset(dot_on_ + dot_mark_, on, kLineDots - dot_mark_);
        dot_line_ = v;
        dot_mark_ = 0;
    }
    // O dot em curso ainda usa o estado antigo.
    const uint16_t dot = uint16_t(std::min<int>(h / 4 + 1, kLineDots));
    if (dot > dot_mark_) {
        std::memset(dot_on_ + dot_mark_, on, dot - dot_mark_);
        dot_mark_ = dot;
    }
}

void Ppu::write(uint16_t reg, uint8_t value, uint16_t h, uint16_t v) {
    switch (reg & 0x3F) {
    case 0x00:
        track_blank(h, v);
        // Sair do forced blank na primeira linha do vblank recarrega a OAM.
        if ((r.inidisp & 0x80) && !(value & 0x80) && v == vdisp_end) r.oamaddr = uint16_t((r.oamadd & 0x1FF) << 1);
        r.inidisp = value;
        break;
    case 0x01:
        // Numa linha que avalia sprites para a seguinte (0 ate a penultima
        // visivel), a escrita depois do dot 255 ja nao entra nessa avaliacao.
        if (v + 1u >= vdisp_end || h / 4 < 256) obsel_eval_ = value;
        else if (obsel_split_line_ != v) {
            obsel_old_ = r.obsel;
            obsel_split_line_ = v;
            obsel_split_dot_ = uint16_t(h / 4);
        }
        r.obsel = value;
        break;
    case 0x02:
        r.oamadd = uint16_t((r.oamadd & 0xFF00) | value);
        r.oamaddr = uint16_t((r.oamadd & 0x1FF) << 1);
        break;
    case 0x03:
        r.oamadd = uint16_t((value & 0x80 ? 0x8000 : 0) | ((value & 1) << 8) | (r.oamadd & 0xFF));
        r.oamaddr = uint16_t((r.oamadd & 0x1FF) << 1);
        break;
    case 0x04: {
        if (!forced_blank() && v < vdisp_end) {
            // Durante a renderizacao a OAM esta com a PPU: a escrita cai no
            // sprite que ela esta lendo (o avaliado, 2 dots por sprite, ate o
            // dot 255; depois o buscado) e grava tambem o byte da tabela alta
            // dessa linha da OAM. OAMADDR avanca do mesmo jeito.
            const uint16_t a = h <= 1020 ? uint16_t(((obj_first_ + std::min(127, h / 8)) & 127) << 2)
                                         : uint16_t(obj_last_ << 2);
            if (!(a & 1)) r.oam_latch = value;
            else {
                m.oam[a - 1] = r.oam_latch;
                m.oam[a] = value;
            }
            m.oam[0x200 | ((a & 0x1F0) >> 4)] = value;
            r.oamaddr = uint16_t((r.oamaddr + 1) & 0x3FF);
            break;
        }
        const uint16_t a = r.oamaddr & 0x3FF;
        if (a >= 0x200) {
            m.oam[0x200 | (a & 0x1F)] = value;
        } else if (!(a & 1)) {
            r.oam_latch = value;
        } else {
            m.oam[a - 1] = r.oam_latch;
            m.oam[a] = value;
        }
        r.oamaddr = uint16_t((r.oamaddr + 1) & 0x3FF);
        break;
    }
    case 0x05: r.bgmode = value; break;
    case 0x06: r.mosaic = value; break;
    case 0x07: case 0x08: case 0x09: case 0x0A: r.bgsc[(reg & 0x3F) - 0x07] = value; break;
    case 0x0B: case 0x0C: r.bgnba[(reg & 0x3F) - 0x0B] = value; break;
    case 0x0D: case 0x0F: case 0x11: case 0x13: {
        const int n = ((reg & 0x3F) - 0x0D) >> 1;
        // Rolagem horizontal: o byte novo vira o alto; os bits 3-7 do baixo
        // vem do latch comum a todas as rolagens e os bits 0-2 de um segundo
        // latch, que so as escritas de rolagem horizontal atualizam.
        r.bghofs[n] = uint16_t(((value << 8) | (r.scroll_prev & ~7) | (r.hofs_prev & 7)) & 0x3FF);
        r.scroll_prev = value;
        r.hofs_prev = value;
        if (n == 0) {
            r.m7hofs = uint16_t((value << 8) | r.m7_latch);
            r.m7_latch = value;
        }
        break;
    }
    case 0x0E: case 0x10: case 0x12: case 0x14: {
        const int n = ((reg & 0x3F) - 0x0E) >> 1;
        r.bgvofs[n] = uint16_t(((value << 8) | r.scroll_prev) & 0x3FF);
        r.scroll_prev = value;
        if (n == 0) {
            r.m7vofs = uint16_t((value << 8) | r.m7_latch);
            r.m7_latch = value;
        }
        break;
    }
    case 0x15: r.vmain = value; break;
    case 0x16:
        r.vaddr = uint16_t((r.vaddr & 0xFF00) | value);
        vram_prefetch();
        break;
    case 0x17:
        r.vaddr = uint16_t((r.vaddr & 0x00FF) | (value << 8));
        vram_prefetch();
        break;
    case 0x18: {
        if (vram_access(v)) {
            uint16_t& w = m.vram[vram_translate(r.vaddr) & 0x7FFF];
            w = uint16_t((w & 0xFF00) | value);
        }
        if (!(r.vmain & 0x80)) r.vaddr = uint16_t(r.vaddr + vram_step());
        break;
    }
    case 0x19: {
        if (vram_access(v)) {
            uint16_t& w = m.vram[vram_translate(r.vaddr) & 0x7FFF];
            w = uint16_t((w & 0x00FF) | (value << 8));
        }
        if (r.vmain & 0x80) r.vaddr = uint16_t(r.vaddr + vram_step());
        break;
    }
    case 0x1A: r.m7sel = value; break;
    case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F: case 0x20:
        r.m7[(reg & 0x3F) - 0x1B] = uint16_t((value << 8) | r.m7_latch);
        r.m7_latch = value;
        break;
    case 0x21:
        r.cgaddr = uint16_t(value << 1);
        r.cg_flip = 0;
        break;
    case 0x22:
        if (!(r.cgaddr & 1)) {
            r.cg_latch = value;
        } else {
            const unsigned a = cgram_access(h, v) ? ((r.cgaddr >> 1) & 0xFF) : cg_internal_;
            m.cgram[a] = uint16_t(r.cg_latch | ((value & 0x7F) << 8));
        }
        r.cgaddr = uint16_t((r.cgaddr + 1) & 0x1FF);
        break;
    case 0x23: r.w12sel = value; break;
    case 0x24: r.w34sel = value; break;
    case 0x25: r.wobjsel = value; break;
    case 0x26: case 0x27: case 0x28: case 0x29: r.wh[(reg & 0x3F) - 0x26] = value; break;
    case 0x2A: r.wbglog = value; break;
    case 0x2B: r.wobjlog = value; break;
    case 0x2C: r.tm = value; break;
    case 0x2D: r.ts = value; break;
    case 0x2E: r.tmw = value; break;
    case 0x2F: r.tsw = value; break;
    case 0x30: r.cgwsel = value; break;
    case 0x31: r.cgadsub = value; break;
    case 0x32: {
        const uint16_t c = value & 0x1F;
        if (value & 0x20) r.coldata = uint16_t((r.coldata & ~0x001F) | c);
        if (value & 0x40) r.coldata = uint16_t((r.coldata & ~0x03E0) | (c << 5));
        if (value & 0x80) r.coldata = uint16_t((r.coldata & ~0x7C00) | (c << 10));
        break;
    }
    case 0x33:
        r.setini = value;
        vdisp_end = (value & 0x04) ? 240 : 225;
        break;
    default: break;
    }
}

} // namespace playtendo::atlas
