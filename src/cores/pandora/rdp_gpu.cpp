#include "cores/pandora/rdp_gpu.hpp"

#include <algorithm>
#include <cstring>

namespace playtendo::pandora {
namespace {
#include "rdp_spv.inc"  // kRdpSpv: shaders/rdp.comp em SPIR-V (gerado no build)

struct Push {
    uint32_t row_base;
    int32_t y0;
    uint32_t nrows, rdram_size, hidden_size;
};
} // namespace

std::unique_ptr<RdpGpu> RdpGpu::create(std::string* err) {
    std::unique_ptr<RdpGpu> g(new RdpGpu);
    g->vk_ = gfx::VkCompute::create(err);
    if (!g->vk_) return nullptr;
    gfx::VkCompute& vk = *g->vk_;
    if (!vk.alloc_host(sizeof(GpuState) * kMaxStates, g->states_buf_) ||
        !vk.alloc_host(sizeof(GpuItem) * kMaxItems, g->items_buf_) ||
        !vk.alloc_host(sizeof(uint32_t) * kMaxRows, g->rows_buf_) || !vk.alloc_host(4096, g->tmem_buf_) ||
        !vk.alloc_host(sizeof(int32_t) * 4 * kMaxItems, g->comb_buf_)) {
        if (err) *err = "sem memoria para as listas do RDP";
        return nullptr;
    }
    return g;
}

RdpGpu::~RdpGpu() {
    if (!vk_) return;
    vk_->wait();
    vk_->destroy(pipe_);
    for (auto* b : {&rdram_buf_, &hidden_buf_, &states_buf_, &items_buf_, &rows_buf_, &tmem_buf_, &comb_buf_}) vk_->release(*b);
}

bool RdpGpu::bind(uint8_t* rdram, uint32_t rdram_size, size_t rdram_bytes, uint8_t* hidden, uint32_t hidden_size,
                  size_t hidden_bytes) {
    finish();
    vk_->destroy(pipe_);
    vk_->release(rdram_buf_);
    vk_->release(hidden_buf_);
    if (!vk_->import_host(rdram, rdram_bytes, rdram_buf_) || !vk_->import_host(hidden, hidden_bytes, hidden_buf_))
        return false;
    rdram_size_ = rdram_size;
    hidden_size_ = hidden_size;
    return vk_->create_pipeline(kRdpSpv, sizeof kRdpSpv, {&rdram_buf_, &hidden_buf_, &states_buf_, &items_buf_, &rows_buf_, &tmem_buf_, &comb_buf_},
                                sizeof(Push), pipe_);
}

uint32_t RdpGpu::state(const GpuState& st) {
    if (!states_.empty() && std::memcmp(&states_.back(), &st, sizeof st) == 0) return uint32_t(states_.size() - 1);
    if (states_.size() >= kMaxStates) flush();
    states_.push_back(st);
    // Imagem de cor ou de Z diferente da do trecho atual: outro despacho,
    // para que dois pixels de (x, y) diferentes nunca caiam no mesmo endereco
    // em threads diferentes do mesmo despacho (o Rdp confere que cor e Z nao
    // se sobrepoem entre linhas).
    const uint32_t key[4] = {st.ci_addr, st.ci_width, st.ci_size, st.cycle < 2 ? st.zi_addr : 0};
    if (segs_.empty() || std::memcmp(segs_.back().key, key, sizeof key) != 0) {
        // Cada trecho ocupa ate 2 * 1024 palavras de cabecalho nas listas.
        if (segs_.size() >= kMaxSegs) {
            flush();
            states_.push_back(st);
        }
        segs_.push_back(Segment{uint32_t(items_.size()), {key[0], key[1], key[2], key[3]}});
    }
    return uint32_t(states_.size() - 1);
}

void RdpGpu::item(const GpuItem& it) {
    items_.push_back(it);
    if (items_.size() >= kMaxItems) {
        // A fila cheia vai inteira; o estado atual continua valendo depois.
        const GpuState cur = states_[it.state];
        flush();
        state(cur);
    }
}

void RdpGpu::flush() {
    if (items_.empty()) {
        states_.clear();
        segs_.clear();
        return;
    }
    items_total_ += items_.size();
    ++submits_total_;
    upload_and_dispatch();
    vk_->submit();
    inflight_items_ = uint32_t(items_.size());
    states_.clear();
    items_.clear();
    segs_.clear();
}

void RdpGpu::finish() {
    flush();
    wait_and_collect();
}

// Espera o lote enviado e copia o COMBINED do ultimo item que desenhou algum
// pixel em 1 ou 2 ciclos (a GPU grava -1 nos outros).
void RdpGpu::wait_and_collect() {
    vk_->wait();
    if (!inflight_items_) return;
    const auto* c = static_cast<const int32_t*>(comb_buf_.map);
    for (uint32_t i = inflight_items_; i-- > 0;) {
        if (c[i * 4] < 0) continue;
        if (comb_) std::copy(c + i * 4, c + i * 4 + 4, comb_);
        break;
    }
    inflight_items_ = 0;
}

// Listas por linha de cada trecho (contagem por y, depois os indices na
// ordem dos itens) e um despacho por trecho, com barreira entre eles.
void RdpGpu::upload_and_dispatch() {
    wait_and_collect();  // os buffers das listas ainda podem estar com a GPU
    std::memcpy(states_buf_.map, states_.data(), states_.size() * sizeof(GpuState));
    std::memcpy(items_buf_.map, items_.data(), items_.size() * sizeof(GpuItem));
    if (tmem_) std::memcpy(tmem_buf_.map, tmem_, 4096);
    rows_.clear();
    struct Disp { Push p; };
    std::vector<Disp> disps;
    for (size_t sg = 0; sg < segs_.size(); ++sg) {
        const uint32_t i0 = segs_[sg].first_item;
        const uint32_t i1 = sg + 1 < segs_.size() ? segs_[sg + 1].first_item : uint32_t(items_.size());
        if (i0 >= i1) continue;
        int ymin = INT32_MAX, ymax = INT32_MIN;
        for (uint32_t i = i0; i < i1; ++i) {
            ymin = std::min(ymin, items_[i].y);
            ymax = std::max(ymax, items_[i].y);
        }
        const uint32_t nrows = uint32_t(ymax - ymin + 1);
        const uint32_t base = uint32_t(rows_.size());
        rows_.resize(base + nrows * 2 + (i1 - i0));
        uint32_t* hdr = rows_.data() + base;
        std::fill(hdr, hdr + nrows * 2, 0u);
        for (uint32_t i = i0; i < i1; ++i) ++hdr[uint32_t(items_[i].y - ymin) * 2 + 1];
        uint32_t at = base + nrows * 2;
        for (uint32_t r = 0; r < nrows; ++r) {
            hdr[r * 2] = at;
            at += hdr[r * 2 + 1];
            hdr[r * 2 + 1] = 0;
        }
        for (uint32_t i = i0; i < i1; ++i) {
            uint32_t* h = hdr + uint32_t(items_[i].y - ymin) * 2;
            rows_[h[0] + h[1]++] = i;
        }
        disps.push_back(Disp{Push{base, ymin, nrows, rdram_size_, hidden_size_}});
    }
    std::memcpy(rows_buf_.map, rows_.data(), rows_.size() * sizeof(uint32_t));
    for (size_t d = 0; d < disps.size(); ++d) {
        if (d) vk_->barrier();
        vk_->dispatch(pipe_, &disps[d].p, disps[d].p.nrows);
    }
}

} // namespace playtendo::pandora
