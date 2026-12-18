#pragma once
// Contrato comum dos cores (Vega, Atlas, Pandora).
//
// Regras para toda implementacao:
//  - Deterministico: mesmo estado + mesma entrada = mesmo resultado, bit a bit.
//  - Sem alocacao de memoria em run_frame, serialize e unserialize (Run-Ahead).
//  - Nada de plataforma dentro do core: sem arquivos, threads, relogio ou SO.
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace playtendo {

// Botoes padronizados. Cada core mapeia para o controle do seu console.
enum Button : uint32_t {
    BTN_A      = 1u << 0,
    BTN_B      = 1u << 1,
    BTN_X      = 1u << 2,
    BTN_Y      = 1u << 3,
    BTN_L      = 1u << 4,
    BTN_R      = 1u << 5,
    BTN_Z      = 1u << 6,  // N64
    BTN_START  = 1u << 7,
    BTN_SELECT = 1u << 8,
    BTN_UP     = 1u << 9,
    BTN_DOWN   = 1u << 10,
    BTN_LEFT   = 1u << 11,
    BTN_RIGHT  = 1u << 12,
    BTN_TRIGGER = 1u << 13, // Zapper / botao do mouse
    BTN_C_UP    = 1u << 14, // N64 (quando nao vier do analogico direito)
    BTN_C_DOWN  = 1u << 15,
    BTN_C_LEFT  = 1u << 16,
    BTN_C_RIGHT = 1u << 17,
};

struct InputState {
    uint32_t buttons = 0;  // Bitmask de Button
    int16_t analog_x = 0;
    int16_t analog_y = 0;
    int16_t analog_rx = 0; // C-Buttons no N64
    int16_t analog_ry = 0;
    float gyro_x = 0.f, gyro_y = 0.f; // Zapper (NES) e SNES Mouse
};

constexpr size_t kMaxPorts = 4;
struct InputFrame {
    std::array<InputState, kMaxPorts> port{};
};

enum class Region : uint8_t { NTSC, PAL, Dendy };

struct AvInfo {
    double fps = 60.0;                  // Quadros por segundo do console
    uint32_t sample_rate = 48000;       // Taxa das amostras de get_audio_samples
    uint32_t max_width = 0, max_height = 0;
    Region region = Region::NTSC;
};

// Firmwares que nao podem ser distribuidos. Com eles, LLE; sem eles, o core
// decide se ha alternativa (HLE) ou se o jogo nao roda.
enum class Firmware : uint8_t {
    FdsBios,     // Vega: Famicom Disk System
    SnesDsp1, SnesDsp1B, SnesDsp2, SnesDsp3, SnesDsp4,
    SnesSt010, SnesSt011, SnesSt018, SnesCx4,
    N64Pif,      // Pandora: boot pela ROM do PIF
    Count
};

// Midia auxiliar que acompanha a ROM (MSU-1: dados .msu e faixas -N.pcm). O
// core nao abre arquivos: a plataforma entrega um provedor que localiza o
// arquivo irmao pelo sufixo e le blocos dele. Leituras devem ser rapidas
// (arquivo em memoria ou com cache): acontecem dentro de run_frame.
class MediaFile {
public:
    virtual ~MediaFile() = default;
    virtual uint64_t size() const = 0;
    // Le ate n bytes a partir de offset; devolve quantos leu.
    virtual size_t read(uint64_t offset, uint8_t* dst, size_t n) = 0;
};
class MediaProvider {
public:
    virtual ~MediaProvider() = default;
    // Sufixo relativo ao nome da ROM sem extensao, por exemplo ".msu" ou "-3.pcm".
    virtual std::unique_ptr<MediaFile> open(std::string_view suffix) = 0;
};

class ICore {
public:
    virtual ~ICore() = default;

    // Firmwares opcionais: chamar antes de load_rom. O core copia o conteudo.
    virtual void set_firmware(Firmware id, std::span<const uint8_t> data) = 0;

    // Regiao do jogo segundo a plataforma (games.db ou etiqueta do nome do
    // arquivo). Chamar antes de load_rom. Quando o proprio cartucho informa a
    // regiao (header NES 2.0, por exemplo), o core segue o cartucho.
    virtual void set_region(Region /*region*/) {}

    // Provedor de midia auxiliar (opcional). Chamar antes de load_rom; o
    // provedor deve viver enquanto o core existir.
    virtual void set_media(MediaProvider* /*media*/) {}

    // Inicializacao e carregamento. A ROM pode vir com header de dump.
    virtual bool load_rom(std::span<const uint8_t> rom_data) = 0;
    virtual void reset(bool hard_reset) = 0;
    virtual AvInfo av_info() const = 0;

    // Execucao deterministica de exatamente 1 quadro de video.
    // render_video == false: frame especulativo do Run-Ahead, sem rasterizar
    // pixels, mas com toda a logica e o audio.
    virtual void run_frame(const InputFrame& input, bool render_video) = 0;

    // Serializacao em memoria para Run-Ahead e Save States.
    // O buffer vem pre-alocado com state_size() bytes.
    virtual size_t state_size() const = 0;
    virtual bool serialize(std::span<uint8_t> buffer) const = 0;
    virtual bool unserialize(std::span<const uint8_t> buffer) = 0;

    // Memoria de save do cartucho (SRAM com bateria, EEPROM, FlashRAM...).
    // Vazio quando o jogo nao tem. A plataforma grava no disco quando quiser.
    virtual std::span<uint8_t> battery_ram() = 0;

    // Video em XRGB8888 (uint32_t 0x00RRGGBB por pixel, linhas contiguas).
    virtual const uint32_t* get_framebuffer(uint32_t& width, uint32_t& height) const = 0;
    // Audio estereo intercalado (L, R) em int16, gerado no ultimo run_frame.
    virtual std::span<const int16_t> get_audio_samples() const = 0;

    // Intensidade de vibracao pedida pelo jogo (0..1) por porta.
    virtual float rumble(size_t /*port*/) const { return 0.f; }
};

} // namespace playtendo
