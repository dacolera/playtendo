#include "ppu.hpp"

#include <cstring>

namespace playtendo::vega {
namespace {
constexpr uint32_t kIoDecayFrames = 36; // ~600 ms
// Dots entre a leitura de $2007 e a busca na VRAM encher o buffer: a leitura
// seguinte da CPU (3 dots depois) ainda encontra a busca em andamento.
constexpr uint8_t kReadFillDots = 5;
// Numa leitura de $2002 as flags de sprite sao amostradas depois do VBL: elas
// ja veem o que o PPU faz nos proximos kSpriteFlagLag dots.
constexpr int kSpriteFlagLag = 1;
// Fase entre CPU e PPU ao ligar: o PPU comeca kPowerOnDot dots a frente do
// primeiro ciclo da CPU. No console ela varia a cada vez que liga; esta e a
// fase padrao do Mesen2, conferida escrita por escrita (litewall3 e
// full_palette caem no mesmo dot, e o NMI entra no mesmo ponto do laco em
// todos os quadros do ciclo de 6 criado pelo pulo do quadro impar).
constexpr int16_t kPowerOnDot = 5;
// Paleta ao ligar: a SRAM da paleta nao e zerada. Valores lidos por blargg
// no NES dele (fonte do teste power_up_palette, 2005), os mesmos que o
// NESdev cita em "PPU power up state". Variam de console para console.
constexpr uint8_t kPowerOnPalette[32] = {
    0x09, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x0D, 0x08, 0x10, 0x08, 0x24, 0x00, 0x00, 0x04, 0x2C,
    0x09, 0x01, 0x34, 0x03, 0x00, 0x04, 0x00, 0x14, 0x08, 0x3A, 0x00, 0x02, 0x00, 0x20, 0x2C, 0x08,
};
} // namespace

void Ppu::power_on() {
    st_ = PpuState{};
    st_.scanline = 0;
    st_.dot = kPowerOnDot;
    std::memcpy(st_.palette, kPowerOnPalette, sizeof st_.palette);
    st_.ready = warmup_ ? 0 : 1;
}

void Ppu::reset() {
    st_.ctrl = st_.mask = 0;
    st_.rend = st_.rend_delay = st_.rend_spr = st_.rend_spr_delay = st_.v_delay = st_.rd_inc = st_.oam_corrupt = 0;
    st_.w = 0;
    st_.read_buffer = 0;
    st_.odd_frame = 0;
    st_.ready = warmup_ ? 0 : 1;
    st_.t = 0;
    st_.x = 0;
}

// ---------------------------------------------------------------- latch de E/S

void Ppu::io_refresh(uint8_t mask, uint8_t value) {
    st_.io_latch = uint8_t((st_.io_latch & ~mask) | (value & mask));
    for (int b = 0; b < 8; ++b)
        if (mask & (1u << b)) st_.io_refresh[b] = st_.frame;
}

uint8_t Ppu::io_latch_read() {
    for (int b = 0; b < 8; ++b)
        if (st_.frame - st_.io_refresh[b] > kIoDecayFrames) st_.io_latch &= uint8_t(~(1u << b));
    return st_.io_latch;
}

// ---------------------------------------------------------------- memoria

uint8_t Ppu::palette_read(uint16_t addr) const {
    addr &= 0x1F;
    if ((addr & 0x13) == 0x10) addr &= 0x0F;
    uint8_t v = st_.palette[addr];
    if (st_.mask & 0x01) v &= 0x30;
    return v;
}

void Ppu::palette_write(uint16_t addr, uint8_t v) {
    addr &= 0x1F;
    if ((addr & 0x13) == 0x10) addr &= 0x0F;
    st_.palette[addr] = v & 0x3F;
}

uint8_t Ppu::mem_read(uint16_t addr) {
    addr &= 0x3FFF;
    if (addr >= 0x3000) addr -= 0x1000; // 0x3000-0x3EFF espelha 0x2000
    return bus_.ppu_read(addr);
}

void Ppu::mem_write(uint16_t addr, uint8_t v) {
    addr &= 0x3FFF;
    if (addr >= 0x3F00) {
        palette_write(addr, v);
        return;
    }
    if (addr >= 0x3000) addr -= 0x1000;
    bus_.ppu_write(addr, v);
}

// ---------------------------------------------------------------- registradores

bool Ppu::sprite_flags_clear_within(int dots) const {
    // Dots ate o dot 1 da pre-render (0 = acontece no dot atual).
    int until;
    if (st_.scanline == pre_line_) until = 1 - st_.dot;
    else if (st_.scanline == pre_line_ - 1) until = 341 - st_.dot + 1;
    else return false;
    return until >= 0 && until < dots;
}

uint8_t Ppu::read_reg(uint16_t addr) {
    switch (addr & 7) {
    case 2: {
        uint8_t r = uint8_t((st_.status & 0xE0) | (status_id_ ? status_id_ : (io_latch_read() & 0x1F)));
        // O VBL e amostrado quando M2 sobe; as flags de sprite so quando M2
        // desce, ~1,9 dot depois (ciclo de trabalho de 15/24 do M2). Se a
        // limpeza do dot 1 da pre-render cair nesse meio, elas saem zeradas.
        if (sprite_flags_clear_within(kSpriteFlagLag)) r &= 0x9F;
        // Leitura um dot antes do VBL: a flag nao liga neste quadro.
        if (st_.scanline == vbl_line_ && st_.dot == 1) st_.suppress_vbl = 1;
        st_.status &= 0x7F;
        st_.w = 0;
        io_refresh(0xE0, r);
        return r;
    }
    case 4: {
        uint8_t r;
        const bool visible = st_.scanline < 240;
        // st_.dot e o proximo dot: o ultimo executado e st_.dot - 1. A
        // limpeza da OAM2 (dots 1 a 64) devolve $FF.
        if (rendering_spr() && visible && st_.dot >= 2 && st_.dot <= 65) r = 0xFF;
        else if (rendering_spr() && (visible || (st_.scanline == pre_line_ && st_.dot >= 1))) r = st_.oam_latch;
        else r = st_.oam[st_.oam_addr];
        if ((st_.oam_addr & 3) == 2 && !(rendering_spr() && (visible || st_.scanline == pre_line_)))
            r &= 0xE3;
        io_refresh(0xFF, r);
        return r;
    }
    case 7: {
        const uint16_t a = st_.v & 0x3FFF;
        uint8_t r;
        // A leitura devolve o buffer e dispara uma busca na VRAM que so o
        // enche alguns dots depois; outra leitura nesse meio tempo (leitura
        // dupla em ciclos seguidos) devolve o buffer e e ignorada.
        if (a >= 0x3F00) {
            r = uint8_t((io_latch_read() & 0xC0) | palette_read(a));
            io_refresh(0x3F, r);
        } else {
            r = st_.read_buffer;
            io_refresh(0xFF, r);
        }
        if (st_.rd_delay) return r;
        st_.rd_addr = a >= 0x3F00 ? uint16_t(a - 0x1000) : a;
        st_.rd_delay = kReadFillDots;
        // Durante a renderizacao o incremento de v (o de coarse X e Y) vem
        // junto com a leitura da maquina, depois das buscas dos dots
        // seguintes (AccuracyCoin, $2007 Stress Test). Fora dela, na hora.
        if (rendering() && (st_.scanline < 240 || st_.scanline == pre_line_)) st_.rd_inc = 1;
        else inc_v_after_access();
        return r;
    }
    default:
        return io_latch_read();
    }
}

void Ppu::write_reg(uint16_t addr, uint8_t v) {
    io_refresh(0xFF, v);
    if (swap_ctrl_mask_ && (addr & 6) == 0) addr ^= 1;
    switch (addr & 7) {
    case 0:
        if (!st_.ready) return;
        st_.ctrl = v;
        st_.t = uint16_t((st_.t & 0xF3FF) | ((v & 3) << 10));
        break;
    case 1:
        if (!st_.ready) return;
        st_.mask = v;
        // Ligar ou desligar a renderizacao vale alguns dots depois da
        // escrita (o NESdev cita 3-4). O fundo demora um dot a mais para
        // ligar do que para desligar, e os sinais de sprite tem atraso
        // proprio. Os valores sao os que o AccuracyCoin confirma.
        st_.rend_delay = (v & 0x18) ? kRendOnDelayBg : kRendOffDelayBg;
        st_.rend_spr_delay = kRendDelaySpr;
        break;
    case 3:
        st_.oam_addr = v;
        break;
    case 4:
        if (rendering_spr() && (st_.scanline < 240 || st_.scanline == pre_line_)) {
            // Escrita durante a renderizacao nao grava; avanca os 6 bits altos e zera os 2 baixos.
            st_.oam_addr = uint8_t((st_.oam_addr + 4) & 0xFC);
        } else {
            // Os bits 2-4 do byte de atributo nao existem na OAM.
            st_.oam[st_.oam_addr] = (st_.oam_addr & 3) == 2 ? uint8_t(v & 0xE3) : v;
            st_.oam_addr++;
        }
        break;
    case 5:
        if (!st_.ready) return;
        if (!st_.w) {
            st_.t = uint16_t((st_.t & ~0x001F) | (v >> 3));
            st_.x = v & 7;
        } else {
            st_.t = uint16_t((st_.t & 0x8C1F) | ((v & 7) << 12) | ((v & 0xF8) << 2));
        }
        st_.w ^= 1;
        break;
    case 6:
        if (!st_.ready) return;
        if (!st_.w) {
            st_.t = uint16_t((st_.t & 0x00FF) | ((v & 0x3F) << 8));
        } else {
            st_.t = uint16_t((st_.t & 0xFF00) | v);
            // A copia de t para v chega alguns dots depois da escrita; uma
            // escrita no meio de uma leitura de dois dots gera um endereco
            // hibrido (AccuracyCoin, Hybrid Addresses).
            st_.v_delay = kVCopyDelay;
        }
        st_.w ^= 1;
        break;
    case 7:
        mem_write(st_.v, v);
        inc_v_after_access();
        break;
    default:
        break;
    }
}

void Ppu::inc_v_after_access() {
    if (rendering() && (st_.scanline < 240 || st_.scanline == pre_line_)) {
        // Acesso a $2007 durante a renderizacao incrementa X grosso e Y juntos.
        inc_coarse_x();
        inc_y();
    } else {
        st_.v = uint16_t((st_.v + ((st_.ctrl & 0x04) ? 32 : 1)) & 0x7FFF);
        if (!rendering() || st_.scanline >= 240) bus_.ppu_addr_bus(st_.v & 0x3FFF);
    }
}

// ---------------------------------------------------------------- incrementos de v

void Ppu::inc_coarse_x() {
    if ((st_.v & 0x001F) == 31) {
        st_.v &= uint16_t(~0x001F);
        st_.v ^= 0x0400;
    } else {
        st_.v++;
    }
}

void Ppu::inc_y() {
    if ((st_.v & 0x7000) != 0x7000) {
        st_.v = uint16_t(st_.v + 0x1000);
        return;
    }
    st_.v &= uint16_t(~0x7000);
    unsigned y = (st_.v & 0x03E0) >> 5;
    if (y == 29) {
        y = 0;
        st_.v ^= 0x0800;
    } else if (y == 31) {
        y = 0;
    } else {
        y++;
    }
    st_.v = uint16_t((st_.v & ~0x03E0) | (y << 5));
}

// ---------------------------------------------------------------- renderizacao

void Ppu::bg_fetch() {
    const int d = st_.dot;
    // Deslocamento e recarga dos registradores.
    // A entrada serial dos registradores: 0 no plano baixo, 1 no alto e o
    // latch de atributo nos de atributo. So aparece quando uma recarga e
    // perdida (renderizacao desligada no dot da carga).
    if ((d >= 2 && d <= 257) || (d >= 322 && d <= 337)) {
        st_.bg_lo = uint16_t(st_.bg_lo << 1);
        st_.bg_hi = uint16_t((st_.bg_hi << 1) | 1);
        st_.at_lo = uint16_t((st_.at_lo << 1) | (st_.at_byte & 1));
        st_.at_hi = uint16_t((st_.at_hi << 1) | ((st_.at_byte >> 1) & 1));
    }
    if (((d >= 9 && d <= 257) || d == 329 || d == 337) && (d & 7) == 1) {
        st_.bg_lo = uint16_t((st_.bg_lo & 0xFF00) | st_.pt_lo);
        st_.bg_hi = uint16_t((st_.bg_hi & 0xFF00) | st_.pt_hi);
        st_.at_lo = uint16_t((st_.at_lo & 0xFF00) | ((st_.at_byte & 1) ? 0xFF : 0x00));
        st_.at_hi = uint16_t((st_.at_hi & 0xFF00) | ((st_.at_byte & 2) ? 0xFF : 0x00));
        // Os latches de padrao se esvaziam na carga: se a busca seguinte nao
        // acontecer (renderizacao desligada), a proxima carga traz 0 no plano
        // baixo e 1 no alto, como a entrada serial.
        st_.pt_lo = 0x00;
        st_.pt_hi = 0xFF;
    }
}

void Ppu::output_pixel() {
    const int px = st_.dot - 1;
    uint8_t color;
    int slot = -1;
    if (!rendering() && !rendering_spr()) {
        // Os contadores de sprite que ja comecaram seguem contando.
        sprite_dot(false, slot);
        // Com a renderizacao desligada, se v aponta para a paleta, essa cor sai.
        const uint16_t a = st_.v & 0x3FFF;
        color = (a >= 0x3F00) ? palette_read(a) : palette_read(0);
    } else {
        uint8_t bg = 0;
        if (rendering() && (st_.mask & 0x08) && (px >= 8 || (st_.mask & 0x02))) {
            const int bit = 15 - st_.x;
            const uint8_t p = uint8_t(((st_.bg_lo >> bit) & 1) | (((st_.bg_hi >> bit) & 1) << 1));
            if (p) bg = uint8_t(p | ((((st_.at_lo >> bit) & 1) | (((st_.at_hi >> bit) & 1) << 1)) << 2));
        }
        uint8_t sp = 0, sp_front = 0, sp_is_zero = 0;
        const uint8_t spx = sprite_dot(rendering_spr(), slot);
        if (spx && (st_.mask & 0x10) && (px >= 8 || (st_.mask & 0x04))) {
            sp = spx;
            sp_front = !(st_.sp_attr[slot] & 0x20);
            sp_is_zero = (slot == 0) && st_.sp_zero_line;
        }
        if (sp_is_zero && bg && px != 255) st_.status |= 0x40;
        uint8_t idx;
        if (!bg && !sp) idx = 0;
        else if (!sp) idx = bg;
        else if (!bg) idx = sp;
        else idx = sp_front ? sp : bg;
        color = palette_read(idx);
    }
    if (render_ && out_)
        out_[st_.scanline * kWidth + px] = uint16_t(color | (emphasis() << 6));
}

// Um dot visivel (linhas 0-239, dots 1-256) dos oito shifters de sprite.
// Contando, o contador de X decrementa ate zerar, com ou sem renderizacao;
// ao zerar, o slot passa a desenhar. Desenhando, o slot poe o bit mais alto
// para fora e desloca, mas so com a renderizacao ligada. O sinal do dot 339
// chega antes do dot 1; com o ultimo dot da pre-render pulado, chega um dot
// tarde: o primeiro pixel sai em X=0 e os outros 7 no lugar de sempre.
uint8_t Ppu::sprite_dot(bool shift, int& slot) {
    if (st_.dot == 1 && st_.spr_start == 1) st_.sp_counting = 0xFF;
    uint8_t out = 0;
    slot = -1;
    for (int i = 0; i < 8; ++i) {
        const uint8_t bit = uint8_t(1u << i);
        if (st_.sp_counting & bit) {
            if (st_.sp_x[i]) {
                st_.sp_x[i]--;
                continue;
            }
            st_.sp_counting &= uint8_t(~bit);
        }
        if (!shift) continue;
        const uint8_t p = uint8_t(((st_.sp_lo[i] >> 7) & 1) | (((st_.sp_hi[i] >> 7) & 1) << 1));
        st_.sp_lo[i] = uint8_t(st_.sp_lo[i] << 1);
        st_.sp_hi[i] = uint8_t(st_.sp_hi[i] << 1);
        if (p && slot < 0) {
            out = uint8_t(0x10 | ((st_.sp_attr[i] & 3) << 2) | p);
            slot = i;
        }
    }
    if (st_.dot == 1 && st_.spr_start == 2) st_.sp_counting = 0xFF;
    return out;
}

void Ppu::sprite_eval() {
    const int d = st_.dot;
    const int h = (st_.ctrl & 0x20) ? 16 : 8;
    if (d >= 1 && d <= 64) {
        if (d & 1) st_.oam_latch = 0xFF;
        else st_.sec_oam[(d - 2) >> 1] = st_.oam_latch;
        if (d == 64) {
            st_.eval_n = uint8_t(st_.oam_addr >> 2);
            st_.eval_m = uint8_t(st_.oam_addr & 3);
            st_.eval_sec = 0;
            st_.eval_count = 0;
            st_.eval_done = 0;
            st_.eval_sprite0 = 0;
        }
        return;
    }
    if (d >= 65 && d <= 256) {
        if (d & 1) {
            st_.oam_latch = st_.oam[uint8_t(st_.eval_n * 4 + st_.eval_m)];
            return;
        }
        const uint8_t val = st_.oam_latch;
        const int diff = st_.scanline - val;
        const bool in_range = diff >= 0 && diff < h;
        const bool copying = !st_.eval_done && st_.eval_count < 8;
        if (st_.eval_done >= 3) {
            const unsigned a = (unsigned(st_.eval_n) * 4 + st_.eval_m + 1) & 0xFF;
            st_.eval_n = uint8_t(a >> 2);
            st_.eval_m = uint8_t(a & 3);
            st_.eval_done--;
        } else if (st_.eval_done == 2) {
            st_.eval_m = 0;
            st_.eval_done = 1;
        } else if (st_.eval_done) {
            st_.eval_n = uint8_t((st_.eval_n + 1) & 63);
        } else if (st_.eval_count < 8) {
            // O endereco da OAM e um contador de 8 bits. Cada byte lido passa
            // pelo comparador de faixa: no Y decide se o objeto entra (+1) ou
            // nao (+4 e alinha); no X, fora da faixa, alinha depois do +1.
            // Com a OAM desalinhada ($2003 antes da avaliacao) isso aparece.
            unsigned addr = unsigned(st_.eval_n) * 4 + st_.eval_m;
            const int step = st_.eval_sec & 3;
            st_.sec_oam[st_.eval_sec & 31] = val;
            if (step == 0) {
                if (in_range) {
                    // O primeiro objeto avaliado (dot 66) vale como sprite 0.
                    if (d == 66) st_.eval_sprite0 = 1;
                    st_.eval_sec++;
                    addr += 1;
                } else {
                    addr = (addr + 4) & ~3u;
                }
            } else {
                st_.eval_sec++;
                if (step == 3) {
                    st_.eval_count++;
                    addr = in_range ? addr + 1 : (addr + 1) & ~3u;
                } else {
                    addr += 1;
                }
            }
            if (addr > 0xFF) st_.eval_done = 1;
            st_.eval_n = uint8_t((addr >> 2) & 63);
            st_.eval_m = uint8_t(addr & 3);
        } else {
            // Secundaria cheia: busca de overflow com o defeito do hardware
            // (m avanca junto com n, sem vai-um).
            if (in_range) {
                // Objeto de overflow: o endereco anda +1 por tres leituras,
                // volta ao byte 0 do objeto e dai segue so com n (m = 0) ate
                // n dar a volta (conforme o $2004 Stress Test do AccuracyCoin).
                st_.status |= 0x20;
                const unsigned a = (unsigned(st_.eval_n) * 4 + st_.eval_m + 1) & 0xFF;
                st_.eval_n = uint8_t(a >> 2);
                st_.eval_m = uint8_t(a & 3);
                st_.eval_done = 4;
            } else {
                st_.eval_n = uint8_t((st_.eval_n + 1) & 63);
                st_.eval_m = uint8_t((st_.eval_m + 1) & 3);
                if (st_.eval_n == 0) st_.eval_done = 1;
            }
        }
        if (d < 255) {
            if (!st_.oam2_ovf) {
                st_.oam2_addr = uint8_t(st_.eval_sec & 31);
                if (st_.eval_sec >= 32) st_.oam2_ovf = 1;
            }
        }
        // Sem copia (OAM2 cheia ou avaliacao encerrada), a escrita na OAM2
        // vira leitura: o latch recebe OAM2[endereco].
        // No dot 256 a leitura ainda usa o endereco de antes do reset do
        // dot 255.
        if (!copying) {
            const uint8_t a = d == 256 ? uint8_t(st_.eval_sec < 32 ? st_.eval_sec : 0) : st_.oam2_addr;
            st_.oam_latch = st_.sec_oam[a & 31];
        }
        if (d == 256) st_.next_zero = st_.eval_sprite0;
    }
}

// Fase de endereco de uma busca: o PPU poe o endereco no barramento um dot
// antes da leitura. Mappers que observam A12 (MMC3 e clones) veem a borda aqui.
//
// AD0-AD7 servem de endereco baixo (guardado no latch octal quando ALE
// sobe) e de dados. Se a leitura da maquina de $2007 cai no mesmo dot que o
// ALE da cadencia de busca, o latch fica com o que ja estava nos pinos (o
// ultimo dado lido): a maquina le de (alto novo | dado antigo) e a leitura
// seguinte da cadencia herda o latch corrompido (AccuracyCoin, ALE + Read).
void Ppu::set_fetch(uint16_t addr) {
    if (sm_now_ == 2) {
        addr = uint16_t((addr & 0xFF00) | st_.dbus);
        st_.read_buffer = st_.dbus = mem_read(addr);
        sm_done_ = true;
    } else if (sm_now_ == 1) {
        sm_done_ = true;  // a cadencia tem prioridade no ALE
    }
    st_.fetch_addr = addr;
    bus_.ppu_addr_bus(addr);
}

// Leitura da cadencia de busca. Se a maquina de $2007 le no mesmo dot, o
// buffer recebe o mesmo valor.
uint8_t Ppu::cad_read(uint16_t addr) {
    const uint8_t v = mem_read(addr);
    st_.dbus = v;
    if (sm_now_ == 2) {
        st_.read_buffer = v;
        sm_done_ = true;
    } else if (sm_now_ == 1) {
        sm_done_ = true;
    }
    return v;
}

void Ppu::oam2_inc() {
    if (st_.oam2_ovf) return;
    st_.oam2_addr = uint8_t((st_.oam2_addr + 1) & 31);
    if (st_.oam2_addr == 0) st_.oam2_ovf = 1;
}

void Ppu::sprite_fetch() {
    const int d = st_.dot;
    st_.oam_addr = 0;
    const int slot = (d - 257) >> 3;
    const int sub = (d - 257) & 7;
    // Os quatro primeiros dots de cada objeto leem Y, tile, atributo e X da
    // OAM2 no endereco atual (que avanca a cada um); os outros repetem o X.
    if (sub < 4) {
        const uint8_t b = st_.sec_oam[st_.oam2_addr & 31];
        st_.oam_latch = b;
        switch (sub) {
        case 0: st_.fetch_y = b; break;
        case 1: st_.fetch_tile = b; break;
        case 2: st_.sp_attr[slot] = b; break;
        case 3: st_.sp_x[slot] = b; break;
        }
        oam2_inc();
    } else {
        st_.oam_latch = st_.sp_x[slot];
    }
    switch (sub) {
    case 0: set_fetch(uint16_t(0x2000 | (st_.v & 0x0FFF))); break; // NT descartada
    case 1: cad_read(st_.fetch_addr); break;
    case 2: set_fetch(uint16_t(0x2000 | (st_.v & 0x0FFF))); break; // AT descartada
    case 3: cad_read(st_.fetch_addr); break;
    case 4:
    case 6: {
        const int h = (st_.ctrl & 0x20) ? 16 : 8;
        const uint8_t y = st_.fetch_y, tile = st_.fetch_tile, attr = st_.sp_attr[slot];
        // A faixa usa so os 8 bits baixos da linha: a pre-render (261) vale
        // como linha 5 e carrega o que ficou na OAM2.
        int row = (st_.scanline & 0xFF) - y;
        if (row < 0 || row >= h) row = 0;
        if (attr & 0x80) row = h - 1 - row;
        uint16_t a;
        if (h == 16) a = uint16_t(((tile & 1) << 12) | ((tile & 0xFE) << 4) | ((row & 8) << 1) | (row & 7));
        else a = uint16_t(((st_.ctrl & 0x08) << 9) | (tile << 4) | row);
        set_fetch(uint16_t(a | (sub == 6 ? 8 : 0)));
        break;
    }
    case 5:
    case 7: {
        uint8_t p = cad_read(st_.fetch_addr);
        // Objeto fora da faixa (inclusive as entradas $FF da OAM2) carrega
        // pixels transparentes.
        const int r = (st_.scanline & 0xFF) - st_.fetch_y;
        if (r < 0 || r >= ((st_.ctrl & 0x20) ? 16 : 8)) p = 0;
        if (st_.sp_attr[slot] & 0x40) {
            p = uint8_t(((p * 0x0802u & 0x22110u) | (p * 0x8020u & 0x88440u)) * 0x10101u >> 16);
        }
        if (sub == 5) st_.sp_lo[slot] = p;
        else st_.sp_hi[slot] = p;
        break;
    }
    }
}

void Ppu::render_dot() {
    const int d = st_.dot;
    const bool pre = st_.scanline == pre_line_;
    if (!rendering()) {
        if (!pre && d >= 1 && d <= 256) output_pixel();
        render_sprites();
        return;
    }

    if ((d >= 1 && d <= 257) || (d >= 321 && d <= 337)) bg_fetch();
    if (!pre && d >= 1 && d <= 256) output_pixel();

    if ((d >= 1 && d <= 256) || (d >= 321 && d <= 336)) {
        switch (d & 7) {
        case 1: set_fetch(uint16_t(0x2000 | (st_.v & 0x0FFF))); break;
        // A leitura dura dois dots: o byte baixo fica no latch octal desde o
        // dot anterior, mas os 6 bits altos saem de v no dot da leitura.
        // Uma escrita em $2006 no meio gera um endereco hibrido.
        case 2: st_.nt_byte = cad_read(uint16_t((st_.fetch_addr & 0x00FF) | ((0x2000 | (st_.v & 0x0F00)) & 0x3F00))); break;
        case 3:
            set_fetch(uint16_t(0x23C0 | (st_.v & 0x0C00) | ((st_.v >> 4) & 0x38) | ((st_.v >> 2) & 0x07)));
            break;
        case 4: {
            const uint8_t at = cad_read(uint16_t((st_.fetch_addr & 0x00FF) | 0x2300 | (st_.v & 0x0C00)));
            const int shift = ((st_.v >> 4) & 4) | (st_.v & 2);
            st_.at_byte = uint8_t((at >> shift) & 3);
            break;
        }
        case 5:
            set_fetch(uint16_t(((st_.ctrl & 0x10) << 8) | (st_.nt_byte << 4) | ((st_.v >> 12) & 7)));
            break;
        case 6: st_.pt_lo = cad_read(st_.fetch_addr); break;
        case 7: set_fetch(uint16_t(st_.fetch_addr | 8)); break; // plano alto: mesmo endereco com A3
        case 0:
            st_.pt_hi = cad_read(st_.fetch_addr);
            inc_coarse_x();
            break;
        }
    }
    if (d == 256) inc_y();
    if (pre && d >= 280 && d <= 304) st_.v = uint16_t((st_.v & ~0x7BE0) | (st_.t & 0x7BE0));
    if (d == 337 || d == 339) set_fetch(uint16_t(0x2000 | (st_.v & 0x0FFF)));
    if (d == 338 || d == 340) cad_read(st_.fetch_addr);

    render_sprites();
    // A busca de nametable do dot 257 (inicio da busca de sprites) ainda usa
    // o v de antes da copia horizontal.
    if (d == 257) st_.v = uint16_t((st_.v & ~0x041F) | (st_.t & 0x041F));
}

// Parte de sprites do dot: avaliacao, busca e OAM2. Segue o flag de
// renderizacao visto pelos sprites, que muda alguns dots depois do fundo.
void Ppu::render_sprites() {
    if (!rendering_spr()) return;
    const int d = st_.dot;
    const bool pre = st_.scanline == pre_line_;
    // Corrupcao da OAM: no primeiro dot com a OAM2 em uso, o acesso ainda
    // pega a linha da OAM primaria (OAMADDR) e, ao trocar para a linha da
    // OAM2, os bitlines ja carregados regravam a linha inteira: os 8 bytes
    // da primaria e o byte da OAM2 dessa linha viram copia da linha lida.
    if (d == 1 && (st_.oam_corrupt & 0x80)) {
        const int dst = st_.oam_corrupt & 31, src = st_.oam_addr >> 3;
        if (dst != src) {
            std::memcpy(&st_.oam[dst * 8], &st_.oam[src * 8], 8);
            st_.sec_oam[dst] = st_.sec_oam[src];
        }
        st_.oam_corrupt = 0;
    }
    if (!pre && d >= 1 && d <= 256) sprite_eval();
    // Na pre-render a avaliacao nao roda, mas o latch de sprite 0 zera no dot 65.
    if (pre && d == 65) st_.next_zero = 0;
    if (d >= 257 && d <= 320) sprite_fetch();
    // OAM2: o fim da busca avanca o endereco mais uma vez (dot 321); dos dots
    // 321 a 340 o PPU le a OAM2 nesse endereco. Os dots 63, 255 e 339 com
    // renderizacao zeram o endereco e a flag de estouro.
    if (d == 321) oam2_inc();
    if (d >= 321) st_.oam_latch = st_.sec_oam[st_.oam2_addr & 31];
    if (d == 63 || d == 255 || d == 339) {
        st_.oam2_addr = 0;
        st_.oam2_ovf = 0;
    }
    if (d == 257) st_.sp_zero_line = st_.next_zero;  // a busca comeca com o resultado da avaliacao
    if (d == 339) st_.spr_start = (pre && st_.skip_dot) ? 2 : 1;
}

void Ppu::tick() {
    if (st_.v_delay && --st_.v_delay == 0) {
        st_.v = st_.t;
        if (!(rendering() && (st_.scanline < 240 || st_.scanline == pre_line_)))
            bus_.ppu_addr_bus(st_.v & 0x3FFF);
    }
    if (st_.rend_delay && --st_.rend_delay == 0) st_.rend = (st_.mask & 0x18) != 0;
    if (st_.rend_spr_delay && --st_.rend_spr_delay == 0) {
        const bool on = (st_.mask & 0x18) != 0;
        // Desligar no meio de uma linha renderizada deixa a OAM2 parada numa
        // linha; ao religar, essa linha e corrompida (ver render_sprites).
        if (st_.rend_spr && !on && (st_.scanline < 240 || st_.scanline == pre_line_)) {
            const int d = st_.dot;
            const int row = d <= 64 ? (d >> 1) : d <= 320 ? st_.oam2_addr : 0;
            st_.oam_corrupt = uint8_t(0x80 | (row & 31));
        }
        // Religar no meio de uma linha renderizada: a troca para o endereco
        // da OAM2 acontece com o relogio alto (pre-carga) e nada e regravado.
        // So a passagem do vblank para a pre-render troca o endereco no meio
        // do acesso, que e quando a corrupcao pendente acontece.
        if (!st_.rend_spr && on && st_.dot > 1 && (st_.scanline < 240 || st_.scanline == pre_line_))
            st_.oam_corrupt = 0;
        st_.rend_spr = on;
    }
    // Maquina de $2007: ALE dois dots antes da leitura (um dot ocioso no meio).
    sm_now_ = 0;
    sm_done_ = false;
    if (st_.rd_delay) {
        --st_.rd_delay;
        sm_now_ = st_.rd_delay == 2 ? 1 : st_.rd_delay == 0 ? 2 : 0;
    }
    const int line = st_.scanline;
    if (line < 240 || line == pre_line_) {
        if (rendering() || rendering_spr()) {
            render_dot();
        } else if (line < 240 && st_.dot >= 1 && st_.dot <= 256) {
            output_pixel();
        }
    }

    if (sm_now_ == 2 && !sm_done_) st_.read_buffer = st_.dbus = mem_read(st_.rd_addr);
    if (sm_now_ == 2 && st_.rd_inc) { st_.rd_inc = 0; inc_v_after_access(); }
    sm_now_ = 0;

    if (st_.dot == 1) st_.spr_start = 0;  // o sinal do dot 339 so vale uma vez

    if (line == vbl_line_ && st_.dot == 1) {
        if (!st_.suppress_vbl) st_.status |= 0x80;
        st_.suppress_vbl = 0;
        st_.frame_done = 1;
    }
    if (line == pre_line_ && st_.dot == 1) {
        st_.status &= 0x1F;
        st_.ready = 1;
    }

    st_.nmi_out = (st_.status & 0x80) && (st_.ctrl & 0x80);

    // Avanca o dot. Quadro impar com renderizacao pula o ultimo dot da pre.
    // A decisao sai dois dots antes do pulo: ligar o fundo depois disso nao pula.
    // A decisao usa o valor escrito em $2001, sem o atraso de propagacao da
    // renderizacao (calibrado pelo even_odd_timing do blargg).
    if (line == pre_line_ && st_.dot == 337) st_.skip_dot = odd_skip_ && st_.odd_frame && (st_.mask & 0x18);
    if (line == pre_line_ && st_.dot == 339 && st_.skip_dot) st_.dot = 340;
    if (++st_.dot > 340) {
        st_.dot = 0;
        if (++st_.scanline > pre_line_) {
            st_.scanline = 0;
            st_.frame++;
            st_.odd_frame ^= 1;
        }
    }
}

} // namespace playtendo::vega
