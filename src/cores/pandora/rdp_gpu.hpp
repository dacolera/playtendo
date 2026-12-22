#pragma once
// RDP em Vulkan compute (docs/pandora_rdp_gpu.md): a thread do RDP prepara as
// primitivas e manda para ca as linhas (itens), cada uma apontando para um
// registro de estado; a GPU faz o trabalho por pixel direto na RDRAM do host.
// O resultado tem de ser igual ao do RDP em software (rdp.cpp).
#include <cstdint>
#include <climits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "gfx_vulkan/vk_compute.hpp"

namespace playtendo::pandora {

// Layout std430: so campos de 32 bits (o shader declara igual).
struct GpuState {
    uint32_t ci_addr, ci_width, ci_size, fill_color;
    uint32_t cycle, s0_only, om_lo, om_hi;  // om: other_modes
    // Tile da primitiva: format, size, line, tmem, palette, ct, mt, mask_t,
    // shift_t, cs, ms, mask_s, shift_s, sl, tl, sh, th.
    uint32_t tile[17];
    int32_t ddx[3];   // passo de s, t e w por x (triangulo)
    uint32_t flags;   // kTex, kPersp, kGroupCopy, kNoise
    // Ciclos 1 e 2 (Rdp::prepare_plan e span_pixel): imagem de Z, Z e dz da
    // primitiva, dz do triangulo, cores do blender e da neblina, indices do
    // combiner (a, b, c, d [ciclo][canal], 4 por palavra) e valores fixos
    // das entradas.
    uint32_t zi_addr, prim_z, prim_dz;
    int32_t dzpix;
    uint32_t blend, fog;
    uint32_t plan[8];
    int32_t slot[56];
    int32_t sddx[5], sddy[5];  // passos do shade (r, g, b, a) e do Z em x e em y
    // Textura em 1 e 2 ciclos: os 8 tiles (mesma ordem de tile), K0 a K3 do
    // conversor, nivel minimo e maximo, bits de LOD (kLod*) e DsDy, DtDy e
    // DwDy sem os 15 bits baixos.
    uint32_t tiles[8 * 17];
    uint32_t kconv[4];
    uint32_t min_level, max_level, lod_bits;
    int32_t dsdy[3];
    uint32_t prim_tile;  // numero do tile da primitiva
    uint32_t tmem_ver;   // versao da TMEM no lote (preenchida por RdpGpu::state)
    uint32_t pad_[3];
    static constexpr uint32_t kTex = 1, kPersp = 2, kGroupCopy = 4, kNoise = 8;
    static constexpr uint32_t kLodEn = 1, kSharpen = 2, kDetail = 4, kLft = 8, kDoLod = 16;
};
struct GpuItem {
    int32_t y, x0, x1;
    uint32_t state;
    int32_t left[4], right[4];
    uint32_t valid;       // bit i: sublinha i valida
    int32_t in_lo, in_hi; // faixa de x com todas as amostras dentro
    uint32_t full;        // cobertura nessa faixa
    uint32_t kind;        // kTri ou kRect
    // Retangulo: x e y do canto nao cortado, S, T, DsDx, DtDy, flip.
    // Triangulo: s, t e w no primeiro x (int64 em pares lo/hi, p[0..5]), s, t
    // e w no inicio da span (copia em grupos de 4, p[6..8]), shade r, g, b, a
    // (p[9..16]) e Z (p[17..18]) no primeiro x.
    // Os dois: estado do gerador de ruido no primeiro pixel da linha (p[19]).
    // Triangulo com LOD: x do inicio da span (p[20]), linha seguinte valida
    // (p[21]) e s, t e w no inicio da span da linha seguinte (p[22..24]).
    int32_t p[27];
    static constexpr uint32_t kTri = 0, kRect = 1;
    static constexpr int kNoiseAt = 19, kUnscrx = 20, kNValid = 21, kNsp = 22;
};
static_assert(sizeof(GpuState) == 1040 && sizeof(GpuItem) == 176);

class RdpGpu {
public:
    // nullptr (motivo em err) sem Vulkan ou sem os shaders.
    static std::unique_ptr<RdpGpu> create(std::string* err);
    ~RdpGpu();
    const std::string& device_name() const { return vk_->device_name(); }
    double gpu_seconds() const { return vk_->gpu_seconds(); }

    // A GPU passa a enxergar a RDRAM e os bits ocultos (memoria alinhada por
    // PageAlloc, `*_bytes` ja arredondados).
    bool bind(uint8_t* rdram, uint32_t rdram_size, size_t rdram_bytes, uint8_t* hidden, uint32_t hidden_size,
              size_t hidden_bytes);
    // TMEM do RDP. Cada registro de estado aponta para uma versao dela no
    // lote: quando a TMEM mudou desde a ultima versao (uma carga rodou), o
    // estado seguinte guarda uma copia nova. Assim as cargas nao esperam a GPU.
    void set_tmem(const uint8_t* tmem) { tmem_ = tmem; }
    // O trabalho pendente na GPU escreve em algum byte de [lo, hi) da RDRAM?
    // Conservador: imagens de cor e de Z de cada trecho nas linhas usadas.
    bool writes(uint64_t lo, uint64_t hi) const;
    // COMBINED do RDP (s.comb): recebe o do ultimo pixel desenhado em 1 ou 2
    // ciclos quando um lote termina.
    void set_comb(int32_t* comb) { comb_ = comb; }

    // Registro de estado para os proximos itens (repete o ultimo se igual).
    uint32_t state(const GpuState& st);
    void item(const GpuItem& it);
    bool pending() const { return !items_.empty() || inflight_items_[0] || inflight_items_[1] || vk_->busy(); }
    // Estatistica: itens e envios desde a criacao.
    uint64_t items_total() const { return items_total_; }
    uint64_t submits_total() const { return submits_total_; }
    // Envia o que esta na fila (sem esperar) / envia e espera.
    void flush();
    void finish();
    // Envia o que falta e espera os lotes por ate ns nanossegundos: true se
    // todos acabaram (como finish), false se algum ainda esta na GPU.
    bool finish_for(uint64_t ns);
    // Teste: envia o lote a cada n itens (0: so com a fila cheia), para ter
    // varios lotes na GPU dentro de uma lista.
    void set_flush_every(uint32_t n) { flush_every_ = n; }

private:
    RdpGpu() = default;
    struct Segment {
        uint32_t first_item;
        uint32_t key[4];
        uint32_t zi = 0;
        bool zuse = false;  // algum estado de 1 ou 2 ciclos com Z ligado (le ou grava Z)
        bool c12 = false, c34 = false;  // algum estado de 1 ou 2 ciclos / de copia ou preenchimento
        int ymin = INT32_MAX, ymax = INT32_MIN, xmax = INT32_MIN;
    };
    // Faixas de RDRAM (enderecos de 24 bits, [lo, hi)) que o trecho le e grava:
    // cor e Z nas linhas usadas.
    using Range = std::pair<uint64_t, uint64_t>;
    static int seg_ranges(const Segment& sg, Range (&out)[4]);  // devolve quantas
    static bool seg_writes(const Segment& sg, uint64_t lo, uint64_t hi);
    uint32_t tmem_version();
    // Ate dois lotes na GPU (os slots do VkCompute): cada um com seus
    // buffers de listas, o seu conjunto de descritores e o que ele grava.
    std::vector<Segment> inflight_segs_[2];
    std::vector<uint8_t> tmem_vers_;
    uint32_t ntmem_ = 0;
    void upload_and_dispatch();
    std::unique_ptr<gfx::VkCompute> vk_;
    // RDRAM e bits ocultos: os do host (importados) e uma copia na memoria da
    // placa, onde o shader trabalha. Cada lote copia para la as faixas dos
    // seus trechos e as copia de volta no fim: pixel a pixel pelo PCIe era
    // ordens de grandeza mais lento.
    gfx::VkCompute::Buffer rdram_buf_, hidden_buf_, rdram_dev_, hidden_dev_;
    gfx::VkCompute::Buffer states_buf_[2], items_buf_[2], rows_buf_[2], tmem_buf_[2], comb_buf_[2];
    std::vector<Range> ranges_;
    std::vector<gfx::VkCompute::Region> regions_;
    const uint8_t* tmem_ = nullptr;
    int32_t* comb_ = nullptr;
    uint32_t inflight_items_[2] = {};  // itens de cada lote enviado (a GPU grava um COMBINED por item)
    void wait_and_collect();           // todos os lotes, na ordem de envio
    void collect(int slot);            // so o lote daquele slot (o mais antigo)
    gfx::VkCompute::Pipeline pipe_[2];
    uint32_t rdram_size_ = 0, hidden_size_ = 0;
    std::vector<GpuState> states_;
    std::vector<GpuItem> items_;
    std::vector<Segment> segs_;
    std::vector<uint32_t> rows_;
    uint64_t items_total_ = 0, submits_total_ = 0;
    uint32_t flush_every_ = 0;
    // Depois de um envio no meio de uma primitiva: o indice de estado que ela
    // ainda usa (from) vira o do lote novo (to), ate o proximo state().
    bool remap_ = false;
    uint32_t remap_from_ = 0, remap_to_ = 0;
    static constexpr uint32_t kMaxStates = 1u << 16, kMaxItems = 1u << 18, kMaxRows = 1u << 21, kMaxSegs = 512, kMaxTmem = 256;
};

} // namespace playtendo::pandora
