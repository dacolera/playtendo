#pragma once
// Contexto minimo de Vulkan compute: carrega a libvulkan em tempo de execucao
// (sem dependencia no link), escolhe uma GPU com o que os shaders precisam
// (acesso de 8 e 16 bits em buffer, inteiros de 64 bits e memoria do host
// importada), cria pipelines a partir de SPIR-V e grava, envia e espera um
// command buffer por vez.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace playtendo::gfx {

class VkCompute {
public:
    struct Buffer {
        uint64_t buf = 0, mem = 0;  // VkBuffer, VkDeviceMemory
        void* map = nullptr;        // ponteiro do host (importado ou mapeado)
        size_t size = 0;
    };
    struct Pipeline {
        uint64_t layout = 0, pipe = 0, set_layout = 0, pool = 0, set = 0;
        uint32_t buffers = 0, push = 0;
    };

    // nullptr (com o motivo em err) quando nao ha Vulkan ou GPU adequada.
    // PLAYTENDO_VK_DEVICE=N escolhe a GPU pelo indice.
    static std::unique_ptr<VkCompute> create(std::string* err);
    ~VkCompute();
    VkCompute(const VkCompute&) = delete;
    VkCompute& operator=(const VkCompute&) = delete;

    const std::string& device_name() const { return name_; }
    // Alinhamento exigido para importar memoria do host (endereco e tamanho).
    size_t import_alignment() const { return import_align_; }

    // A GPU passa a ler e gravar `ptr` direto (alinhado a import_alignment()).
    bool import_host(void* ptr, size_t size, Buffer& out);
    // Buffer do host mapeado e coerente, para listas que a CPU monta.
    bool alloc_host(size_t size, Buffer& out, bool readback = false);
    // Buffer so da GPU (memoria da placa), para copias que o shader usa de perto.
    bool alloc_device(size_t size, Buffer& out);
    void release(Buffer& b);

    // Pipeline com `buffers` storage buffers nos bindings 0.. e `push` bytes
    // de push constants; os buffers ficam fixos no descriptor set.
    bool create_pipeline(const uint32_t* spv, size_t bytes, const std::vector<const Buffer*>& buffers,
                         uint32_t push, Pipeline& out);
    void destroy(Pipeline& p);
    // Troca o buffer de um binding (o pipeline nao pode estar em uso na GPU).
    void rebind(Pipeline& p, uint32_t binding, const Buffer& b);

    // Gravacao: begin, binds/dispatches/barreiras, submit (sem esperar) e
    // wait. Um command buffer por vez: begin espera o envio anterior.
    void begin();
    void dispatch(const Pipeline& p, const void* push, uint32_t gx, uint32_t gy = 1, uint32_t gz = 1);
    void barrier();   // escritas dos shaders visiveis para os proximos despachos
    struct Region { uint64_t src, dst, size; };
    void copy(const Buffer& src, const Buffer& dst, const std::vector<Region>& regions);  // regioes de dst sem sobreposicao
    // Copias visiveis para os despachos seguintes (true) ou escritas dos despachos para as copias seguintes (false).
    void barrier_transfer_compute(bool to_compute);
    // Dois lotes podem estar na GPU ao mesmo tempo (slots 0 e 1, em
    // alternancia): begin espera so o lote que usou o slot da vez, e cada lote
    // comeca com uma barreira que o poe depois do anterior.
    void submit();
    void wait();                  // todos os lotes enviados
    void wait_slot(int slot);     // so o lote daquele slot
    // Como wait_slot, mas desiste depois de ns nanossegundos (false: o lote
    // ainda esta na GPU). Os lotes mais antigos que ele ja tem de ter acabado.
    bool wait_slot_for(int slot, uint64_t ns);
    int slot() const { return cur_; }  // slot do proximo lote gravado
    bool busy() const { return pending_[0] || pending_[1]; }
    bool busy_slot(int slot) const { return pending_[slot]; }
    // Tempo somado de execucao na GPU dos envios ja esperados (0 sem carimbos de tempo).
    double gpu_seconds() const { return gpu_ns_ * 1e-9; }

private:
    VkCompute() = default;
    struct Fns;
    std::unique_ptr<Fns> f_;
    void* lib_ = nullptr;
    uint64_t instance_ = 0, phys_ = 0, device_ = 0, queue_ = 0, pool_ = 0, query_ = 0;
    uint64_t cmd_[2] = {}, fence_[2] = {};
    int cur_ = 0;
    int order_[2] = {-1, -1};  // slots enviados, do mais antigo ao mais novo
    double ts_period_ = 0, gpu_ns_ = 0;
    uint32_t family_ = 0;
    size_t import_align_ = 4096;
    bool recording_ = false, pending_[2] = {};
    bool wave32_ = false;  // pipelines com subgrupo de 32 (VK_EXT_subgroup_size_control)
    std::string name_;
    uint32_t memory_type(uint32_t bits, uint32_t want, uint32_t avoid = 0) const;
};

} // namespace playtendo::gfx
