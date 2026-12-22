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
    for (int k = 0; k < 2; ++k)
        if (!vk.alloc_host(sizeof(GpuState) * kMaxStates, g->states_buf_[k]) ||
            !vk.alloc_host(sizeof(GpuItem) * kMaxItems, g->items_buf_[k]) ||
            !vk.alloc_host(sizeof(uint32_t) * kMaxRows, g->rows_buf_[k]) || !vk.alloc_host(4096 * kMaxTmem, g->tmem_buf_[k]) ||
            !vk.alloc_host(sizeof(int32_t) * 4 * kMaxItems, g->comb_buf_[k], true)) {
            if (err) *err = "sem memoria para as listas do RDP";
            return nullptr;
        }
    return g;
}

RdpGpu::~RdpGpu() {
    if (!vk_) return;
    vk_->wait();
    for (auto& p : pipe_) vk_->destroy(p);
    for (auto* b : {&rdram_buf_, &hidden_buf_, &rdram_dev_, &hidden_dev_}) vk_->release(*b);
    for (int k = 0; k < 2; ++k)
        for (auto* b : {&states_buf_[k], &items_buf_[k], &rows_buf_[k], &tmem_buf_[k], &comb_buf_[k]}) vk_->release(*b);
}

bool RdpGpu::bind(uint8_t* rdram, uint32_t rdram_size, size_t rdram_bytes, uint8_t* hidden, uint32_t hidden_size,
                  size_t hidden_bytes) {
    finish();
    for (auto& p : pipe_) vk_->destroy(p);
    for (auto* b : {&rdram_buf_, &hidden_buf_, &rdram_dev_, &hidden_dev_}) vk_->release(*b);
    if (!vk_->import_host(rdram, rdram_bytes, rdram_buf_) || !vk_->import_host(hidden, hidden_bytes, hidden_buf_) ||
        !vk_->alloc_device(rdram_bytes, rdram_dev_) || !vk_->alloc_device(hidden_bytes, hidden_dev_))
        return false;
    rdram_size_ = rdram_size;
    hidden_size_ = hidden_size;
    for (int k = 0; k < 2; ++k)
        if (!vk_->create_pipeline(kRdpSpv, sizeof kRdpSpv,
                                  {&rdram_dev_, &hidden_dev_, &states_buf_[k], &items_buf_[k], &rows_buf_[k], &tmem_buf_[k], &comb_buf_[k]},
                                  sizeof(Push), pipe_[k]))
            return false;
    return true;
}

// Versao atual da TMEM no lote: uma copia nova se ela mudou desde a ultima.
uint32_t RdpGpu::tmem_version() {
    if (ntmem_ && std::memcmp(tmem_vers_.data() + size_t(ntmem_ - 1) * 4096, tmem_, 4096) == 0) return ntmem_ - 1;
    if (ntmem_ >= kMaxTmem) flush();
    if (tmem_vers_.size() < size_t(ntmem_ + 1) * 4096) tmem_vers_.resize(size_t(ntmem_ + 1) * 4096);
    std::memcpy(tmem_vers_.data() + size_t(ntmem_) * 4096, tmem_, 4096);
    return ntmem_++;
}

uint32_t RdpGpu::state(const GpuState& in) {
    remap_ = false;
    GpuState st = in;
    if (states_.size() >= kMaxStates) flush();
    st.tmem_ver = tmem_ ? tmem_version() : 0;
    if (!states_.empty() && std::memcmp(&states_.back(), &st, sizeof st) == 0) return uint32_t(states_.size() - 1);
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
            st.tmem_ver = tmem_ ? tmem_version() : 0;
            states_.push_back(st);
        }
        Segment sg;
        sg.first_item = uint32_t(items_.size());
        std::copy(key, key + 4, sg.key);
        segs_.push_back(sg);
    }
    if (st.cycle < 2) {
        segs_.back().c12 = true;
        if (st.om_lo & 0x30) {  // compara ou grava Z
            segs_.back().zuse = true;
            segs_.back().zi = st.zi_addr;
        }
    } else {
        segs_.back().c34 = true;
    }
    return uint32_t(states_.size() - 1);
}

void RdpGpu::item(const GpuItem& in) {
    GpuItem it = in;
    if (remap_ && it.state == remap_from_) it.state = remap_to_;
    Segment& sg = segs_.back();
    sg.ymin = std::min(sg.ymin, it.y);
    sg.ymax = std::max(sg.ymax, it.y);
    sg.xmax = std::max(sg.xmax, it.x1);
    items_.push_back(it);
    if (items_.size() >= (flush_every_ ? flush_every_ : kMaxItems)) {
        // A fila cheia vai inteira; o estado atual continua valendo depois,
        // com o indice dele no lote novo para o resto da primitiva.
        const GpuState cur = states_[it.state];
        flush();
        const uint32_t to = state(cur);
        remap_ = true;
        remap_from_ = in.state;
        remap_to_ = to;
    }
}

void RdpGpu::flush() {
    if (items_.empty()) {
        states_.clear();
        segs_.clear();
        ntmem_ = 0;
        return;
    }
    items_total_ += items_.size();
    ++submits_total_;
    // O slot da vez e o do lote mais antigo: os buffers dele so sao
    // reescritos depois que ele acaba (collect). O outro lote segue na GPU.
    const int sl = vk_->slot();
    collect(sl);
    upload_and_dispatch();
    vk_->submit();
    inflight_items_[sl] = uint32_t(items_.size());
    inflight_segs_[sl].swap(segs_);
    states_.clear();
    items_.clear();
    segs_.clear();
    ntmem_ = 0;
}

void RdpGpu::finish() {
    flush();
    wait_and_collect();
}

bool RdpGpu::finish_for(uint64_t ns) {
    flush();
    const int older = vk_->slot();
    for (int sl : {older, older ^ 1}) {
        if (!vk_->wait_slot_for(sl, ns)) return false;
        collect(sl);
    }
    return true;
}

// Espera os lotes enviados, do mais antigo (o do slot da vez) ao mais novo.
void RdpGpu::wait_and_collect() {
    const int older = vk_->slot();
    collect(older);
    collect(older ^ 1);
    vk_->wait();
}

// Espera o lote do slot e copia o COMBINED do ultimo item que desenhou algum
// pixel em 1 ou 2 ciclos (a GPU grava -1 nos outros). Chamado na ordem de
// envio, o COMBINED que fica e o do lote mais novo que desenhou.
void RdpGpu::collect(int slot) {
    vk_->wait_slot(slot);
    inflight_segs_[slot].clear();
    if (!inflight_items_[slot]) return;
    const auto* c = static_cast<const int32_t*>(comb_buf_[slot].map);
    for (uint32_t i = inflight_items_[slot]; i-- > 0;) {
        if (c[i * 4] < 0) continue;
        if (comb_) std::copy(c + i * 4, c + i * 4 + 4, comb_);
        break;
    }
    inflight_items_[slot] = 0;
}

int RdpGpu::seg_ranges(const Segment& sg, Range (&out)[4]) {
    int n = 0;
    if (sg.ymin > sg.ymax) return 0;
    if (sg.ymin < 0) {
        out[0] = {0, 0x1000000};
        return 1;
    }
    // Bytes por pixel menor (inicio da faixa) e maior (fim). O x passa da
    // largura so em listas estranhas; o fim cobre tambem esse caso.
    auto put = [&](uint32_t addr, uint64_t bmin, uint64_t bmax) {
        const uint64_t a = addr & 0xFFFFFF, w = sg.key[1];
        const uint64_t lo = a + uint64_t(sg.ymin) * w * bmin;
        const uint64_t hi = a + std::max(uint64_t(sg.ymax + 1) * w, uint64_t(sg.ymax) * w + uint64_t(std::max(sg.xmax, 0)) + 1) * bmax;
        if (hi - lo >= 0x1000000) {
            out[n++] = {0, 0x1000000};
        } else if (hi > 0x1000000) {  // da a volta nos 24 bits, como os enderecos do shader
            out[n++] = {lo, 0x1000000};
            out[n++] = {0, hi - 0x1000000};
        } else {
            out[n++] = {lo, hi};
        }
    };
    // Cor: 4 bytes em 32 bits, 2 em 16; em 4 e 8 bits o preenchimento e a
    // copia gravam 1 byte e os ciclos 1 e 2 gravam 2.
    const uint32_t size = sg.key[2];
    put(sg.key[0], size == 3 ? 4 : size == 2 || !sg.c34 ? 2 : 1, size == 3 ? 4 : size == 2 || sg.c12 ? 2 : 1);
    if (sg.zuse) put(sg.zi, 2, 2);
    return n;
}

bool RdpGpu::seg_writes(const Segment& sg, uint64_t lo, uint64_t hi) {
    Range v[4];
    const int n = seg_ranges(sg, v);
    for (int i = 0; i < n; ++i)
        if (v[i].first < hi && lo < v[i].second) return true;
    return false;
}

bool RdpGpu::writes(uint64_t lo, uint64_t hi) const {
    // Faixa que da a volta nos 24 bits pode cair em qualquer lugar.
    if (hi > 0x1000000 || lo >= hi) return !segs_.empty() || !inflight_segs_[0].empty() || !inflight_segs_[1].empty();
    for (const Segment& sg : segs_)
        if (seg_writes(sg, lo, hi)) return true;
    for (const auto& v : inflight_segs_)
        for (const Segment& sg : v)
            if (seg_writes(sg, lo, hi)) return true;
    return false;
}

// Listas por linha de cada trecho (contagem por y, depois os indices na
// ordem dos itens) e um despacho por trecho, com barreira entre eles.
void RdpGpu::upload_and_dispatch() {
    const int sl = vk_->slot();  // o lote desse slot ja acabou (flush)
    std::memcpy(states_buf_[sl].map, states_.data(), states_.size() * sizeof(GpuState));
    std::memcpy(items_buf_[sl].map, items_.data(), items_.size() * sizeof(GpuItem));
    std::memcpy(tmem_buf_[sl].map, tmem_vers_.data(), size_t(ntmem_) * 4096);
    rows_.clear();
    ranges_.clear();
    // Linhas y0..y1 do trecho: cor (com a largura em bytes de cada modo
    // usado) e Z, nos enderecos de 24 bits que dao a volta como no shader.
    auto add_rows = [&](const Segment& seg, int y0, int y1) {
        auto push = [&](uint64_t lo, uint64_t hi) {
            if (hi - lo >= 0x1000000) {
                ranges_.emplace_back(0, 0x1000000);
            } else if (hi > 0x1000000) {
                ranges_.emplace_back(lo, 0x1000000);
                ranges_.emplace_back(0, hi - 0x1000000);
            } else {
                ranges_.emplace_back(lo, hi);
            }
        };
        if (y0 < 0) {
            push(0, 0x1000000);
            return;
        }
        const uint64_t w = seg.key[1], xend = std::max<uint64_t>(w, uint64_t(std::max(seg.xmax, 0)) + 1);
        auto put = [&](uint32_t addr, uint64_t b) {
            const uint64_t a = addr & 0xFFFFFF;
            push(a + uint64_t(y0) * w * b, a + (uint64_t(y1) * w + xend) * b);
        };
        const uint32_t size = seg.key[2];
        if (size >= 2) {
            put(seg.key[0], size == 3 ? 4 : 2);
        } else {
            if (seg.c34) put(seg.key[0], 1);
            if (seg.c12) put(seg.key[0], 2);
        }
        if (seg.zuse) put(seg.zi, 2);
    };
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
        // Faixas a copiar: so as linhas com itens (as que o Rdp marcou como
        // escritas, e a CPU espera para mexer nelas), em sequencias de linhas.
        const Segment& seg = segs_[sg];
        for (uint32_t r = 0; r < nrows;) {
            if (!hdr[r * 2 + 1]) {
                ++r;
                continue;
            }
            uint32_t e = r;
            while (e + 1 < nrows && hdr[(e + 1) * 2 + 1]) ++e;
            add_rows(seg, ymin + int(r), ymin + int(e));
            r = e + 1;
        }
    }
    std::memcpy(rows_buf_[sl].map, rows_.data(), rows_.size() * sizeof(uint32_t));

    // Faixas de RDRAM do lote (cortadas no tamanho dela, como o shader faz) e
    // as dos bits ocultos (um byte por 2 da RDRAM), juntas e sem sobreposicao.
    auto merge = [](std::vector<Range>& v, uint64_t limit) {
        for (Range& r : v) r = {std::min(r.first, limit), std::min(r.second, limit)};
        std::sort(v.begin(), v.end());
        size_t n = 0;
        for (const Range& r : v) {
            if (r.first >= r.second) continue;
            if (n && r.first <= v[n - 1].second) v[n - 1].second = std::max(v[n - 1].second, r.second);
            else v[n++] = r;
        }
        v.resize(n);
    };
    std::vector<Range> hid = ranges_;
    for (Range& r : hid) r = {r.first >> 1, (r.second + 1) >> 1};
    merge(ranges_, rdram_size_);
    merge(hid, hidden_size_);
    auto copy = [&](const gfx::VkCompute::Buffer& src, const gfx::VkCompute::Buffer& dst, const std::vector<Range>& v) {
        regions_.clear();
        for (const Range& r : v) regions_.push_back({r.first, r.first, r.second - r.first});
        vk_->copy(src, dst, regions_);
    };
    copy(rdram_buf_, rdram_dev_, ranges_);
    copy(hidden_buf_, hidden_dev_, hid);
    vk_->barrier_transfer_compute(true);
    for (size_t d = 0; d < disps.size(); ++d) {
        if (d) vk_->barrier();
        vk_->dispatch(pipe_[sl], &disps[d].p, disps[d].p.nrows);
    }
    vk_->barrier_transfer_compute(false);
    copy(rdram_dev_, rdram_buf_, ranges_);
    copy(hidden_dev_, hidden_buf_, hid);
}

} // namespace playtendo::pandora
