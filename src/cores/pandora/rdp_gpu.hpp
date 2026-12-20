#pragma once
// RDP em Vulkan compute (docs/pandora_rdp_gpu.md): a thread do RDP prepara as
// primitivas e manda para ca as linhas (itens), cada uma apontando para um
// registro de estado; a GPU faz o trabalho por pixel direto na RDRAM do host.
// O resultado tem de ser igual ao do RDP em software (rdp.cpp).
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gfx_vulkan/vk_compute.hpp"

namespace playtendo::pandora {

// Layout std430: so campos de 32 bits (o shader declara igual).
struct GpuState {
    uint32_t ci_addr, ci_width, ci_size, fill_color;
    uint32_t cycle, s0_only, pad_[2];
};
struct GpuItem {
    int32_t y, x0, x1;
    uint32_t state;
    int32_t left[4], right[4];
    uint32_t valid;       // bit i: sublinha i valida
    int32_t in_lo, in_hi; // faixa de x com todas as amostras dentro
    uint32_t full;        // cobertura nessa faixa
};
static_assert(sizeof(GpuState) == 32 && sizeof(GpuItem) == 64);

class RdpGpu {
public:
    // nullptr (motivo em err) sem Vulkan ou sem os shaders.
    static std::unique_ptr<RdpGpu> create(std::string* err);
    ~RdpGpu();
    const std::string& device_name() const { return vk_->device_name(); }

    // A GPU passa a enxergar a RDRAM e os bits ocultos (memoria alinhada por
    // PageAlloc, `*_bytes` ja arredondados).
    bool bind(uint8_t* rdram, uint32_t rdram_size, size_t rdram_bytes, uint8_t* hidden, uint32_t hidden_size,
              size_t hidden_bytes);

    // Registro de estado para os proximos itens (repete o ultimo se igual).
    uint32_t state(const GpuState& st);
    void item(const GpuItem& it);
    bool pending() const { return !items_.empty() || vk_->busy(); }
    // Estatistica: itens e envios desde a criacao.
    uint64_t items_total() const { return items_total_; }
    uint64_t submits_total() const { return submits_total_; }
    // Envia o que esta na fila (sem esperar) / envia e espera.
    void flush();
    void finish();

private:
    RdpGpu() = default;
    struct Segment { uint32_t first_item; uint32_t key[3]; };
    void upload_and_dispatch();
    std::unique_ptr<gfx::VkCompute> vk_;
    gfx::VkCompute::Buffer rdram_buf_, hidden_buf_, states_buf_, items_buf_, rows_buf_;
    gfx::VkCompute::Pipeline pipe_;
    uint32_t rdram_size_ = 0, hidden_size_ = 0;
    std::vector<GpuState> states_;
    std::vector<GpuItem> items_;
    std::vector<Segment> segs_;
    std::vector<uint32_t> rows_;
    uint64_t items_total_ = 0, submits_total_ = 0;
    static constexpr uint32_t kMaxStates = 1u << 16, kMaxItems = 1u << 18, kMaxRows = 1u << 21, kMaxSegs = 512;
};

} // namespace playtendo::pandora
