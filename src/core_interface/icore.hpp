#pragma once
#include <cstdint>
#include <span>

struct InputState {
    uint32_t buttons;     // Bitmask padronizado
    int16_t analog_x;
    int16_t analog_y;
    int16_t analog_rx;    // Usado para C-Buttons no N64
    int16_t analog_ry;
    float gyro_x, gyro_y; // Emulacao de Zapper (NES) e SNES Mouse
};

class ICore {
public:
    virtual ~ICore() = default;

    // Inicializacao e carregamento
    virtual bool load_rom(std::span<const uint8_t> rom_data) = 0;
    virtual void reset(bool hard_reset) = 0;

    // Execucao deterministica de exato 1 frame de video
    virtual void run_frame(const InputState& input, bool render_video) = 0;

    // Serializacao ultrarrapida em memoria para Run-Ahead e Save States
    // O buffer deve ser pre-alocado para evitar malloc/new durante o gameplay
    virtual size_t state_size() const = 0;
    virtual bool serialize(std::span<uint8_t> buffer) const = 0;
    virtual bool unserialize(std::span<const uint8_t> buffer) = 0;

    // Ponteiros diretos para o pipeline Vulkan e Audio
    virtual const void* get_framebuffer(uint32_t& width, uint32_t& height) const = 0;
    virtual std::span<const int16_t> get_audio_samples() const = 0;
};
