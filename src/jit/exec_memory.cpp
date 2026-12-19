#include "jit/exec_memory.hpp"

#if defined(__unix__) || defined(__APPLE__)
#include <sys/mman.h>
#endif

namespace playtendo::jit {
namespace {

void* default_alloc(size_t size) {
#if (defined(__unix__) || defined(__APPLE__)) && defined(__x86_64__)
    void* p = mmap(nullptr, size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? nullptr : p;
#else
    (void)size;
    return nullptr;
#endif
}

void default_release(void* ptr, size_t size) {
#if (defined(__unix__) || defined(__APPLE__)) && defined(__x86_64__)
    if (ptr) munmap(ptr, size);
#else
    (void)ptr;
    (void)size;
#endif
}

ExecAllocator g_alloc{default_alloc, default_release};

} // namespace

void set_exec_allocator(const ExecAllocator* allocator) {
    g_alloc = allocator ? *allocator : ExecAllocator{default_alloc, default_release};
}

void* exec_alloc(size_t size) { return g_alloc.alloc ? g_alloc.alloc(size) : nullptr; }

void exec_release(void* ptr, size_t size) {
    if (g_alloc.release) g_alloc.release(ptr, size);
}

} // namespace playtendo::jit
