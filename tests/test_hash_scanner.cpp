// Testes do hash_scanner com vetores oficiais (FIPS 180 / CRC-32 "check").
#include "database/hash_scanner.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace playtendo::db;

static int g_failures = 0;
#define EXPECT(cond)                                                          \
    do {                                                                      \
        if (!(cond)) {                                                        \
            std::fprintf(stderr, "FALHOU %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                     \
        }                                                                     \
    } while (0)

static std::string hex(const std::array<uint8_t, 20>& h) {
    RomHash r;
    r.sha1 = h;
    return r.sha1_hex();
}

static const uint8_t* u8(const char* s) { return reinterpret_cast<const uint8_t*>(s); }

static void test_primitives() {
    EXPECT(crc32(u8("123456789"), 9) == 0xCBF43926u);
    EXPECT(crc32(nullptr, 0) == 0u);

    EXPECT(hex(sha1(u8(""), 0)) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    EXPECT(hex(sha1(u8("abc"), 3)) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    const char* two_blocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    EXPECT(hex(sha1(u8(two_blocks), std::strlen(two_blocks))) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    std::vector<uint8_t> million(1000000, 'a');
    EXPECT(hex(sha1(million.data(), million.size())) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

static std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = uint8_t(i * 31u + seed);
    return v;
}

static void test_nes() {
    auto prg = pattern(32 * 1024, 7);
    const RomHash raw = hash_rom(prg.data(), prg.size(), System::NES);

    std::vector<uint8_t> ines = {'N', 'E', 'S', 0x1A, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    ines.insert(ines.end(), prg.begin(), prg.end());
    const RomHash headered = hash_rom(ines.data(), ines.size());
    EXPECT(headered.system == System::NES);
    EXPECT(headered.sha1 == raw.sha1);
    EXPECT(headered.crc32 == raw.crc32);

    std::vector<uint8_t> trainer = {'N', 'E', 'S', 0x1A, 2, 1, 0x04, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    trainer.resize(trainer.size() + 512, 0xEE);
    trainer.insert(trainer.end(), prg.begin(), prg.end());
    EXPECT(hash_rom(trainer.data(), trainer.size()).sha1 == raw.sha1);
}

static void test_snes() {
    auto rom = pattern(512 * 1024, 3);
    const RomHash clean = hash_rom(rom.data(), rom.size(), System::Unknown, "Jogo.SFC");
    EXPECT(clean.system == System::SNES);

    std::vector<uint8_t> smc(512, 0);
    smc.insert(smc.end(), rom.begin(), rom.end());
    const RomHash copier = hash_rom(smc.data(), smc.size(), System::Unknown, "jogo.smc");
    EXPECT(copier.system == System::SNES);
    EXPECT(copier.sha1 == clean.sha1);

    EXPECT(hash_rom(rom.data(), rom.size()).system == System::Unknown); // sem magic, sem extensao
}

static void test_n64() {
    auto z64 = pattern(1024 * 1024, 11);
    z64[0] = 0x80; z64[1] = 0x37; z64[2] = 0x12; z64[3] = 0x40;

    std::vector<uint8_t> v64(z64.size()), n64(z64.size());
    for (size_t i = 0; i < z64.size(); i += 2) { v64[i] = z64[i + 1]; v64[i + 1] = z64[i]; }
    for (size_t i = 0; i < z64.size(); i += 4)
        for (int k = 0; k < 4; ++k) n64[i + k] = z64[i + 3 - k];

    const RomHash a = hash_rom(z64.data(), z64.size());
    const RomHash b = hash_rom(v64.data(), v64.size());
    const RomHash c = hash_rom(n64.data(), n64.size());
    EXPECT(a.system == System::N64);
    EXPECT(b.system == System::N64);
    EXPECT(c.system == System::N64);
    EXPECT(a.sha1 == b.sha1);
    EXPECT(a.sha1 == c.sha1);
    EXPECT(a.sha1 == sha1(z64.data(), z64.size()));

    std::vector<uint8_t> odd(z64.begin(), z64.begin() + 6); // tamanho nao multiplo de 4
    EXPECT(hash_rom(odd.data(), odd.size()).system == System::Unknown);
}

static void test_hex_format() {
    RomHash r;
    r.crc32 = 0x0000ABCDu;
    EXPECT(r.crc32_hex() == "0000ABCD");
}

int main() {
    test_primitives();
    test_nes();
    test_snes();
    test_n64();
    test_hex_format();
    if (g_failures) {
        std::fprintf(stderr, "%d falha(s)\n", g_failures);
        return 1;
    }
    std::puts("test_hash_scanner: OK");
    return 0;
}
