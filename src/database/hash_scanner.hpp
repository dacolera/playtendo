#pragma once
// Identificacao de ROM: normalizacao (remocao de header / byte order) + CRC32 + SHA-1.
//
// O nucleo trabalha com (ponteiro, tamanho) para nao depender de <span> no host;
// overloads com std::span existem quando a biblioteca padrao oferece.
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>
#include <version>
#if defined(__cpp_lib_span)
#include <span>
#endif

namespace playtendo::db {

enum class System : uint8_t { Unknown, NES, SNES, N64 };

struct RomView {
    const uint8_t* data = nullptr;
    size_t size = 0;
};

struct RomHash {
    System system = System::Unknown;
    uint32_t crc32 = 0;
    std::array<uint8_t, 20> sha1{};

    std::string crc32_hex() const; // 8 digitos, maiusculo (padrao No-Intro)
    std::string sha1_hex() const;  // 40 digitos, minusculo
};

// Hashes primitivos.
uint32_t crc32(const uint8_t* data, size_t size, uint32_t seed = 0);
std::array<uint8_t, 20> sha1(const uint8_t* data, size_t size);

// Deduz o sistema pelo conteudo (magic do iNES, magic do header N64) e, se
// inconclusivo, pela extensao do arquivo (".sfc", ".smc", ...). Sem extensao e
// sem magic, retorna Unknown.
System detect_system(const uint8_t* data, size_t size, const std::string& filename_hint = {});

// Devolve a ROM "pura" usada como chave do banco:
//  - NES: remove header iNES/NES 2.0 (16 bytes) e trainer (512 bytes) se presente.
//  - SNES: remove header de copiadora de 512 bytes quando size % 1024 == 512.
//  - N64: converte .v64 (byte-swap 16 bits) e .n64 (little-endian 32 bits) para
//         big-endian .z64. Nesse caso a conversao vai para `scratch` e a view
//         aponta para ele.
// Formato invalido retorna view vazia.
RomView normalize_rom(System system, const uint8_t* data, size_t size, std::vector<uint8_t>& scratch);

// normalize_rom + crc32 + sha1. system == Unknown faz detect_system antes.
RomHash hash_rom(const uint8_t* data, size_t size, System system = System::Unknown,
                 const std::string& filename_hint = {});

#if defined(__cpp_lib_span)
inline RomHash hash_rom(std::span<const uint8_t> rom, System system = System::Unknown,
                        const std::string& filename_hint = {}) {
    return hash_rom(rom.data(), rom.size(), system, filename_hint);
}
#endif

} // namespace playtendo::db
