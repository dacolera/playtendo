// Vega: mappers. Cada um descreve so o que muda em relacao a base.
// Estado proprio de cada mapper fica numa struct POD (serializada com memcpy).
#include <cstring>

#include "mapper_util.hpp"

namespace playtendo::vega {
namespace {

// ---------------------------------------------------------------- 0: NROM
class Nrom final : public Mapper {
public:
    using Mapper::Mapper;
};

// ---------------------------------------------------------------- 99: Vs. System
// OUT2 ($4016 bit 2) escolhe o banco de 8 KB da CHR e, nas placas com 40 KB de
// PRG (Vs. Gumshoe), o de $8000-$9FFF; $A000-$FFFF fica fixo.
struct Vs99State {
    uint8_t out = 0;
    uint8_t pad_[3] = {};
};
class Vs99 final : public MapperWith<Vs99State> {
public:
    Vs99(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void out_latch(uint8_t v) override {
        s_.out = v;
        update();
    }

private:
    void update() {
        const int sel = (s_.out >> 2) & 1;
        set_prg8(0, sel && info_.prg_rom_size > 0x8000 ? 4 : 0);
        for (int i = 1; i < 4; ++i) set_prg8(i, i);
        set_chr8(sel);
    }
};

// ---------------------------------------------------------------- 1: MMC1 (SxROM)
struct Mmc1State {
    uint8_t shift = 0x10, control = 0x0C, chr0 = 0, chr1 = 0, prg = 0;
    uint8_t nwc_stage = 0, irq_flag = 0;  // 105: inicializacao do timer e IRQ
    uint8_t pad_[1] = {};
    uint32_t counter = 0, pad2_ = 0;      // 105: contador de 30 bits
    uint64_t cycle = 0, last_write = ~0ull;
};
class Mmc1 final : public MapperWith<Mmc1State> {
public:
    Mmc1(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) { update(); }
    void reset(bool) override {
        s_.shift = 0x10;
        s_.control |= 0x0C;
        s_.nwc_stage = 0;  // 105: o primeiro bloco de 32 KB volta ate religar o timer
        update();
    }
    void cpu_cycle() override {
        s_.cycle++;
        // 105 (NES-EVENT): com I = 0 o contador sobe a cada ciclo e a IRQ fica
        // ativa quando chega a 1D CBA0 0000... (chaves DIP em 0: $20000000).
        if (info_.mapper == 105 && s_.nwc_stage == 2 && !(s_.chr0 & 0x10)) {
            if (++s_.counter >= kNwcTarget) s_.irq_flag = 1;
        }
    }
    bool irq() const override { return s_.irq_flag; }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) {
            Mapper::cpu_write(addr, v);
            return;
        }
        // Escritas em ciclos consecutivos (instrucoes RMW) sao ignoradas.
        const bool consecutive = s_.last_write + 1 == s_.cycle;
        s_.last_write = s_.cycle;
        if (consecutive) return;
        if (v & 0x80) {
            s_.shift = 0x10;
            s_.control |= 0x0C;
            update();
            return;
        }
        const bool full = s_.shift & 1;
        s_.shift = uint8_t((s_.shift >> 1) | ((v & 1) << 4));
        if (!full) return;
        const uint8_t value = s_.shift;
        s_.shift = 0x10;
        switch ((addr >> 13) & 3) {
        case 0: s_.control = value; break;
        case 1:
            s_.chr0 = value;
            if (info_.mapper == 105) {
                // Timer: escrever I = 0 e depois I = 1 tira o cartucho do
                // bloco inicial; I = 1 zera o contador e reconhece a IRQ.
                if (value & 0x10) {
                    if (s_.nwc_stage == 1) s_.nwc_stage = 2;
                    s_.counter = 0;
                    s_.irq_flag = 0;
                } else if (s_.nwc_stage == 0) {
                    s_.nwc_stage = 1;
                }
            }
            break;
        case 2: s_.chr1 = value; break;
        case 3: s_.prg = value; break;
        }
        update();
    }

private:
    void update() {
        static constexpr Mirroring kMir[4] = {Mirroring::SingleA, Mirroring::SingleB, Mirroring::Vertical,
                                              Mirroring::Horizontal};
        set_mirroring(kMir[s_.control & 3]);
        if (info_.mapper == 105) return update_nwc();
        // SUROM/SXROM: bit 4 do registro de CHR escolhe a metade de 256 KB da PRG.
        const int outer = (prg_rom_.size() > 262144) ? (s_.chr0 & 0x10) : 0;
        const int bank = (s_.prg & 0x0F) | outer;
        switch ((s_.control >> 2) & 3) {
        case 0:
        case 1: set_prg32(bank >> 1); break;
        case 2: set_prg16(0, outer); set_prg16(1, bank); break;
        case 3: set_prg16(0, bank); set_prg16(1, (outer | 0x0F)); break;
        }
        if (s_.control & 0x10) {
            set_chr4(0, s_.chr0);
            set_chr4(1, s_.chr1);
        } else {
            set_chr8(s_.chr0 >> 1);
        }
        // Bit 4 da PRG desliga a RAM so no MMC1B. O MMC1A (placas antigas, muitos
        // jogos japoneses de 1987-88) nao tem esse bit e alguns jogos o deixam
        // ligado. Sem tabela de revisao, so placas com bateria (onde o bit
        // protege o save) respeitam o desligamento.
        base_.prg_ram_enabled = info_.battery ? !(s_.prg & 0x10) : 1;
    }
    // 105: dois chips de 128 KB. O = 0 escolhe 32 KB do primeiro pelo $A000;
    // O = 1 usa o MMC1 normal no segundo. CHR RAM de 8 KB sem banco.
    static constexpr uint32_t kNwcTarget = 0x20000000;
    void update_nwc() {
        set_chr8(0);
        base_.prg_ram_enabled = !(s_.prg & 0x10);
        if (s_.nwc_stage < 2) return set_prg32(0);
        if (!(s_.chr0 & 0x08)) return set_prg32((s_.chr0 >> 1) & 3);
        const int bank = 8 | (s_.prg & 7);
        switch ((s_.control >> 2) & 3) {
        case 0: case 1: set_prg32(bank >> 1); break;
        case 2: set_prg16(0, 8); set_prg16(1, bank); break;
        case 3: set_prg16(0, bank); set_prg16(1, 15); break;
        }
    }
};

// ---------------------------------------------------------------- 2: UxROM
class Uxrom final : public Mapper {
public:
    Uxrom(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_prg16(0, 0);
        set_prg16(1, -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x8000) set_prg16(0, v);
        else Mapper::cpu_write(addr, v);
    }
};

// ---------------------------------------------------------------- 3: CNROM
class Cnrom final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x8000) set_chr8(v);
        else Mapper::cpu_write(addr, v);
    }
};

// ---------------------------------------------------------------- 4: MMC3 (TxROM)
// Variantes na mesma classe: 118 TxSROM (A10 da nametable vem do bit 7 do
// banco de CHR), 119 TQROM (bit 6 do banco escolhe 8 KB de CHR RAM extra) e
// 47 (multicart da Nintendo com bloco externo de 128 KB em $6000).
struct Mmc3State {
    uint8_t select = 0, regs[8] = {0, 2, 4, 5, 6, 7, 0, 1};
    uint8_t mirroring = 0, ram_protect = 0x80;
    uint8_t irq_latch = 0, irq_counter = 0, irq_reload = 0, irq_enabled = 0, irq_flag = 0;
    uint8_t a12 = 0;
    uint8_t outer = 0;  // 47: bloco de 128 KB; 37: registro Q de 3 bits
    uint8_t ex[3] = {};  // 114, 115, 123, 187, 189, 215, 262: registros extras da placa
    uint8_t pad_[3] = {};
    uint64_t cycle = 0, a12_low_since = 0;
};
class Mmc3 final : public MapperWith<Mmc3State> {
public:
    Mmc3(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        if (info_.mapper == 119 || info_.mapper == 262) chr_ram_.assign(8192, 0);
        if (info_.mapper == 215) s_.ex[1] = 0x0F;
        if (info_.mapper == 74 || info_.mapper == 194) chr_ram_.assign(2048, 0);
        if (info_.mapper == 192) chr_ram_.assign(4096, 0);
        update();
    }
    void cpu_cycle() override { s_.cycle++; }
    bool irq() const override { return s_.irq_flag; }
    // MMC6 (StarTropics): 1 KB de RAM interna espelhada em $7000-$7FFF, em
    // duas metades de 512 bytes com leitura e escrita habilitadas em $A001
    // (bits 5/4 a de baixo, 7/6 a de cima), tudo sob o bit 5 de $8000.
    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override {
        // 262: $4100 le o jumper do titulo (0 = Street Heroes).
        if (info_.mapper == 262 && (addr & 0xC100) == 0x4100) return uint8_t(open_bus & 0x7F);
        // 187: a protecao em $5000-$5FFF so confere o bit 7 em 1.
        if (info_.mapper == 187 && addr >= 0x5000 && addr < 0x6000) return uint8_t(open_bus | 0x80);
        // 115: $6002 le os jumpers (todos abertos).
        if (info_.mapper == 115 && addr >= 0x6000 && addr < 0x8000) {
            if ((addr & 0xE003) == 0x6002) return uint8_t(open_bus & 0xF8);
            return open_bus;
        }
        if (!mmc6() || addr >= 0x8000 || addr < 0x6000) return Mapper::cpu_read(addr, open_bus);
        if (addr < 0x7000 || !(s_.select & 0x20) || prg_ram_.empty()) return open_bus;
        const bool hi = addr & 0x200;
        const bool rd_lo = s_.ram_protect & 0x20, rd_hi = s_.ram_protect & 0x80;
        if (!rd_lo && !rd_hi) return open_bus;
        if (hi ? !rd_hi : !rd_lo) return 0;  // so a outra metade le: esta devolve 0
        return prg_ram_[addr & 0x3FF & (prg_ram_.size() - 1)];
    }
    uint8_t peek(uint16_t addr) override { return cpu_read(addr, 0); }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (mmc6() && addr >= 0x6000 && addr < 0x8000) {
            if (addr < 0x7000 || !(s_.select & 0x20) || prg_ram_.empty()) return;
            const bool hi = addr & 0x200;
            const bool rd = s_.ram_protect & (hi ? 0x80 : 0x20), wr = s_.ram_protect & (hi ? 0x40 : 0x10);
            if (rd && wr) prg_ram_[addr & 0x3FF & (prg_ram_.size() - 1)] = v;
            return;
        }
        // 250 (Nitra): A10 faz o papel de A0 e o dado e o byte baixo do endereco.
        if (info_.mapper == 250 && addr >= 0x8000) {
            v = uint8_t(addr & 0xFF);
            addr = uint16_t((addr & 0xE000) | ((addr >> 10) & 1));
        }
        if (board_regs(addr, v)) return;
        // 263 (KOF97): A12 faz o papel de A0 e os bits do dado vem trocados.
        if (info_.mapper == 263 && addr >= 0x8000) {
            addr = uint16_t((addr & 0xE000) | ((addr >> 12) & 1));
            v = uint8_t((v & 0xD8) | ((v & 0x20) >> 4) | ((v & 4) << 3) | ((v & 2) >> 1) | ((v & 1) << 2));
        }
        // 123: indices do $8000 embaralhados como no 114.
        if (info_.mapper == 123 && (addr & 0xE001) == 0x8000) {
            static constexpr uint8_t kIdx[8] = {0, 3, 1, 5, 6, 7, 2, 4};
            v = uint8_t((v & 0xC0) | kIdx[v & 7]);
        }
        // 215: oito padroes de embaralhamento de endereco e de indice ($5007).
        if (info_.mapper == 215 && addr >= 0x8000) {
            static constexpr uint16_t kAddr[3][8] = {
                {0xA001, 0xA000, 0x8000, 0xC000, 0x8001, 0xC001, 0xE000, 0xE001},   // modo 1
                {0xC001, 0x8000, 0x8001, 0xA000, 0xA001, 0xE001, 0xE000, 0xC000},   // modo 3
                {0xA001, 0x8001, 0x8000, 0xC000, 0xA000, 0xC001, 0xE000, 0xE001}};  // modo 4
            static constexpr uint8_t kIdx[5][8] = {{0, 1, 2, 3, 4, 5, 6, 7},
                                                   {0, 2, 6, 1, 7, 3, 4, 5},
                                                   {0, 5, 4, 1, 7, 2, 6, 3},
                                                   {0, 6, 3, 7, 5, 2, 4, 1},
                                                   {0, 2, 5, 3, 6, 1, 7, 4}};
            const int mode = s_.ex[2] & 7;
            const int a = ((addr >> 12) & 6) | (addr & 1);
            if (mode == 1) addr = kAddr[0][a];
            else if (mode == 3) addr = kAddr[1][a];
            else if (mode == 4) addr = kAddr[2][a];
            else addr = uint16_t(addr & 0xE001);
            if (addr == 0x8000 && mode >= 1 && mode <= 4) v = uint8_t((v & 0xC0) | kIdx[mode][v & 7]);
        }
        // 114: enderecos e indices de registro embaralhados.
        if (info_.mapper == 114 || info_.mapper == 182) {
            if (addr >= 0x8000) {
                static constexpr uint16_t kAddr[2][8] = {
                    {0xA001, 0xA000, 0x8000, 0xC000, 0x8001, 0xC001, 0xE000, 0xE001},
                    {0xA001, 0x8001, 0x8000, 0xC001, 0xA000, 0xC000, 0xE000, 0xE001}};
                static constexpr uint8_t kIndex[2][8] = {{0, 3, 1, 5, 6, 7, 2, 4}, {0, 2, 5, 3, 6, 1, 7, 4}};
                const int sub = info_.submapper == 1 ? 1 : 0;
                addr = kAddr[sub][((addr >> 12) & 6) | (addr & 1)];
                if (addr == 0x8000) v = uint8_t((v & 0xC0) | kIndex[sub][v & 7]);
            }
        }
        // MMC6: $A001 so aceita escrita com a RAM ligada em $8000.
        if (mmc6() && (addr & 0xE001) == 0xA001 && !(s_.select & 0x20)) return;
        if (addr < 0x8000) {
            if ((info_.mapper == 47 || info_.mapper == 37) && addr >= 0x6000 && base_.prg_ram_enabled &&
                base_.prg_ram_writable) {
                s_.outer = info_.mapper == 47 ? (v & 1) : (v & 7);
                update();
                return;
            }
            Mapper::cpu_write(addr, v);
            return;
        }
        const bool odd = addr & 1;
        switch ((addr >> 13) & 3) {
        case 0:
            if (odd) s_.regs[s_.select & 7] = v;
            else s_.select = v;
            break;
        case 1:
            if (odd) s_.ram_protect = v;
            else s_.mirroring = v & 1;
            break;
        case 2:
            if (odd) { s_.irq_counter = 0; s_.irq_reload = 1; }
            else s_.irq_latch = v;
            break;
        case 3:
            if (odd) s_.irq_enabled = 1;
            else { s_.irq_enabled = 0; s_.irq_flag = 0; }
            break;
        }
        update();
    }
    uint8_t ppu_read(uint16_t addr) override {
        watch_a12(addr);
        if (addr < 0x2000 && ram_slot_[addr >> 10] >= 0) return chr_ram_[ram_slot_[addr >> 10] * 1024 + (addr & 0x3FF)];
        return Mapper::ppu_read(addr);
    }
    void ppu_write(uint16_t addr, uint8_t v) override {
        watch_a12(addr);
        if (addr < 0x2000 && ram_slot_[addr >> 10] >= 0) {
            chr_ram_[ram_slot_[addr >> 10] * 1024 + (addr & 0x3FF)] = v;
            return;
        }
        Mapper::ppu_write(addr, v);
    }
    void ppu_addr(uint16_t addr) override { watch_a12(addr); }
    bool mmc6() const { return info_.mapper == 4 && info_.submapper == 1; }
    bool t9552_on() const { return info_.mapper == 249 || (info_.mapper == 4 && info_.submapper == 5); }

    // Registros extras das placas derivadas do MMC3. Devolve true se a
    // escrita foi consumida.
    bool board_regs(uint16_t addr, uint8_t v) {
        switch (info_.mapper) {
        case 114: case 182:
            if (addr < 0x6000 || addr >= 0x8000) return false;
            s_.ex[addr & 1] = v;
            break;
        case 115:
            if (addr < 0x6000 || addr >= 0x8000) return false;
            if ((addr & 3) < 2) s_.ex[addr & 1] = v;
            break;
        case 187:
            if ((addr & 0xF001) != 0x5000) return false;
            s_.ex[0] = v;
            break;
        case 123:
            if ((addr & 0xF800) != 0x5800) return false;
            s_.ex[0] = v;
            break;
        case 215:
            if ((addr & 0xF000) != 0x5000) return false;
            if ((addr & 7) == 0) s_.ex[0] = v;
            else if ((addr & 7) == 1) s_.ex[1] = v;
            else if ((addr & 7) == 7) s_.ex[2] = v;
            break;
        case 262:
            if ((addr & 0xC100) != 0x4100 || addr >= 0x6000) return false;
            s_.ex[0] = v;
            break;
        case 249:
            if ((addr & 0xF000) != 0x5000) return false;
            s_.ex[0] = v;
            break;
        case 189:
            if (addr < 0x4100 || addr >= 0x8000) return false;
            s_.ex[0] = uint8_t((v | (v >> 4)) & 0x0F);
            break;
        default: return false;
        }
        update();
        return true;
    }
    // Sobrepoe o PRG do MMC3 com NROM-128/256 quando a placa manda.
    void board_prg() {
        int bank16 = -1;
        bool nrom256 = false;
        switch (info_.mapper) {
        case 114: case 182:
            if (!(s_.ex[0] & 0x80)) return;
            bank16 = s_.ex[0] & 0x0F;
            nrom256 = s_.ex[0] & 0x20;
            break;
        case 115:
            if (!(s_.ex[0] & 0x80)) return;
            bank16 = (s_.ex[0] & 0x0F) | ((s_.ex[0] & 0x40) >> 2);
            nrom256 = s_.ex[0] & 0x20;
            break;
        case 187:
            if (!(s_.ex[0] & 0x80)) return;
            bank16 = (s_.ex[0] >> 1) & 0x0F;
            nrom256 = s_.ex[0] & 0x20;
            break;
        case 189:
            set_prg32(s_.ex[0] & 7);
            return;
        case 123: {
            const uint8_t e = s_.ex[0];
            if (!(e & 0x40)) return;
            bank16 = (e & 1) | ((e & 0x10) >> 3) | (e & 4) | ((e & 0x20) >> 2);  // .M31 .2S0
            nrom256 = e & 2;
            break;
        }
        case 215: {
            const uint8_t e = s_.ex[0], o = s_.ex[1];
            if (!(e & 0x80)) return;
            bank16 = (e & 0x40) ? ((e & 7) | ((o & 0x10) >> 1) | ((o & 3) << 4)) : ((e & 0x0F) | ((o & 3) << 4));
            nrom256 = e & 0x20;
            break;
        }
        default: return;
        }
        if (nrom256) {
            set_prg16(0, bank16 & ~1);
            set_prg16(1, bank16 | 1);
        } else {
            set_prg16(0, bank16);
            set_prg16(1, bank16);
        }
    }

protected:
    size_t extra_size() const override { return sizeof(Mmc3State) + chr_ram_.size(); }
    void save_extra(uint8_t* out) const override {
        MapperWith::save_extra(out);
        if (!chr_ram_.empty()) std::memcpy(out + sizeof(Mmc3State), chr_ram_.data(), chr_ram_.size());
    }
    void load_extra(const uint8_t* in) override {
        MapperWith::load_extra(in);
        if (!chr_ram_.empty()) std::memcpy(chr_ram_.data(), in + sizeof(Mmc3State), chr_ram_.size());
        update();
    }

private:
    std::vector<uint8_t> chr_ram_;  // 119: 8 KB extra
    int8_t ram_slot_[8] = {-1, -1, -1, -1, -1, -1, -1, -1};

    void watch_a12(uint16_t addr) {
        const uint8_t a12 = (addr & 0x1000) ? 1 : 0;
        if (a12 && !s_.a12) {
            // Borda de subida conta so se A12 ficou baixo por alguns ciclos de M2.
            if (s_.cycle - s_.a12_low_since >= 4) clock_irq();
        } else if (!a12 && s_.a12) {
            s_.a12_low_since = s_.cycle;
        }
        s_.a12 = a12;
    }
    void clock_irq() {
        if (s_.irq_counter == 0 || s_.irq_reload) {
            s_.irq_counter = s_.irq_latch;
            s_.irq_reload = 0;
        } else {
            s_.irq_counter--;
        }
        // 114 tem a IRQ do MMC3A: latch 0 nao dispara.
        const bool mmc3a = info_.mapper == 114 || info_.mapper == 182;
        if (s_.irq_counter == 0 && s_.irq_enabled && !(mmc3a && s_.irq_latch == 0)) s_.irq_flag = 1;
    }
    // 249 e 4.5 (Waixing T9552): $5000 escolhe como as saidas de endereco do
    // MMC3 chegam a ROM (tabelas da pagina T9552 da NESdev; linha i = linha
    // A(base+i) da ROM, valor = saida do MMC3 que a alimenta). O arquivo do
    // 249 guarda os bancos na ordem vista com o padrao 0; o do 4.5, com o 2.
    int t9552(int bank, bool chr) const {
        static constexpr uint8_t kPrg[4][4] = {{16, 17, 15, 14}, {17, 16, 14, 15}, {14, 15, 16, 17}, {15, 14, 17, 16}};
        static constexpr uint8_t kChr[8][6] = {{15, 12, 16, 17, 14, 13}, {14, 15, 13, 12, 17, 16},
                                               {12, 13, 14, 15, 16, 17}, {16, 14, 12, 13, 17, 15},
                                               {15, 13, 17, 16, 12, 14}, {14, 12, 15, 16, 17, 13},
                                               {13, 16, 14, 15, 12, 17}, {12, 15, 16, 17, 13, 14}};
        const int stored = info_.mapper == 249 ? 0 : 2;
        // Banco de 8 KB: bit k = A(13+k); banco de 1 KB: bit k = A(10+k).
        const int lsb = chr ? 10 : 13, base = chr ? 12 : 14, n = chr ? 6 : 4;
        const uint8_t* cur = chr ? kChr[s_.ex[0] & 7] : kPrg[s_.ex[0] & 3];
        const uint8_t* st = chr ? kChr[stored] : kPrg[stored];
        const int field = ((1 << n) - 1) << (base - lsb);
        int rom = 0, file = bank & ~field;
        for (int i = 0; i < n; ++i)
            if (bank & (1 << (cur[i] - lsb))) rom |= 1 << (base + i - lsb);
        for (int i = 0; i < n; ++i)
            if (rom & (1 << (base + i - lsb))) file |= 1 << (st[i] - lsb);
        return file;
    }
    void update() {
        if (info_.mapper == 262) set_mirroring(Mirroring::FourScreen);  // 4 KB de VRAM na placa
        else if (info_.mirroring != Mirroring::FourScreen)
            set_mirroring(s_.mirroring ? Mirroring::Horizontal : Mirroring::Vertical);
        base_.prg_ram_enabled = (s_.ram_protect & 0x80) != 0;  // MMC6 usa cpu_read/cpu_write proprios
        base_.prg_ram_writable = !(s_.ram_protect & 0x40);
        // Bloco externo de PRG: 47 (128 KB via $6000), 245 (256 KB pelo bit 1 de R0).
        const bool m47 = info_.mapper == 47;
        int prg_mask = 0xFF, prg_or = 0, last = -1, second = -2;
        if (m47) prg_mask = 0x0F, prg_or = s_.outer << 4;
        if (info_.mapper == 245) prg_mask = 0x1F, prg_or = (s_.regs[0] & 2) << 4;
        if (info_.mapper == 115) prg_mask = 0x1F, prg_or = (s_.ex[0] & 0x40) >> 1;
        // 215: bloco de 256 KB (PP) ou de 128 KB (com p) quando $5000 bit 6.
        if (info_.mapper == 215) {
            if (s_.ex[0] & 0x40) prg_mask = 0x0F, prg_or = ((s_.ex[1] & 0x10)) | ((s_.ex[1] & 3) << 5);
            else prg_mask = 0x1F, prg_or = (s_.ex[1] & 3) << 5;
        }
        // 37 (ZZ): Q2 escolhe a metade alta (128 KB); com Q2 = 0 o bloco e de
        // 64 KB e A16 vem de Q0 & Q1.
        if (info_.mapper == 37) {
            if (s_.outer & 4) prg_mask = 0x0F, prg_or = 0x10;
            else prg_mask = 0x07, prg_or = ((s_.outer & 3) == 3) ? 0x08 : 0;
        }
        if (prg_mask != 0xFF) last = prg_or | (prg_mask & 0xFF), second = prg_or | (prg_mask - 1);
        if (s_.select & 0x40) {
            set_prg8(0, second);
            set_prg8(2, (s_.regs[6] & prg_mask) | prg_or);
        } else {
            set_prg8(0, (s_.regs[6] & prg_mask) | prg_or);
            set_prg8(2, second);
        }
        set_prg8(1, (s_.regs[7] & prg_mask) | prg_or);
        set_prg8(3, last);
        if (t9552_on()) {
            const int n = int(prg_rom_.size() / 0x2000);
            for (int w = 0; w < 4; ++w) {
                int b = w == 0 ? ((s_.select & 0x40) ? n - 2 : s_.regs[6]) : w == 1 ? s_.regs[7]
                      : w == 2 ? ((s_.select & 0x40) ? s_.regs[6] : n - 2) : n - 1;
                set_prg8(w, t9552(b & (n - 1), false));
            }
        }
        // Banco de 1 KB em cada janela de $0000-$1FFF.
        const int inv = (s_.select & 0x80) ? 4 : 0;
        int bank[8];
        bank[0 ^ inv] = s_.regs[0] & 0xFE;
        bank[1 ^ inv] = s_.regs[0] | 0x01;
        bank[2 ^ inv] = s_.regs[1] & 0xFE;
        bank[3 ^ inv] = s_.regs[1] | 0x01;
        for (int i = 0; i < 4; ++i) bank[(4 + i) ^ inv] = s_.regs[2 + i];
        for (int slot = 0; slot < 8; ++slot) {
            int b = bank[slot];
            if (info_.mapper == 119 && (b & 0x40)) {
                ram_slot_[slot] = int8_t(b & 7);
                continue;
            }
            // 74 (Waixing): os bancos 8 e 9 sao 2 KB de CHR RAM na placa.
            // Waixing: bancos 8-9 (74), 8-11 (192) ou 0-1 (194) sao CHR RAM.
            if ((info_.mapper == 74 && (b == 8 || b == 9)) || (info_.mapper == 192 && b >= 8 && b <= 11) ||
                (info_.mapper == 194 && b <= 1)) {
                ram_slot_[slot] = int8_t(b & (info_.mapper == 192 ? 3 : 1));
                continue;
            }
            ram_slot_[slot] = -1;
            if (m47) b = (b & 0x7F) | (s_.outer << 7);
            if (info_.mapper == 37) b = (b & 0x7F) | ((s_.outer & 4) << 5);
            if (info_.mapper == 114 || info_.mapper == 182 || info_.mapper == 115) b = (b & 0xFF) | ((s_.ex[1] & 1) << 8);
            if (info_.mapper == 187 && slot >= 4) b = (b & 0xFF) | 0x100;  // CHR A18 = PPU A12
            if (info_.mapper == 215) {
                const uint8_t o = s_.ex[1];
                b = (s_.ex[0] & 0x40) ? ((b & 0x7F) | ((o & 0x20) << 2) | ((o & 0x0C) << 6))
                                      : ((b & 0xFF) | ((o & 0x0C) << 6));
            }
            if (info_.mapper == 262) {
                if (s_.ex[0] & 0x40) {  // CHR RAM de 8 KB sem banco
                    ram_slot_[slot] = int8_t(slot);
                    continue;
                }
                static constexpr int kBit[8] = {3, 3, 2, 2, 0, 0, 1, 1};
                b = (b & 0xFF) | (((s_.ex[0] >> kBit[slot]) & 1) << 8);
            }
            if (t9552_on() && !chr_is_ram_) b = t9552(b, true);
            set_chr1(slot, b);
        }
        // TxSROM: cada nametable usa o bit 7 do banco da janela correspondente
        // em $0000-$0FFF.
        if (info_.mapper == 118)
            for (int n = 0; n < 4; ++n) base_.nt_page[n] = uint16_t((bank[n] >> 7) & 1);
        board_prg();
    }
};

// ---------------------------------------------------------------- 7: AxROM
class Axrom final : public Mapper {
public:
    Axrom(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_mirroring(Mirroring::SingleA);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg32(v & 0x0F);
        set_mirroring((v & 0x10) ? Mirroring::SingleB : Mirroring::SingleA);
    }
};

// ---------------------------------------------------------------- 9 e 10: MMC2 / MMC4
struct Mmc24State {
    uint8_t chr[4] = {};  // 0: $0000 FD, 1: $0000 FE, 2: $1000 FD, 3: $1000 FE
    uint8_t latch0 = 1, latch1 = 1;
    uint8_t pad_[2] = {};
};
class Mmc24 final : public MapperWith<Mmc24State> {
public:
    Mmc24(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c, bool mmc4)
        : MapperWith(i, p, c), mmc4_(mmc4) {
        if (mmc4_) { set_prg16(0, 0); set_prg16(1, -1); }
        else { set_prg8(0, 0); set_prg8(1, -3); set_prg8(2, -2); set_prg8(3, -1); }
        update_chr();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0xA000) return Mapper::cpu_write(addr, v);
        switch (addr >> 12) {
        case 0xA:
            if (mmc4_) set_prg16(0, v & 0x0F);
            else set_prg8(0, v & 0x0F);
            break;
        case 0xB: s_.chr[0] = v & 0x1F; break;
        case 0xC: s_.chr[1] = v & 0x1F; break;
        case 0xD: s_.chr[2] = v & 0x1F; break;
        case 0xE: s_.chr[3] = v & 0x1F; break;
        case 0xF: set_mirroring((v & 1) ? Mirroring::Horizontal : Mirroring::Vertical); break;
        }
        update_chr();
    }
    uint8_t ppu_read(uint16_t addr) override {
        const uint8_t v = Mapper::ppu_read(addr);
        // A troca acontece depois da busca que tocou o endereco gatilho.
        if (mmc4_ ? (addr >= 0x0FD8 && addr <= 0x0FDF) : addr == 0x0FD8) { s_.latch0 = 0; update_chr(); }
        else if (mmc4_ ? (addr >= 0x0FE8 && addr <= 0x0FEF) : addr == 0x0FE8) { s_.latch0 = 1; update_chr(); }
        else if (addr >= 0x1FD8 && addr <= 0x1FDF) { s_.latch1 = 0; update_chr(); }
        else if (addr >= 0x1FE8 && addr <= 0x1FEF) { s_.latch1 = 1; update_chr(); }
        return v;
    }

private:
    void update_chr() {
        set_chr4(0, s_.chr[s_.latch0]);
        set_chr4(1, s_.chr[2 + s_.latch1]);
    }
    bool mmc4_;
};

// ---------------------------------------------------------------- 11: Color Dreams
class ColorDreams final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg32(v & 3);
        set_chr8(v >> 4);
    }
};

// ---------------------------------------------------------------- 34: BNROM
class Bnrom final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg32(v);
    }
};

// ---------------------------------------------------------------- 66: GxROM
class Gxrom final : public Mapper {
public:
    using Mapper::Mapper;
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        set_prg32((v >> 4) & 3);
        set_chr8(v & 3);
    }
};

// ---------------------------------------------------------------- 71: Camerica
class Camerica final : public Mapper {
public:
    Camerica(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : Mapper(i, p, c) {
        set_prg16(0, 0);
        set_prg16(1, -1);
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0xC000) set_prg16(0, v);
        else if (addr >= 0x9000 && addr < 0xA000) // Fire Hawk: tela unica
            set_mirroring((v & 0x10) ? Mirroring::SingleB : Mirroring::SingleA);
    }
};

} // namespace

// ---------------------------------------------------------------- 28: Action 53
// Multicart de homebrew (NESdev, "Action 53 mapper"). $5000-$5FFF escolhe o
// registrador (bits 7 e 0), $8000-$FFFF grava nele, sem conflito de barramento.
// $00: banco da CHR RAM (bits 1-0) e bit 4 = bit 0 do espelhamento de uma tela;
// $01: banco interno de PRG (bits 3-0), bit 4 idem; $80: espelhamento (1-0),
// modo de PRG (3-2) e tamanho do banco externo (5-4); $81: banco externo.
struct Action53State {
    uint8_t sel = 0, chr = 0, inner = 0, mode = 0, outer = 0xFF;
    uint8_t pad_[3] = {};
};
class Action53 final : public MapperWith<Action53State> {
public:
    Action53(const CartInfo& i, std::span<const uint8_t> p, std::span<const uint8_t> c) : MapperWith(i, p, c) {
        // A placa tem 32 KB de CHR RAM.
        if (chr_is_ram_ && chr_.size() < 32768) chr_.assign(32768, 0);
        // Ao ligar os ultimos 16 KB ficam em $C000; o resto nao e definido.
        update();
    }
    void cpu_write(uint16_t addr, uint8_t v) override {
        if (addr >= 0x5000 && addr < 0x6000) {
            s_.sel = v & 0x81;
            return;
        }
        if (addr < 0x8000) return Mapper::cpu_write(addr, v);
        switch (s_.sel) {
        case 0x00:
            s_.chr = v & 3;
            if (!(s_.mode & 2)) s_.mode = uint8_t((s_.mode & ~1) | ((v >> 4) & 1));
            break;
        case 0x01:
            s_.inner = v & 0x0F;
            if (!(s_.mode & 2)) s_.mode = uint8_t((s_.mode & ~1) | ((v >> 4) & 1));
            break;
        case 0x80: s_.mode = v & 0x3F; break;
        case 0x81: s_.outer = v; break;
        }
        update();
    }

private:
    int bank16(int a14) const {
        int mode = s_.mode >> 2;
        if (((mode ^ a14) & 3) == 2) mode = 0;  // banco fixo do modo UNROM: como NROM
        int cur = s_.inner;
        if (!(mode & 2)) cur = (cur << 1) | a14;  // modo de 32 KB
        const int mask = (2 << ((mode >> 2) & 3)) - 1;
        return (cur & mask) | ((s_.outer << 1) & ~mask);
    }
    void update() {
        set_prg16(0, bank16(0));
        set_prg16(1, bank16(1));
        set_chr8(s_.chr);
        static constexpr Mirroring kMir[4] = {Mirroring::SingleA, Mirroring::SingleB, Mirroring::Vertical,
                                              Mirroring::Horizontal};
        set_mirroring(kMir[s_.mode & 3]);
    }
};

std::unique_ptr<Mapper> create_mapper_for(const CartInfo& info, std::span<const uint8_t> prg,
                                          std::span<const uint8_t> chr) {
    if (info.mapper == 248) {  // numero errado dado a jogos da placa 115
        CartInfo fixed = info;
        fixed.mapper = 115;
        return create_mapper_for(fixed, prg, chr);
    }
    if (info.mapper == 151) {  // numero antigo do VRC1 nas placas Vs. System
        CartInfo fixed = info;
        fixed.mapper = 75;
        return create_mapper_for(fixed, prg, chr);
    }
    switch (info.mapper) {
    case 0: return std::make_unique<Nrom>(info, prg, chr);
    case 1: case 105: return std::make_unique<Mmc1>(info, prg, chr);
    case 2: return std::make_unique<Uxrom>(info, prg, chr);
    case 3: return std::make_unique<Cnrom>(info, prg, chr);
    case 4: case 37: case 47: case 74: case 250: case 114: case 115: case 182: case 187: case 189: case 123: case 215: case 262: case 263: case 118: case 119: case 245: case 192: case 194: case 249: return std::make_unique<Mmc3>(info, prg, chr);
    case 7: return std::make_unique<Axrom>(info, prg, chr);
    case 28: return std::make_unique<Action53>(info, prg, chr);
    case 9: return std::make_unique<Mmc24>(info, prg, chr, false);
    case 10: return std::make_unique<Mmc24>(info, prg, chr, true);
    case 11: return std::make_unique<ColorDreams>(info, prg, chr);
    case 34: return std::make_unique<Bnrom>(info, prg, chr);
    case 66: return std::make_unique<Gxrom>(info, prg, chr);
    case 71: return std::make_unique<Camerica>(info, prg, chr);
    case 99: return std::make_unique<Vs99>(info, prg, chr);
    default: return create_mapper_extra(info, prg, chr);
    }
}

} // namespace playtendo::vega
