#pragma once
// Vega: Famicom Disk System. Adaptador de RAM (RP2C33: 32 KB de PRG RAM em
// $6000-$DFFF, BIOS em $E000, 8 KB de CHR RAM, timer IRQ, porta serial do
// drive e o canal de som de wavetable) e o drive de Quick Disk.
//
// O disco e guardado como o fluxo fisico de cada lado: gap inicial de zeros
// terminado por um bit 1, blocos com o CRC no fim e gaps entre blocos. A
// imagem .fds (sem gaps nem CRC) e convertida na carga. O drive avanca um
// byte a cada 1792 ciclos do clock mestre (149 1/3 ciclos de CPU) com o
// motor ligado e a varredura ativa; o fim do lado manda a cabeca de volta.
//
// Referencia: paginas "Family Computer Disk System", "FDS disk format",
// "FDS file format" e "FDS audio" da NESdev.
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "cart.hpp"

namespace playtendo::vega {

// Canal de som do RP2C33 ($4040-$4097).
struct FdsAudio {
    uint8_t wave[64] = {};
    uint8_t mod_table[32] = {};
    uint32_t wave_acc = 0;     // 24 bits; endereco da onda = bits 23-18
    uint32_t mod_acc = 0;      // 18 bits; bits 13-17 indexam a tabela
    uint16_t pitch = 0, mod_freq = 0;
    uint8_t vol_ctrl = 0x80, mod_ctrl = 0x80;  // $4080 e $4084
    uint8_t vol_gain = 0, mod_gain = 0;
    uint8_t vol_out = 0;       // ganho travado no inicio do ciclo da onda
    uint8_t ctrl4083 = 0, ctrl4087 = 0x80, master = 0, env_speed = 0xE8;
    int8_t counter = 0;        // 7 bits com sinal ($4085)
    uint8_t enabled = 0;       // $4023 bit 1
    uint8_t div16 = 0;
    uint16_t vol_timer = 0, mod_timer = 0;
    uint8_t pad_[2] = {};
    double out = 0.0, lp = 0.0;

    void write(uint16_t addr, uint8_t v);
    uint8_t read(uint16_t addr, uint8_t open_bus) const;
    void set_enabled(bool on);
    void cpu_cycle();
    double output() const { return lp; }

private:
    uint32_t wave_pitch() const;
    void clock_envelopes();
    void step_units();
};

struct FdsState {
    // Timer IRQ
    uint16_t timer_reload = 0, timer_counter = 0;
    uint8_t timer_ctrl = 0, timer_irq = 0;
    // $4023, $4025, $4026
    uint8_t io_enable = 0, ctrl = 0x06, ext_out = 0x7F;
    // Porta serial
    uint8_t write_data = 0, read_data = 0, transfer_flag = 0, disk_irq = 0;
    uint8_t crc_fail = 0, in_block = 0, end_of_head = 0, crc_out = 0;
    uint16_t crc = 0;
    // Drive
    int8_t side = 0;           // lado inserido (-1 = sem disco)
    uint8_t ready = 0;         // 1 = cabeca pronta no inicio do lado
    uint8_t pad_[2] = {};
    uint32_t head = 0;         // posicao em bytes no fluxo do lado
    uint32_t byte_clock = 0;   // em terços de ciclo de CPU (1792 mestre = 448 tercos)
    uint32_t rewind = 0;       // ciclos ate a cabeca voltar ao inicio
    // Troca automatica (opcional): leituras de $4032 com o motor parado
    // dentro da janela atual e o tempo ate reinserir depois de ejetar.
    uint32_t auto_window = 0, auto_reinsert = 0;
    uint16_t auto_polls = 0;
    int8_t auto_next = -1;
    uint8_t pad2_ = 0;
    FdsAudio audio;
};

class FdsMapper final : public Mapper {
public:
    FdsMapper(const CartInfo& info, std::span<const uint8_t> bios, std::vector<std::vector<uint8_t>> sides);

    uint8_t cpu_read(uint16_t addr, uint8_t open_bus) override;
    void cpu_write(uint16_t addr, uint8_t value) override;
    uint8_t peek(uint16_t addr) override;
    void cpu_cycle() override;
    bool irq() const override { return s_.timer_irq || s_.disk_irq; }
    double audio_out() const override;
    void reset(bool hard) override;

    int side_count() const { return int(sides_.size()); }
    int side() const { return s_.side; }
    // -1 ejeta. O BIOS so ve o disco novo depois de um tempo sem disco.
    void insert(int side);
    void set_auto(bool on) { auto_ = on; }

protected:
    size_t extra_size() const override;
    void save_extra(uint8_t* out) const override;
    void load_extra(const uint8_t* in) override;

private:
    void step_drive();
    void update_mirroring();
    bool disk_enabled() const { return s_.io_enable & 1; }

    std::vector<std::vector<uint8_t>> sides_;  // fluxo fisico de cada lado
    bool auto_ = false;
    FdsState s_;
};

// Imagem .fds (com ou sem o header fwNES)?
bool is_fds_image(std::span<const uint8_t> data);
// Monta o mapper. Sem BIOS devolve nullptr.
std::unique_ptr<Mapper> create_fds(std::span<const uint8_t> image, std::span<const uint8_t> bios);
// Converte um lado de 65500 bytes no fluxo fisico (gaps + CRC).
std::vector<uint8_t> fds_side_stream(std::span<const uint8_t> side);
// CRC do RP2C33 (CRC-16/KERMIT) a partir do bit 1 que termina o gap.
uint16_t fds_crc(std::span<const uint8_t> bytes);

} // namespace playtendo::vega
