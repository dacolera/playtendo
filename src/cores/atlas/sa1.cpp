#include "sa1.hpp"

#include <cstring>

#include "cart.hpp"

namespace playtendo::atlas {

namespace {
constexpr unsigned kFast = 2;   // ciclo de 10,74 MHz em clocks mestre
constexpr unsigned kBwram = 4;  // BW-RAM a 5,37 MHz
} // namespace

void Sa1::power(bool pal) {
    pal_ = pal;
    s = Sa1State{};
    std::memset(iram, 0, sizeof(iram));
    cpu_.power();
}

void Sa1::tick(unsigned clocks) {
    s.clock += clocks;
    s.timer_frac += clocks;
    while (s.timer_frac >= 4) {
        s.timer_frac -= 4;
        timer_dot();
    }
}

// O timer conta dots (4 clocks mestre). No modo H/V a linha tem 341 dots,
// sem os dots longos da PPU; no modo linear H e V formam um contador de 18
// bits. HEN e VEN escolhem a comparacao que dispara a IRQ.
void Sa1::timer_dot() {
    if (s.tmc & 0x80) {
        s.h = uint16_t((s.h + 1) & 0x1FF);
        if (!s.h) s.v = uint16_t((s.v + 1) & 0x1FF);
    } else if (++s.h >= 341) {
        s.h = 0;
        if (++s.v >= (pal_ ? 312 : 262)) s.v = 0;
    }
    const bool hen = s.tmc & 1, ven = s.tmc & 2;
    bool hit = false;
    if (hen && ven) hit = s.h == s.hcnt && s.v == s.vcnt;
    else if (hen) hit = s.h == s.hcnt;
    else if (ven) hit = s.v == s.vcnt && s.h == 0;
    if (hit) s.sa1_flags |= 0x40;
}

void Sa1::run(uint64_t target) {
    while (s.clock < target) {
        if (s.reset_pending) {
            s.reset_pending = 0;
            cpu_.reset();
            continue;
        }
        if (s.ccnt & 0x60) {  // em reset ou em espera
            tick(unsigned(target - s.clock));
            break;
        }
        cpu_.step();
    }
}

// ---------------------------------------------------------------- mapa

// Os bancos LoROM 00-1F, 20-3F, 80-9F e A0-BF correspondem a CXB, DXB, EXB e
// FXB. Com o bit 7 do registrador em 0, cada um mostra o bloco fixo da sua
// posicao (0 a 3); em 1, mostra o bloco escolhido. Os bancos C0-FF mostram
// sempre o bloco escolhido, em blocos de 16 bancos de 64 KB.
uint32_t Sa1::rom_offset(uint32_t addr) const {
    const uint32_t bank = (addr >> 16) & 0xFF, a = addr & 0xFFFF;
    uint32_t off;
    if (bank & 0x40) {
        const uint8_t r = s.xb[(bank >> 4) & 3];
        off = (uint32_t(r & 7) << 20) | ((bank & 0x0F) << 16) | a;
    } else {
        const unsigned slot = ((bank & 0x80) ? 2u : 0u) + ((bank & 0x20) ? 1u : 0u);
        const uint8_t r = s.xb[slot];
        const uint32_t block = (r & 0x80) ? (r & 7u) : slot;
        off = (block << 20) | ((bank & 0x1F) << 15) | (a & 0x7FFF);
    }
    return mirror_address(off, uint32_t(rom_.size()));
}

uint8_t Sa1::rom_read(uint32_t addr) const { return rom_[rom_offset(addr)]; }

uint32_t Sa1::bw_offset(uint32_t off) const { return bwram_.empty() ? 0 : off % uint32_t(bwram_.size()); }

// A area protegida comeca no inicio da BW-RAM e tem 256 << BWPA bytes. A
// protecao so vale com SBWE e CBWE desligados: ligar qualquer um libera os
// dois lados. Kirby's Dream Land 3 liga so o SBWE e o SA-1 grava variaveis
// dentro da area (com protecao por lado, o jogo fica sem sprites).
bool Sa1::bw_writable(uint32_t off) const {
    if ((s.sbwe | s.cbwe) & 0x80) return true;
    return off >= (0x100u << (s.bwpa & 0x0F));
}

// Visao de bitmap (bancos 60-6F): um byte por pixel, empacotado na BW-RAM
// com o pixel da esquerda nos bits baixos.
uint8_t Sa1::bitmap_read(uint32_t p) const {
    if (bwram_.empty()) return 0;
    if (s.bbf & 0x80) return uint8_t((bwram_[bw_offset(p >> 2)] >> ((p & 3) * 2)) & 3);
    return uint8_t((bwram_[bw_offset(p >> 1)] >> ((p & 1) * 4)) & 15);
}

void Sa1::bitmap_write(uint32_t p, uint8_t v) {
    if (bwram_.empty()) return;
    if (s.bbf & 0x80) {
        uint8_t& b = bwram_[bw_offset(p >> 2)];
        const unsigned sh = (p & 3) * 2;
        b = uint8_t((b & ~(3u << sh)) | ((v & 3u) << sh));
    } else {
        uint8_t& b = bwram_[bw_offset(p >> 1)];
        const unsigned sh = (p & 1) * 4;
        b = uint8_t((b & ~(15u << sh)) | ((v & 15u) << sh));
    }
}

// ---------------------------------------------------------------- lado SA-1

uint8_t Sa1::read(uint32_t addr) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    uint8_t v = s.mdr;
    if (!(bank & 0x40)) {
        if (a < 0x0800) { tick(kFast); v = iram[a]; }
        else if (a >= 0x2200 && a < 0x2400) { tick(kFast); v = io_read(uint16_t(a), s.mdr, false); }
        else if (a >= 0x3000 && a < 0x3800) { tick(kFast); v = iram[a & 0x7FF]; }
        else if (a >= 0x6000 && a < 0x8000) {
            tick(kBwram);
            if (s.bmap & 0x80) v = bitmap_read((uint32_t(s.bmap & 0x7F) << 13) | (a & 0x1FFF));
            else if (!bwram_.empty()) v = bwram_[bw_offset((uint32_t(s.bmap & 0x1F) << 13) | (a & 0x1FFF))];
        } else if (a & 0x8000) {
            tick(kFast);
            // Os vetores de reset, NMI e IRQ do SA-1 vem sempre dos registradores.
            if (bank == 0x00 && a >= 0xFFEA) {
                switch (a) {
                case 0xFFEA: v = uint8_t(s.cnv); break;
                case 0xFFEB: v = uint8_t(s.cnv >> 8); break;
                case 0xFFEE: v = uint8_t(s.civ); break;
                case 0xFFEF: v = uint8_t(s.civ >> 8); break;
                case 0xFFFC: v = uint8_t(s.crv); break;
                case 0xFFFD: v = uint8_t(s.crv >> 8); break;
                default: v = rom_read(addr); break;
                }
            } else {
                v = rom_read(addr);
            }
        } else {
            tick(kFast);
        }
    } else if ((bank & 0xF0) == 0x40) {
        tick(kBwram);
        if (!bwram_.empty()) v = bwram_[bw_offset(((bank & 0x0F) << 16) | a)];
    } else if ((bank & 0xF0) == 0x60) {
        tick(kBwram);
        v = bitmap_read(((bank & 0x0F) << 16) | a);
    } else if (bank >= 0xC0) {
        tick(kFast);
        v = rom_read(addr);
    } else {
        tick(kFast);
    }
    s.mdr = v;
    return v;
}

void Sa1::write(uint32_t addr, uint8_t value) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    s.mdr = value;
    if (!(bank & 0x40)) {
        if (a < 0x0800 || (a >= 0x3000 && a < 0x3800)) {
            tick(kFast);
            const uint32_t off = a & 0x7FF;
            if (s.ciwp & (1u << (off >> 8))) iram[off] = value;
        } else if (a >= 0x2200 && a < 0x2400) {
            tick(kFast);
            io_write(uint16_t(a), value, false);
        } else if (a >= 0x6000 && a < 0x8000) {
            tick(kBwram);
            if (s.bmap & 0x80) {
                bitmap_write((uint32_t(s.bmap & 0x7F) << 13) | (a & 0x1FFF), value);
            } else if (!bwram_.empty()) {
                const uint32_t off = bw_offset((uint32_t(s.bmap & 0x1F) << 13) | (a & 0x1FFF));
            if (bw_writable(off)) bwram_[off] = value;
            }
        } else {
            tick(kFast);
        }
    } else if ((bank & 0xF0) == 0x40) {
        tick(kBwram);
        if (!bwram_.empty()) {
            const uint32_t off = bw_offset(((bank & 0x0F) << 16) | a);
            if (bw_writable(off)) bwram_[off] = value;
        }
    } else if ((bank & 0xF0) == 0x60) {
        tick(kBwram);
        bitmap_write(((bank & 0x0F) << 16) | a, value);
    } else {
        tick(kFast);
    }
}

uint8_t Sa1::peek(uint32_t addr) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40)) {
        if (a < 0x0800) return iram[a];
        if (a >= 0x3000 && a < 0x3800) return iram[a & 0x7FF];
        if (a & 0x8000) return rom_read(addr);
        return s.mdr;
    }
    if ((bank & 0xF0) == 0x40) return bwram_.empty() ? 0 : bwram_[bw_offset(((bank & 0x0F) << 16) | a)];
    if ((bank & 0xF0) == 0x60) return bitmap_read(((bank & 0x0F) << 16) | a);
    if (bank >= 0xC0) return rom_read(addr);
    return s.mdr;
}

// ---------------------------------------------------------------- lado SNES

uint8_t Sa1::snes_read(uint32_t addr, uint8_t mdr) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40)) {
        if (a >= 0x2200 && a < 0x2400) return io_read(uint16_t(a), mdr, true);
        if (a >= 0x3000 && a < 0x3800) return iram[a & 0x7FF];
        if (a >= 0x6000 && a < 0x8000) {
            const uint32_t off = (uint32_t(s.bmaps & 0x1F) << 13) | (a & 0x1FFF);
            if (s.cc1_active) return cc1_read(off);
            return bwram_.empty() ? mdr : bwram_[bw_offset(off)];
        }
        if (a & 0x8000) {
            // O SA-1 pode trocar os vetores de NMI e IRQ da CPU principal.
            if (bank == 0x00) {
                if ((s.scnt & 0x10) && (a == 0xFFEA || a == 0xFFEB)) return uint8_t(s.snv >> ((a & 1) * 8));
                if ((s.scnt & 0x40) && (a == 0xFFEE || a == 0xFFEF)) return uint8_t(s.siv >> ((a & 1) * 8));
            }
            return rom_read(addr);
        }
        return mdr;
    }
    if ((bank & 0xF0) == 0x40) {
        const uint32_t off = ((bank & 0x0F) << 16) | a;
        if (s.cc1_active) return cc1_read(off);
        return bwram_.empty() ? mdr : bwram_[bw_offset(off)];
    }
    if (bank >= 0xC0) return rom_read(addr);
    return mdr;
}

uint8_t Sa1::snes_peek(uint32_t addr, uint8_t mdr) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40) && a >= 0x2200 && a < 0x2400) return mdr;
    if (s.cc1_active && (((bank & 0xF0) == 0x40) || (!(bank & 0x40) && a >= 0x6000 && a < 0x8000))) return mdr;
    return snes_read(addr, mdr);
}

void Sa1::snes_write(uint32_t addr, uint8_t value) {
    const uint32_t bank = addr >> 16, a = addr & 0xFFFF;
    if (!(bank & 0x40)) {
        if (a >= 0x2200 && a < 0x2400) return io_write(uint16_t(a), value, true);
        if (a >= 0x3000 && a < 0x3800) {
            const uint32_t off = a & 0x7FF;
            if (s.siwp & (1u << (off >> 8))) iram[off] = value;
            return;
        }
        if (a >= 0x6000 && a < 0x8000 && !bwram_.empty()) {
            const uint32_t off = bw_offset((uint32_t(s.bmaps & 0x1F) << 13) | (a & 0x1FFF));
        if (bw_writable(off)) bwram_[off] = value;
        }
        return;
    }
    if ((bank & 0xF0) == 0x40 && !bwram_.empty()) {
        const uint32_t off = bw_offset(((bank & 0x0F) << 16) | a);
        if (bw_writable(off)) bwram_[off] = value;
    }
}

// ---------------------------------------------------------------- registradores

// Cada lado ve so os seus registradores: a CPU principal le SFR e a versao
// do chip, o SA-1 le o resto. Uma leitura do lado errado e barramento aberto.
uint8_t Sa1::io_read(uint16_t a, uint8_t mdr, bool snes) {
    if (snes != (a == 0x2300 || a == 0x230E)) return mdr;
    switch (a) {
    case 0x2300: return uint8_t((s.scnt & 0x5F) | (s.snes_flags & 0xA0));
    case 0x2301: return uint8_t((s.ccnt & 0x0F) | (s.sa1_flags & 0xF0));
    case 0x2302:
        s.hlatch = s.h;
        s.vlatch = s.v;
        return uint8_t(s.hlatch);
    case 0x2303: return uint8_t(s.hlatch >> 8);
    case 0x2304: return uint8_t(s.vlatch);
    case 0x2305: return uint8_t(s.vlatch >> 8);
    case 0x2306: return uint8_t(s.mr);
    case 0x2307: return uint8_t(s.mr >> 8);
    case 0x2308: return uint8_t(s.mr >> 16);
    case 0x2309: return uint8_t(s.mr >> 24);
    case 0x230A: return uint8_t(s.mr >> 32);
    case 0x230B: return s.of;
    case 0x230C: return uint8_t(vdp());
    case 0x230D: {
        const uint8_t v = uint8_t(vdp() >> 8);
        if (s.vbd & 0x80) vbit_advance();
        return v;
    }
    default: return mdr;
    }
}

// Os registradores de escrita tambem sao divididos: controle do SA-1,
// vetores dele, janela da BW-RAM e protecoes da CPU principal sao dela; o
// SA-1 controla os pedidos para a CPU principal, timer, DMA, aritmetica e
// bits variaveis. Mapeamento da ROM e parametros da conversao tipo 1 sao
// dos dois.
static bool io_owner_ok(uint16_t a, bool snes) {
    if ((a >= 0x2220 && a <= 0x2223) || (a >= 0x2231 && a <= 0x2237)) return true;
    const bool snes_reg = a <= 0x2208 || a == 0x2224 || a == 0x2226 || a == 0x2228 || a == 0x2229;
    return snes == snes_reg;
}

void Sa1::io_write(uint16_t a, uint8_t v, bool snes) {
    if (!io_owner_ok(a, snes)) return;
    auto lo = [&](uint16_t& r) { r = uint16_t((r & 0xFF00) | v); };
    auto hi = [&](uint16_t& r) { r = uint16_t((r & 0x00FF) | (v << 8)); };
    switch (a) {
    case 0x2200: {
        const uint8_t old = s.ccnt;
        s.ccnt = v;
        if (v & 0x80) s.sa1_flags |= 0x80;
        if (v & 0x10) {
            s.sa1_flags |= 0x10;
            if (s.cie & 0x10) s.nmi_pending = 1;
        }
        if ((old & 0x20) && !(v & 0x20)) s.reset_pending = 1;
        break;
    }
    case 0x2201: s.sie = v; break;
    case 0x2202: s.snes_flags &= uint8_t(~(v & 0xA0)); break;
    case 0x2203: lo(s.crv); break;
    case 0x2204: hi(s.crv); break;
    case 0x2205: lo(s.cnv); break;
    case 0x2206: hi(s.cnv); break;
    case 0x2207: lo(s.civ); break;
    case 0x2208: hi(s.civ); break;
    case 0x2209:
        s.scnt = v;
        if (v & 0x80) s.snes_flags |= 0x80;
        break;
    case 0x220A: s.cie = v; break;
    case 0x220B:
        s.sa1_flags &= uint8_t(~(v & 0xF0));
        if (v & 0x10) s.nmi_pending = 0;
        break;
    case 0x220C: lo(s.snv); break;
    case 0x220D: hi(s.snv); break;
    case 0x220E: lo(s.siv); break;
    case 0x220F: hi(s.siv); break;
    case 0x2210: s.tmc = v; break;
    case 0x2211: s.h = s.v = 0; break;
    case 0x2212: lo(s.hcnt); break;
    case 0x2213: s.hcnt = uint16_t((s.hcnt & 0xFF) | ((v & 1) << 8)); break;
    case 0x2214: lo(s.vcnt); break;
    case 0x2215: s.vcnt = uint16_t((s.vcnt & 0xFF) | ((v & 1) << 8)); break;
    case 0x2220: case 0x2221: case 0x2222: case 0x2223: s.xb[a & 3] = v; break;
    case 0x2224: s.bmaps = v; break;
    case 0x2225: s.bmap = v; break;
    case 0x2226: s.sbwe = v; break;
    case 0x2227: s.cbwe = v; break;
    case 0x2228: s.bwpa = v; break;
    case 0x2229: s.siwp = v; break;
    case 0x222A: s.ciwp = v; break;
    case 0x2230:
        s.dcnt = v;
        s.cc2_line = 0;
        break;
    case 0x2231:
        s.cdma = v;
        if (v & 0x80) s.cc1_active = 0;
        break;
    case 0x2232: s.sda = (s.sda & 0xFFFF00) | v; break;
    case 0x2233: s.sda = (s.sda & 0xFF00FF) | (uint32_t(v) << 8); break;
    case 0x2234: s.sda = (s.sda & 0x00FFFF) | (uint32_t(v) << 16); break;
    case 0x2235: s.dda = (s.dda & 0xFFFF00) | v; break;
    case 0x2236:
        s.dda = (s.dda & 0xFF00FF) | (uint32_t(v) << 8);
        if (s.dcnt & 0x80) {
            if ((s.dcnt & 0x30) == 0x30) {
                // Conversao tipo 1: a partir daqui as leituras da CPU
                // principal na BW-RAM devolvem os tiles convertidos.
                s.cc1_active = 1;
                s.snes_flags |= 0x20;
            } else if (!(s.dcnt & 0x20) && !(s.dcnt & 0x04)) {
                normal_dma();
            }
        }
        break;
    case 0x2237:
        s.dda = (s.dda & 0x00FFFF) | (uint32_t(v) << 16);
        if ((s.dcnt & 0x80) && !(s.dcnt & 0x20) && (s.dcnt & 0x04)) normal_dma();
        break;
    case 0x2238: lo(s.dtc); break;
    case 0x2239: hi(s.dtc); break;
    case 0x223F: s.bbf = v; break;
    case 0x2250:
        s.mcnt = v;
        if (v & 0x02) {
            s.mr = 0;
            s.of = 0;
        }
        break;
    case 0x2251: lo(s.ma); break;
    case 0x2252: hi(s.ma); break;
    case 0x2253: lo(s.mb); break;
    case 0x2254:
        hi(s.mb);
        math();
        break;
    case 0x2258:
        s.vbd = v;
        if (!(v & 0x80)) vbit_advance();
        break;
    case 0x2259: s.va = (s.va & 0xFFFF00) | v; break;
    case 0x225A: s.va = (s.va & 0xFF00FF) | (uint32_t(v) << 8); break;
    case 0x225B:
        s.va = (s.va & 0x00FFFF) | (uint32_t(v) << 16);
        s.vbit = 0;
        break;
    default:
        if (a >= 0x2240 && a < 0x2250) {
            s.brf[a & 15] = v;
            if ((s.dcnt & 0xB0) == 0xA0 && (a & 7) == 7) cc2_row(a & 8);
        }
        break;
    }
}

// ---------------------------------------------------------------- DMA

// DMA normal: ROM, BW-RAM ou I-RAM para I-RAM ou BW-RAM. O SA-1 fica parado
// enquanto ela corre; ROM para I-RAM anda a 10,74 MHz, o resto a 5,37 MHz.
void Sa1::normal_dma() {
    const unsigned src = s.dcnt & 3;
    const bool to_bw = s.dcnt & 0x04;
    if (src == 3 || (src == 1 && to_bw) || (src == 2 && !to_bw)) return;
    for (uint32_t i = 0; i < s.dtc; ++i) {
        uint8_t v = 0;
        if (src == 0) v = rom_read((s.sda + i) & 0xFFFFFF);
        else if (src == 1) v = bwram_.empty() ? 0 : bwram_[bw_offset((s.sda + i) & 0x3FFFF)];
        else v = iram[(s.sda + i) & 0x7FF];
        if (to_bw) {
            if (!bwram_.empty()) bwram_[bw_offset((s.dda + i) & 0x3FFFF)] = v;
        } else {
            iram[(s.dda + i) & 0x7FF] = v;
        }
    }
    tick(s.dtc * ((src == 0 && !to_bw) ? kFast : kBwram));
    s.sa1_flags |= 0x20;
}

unsigned Sa1::bpp() const {
    switch (s.cdma & 3) {
    case 0: return 8;
    case 1: return 4;
    default: return 2;
    }
}

// Grava uma linha de 8 pixels no formato planar dos tiles da PPU: os planos
// andam em pares intercalados por linha, 16 bytes por par, e o pixel da
// esquerda fica no bit 7.
void Sa1::planar_row(uint32_t dst, unsigned row, const uint8_t* px) {
    const unsigned n = bpp();
    for (unsigned p = 0; p < n; ++p) {
        uint8_t b = 0;
        for (unsigned x = 0; x < 8; ++x) b = uint8_t(b | (((px[x] >> p) & 1) << (7 - x)));
        iram[(dst + (p >> 1) * 16 + row * 2 + (p & 1)) & 0x7FF] = b;
    }
}

// Conversao tipo 1: o bitmap empacotado na BW-RAM tem 2^n caracteres por
// linha; cada linha de um caractere ocupa bpp bytes. O tile convertido vai
// para a metade do buffer na I-RAM escolhida pela paridade do tile.
void Sa1::cc1_tile(uint32_t tile) {
    const unsigned n = bpp(), wshift = (s.cdma >> 2) & 7;
    const unsigned w = 1u << (wshift > 5 ? 5 : wshift);
    const uint32_t bpl = w * n;
    const uint32_t tx = tile & (w - 1), ty = tile / w;
    const uint32_t dst = (s.dda & 0x7FF) + (tile & 1) * 8 * n;
    for (unsigned y = 0; y < 8; ++y) {
        const uint32_t src = (s.sda & 0x3FFFF) + (ty * 8 + y) * bpl + tx * n;
        uint8_t px[8];
        for (unsigned x = 0; x < 8; ++x) {
            if (bwram_.empty()) { px[x] = 0; continue; }
            if (n == 8) px[x] = bwram_[bw_offset(src + x)];
            else if (n == 4) px[x] = uint8_t((bwram_[bw_offset(src + (x >> 1))] >> ((x & 1) * 4)) & 15);
            else px[x] = uint8_t((bwram_[bw_offset(src + (x >> 2))] >> ((x & 3) * 2)) & 3);
        }
        planar_row(dst, y, px);
    }
}

// A CPU principal le a sequencia de tiles a partir de SDA (normalmente por
// DMA). No primeiro byte de cada tile o SA-1 converte o tile seguinte.
uint8_t Sa1::cc1_read(uint32_t off) {
    const uint32_t bytes = 8 * bpp();
    const uint32_t rel = (off - (s.sda & 0x3FFFF)) & 0x3FFFF;
    const uint32_t tile = rel / bytes;
    if (!(rel & (bytes - 1))) cc1_tile(tile);
    return iram[((s.dda & 0x7FF) + (tile & 1) * bytes + (rel & (bytes - 1))) & 0x7FF];
}

// Conversao tipo 2: cada grupo de 8 registradores BRF e uma linha do tile.
// Escrever o ultimo pixel do grupo converte a linha; 16 linhas enchem as
// duas metades do buffer.
void Sa1::cc2_row(unsigned bank) {
    const unsigned n = bpp();
    const uint8_t mask = uint8_t((1u << n) - 1);
    uint8_t px[8];
    for (unsigned x = 0; x < 8; ++x) px[x] = s.brf[bank + x] & mask;
    const unsigned line = s.cc2_line;
    planar_row((s.dda & 0x7FF) + ((line >> 3) & 1) * 8 * n, line & 7, px);
    s.cc2_line = uint8_t((line + 1) & 15);
}

// ---------------------------------------------------------------- aritmetica

// Multiplicacao com sinal, divisao (dividendo com sinal, divisor sem sinal,
// resto sempre positivo) e multiplicacao com soma acumulada em 40 bits.
void Sa1::math() {
    constexpr uint64_t k40 = (uint64_t(1) << 40) - 1;
    const int32_t a = int16_t(s.ma);
    switch (s.mcnt & 3) {
    case 0: {
        const int64_t p = int64_t(a) * int16_t(s.mb);
        s.mr = uint64_t(p) & k40;
        break;
    }
    case 1: {
        const int32_t d = s.mb;
        if (!d) {
            s.mr = 0;
        } else {
            int32_t q = a / d, r = a % d;
            if (r < 0) {
                r += d;
                q -= 1;
            }
            s.mr = uint64_t(uint16_t(q)) | (uint64_t(uint16_t(r)) << 16);
        }
        s.ma = 0;
        break;
    }
    default: {
        const int64_t p = int64_t(a) * int16_t(s.mb);
        int64_t acc = int64_t(s.mr << 24) >> 24;  // estende o sinal dos 40 bits
        acc += p;
        if (acc >= (int64_t(1) << 39) || acc < -(int64_t(1) << 39)) s.of = 0x80;
        s.mr = uint64_t(acc) & k40;
        break;
    }
    }
    s.mb = 0;
}

// ---------------------------------------------------------------- bits variaveis

uint16_t Sa1::vdp() const {
    const uint32_t b0 = rom_read(s.va & 0xFFFFFF), b1 = rom_read((s.va + 1) & 0xFFFFFF),
                   b2 = rom_read((s.va + 2) & 0xFFFFFF);
    return uint16_t((b0 | (b1 << 8) | (b2 << 16)) >> s.vbit);
}

void Sa1::vbit_advance() {
    const unsigned n = (s.vbd & 0x0F) ? (s.vbd & 0x0F) : 16;
    const unsigned bit = s.vbit + n;
    s.va = (s.va + (bit >> 3)) & 0xFFFFFF;
    s.vbit = uint8_t(bit & 7);
}

} // namespace playtendo::atlas
