#pragma once
// Alocador alinhado a 64 KB, com o tamanho arredondado para o mesmo multiplo:
// a RDRAM e os bits ocultos do RDP ficam em memoria que a GPU pode importar
// (VK_EXT_external_memory_host exige endereco e tamanho alinhados).
#include <cstddef>
#include <cstdlib>
#include <new>

namespace playtendo::pandora {

template <class T> struct PageAlloc {
    using value_type = T;
    static constexpr size_t kAlign = 65536;
    PageAlloc() = default;
    template <class U> PageAlloc(const PageAlloc<U>&) {}
    T* allocate(size_t n) {
        const size_t bytes = (n * sizeof(T) + kAlign - 1) & ~(kAlign - 1);
        void* p = std::aligned_alloc(kAlign, bytes ? bytes : kAlign);
        if (!p) throw std::bad_alloc();
        return static_cast<T*>(p);
    }
    void deallocate(T* p, size_t) { std::free(p); }
    // Bytes realmente reservados para n elementos.
    static size_t capacity_bytes(size_t n) { return (n * sizeof(T) + kAlign - 1) & ~(kAlign - 1); }
    template <class U> bool operator==(const PageAlloc<U>&) const { return true; }
};

} // namespace playtendo::pandora
