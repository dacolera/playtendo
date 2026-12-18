#pragma once
// Provedor de midia auxiliar para as ferramentas de linha de comando: os
// arquivos irmaos da ROM (mesmo nome sem extensao + sufixo) lidos do disco.
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

#include "core_interface/icore.hpp"

namespace playtendo::tools {

class DiskFile final : public MediaFile {
public:
    explicit DiskFile(std::FILE* f) : f_(f) {
        std::fseek(f_, 0, SEEK_END);
        size_ = uint64_t(std::ftell(f_));
    }
    ~DiskFile() override { std::fclose(f_); }
    uint64_t size() const override { return size_; }
    size_t read(uint64_t offset, uint8_t* dst, size_t n) override {
        if (offset >= size_) return 0;
        std::fseek(f_, long(offset), SEEK_SET);
        return std::fread(dst, 1, n, f_);
    }

private:
    std::FILE* f_;
    uint64_t size_ = 0;
};

class SiblingFiles final : public MediaProvider {
public:
    explicit SiblingFiles(std::string rom_path) {
        const auto slash = rom_path.find_last_of('/');
        const auto dot = rom_path.find_last_of('.');
        stem_ = (dot != std::string::npos && (slash == std::string::npos || dot > slash)) ? rom_path.substr(0, dot) : rom_path;
    }
    std::unique_ptr<MediaFile> open(std::string_view suffix) override {
        std::FILE* f = std::fopen((stem_ + std::string(suffix)).c_str(), "rb");
        return f ? std::make_unique<DiskFile>(f) : nullptr;
    }

private:
    std::string stem_;
};

} // namespace playtendo::tools
