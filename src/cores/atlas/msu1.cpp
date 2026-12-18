#include "msu1.hpp"

#include <algorithm>
#include <string>

namespace playtendo::atlas {
namespace {
constexpr size_t kCache = 64 * 1024;
constexpr char kId[6] = {'S', '-', 'M', 'S', 'U', '1'};
constexpr uint8_t kRevision = 1;
} // namespace

bool Msu1::attach(MediaProvider* media) {
    media_ = media;
    data_.reset();
    pcm_.reset();
    pcm_track_ = 0xFFFF;
    if (media_) data_ = media_->open(".msu");
    data_cache_.assign(kCache, 0);
    pcm_cache_.assign(kCache, 0);
    data_cache_base_ = pcm_cache_base_ = ~0ull;
    return present();
}

void Msu1::power() {
    st_ = Msu1State{};
    pcm_.reset();
    pcm_track_ = 0xFFFF;
}

uint8_t Msu1::data_byte(uint32_t offset) {
    if (!data_ || offset >= data_->size()) return 0;
    const uint64_t base = offset & ~uint64_t(kCache - 1);
    if (base != data_cache_base_) {
        const size_t got = data_->read(base, data_cache_.data(), kCache);
        std::fill(data_cache_.begin() + long(got), data_cache_.end(), 0);
        data_cache_base_ = base;
    }
    return data_cache_[offset - base];
}

uint8_t Msu1::read(uint16_t addr) {
    switch (addr & 7) {
    case 0:
        // Busca e troca de faixa sao instantaneas: os bits de ocupado ficam em 0.
        return uint8_t((st_.repeat ? 0x20 : 0) | (st_.playing ? 0x10 : 0) | (st_.missing ? 0x08 : 0) | kRevision);
    case 1: return data_byte(st_.data_offset++);
    default: return uint8_t(kId[(addr & 7) - 2]);
    }
}

void Msu1::write(uint16_t addr, uint8_t v) {
    switch (addr & 7) {
    case 0: case 1: case 2: case 3: {
        const int sh = (addr & 3) * 8;
        st_.seek_latch = (st_.seek_latch & ~(0xFFu << sh)) | (uint32_t(v) << sh);
        if ((addr & 7) == 3) st_.data_offset = st_.seek_latch;
        break;
    }
    case 4: st_.track_latch = uint16_t((st_.track_latch & 0xFF00) | v); break;
    case 5:
        st_.track_latch = uint16_t((st_.track_latch & 0x00FF) | (v << 8));
        st_.track = st_.track_latch;
        st_.playing = 0;
        st_.repeat = 0;
        st_.audio_pos = 0;
        st_.frac = 0;
        open_track();
        break;
    case 6: st_.volume = v; break;
    default:
        if (st_.missing) break;
        st_.playing = v & 1;
        st_.repeat = (v >> 1) & 1;
        break;
    }
}

void Msu1::open_track() {
    pcm_.reset();
    pcm_track_ = st_.track;
    pcm_samples_ = 0;
    pcm_cache_base_ = ~0ull;
    st_.missing = 1;
    st_.loop_point = 0;
    if (!media_) return;
    pcm_ = media_->open("-" + std::to_string(st_.track) + ".pcm");
    if (!pcm_ || pcm_->size() < 8) {
        pcm_.reset();
        return;
    }
    uint8_t h[8] = {};
    if (pcm_->read(0, h, 8) != 8 || h[0] != 'M' || h[1] != 'S' || h[2] != 'U' || h[3] != '1') {
        pcm_.reset();
        return;
    }
    st_.loop_point = uint32_t(h[4] | h[5] << 8 | h[6] << 16 | uint32_t(h[7]) << 24);
    pcm_samples_ = uint32_t((pcm_->size() - 8) / 4);
    st_.missing = 0;
}

void Msu1::after_load() {
    if (st_.track != pcm_track_ || !pcm_) {
        const Msu1State keep = st_;
        open_track();
        st_ = keep;
    }
}

bool Msu1::sample(uint32_t index, int16_t& l, int16_t& r) {
    if (!pcm_ || index >= pcm_samples_) return false;
    const uint64_t off = 8 + uint64_t(index) * 4;
    const uint64_t base = off & ~uint64_t(kCache - 1);
    if (base != pcm_cache_base_) {
        const size_t got = pcm_->read(base, pcm_cache_.data(), kCache);
        std::fill(pcm_cache_.begin() + long(got), pcm_cache_.end(), 0);
        pcm_cache_base_ = base;
    }
    const uint8_t* p = &pcm_cache_[off - base];
    l = int16_t(p[0] | p[1] << 8);
    r = int16_t(p[2] | p[3] << 8);
    return true;
}

void Msu1::mix(int16_t* out, size_t frames) {
    if (!present() || !st_.playing || st_.missing) return;
    if (pcm_track_ != st_.track) after_load();
    // 44100/32000 em 16.16; interpolacao linear entre amostras vizinhas.
    constexpr uint32_t kStep = uint32_t((44100ull << 16) / 32000);
    for (size_t i = 0; i < frames && st_.playing; ++i) {
        int16_t l0 = 0, r0 = 0, l1 = 0, r1 = 0;
        if (!sample(st_.audio_pos, l0, r0)) {
            if (st_.repeat && st_.loop_point < pcm_samples_) {
                st_.audio_pos = st_.loop_point;
                --i;
                continue;
            }
            st_.playing = 0;
            break;
        }
        if (!sample(st_.audio_pos + 1, l1, r1)) { l1 = l0; r1 = r0; }
        const int32_t f = int32_t(st_.frac);
        const int32_t l = l0 + ((l1 - l0) * f >> 16), r = r0 + ((r1 - r0) * f >> 16);
        const int32_t vol = st_.volume;
        auto clamp = [](int32_t x) { return int16_t(std::clamp(x, -32768, 32767)); };
        out[i * 2] = clamp(out[i * 2] + l * vol / 255);
        out[i * 2 + 1] = clamp(out[i * 2 + 1] + r * vol / 255);
        st_.frac += kStep;
        st_.audio_pos += st_.frac >> 16;
        st_.frac &= 0xFFFF;
    }
}

} // namespace playtendo::atlas
