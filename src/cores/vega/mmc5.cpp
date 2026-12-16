// Vega: MMC5 (ExROM).
//
// O MMC5 nao recebe a posicao do PPU: ele deduz tudo dos acessos que ve.
// - Tres leituras seguidas do mesmo endereco de nametable (dots 338, 340 e 2)
//   marcam o inicio de uma scanline. A primeira deteccao depois de um periodo
//   sem leituras liga o "in frame" e zera o contador.
// - Contando as leituras desde a deteccao ele sabe se o PPU esta buscando
//   fundo (0-127 e 160-167) ou sprites (128-159), para escolher o conjunto de
//   bancos de CHR com sprites 8x16 e aplicar atributos estendidos e split.
// - Sem leituras do PPU por 3 ciclos de CPU (vblank ou renderizacao
//   desligada), ou lendo o vetor de NMI, o "in frame" cai.
// Som: dois pulsos e PCM (expansion_audio.hpp).
#include <cstring>

#include "expansion_audio.hpp"
#include "mapper_util.hpp"

namespace playtendo::vega {
namespace {

struct Mmc5State {
    uint8_t prg_mode = 3, chr_mode = 0, ram_protect[2] = {}, exram_mode = 0, nt_map = 0;
    uint8_t fill_tile = 0, fill_attr = 0, prg_ram_bank = 0;
    uint8_t prg[5] = {0, 0, 0, 0, 0xFF};       // $5113-$5117
    uint8_t chr_hi = 0, last_set_b = 0;
    uint16_t chr_a[8] = {}, chr_b[4] = {};
    uint8_t split_ctrl = 0, split_scroll = 0, split_bank = 0;
    uint8_t irq_compare = 0, irq_enabled = 0, irq_pending = 0, in_frame = 0, scanline = 0;
    uint8_t mul_a = 0xFF, mul_b = 0xFF;
    uint8_t sprite16 = 0, rendering = 0;
    // Deteccao de scanline e posicao dentro dela.
    uint16_t last_nt_addr = 0;
    uint8_t nt_match = 0, idle_cycles = 0;
    uint16_t fetch_index = 0xFFFF;
    uint8_t ext_byte = 0, split_tile = 0, in_split = 0, split_y = 0;
    uint8_t pad_[4] = {};
    uint8_t exram[1024] = {};
    Mmc5Audio audio;
};

class Mmc5 final : public MapperWith<Mmc5State> {
public:
    Mmc5(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        // iNES 1.0 nao informa a RAM: usa o maximo do ExROM (64 KB).
        if (!info_.nes2 && prg_ram_.size() < 65536) prg_ram_.assign(65536, 0);
        update_prg();
    }

    void reset(bool) override {
        s_.irq_enabled = s_.irq_pending = s_.in_frame = 0;
        s_.prg[4] = 0xFF;
        s_.prg_mode = 3;
        update_prg();
    }

    bool irq() const override { return s_.irq_pending && s_.irq_enabled; }

    double audio_out() const override { return s_.audio.output(); }

    void cpu_cycle() override {
        s_.audio.cpu_cycle();
        if (s_.idle_cycles < 3 && ++s_.idle_cycles == 3) {
            s_.in_frame = 0;
            s_.fetch_index = 0xFFFF;
        }
    }

    void ppu_reg_write(uint16_t reg, uint8_t v) override {
        if (reg == 0x2000) {
            s_.sprite16 = (v >> 5) & 1;
        } else if (reg == 0x2001) {
            s_.rendering = (v & 0x18) != 0;
            if (!s_.rendering) {
                s_.in_frame = 0;
                s_.fetch_index = 0xFFFF;
            }
        }
    }

    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        if (addr >= 0x6000) {
            if (addr == 0xFFFA || addr == 0xFFFB) {
                s_.in_frame = 0;
                s_.fetch_index = 0xFFFF;
            }
            const int slot = (addr - 0x6000) >> 13;  // 0 = $6000, 1-4 = $8000-$E000
            if (prg_is_ram_[slot]) {
                if (prg_ram_.empty()) return open_bus;
                return prg_ram_[prg_off_[slot] + (addr & 0x1FFF)];
            }
            return prg_rom_[prg_off_[slot] + (addr & 0x1FFF)];
        }
        if (addr >= 0x5C00) {
            if (s_.exram_mode >= 2) return s_.exram[addr & 0x3FF];
            return open_bus;
        }
        switch (addr) {
        case 0x5204: {
            const uint8_t v = uint8_t((s_.irq_pending << 7) | (s_.in_frame << 6) | (open_bus & 0x3F));
            s_.irq_pending = 0;
            return v;
        }
        case 0x5015: return s_.audio.status();
        case 0x5205: return uint8_t(s_.mul_a * s_.mul_b);
        case 0x5206: return uint8_t((s_.mul_a * s_.mul_b) >> 8);
        }
        return open_bus;
    }

    uint8_t peek(uint16_t addr) override {
        if (addr == 0x5204) return uint8_t((s_.irq_pending << 7) | (s_.in_frame << 6));
        if (addr == 0xFFFA || addr == 0xFFFB) return prg_rom_[prg_off_[4] + (addr & 0x1FFF)];
        return cpu_read(addr, 0);
    }

    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x6000) {
            const int slot = (addr - 0x6000) >> 13;
            if (prg_is_ram_[slot] && ram_writable() && !prg_ram_.empty())
                prg_ram_[prg_off_[slot] + (addr & 0x1FFF)] = v;
            return;
        }
        if (addr >= 0x5C00) {
            // Nos modos 0 e 1 a ExRAM so aceita dados durante a renderizacao.
            if (s_.exram_mode < 2) s_.exram[addr & 0x3FF] = s_.in_frame ? v : 0;
            else if (s_.exram_mode == 2) s_.exram[addr & 0x3FF] = v;
            return;
        }
        if (addr >= 0x5120 && addr <= 0x512B) {
            const uint16_t bank = uint16_t(v | (s_.chr_hi << 8));
            if (addr < 0x5128) {
                s_.chr_a[addr - 0x5120] = bank;
                s_.last_set_b = 0;
            } else {
                s_.chr_b[addr - 0x5128] = bank;
                s_.last_set_b = 1;
            }
            return;
        }
        switch (addr) {
        case 0x5100: s_.prg_mode = v & 3; break;
        case 0x5101: s_.chr_mode = v & 3; return;
        case 0x5102: s_.ram_protect[0] = v & 3; return;
        case 0x5103: s_.ram_protect[1] = v & 3; return;
        case 0x5104: s_.exram_mode = v & 3; return;
        case 0x5105: s_.nt_map = v; return;
        case 0x5106: s_.fill_tile = v; return;
        case 0x5107: s_.fill_attr = v & 3; return;
        case 0x5113: case 0x5114: case 0x5115: case 0x5116: case 0x5117:
            s_.prg[addr - 0x5113] = v;
            break;
        case 0x5130: s_.chr_hi = v & 3; return;
        case 0x5200: s_.split_ctrl = v; return;
        case 0x5201: s_.split_scroll = v; return;
        case 0x5202: s_.split_bank = v; return;
        case 0x5203: s_.irq_compare = v; return;
        case 0x5204: s_.irq_enabled = v >> 7; return;
        case 0x5205: s_.mul_a = v; return;
        case 0x5206: s_.mul_b = v; return;
        default:
            if (addr >= 0x5000 && addr <= 0x5015) s_.audio.write(addr, v);
            return;
        }
        update_prg();
    }

    uint8_t ppu_read(uint16_t addr) override {
        s_.idle_cycles = 0;
        detect_scanline(addr);
        const uint16_t k = s_.fetch_index;
        const bool fetching = s_.in_frame && k < 168;
        const bool sprite = fetching && k >= 128 && k < 160;
        const int phase = k & 3;  // 0 NT, 1 AT, 2 padrao baixo, 3 padrao alto
        if (s_.fetch_index != 0xFFFF) s_.fetch_index++;

        if (addr >= 0x2000) {
            if (fetching && !sprite) {
                if (phase == 0) begin_bg_tile(k, addr);
                if (s_.in_split) {
                    if (phase == 0) return s_.exram[((s_.split_y >> 3) << 5) | s_.split_tile];
                    if (phase == 1) {
                        const uint8_t at = s_.exram[0x3C0 | ((s_.split_y >> 5) << 3) | (s_.split_tile >> 2)];
                        const int shift = ((s_.split_tile & 2) | ((s_.split_y >> 2) & 4));
                        return uint8_t(((at >> shift) & 3) * 0x55);
                    }
                }
                if (phase == 1 && s_.exram_mode == 1) return uint8_t((s_.ext_byte >> 6) * 0x55);
            }
            return nt_read(addr);
        }

        // Tabela de padroes.
        if (fetching && !sprite) {
            if (s_.in_split) {
                const uint32_t off = bank4k(s_.split_bank) + ((addr & 0xFF8) | (s_.split_y & 7));
                return chr_[off % chr_.size()];
            }
            if (s_.exram_mode == 1) {
                const uint32_t bank = uint32_t((s_.ext_byte & 0x3F) | (s_.chr_hi << 6));
                return chr_[(bank4k(bank) + (addr & 0xFFF)) % chr_.size()];
            }
        }
        bool use_b;
        if (s_.sprite16 && fetching) use_b = !sprite;
        else if (s_.sprite16 && s_.in_frame) use_b = false;
        else use_b = s_.last_set_b;
        return chr_[chr_offset(addr, use_b) % chr_.size()];
    }

    void ppu_write(uint16_t addr, uint8_t v) override {
        s_.idle_cycles = 0;
        if (addr < 0x2000) {
            if (chr_is_ram_) chr_[chr_offset(addr, s_.last_set_b) % chr_.size()] = v;
            return;
        }
        const int sel = (s_.nt_map >> (((addr >> 10) & 3) * 2)) & 3;
        if (sel < 2) ciram_[sel * 1024 + (addr & 0x3FF)] = v;
        else if (sel == 2 && s_.exram_mode < 2) s_.exram[addr & 0x3FF] = v;
    }

protected:
    void load_extra(const uint8_t* in) override {
        MapperWith::load_extra(in);
        update_prg();
    }

private:
    bool ram_writable() const { return s_.ram_protect[0] == 2 && s_.ram_protect[1] == 1; }

    uint32_t bank4k(uint32_t bank) const { return bank * 4096u; }

    void detect_scanline(uint16_t addr) {
        if (addr >= 0x2000 && addr < 0x3000) {
            if (addr == s_.last_nt_addr) {
                if (++s_.nt_match == 2) {
                    scanline_start();
                    return;
                }
            } else {
                s_.last_nt_addr = addr;
                s_.nt_match = 0;
            }
        } else {
            // As tres leituras tem de ser seguidas: busca de padrao quebra a sequencia.
            s_.last_nt_addr = 0xFFFF;
            s_.nt_match = 0;
        }
    }

    void scanline_start() {
        s_.nt_match = 0;
        if (!s_.rendering) return;
        if (!s_.in_frame) {
            s_.in_frame = 1;
            s_.scanline = 0;
            s_.irq_pending = 0;
        } else {
            s_.scanline++;
            if (s_.scanline == s_.irq_compare) s_.irq_pending = 1;
        }
        // A leitura atual (dot 2) e a NT do terceiro tile da linha.
        s_.fetch_index = 0;
    }

    void begin_bg_tile(uint16_t k, uint16_t addr) {
        // Coluna do tile: as 128 primeiras leituras cobrem os tiles 2-33 desta
        // linha; 160-167 sao os tiles 0 e 1 da proxima.
        int tile;
        int line = s_.scanline;
        if (k < 128) {
            tile = (k >> 2) + 2;
        } else {
            tile = (k - 160) >> 2;
            line++;
        }
        s_.ext_byte = s_.exram[addr & 0x3FF];
        s_.in_split = 0;
        if ((s_.split_ctrl & 0x80) && s_.exram_mode < 2 && tile < 34) {
            const int count = s_.split_ctrl & 0x1F;
            const int col = tile & 31;
            const bool right = s_.split_ctrl & 0x40;
            if ((!right && col < count) || (right && col >= count)) {
                s_.in_split = 1;
                s_.split_tile = uint8_t(col);
                int y = s_.split_scroll + line;
                if (s_.split_scroll < 240) y %= 240;
                else y &= 0xFF;
                s_.split_y = uint8_t(y);
            }
        }
    }

    uint8_t nt_read(uint16_t addr) {
        const int sel = (s_.nt_map >> (((addr >> 10) & 3) * 2)) & 3;
        const bool attr = (addr & 0x3FF) >= 0x3C0;
        switch (sel) {
        case 0: case 1: return ciram_[sel * 1024 + (addr & 0x3FF)];
        case 2: return s_.exram_mode < 2 ? s_.exram[addr & 0x3FF] : 0;
        default: return attr ? uint8_t(s_.fill_attr * 0x55) : s_.fill_tile;
        }
    }

    uint32_t chr_offset(uint16_t addr, bool use_b) const {
        const uint16_t a = addr & 0x1FFF;
        if (!use_b) {
            switch (s_.chr_mode) {
            case 0: return s_.chr_a[7] * 8192u + a;
            case 1: return s_.chr_a[(a >> 12) * 4 + 3] * 4096u + (a & 0xFFF);
            case 2: return s_.chr_a[(a >> 11) * 2 + 1] * 2048u + (a & 0x7FF);
            default: return s_.chr_a[a >> 10] * 1024u + (a & 0x3FF);
            }
        }
        switch (s_.chr_mode) {
        case 0: return s_.chr_b[3] * 8192u + a;
        case 1: return s_.chr_b[3] * 4096u + (a & 0xFFF);
        case 2: return s_.chr_b[((a >> 11) & 1) * 2 + 1] * 2048u + (a & 0x7FF);
        default: return s_.chr_b[(a >> 10) & 3] * 1024u + (a & 0x3FF);
        }
    }

    // Mapeia um pedaco de 8 KB: banco em unidades de 8 KB da ROM ou da RAM.
    void map8(int slot, bool rom, uint32_t bank) {
        const uint32_t count = uint32_t((rom ? prg_rom_.size() : prg_ram_.size()) / 8192);
        prg_is_ram_[slot] = rom ? 0 : 1;
        prg_off_[slot] = count ? (bank % count) * 8192u : 0;
    }

    void update_prg() {
        map8(0, false, s_.prg[0] & 7u);  // $6000: sempre RAM
        // reg: bit 7 = ROM; num banco de 16/32 KB os bits baixos vem do endereco.
        auto unit = [&](int slot, uint8_t reg, uint32_t size8, uint32_t part, bool force_rom) {
            const bool rom = force_rom || (reg & 0x80);
            const uint32_t base = rom ? (reg & 0x7Fu) : (reg & 0x07u);
            map8(slot, rom, (base & ~(size8 - 1)) + part);
        };
        const uint8_t* r = s_.prg;  // r[1]=$5114 ... r[4]=$5117
        switch (s_.prg_mode) {
        case 0:
            for (uint32_t i = 0; i < 4; ++i) unit(1 + int(i), r[4], 4, i, true);
            break;
        case 1:
            unit(1, r[2], 2, 0, false);
            unit(2, r[2], 2, 1, false);
            unit(3, r[4], 2, 0, true);
            unit(4, r[4], 2, 1, true);
            break;
        case 2:
            unit(1, r[2], 2, 0, false);
            unit(2, r[2], 2, 1, false);
            unit(3, r[3], 1, 0, false);
            unit(4, r[4], 1, 0, true);
            break;
        default:
            unit(1, r[1], 1, 0, false);
            unit(2, r[2], 1, 0, false);
            unit(3, r[3], 1, 0, false);
            unit(4, r[4], 1, 0, true);
            break;
        }
    }

    // Derivados do estado (recalculados em update_prg); fora da serializacao.
    uint32_t prg_off_[5] = {};
    uint8_t prg_is_ram_[5] = {};
};

} // namespace

std::unique_ptr<Mapper> create_mmc5(const CartInfo& info, std::span<const uint8_t> prg, std::span<const uint8_t> chr) {
    return std::make_unique<Mmc5>(info, prg, chr);
}

} // namespace playtendo::vega
