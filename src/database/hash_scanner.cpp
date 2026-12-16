#include "hash_scanner.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace playtendo::db {
namespace {

// ---------------------------------------------------------------- CRC32 (IEEE 802.3, refletido)
// Implementacao slicing-by-1 portavel. TODO(perf): versao PCLMULQDQ para Zen 2.
struct Crc32Table {
    uint32_t t[256];
    constexpr Crc32Table() : t{} {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[i] = c;
        }
    }
};
constexpr Crc32Table kCrcTable{};

// ---------------------------------------------------------------- SHA-1 (FIPS 180-4)
// Implementacao portavel. TODO(perf): caminho SHA-NI (Zen 2 suporta as instrucoes SHA).
inline uint32_t rol(uint32_t v, int s) { return (v << s) | (v >> (32 - s)); }

inline uint32_t load_be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

void sha1_block(uint32_t h[5], const uint8_t* block) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) w[i] = load_be32(block + i * 4);
    for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999u; }
        else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
        else             { f = b ^ c ^ d;                   k = 0xCA62C1D6u; }
        uint32_t tmp = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = tmp;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

std::string lower_ext(const std::string& name) {
    auto dot = name.find_last_of('.');
    if (dot == std::string::npos) return {};
    std::string ext = name.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return char(std::tolower(ch)); });
    return ext;
}

// Magic do header N64 nos 3 byte orders conhecidos.
enum class N64Order { None, BigEndian, ByteSwapped, LittleEndian };

N64Order n64_order(const uint8_t* d, size_t size) {
    if (size < 4) return N64Order::None;
    if (d[0] == 0x80 && d[1] == 0x37 && d[2] == 0x12 && d[3] == 0x40) return N64Order::BigEndian;    // .z64
    if (d[0] == 0x37 && d[1] == 0x80 && d[2] == 0x40 && d[3] == 0x12) return N64Order::ByteSwapped;  // .v64
    if (d[0] == 0x40 && d[1] == 0x12 && d[2] == 0x37 && d[3] == 0x80) return N64Order::LittleEndian; // .n64
    return N64Order::None;
}

bool has_ines_magic(const uint8_t* d, size_t size) {
    return size >= 16 && d[0] == 'N' && d[1] == 'E' && d[2] == 'S' && d[3] == 0x1A;
}

} // namespace

uint32_t crc32(const uint8_t* data, size_t size, uint32_t seed) {
    uint32_t c = ~seed;
    for (size_t i = 0; i < size; ++i) c = kCrcTable.t[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    return ~c;
}

std::array<uint8_t, 20> sha1(const uint8_t* data, size_t size) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};

    size_t full = size / 64;
    for (size_t i = 0; i < full; ++i) sha1_block(h, data + i * 64);

    // Padding: 0x80, zeros, tamanho em bits (big-endian, 64 bits).
    uint8_t tail[128] = {};
    size_t rem = size - full * 64;
    if (rem) std::memcpy(tail, data + full * 64, rem);
    tail[rem] = 0x80;
    size_t tail_len = (rem < 56) ? 64 : 128;
    uint64_t bits = uint64_t(size) * 8u;
    for (int i = 0; i < 8; ++i) tail[tail_len - 1 - i] = uint8_t(bits >> (i * 8));
    sha1_block(h, tail);
    if (tail_len == 128) sha1_block(h, tail + 64);

    std::array<uint8_t, 20> out{};
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = uint8_t(h[i] >> 24);
        out[i * 4 + 1] = uint8_t(h[i] >> 16);
        out[i * 4 + 2] = uint8_t(h[i] >> 8);
        out[i * 4 + 3] = uint8_t(h[i]);
    }
    return out;
}

System detect_system(const uint8_t* data, size_t size, const std::string& filename_hint) {
    if (has_ines_magic(data, size)) return System::NES;
    if (n64_order(data, size) != N64Order::None) return System::N64;

    const std::string ext = lower_ext(filename_hint);
    if (ext == "nes" || ext == "unf" || ext == "unif") return System::NES;
    if (ext == "sfc" || ext == "smc" || ext == "swc" || ext == "fig") return System::SNES;
    if (ext == "z64" || ext == "v64" || ext == "n64") return System::N64;
    return System::Unknown;
}

RomView normalize_rom(System system, const uint8_t* data, size_t size, std::vector<uint8_t>& scratch) {
    switch (system) {
    case System::NES: {
        if (!has_ines_magic(data, size)) return {data, size}; // dump headerless
        size_t skip = 16;
        if (data[6] & 0x04) skip += 512; // trainer
        if (size < skip) return {};
        return {data + skip, size - skip};
    }
    case System::SNES: {
        if (size % 1024 == 512) {
            if (size == 512) return {};
            return {data + 512, size - 512};
        }
        return {data, size};
    }
    case System::N64: {
        const N64Order order = n64_order(data, size);
        if (order == N64Order::None || size % 4 != 0) return {};
        if (order == N64Order::BigEndian) return {data, size};
        scratch.resize(size);
        if (order == N64Order::ByteSwapped) {
            for (size_t i = 0; i < size; i += 2) {
                scratch[i] = data[i + 1];
                scratch[i + 1] = data[i];
            }
        } else {
            for (size_t i = 0; i < size; i += 4) {
                scratch[i] = data[i + 3];
                scratch[i + 1] = data[i + 2];
                scratch[i + 2] = data[i + 1];
                scratch[i + 3] = data[i];
            }
        }
        return {scratch.data(), size};
    }
    case System::Unknown:
        break;
    }
    return {};
}

RomHash hash_rom(const uint8_t* data, size_t size, System system, const std::string& filename_hint) {
    RomHash out;
    if (system == System::Unknown) system = detect_system(data, size, filename_hint);
    out.system = system;
    if (system == System::Unknown) return out;

    std::vector<uint8_t> scratch;
    const RomView rom = normalize_rom(system, data, size, scratch);
    if (rom.size == 0) {
        out.system = System::Unknown;
        return out;
    }
    out.crc32 = crc32(rom.data, rom.size);
    out.sha1 = sha1(rom.data, rom.size);
    return out;
}

std::string RomHash::crc32_hex() const {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string s(8, '0');
    for (int i = 0; i < 8; ++i) s[7 - i] = kHex[(crc32 >> (i * 4)) & 0xF];
    return s;
}

std::string RomHash::sha1_hex() const {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    s.reserve(40);
    for (uint8_t b : sha1) {
        s.push_back(kHex[b >> 4]);
        s.push_back(kHex[b & 0xF]);
    }
    return s;
}

} // namespace playtendo::db
