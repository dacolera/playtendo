#include "fds.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "expansion_audio.hpp"

namespace playtendo::vega {
namespace {

constexpr size_t kSideSize = 65500;
constexpr size_t kLeadGap = 28300 / 8;   // gap inicial tipico (bits / 8)
constexpr size_t kBlockGap = 976 / 8;    // gap tipico entre blocos
constexpr size_t kTail = 4096;           // zeros depois do ultimo bloco
// Um byte a cada 1792 ciclos do clock mestre = 149 1/3 ciclos de CPU.
// O relogio do drive conta em tercos de ciclo.
constexpr uint32_t kByteThirds = 448;
// Volta da cabeca ao inicio depois do fim do lado (~0,15 s).
constexpr uint32_t kRewindCycles = 270000;

uint16_t crc_step(uint16_t crc, uint8_t b) {
    crc ^= b;
    for (int i = 0; i < 8; ++i) crc = uint16_t((crc >> 1) ^ ((crc & 1) ? 0x8408 : 0));
    return crc;
}

const char kMagic[] = "*NINTENDO-HVC*";

bool side_has_magic(const uint8_t* p) { return p[0] == 1 && std::memcmp(p + 1, kMagic, 14) == 0; }

} // namespace

uint16_t fds_crc(std::span<const uint8_t> bytes) {
    uint16_t c = 0;
    for (uint8_t b : bytes) c = crc_step(c, b);
    return c;
}

std::vector<uint8_t> fds_side_stream(std::span<const uint8_t> side) {
    std::vector<uint8_t> out;
    out.reserve(side.size() + 8192 + kTail);
    size_t pos = 0;
    uint16_t next_size = 0;
    bool first = true;
    while (pos < side.size()) {
        const uint8_t code = side[pos];
        size_t len = 0;
        switch (code) {
        case 1: len = 56; break;
        case 2: len = 2; break;
        case 3: len = 16; break;
        case 4: len = size_t(1) + next_size; break;
        default: break;
        }
        if (!len || pos + len > side.size()) break;
        if (code == 3) next_size = uint16_t(side[pos + 13] | (side[pos + 14] << 8));
        // Gap de zeros terminado pelo bit 1 (byte $80: os bits saem do menos
        // significativo para o mais).
        out.insert(out.end(), (first ? kLeadGap : kBlockGap) - 1, 0);
        out.push_back(0x80);
        first = false;
        uint16_t crc = crc_step(0, 0x80);
        for (size_t i = 0; i < len; ++i) crc = crc_step(crc, side[pos + i]);
        out.insert(out.end(), side.begin() + long(pos), side.begin() + long(pos + len));
        out.push_back(uint8_t(crc));
        out.push_back(uint8_t(crc >> 8));
        pos += len;
    }
    if (first) out.insert(out.end(), kLeadGap, 0);  // lado vazio
    out.insert(out.end(), kTail, 0);
    return out;
}

bool is_fds_image(std::span<const uint8_t> d) {
    if (d.size() >= 16 && d[0] == 'F' && d[1] == 'D' && d[2] == 'S' && d[3] == 0x1A) return true;
    return d.size() >= kSideSize && d.size() % kSideSize == 0 && side_has_magic(d.data());
}

std::unique_ptr<Mapper> create_fds(std::span<const uint8_t> image, std::span<const uint8_t> bios) {
    if (bios.size() < 8192 || !is_fds_image(image)) return nullptr;
    size_t off = (image[0] == 'F' && image[1] == 'D' && image[2] == 'S') ? 16 : 0;
    std::vector<std::vector<uint8_t>> sides;
    while (off + kSideSize <= image.size()) {
        sides.push_back(fds_side_stream(image.subspan(off, kSideSize)));
        off += kSideSize;
    }
    if (sides.empty()) return nullptr;
    CartInfo info;
    info.mapper = 20;
    info.prg_rom_size = 8192;
    info.prg_ram_size = 32768;
    info.chr_ram_size = 8192;
    info.mirroring = Mirroring::Vertical;
    return std::make_unique<FdsMapper>(info, bios.first(8192), std::move(sides));
}

// ---------------------------------------------------------------- adaptador

FdsMapper::FdsMapper(const CartInfo& info, std::span<const uint8_t> bios, std::vector<std::vector<uint8_t>> sides)
    : Mapper(info, bios, {}), sides_(std::move(sides)) {
    update_mirroring();
}

void FdsMapper::reset(bool hard) {
    if (!hard) return;
    // O lado inserido e o conteudo do disco sobrevivem ao power cycle;
    // registradores e audio voltam ao estado de ligar.
    const int8_t side = s_.side;
    s_ = FdsState{};
    s_.side = side;
    update_mirroring();
}

void FdsMapper::insert(int side) {
    s_.side = int8_t(side < 0 || side >= int(sides_.size()) ? -1 : side);
    s_.head = 0;
    s_.end_of_head = 0;
    s_.in_block = 0;
    s_.rewind = 0;
}

void FdsMapper::update_mirroring() {
    // $4025 bit 3: 0 = arranjo horizontal (espelhamento vertical), 1 = o contrario.
    set_mirroring((s_.ctrl & 8) ? Mirroring::Horizontal : Mirroring::Vertical);
}

uint8_t FdsMapper::peek(uint16_t addr) {
    if (addr >= 0x6000 && addr < 0xE000) return prg_ram_[addr - 0x6000];
    if (addr >= 0xE000) return prg_rom_[addr - 0xE000];
    return 0;
}

uint8_t FdsMapper::cpu_read(uint16_t addr, uint8_t open_bus) {
    if (addr >= 0x6000 && addr < 0xE000) return prg_ram_[addr - 0x6000];
    if (addr >= 0xE000) return prg_rom_[addr - 0xE000];
    switch (addr) {
    case 0x4030: {
        const uint8_t v = uint8_t((open_bus & 0x24) | s_.timer_irq | (s_.ctrl & 8) | (s_.crc_fail << 4) |
                                  (s_.end_of_head << 6) | (s_.transfer_flag << 7));
        s_.timer_irq = 0;  // reconhece as IRQs, menos a de transferencia de byte
        return v;
    }
    case 0x4031:
        s_.transfer_flag = 0;
        s_.disk_irq = 0;
        return s_.read_data;
    case 0x4032: {
        // O jogo pediu outro lado e espera o disco sair: ejeta e, depois de
        // ~1 s sem disco, poe o proximo lado (so com a troca automatica).
        if (auto_ && s_.side >= 0 && (s_.ctrl & 2) && sides_.size() > 1 && ++s_.auto_polls >= 60) {
            s_.auto_next = int8_t((s_.side + 1) % int(sides_.size()));
            s_.side = -1;
            s_.auto_reinsert = 1800000;
            s_.auto_polls = 0;
        }
        const bool none = s_.side < 0;
        const bool ready = !none && !(s_.ctrl & 2) && (s_.ctrl & 1) && !s_.rewind && !s_.end_of_head;
        return uint8_t((open_bus & 0xF8) | (none ? 1 : 0) | (ready ? 0 : 2) | (none ? 4 : 0));
    }
    case 0x4033: {
        const bool motor = !(s_.ctrl & 2);
        return uint8_t((motor ? 0x80 : 0) | (s_.ext_out & 0x7F));
    }
    default: break;
    }
    if (addr >= 0x4040 && addr < 0x4098) return s_.audio.read(addr, open_bus);
    return open_bus;
}

void FdsMapper::cpu_write(uint16_t addr, uint8_t v) {
    if (addr >= 0x6000 && addr < 0xE000) {
        prg_ram_[addr - 0x6000] = v;
        return;
    }
    if (addr >= 0xE000) return;
    switch (addr) {
    case 0x4020: s_.timer_reload = uint16_t((s_.timer_reload & 0xFF00) | v); return;
    case 0x4021: s_.timer_reload = uint16_t((s_.timer_reload & 0x00FF) | (v << 8)); return;
    case 0x4022:
        if (!disk_enabled()) return;
        s_.timer_ctrl = v & 3;
        if (v & 2) s_.timer_counter = s_.timer_reload;
        else s_.timer_irq = 0;
        return;
    case 0x4023:
        s_.io_enable = v;
        if (!(v & 1)) {
            s_.ctrl = 0x06;
            s_.timer_irq = 0;
            s_.disk_irq = 0;
            s_.timer_ctrl &= 1;
            s_.ext_out = 0x7F;
            s_.in_block = 0;
            s_.crc = 0;
            update_mirroring();
        }
        s_.audio.set_enabled(v & 2);
        return;
    case 0x4024:
        if (!disk_enabled()) return;
        s_.write_data = v;
        s_.transfer_flag = 0;
        s_.disk_irq = 0;
        return;
    case 0x4025: {
        if (!disk_enabled()) return;
        const uint8_t old = s_.ctrl;
        s_.ctrl = v;
        if (!(v & 0x40)) {  // CRC desligado: zera o calculo e sai do bloco
            s_.in_block = 0;
            s_.crc = 0;
            s_.crc_out = 0;
        }
        if (!(v & 0x80)) s_.disk_irq = 0;
        // Fim da varredura: a cabeca volta ao inicio do lado.
        if ((old & 1) && !(v & 1) && s_.head) s_.rewind = kRewindCycles;
        update_mirroring();
        return;
    }
    case 0x4026:
        if (disk_enabled()) s_.ext_out = v;
        return;
    default: break;
    }
    if (addr >= 0x4040 && addr < 0x4098) s_.audio.write(addr, v);
}

void FdsMapper::cpu_cycle() {
    if ((s_.timer_ctrl & 2) && disk_enabled()) {
        if (s_.timer_counter == 0) {
            s_.timer_irq = 1;
            s_.timer_counter = s_.timer_reload;
            if (!(s_.timer_ctrl & 1)) s_.timer_ctrl &= 1;
        } else {
            --s_.timer_counter;
        }
    }
    if (auto_) {
        if (++s_.auto_window >= 1789773) {  // janela de ~1 s
            s_.auto_window = 0;
            s_.auto_polls = 0;
        }
        if (s_.auto_reinsert && --s_.auto_reinsert == 0 && s_.auto_next >= 0) {
            insert(s_.auto_next);
            s_.auto_next = -1;
        }
    }
    if (s_.rewind && --s_.rewind == 0) {
        s_.head = 0;
        s_.end_of_head = 0;
    }
    s_.byte_clock += 3;
    if (s_.byte_clock >= kByteThirds) {
        s_.byte_clock -= kByteThirds;
        step_drive();
    }
    s_.audio.cpu_cycle();
}

void FdsMapper::step_drive() {
    const bool motor = !(s_.ctrl & 2), scan = s_.ctrl & 1;
    if (s_.side < 0 || !motor || !scan || s_.rewind || s_.end_of_head || !disk_enabled()) return;
    std::vector<uint8_t>& disk = sides_[size_t(s_.side)];
    const bool reading = s_.ctrl & 4, crc_on = s_.ctrl & 0x40, bit5 = s_.ctrl & 0x20;
    if (s_.head >= disk.size()) {
        s_.end_of_head = 1;
        s_.rewind = kRewindCycles;
        return;
    }
    uint8_t& cell = disk[s_.head++];
    if (reading) {
        const uint8_t b = cell;
        if (!crc_on || !bit5) return;
        if (!s_.in_block) {
            // Espera o bit 1 que fecha o gap; ele entra no CRC.
            if (b == 0x80) {
                s_.in_block = 1;
                s_.crc = crc_step(0, 0x80);
            }
            return;
        }
        s_.read_data = b;
        s_.crc = crc_step(s_.crc, b);
        if (s_.ctrl & 0x10) s_.crc_fail = s_.crc != 0;
        else s_.crc_fail = 0;
    } else {
        uint8_t b = s_.write_data;
        if (crc_on && (s_.ctrl & 0x10)) {
            // Transferencia do CRC: os dois bytes saem do calculo do chip.
            b = s_.crc_out == 0 ? uint8_t(s_.crc) : uint8_t(s_.crc >> 8);
            s_.crc_out = uint8_t(s_.crc_out ? 0 : 1);
        } else if (crc_on) {
            if (!s_.in_block) {
                if (b == 0x80) {
                    s_.in_block = 1;
                    s_.crc = crc_step(0, 0x80);
                }
            } else {
                s_.crc = crc_step(s_.crc, b);
            }
        }
        cell = b;
        if (!crc_on || !bit5) return;
    }
    s_.transfer_flag = 1;
    if (s_.ctrl & 0x80) s_.disk_irq = 1;
}

double FdsMapper::audio_out() const {
    // Pico do canal (63 x 32) ~ 2,4 vezes o pico de um pulso da APU.
    return s_.audio.output() * (2.4 * 15.0 * kApuPulseStep / 2016.0);
}

size_t FdsMapper::extra_size() const {
    size_t n = sizeof(FdsState);
    for (const auto& s : sides_) n += s.size();
    return n;
}
void FdsMapper::save_extra(uint8_t* out) const {
    std::memcpy(out, &s_, sizeof(s_));
    out += sizeof(s_);
    for (const auto& s : sides_) {
        std::memcpy(out, s.data(), s.size());
        out += s.size();
    }
}
void FdsMapper::load_extra(const uint8_t* in) {
    std::memcpy(&s_, in, sizeof(s_));
    in += sizeof(s_);
    for (auto& s : sides_) {
        std::memcpy(s.data(), in, s.size());
        in += s.size();
    }
}

// ---------------------------------------------------------------- audio

void FdsAudio::set_enabled(bool on) {
    enabled = on ? 1 : 0;
    if (!on) {
        vol_gain = 0;
        vol_out = 0;
        wave_acc = 0;
        counter = 0;
        out = 0.0;
    }
}

void FdsAudio::write(uint16_t addr, uint8_t v) {
    if (addr < 0x4080) {
        if (master & 0x80) wave[addr & 63] = v & 63;
        return;
    }
    switch (addr) {
    case 0x4080:
        vol_ctrl = v;
        if (v & 0x80) vol_gain = v & 0x3F;
        vol_timer = 0;
        break;
    case 0x4082: pitch = uint16_t((pitch & 0xF00) | v); break;
    case 0x4083:
        pitch = uint16_t((pitch & 0x0FF) | ((v & 15) << 8));
        ctrl4083 = v;
        if (v & 0x80) wave_acc = 0;  // onda parada com o acumulador zerado
        if (v & 0x40) vol_timer = mod_timer = 0;
        break;
    case 0x4084:
        mod_ctrl = v;
        if (v & 0x80) mod_gain = v & 0x3F;
        mod_timer = 0;
        break;
    case 0x4085: counter = int8_t(uint8_t(v << 1)) >> 1; break;
    case 0x4086: mod_freq = uint16_t((mod_freq & 0xF00) | v); break;
    case 0x4087:
        mod_freq = uint16_t((mod_freq & 0x0FF) | ((v & 15) << 8));
        ctrl4087 = v;
        if (v & 0x80) mod_acc &= ~0x1FFFu;
        break;
    case 0x4088:
        if (ctrl4087 & 0x80) {
            mod_table[(mod_acc >> 13) & 31] = v & 7;
            mod_acc = (mod_acc + 0x2000) & 0x3FFFF;
        }
        break;
    case 0x4089: master = v; break;
    case 0x408A: env_speed = v; break;
    default: break;
    }
}

uint8_t FdsAudio::read(uint16_t addr, uint8_t open_bus) const {
    if (addr < 0x4080) return uint8_t((open_bus & 0xC0) | wave[(wave_acc >> 18) & 63]);
    if (addr == 0x4090) return uint8_t((open_bus & 0xC0) | vol_gain);
    if (addr == 0x4092) return uint8_t((open_bus & 0xC0) | mod_gain);
    return open_bus;
}

uint32_t FdsAudio::wave_pitch() const {
    int t = int(counter) * int(mod_gain);
    if ((t & 0x0F) && !(t & 0x800)) t += 0x20;
    t += 0x400;
    t = (t >> 4) & 0xFF;
    return (uint32_t(pitch) * uint32_t(t)) & 0xFFFFF;
}

void FdsAudio::clock_envelopes() {
    if ((ctrl4083 & 0x40) || env_speed == 0) return;
    const uint32_t m = uint32_t(env_speed) + 1;
    auto run = [&](uint8_t ctrl, uint8_t& gain, uint16_t& timer) {
        if (ctrl & 0x80) return;
        // c = 8 (e + 1)(m + 1) ciclos; o timer conta em unidades de 8 ciclos.
        if (++timer < (uint32_t(ctrl & 0x3F) + 1) * m) return;
        timer = 0;
        if (ctrl & 0x40) {
            if (gain < 32) ++gain;
        } else if (gain > 0) {
            --gain;
        }
    };
    run(vol_ctrl, vol_gain, vol_timer);
    run(mod_ctrl, mod_gain, mod_timer);
}

void FdsAudio::step_units() {
    // Modulador: 12 bits de fase; o vai-um avanca a posicao e aplica a tabela.
    if (!(ctrl4087 & 0x80)) {
        const uint32_t low = (mod_acc & 0xFFF) + mod_freq;
        const bool carry = low > 0xFFF || (ctrl4087 & 0x40);
        mod_acc = (mod_acc & ~0xFFFu) | (low & 0xFFF);
        if (carry) {
            static constexpr int kStep[8] = {0, 1, 2, 4, 0, -4, -2, -1};
            const uint8_t e = mod_table[(mod_acc >> 13) & 31];
            int c = e == 4 ? 0 : counter + kStep[e];
            c = ((c + 64) & 127) - 64;  // 7 bits com sinal, dando a volta
            counter = int8_t(c);
            mod_acc = (mod_acc + 0x1000) & 0x3FFFF;
        }
    }
    if (!(ctrl4083 & 0x80) && pitch) wave_acc = (wave_acc + wave_pitch()) & 0xFFFFFF;
    const unsigned pos = (wave_acc >> 18) & 63;
    if (pos == 0) vol_out = uint8_t(std::min<int>(vol_gain, 32));
    if (master & 0x80) return;  // escrita na tabela segura a saida
    static constexpr double kMaster[4] = {1.0, 2.0 / 3.0, 2.0 / 4.0, 2.0 / 5.0};
    out = enabled ? double(wave[pos]) * vol_out * kMaster[master & 3] : 0.0;
}

void FdsAudio::cpu_cycle() {
    if (enabled) {
        if ((div16 & 7) == 0) clock_envelopes();
        if (++div16 == 16) {
            div16 = 0;
            step_units();
        }
    }
    // Passa-baixa de um polo em ~2 kHz na saida do adaptador.
    static const double k = 1.0 - std::exp(-2.0 * 3.141592653589793 * 2000.0 / 1789773.0);
    lp += (out - lp) * k;
}

} // namespace playtendo::vega
