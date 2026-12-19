#pragma once
// Memoria executavel para os recompiladores. No Linux vem de mmap com
// leitura, escrita e execucao; no PS5 a camada da plataforma instala o seu
// alocador (paginas RWX obtidas com elevacao de privilegio) antes de criar
// os cores. Sem memoria executavel os cores caem no interpretador.
#include <cstddef>
#include <cstdint>

namespace playtendo::jit {

struct ExecAllocator {
    void* (*alloc)(size_t size) = nullptr;
    void (*release)(void* ptr, size_t size) = nullptr;
};

// Troca o alocador (chamar antes de criar os cores). nullptr volta ao padrao.
void set_exec_allocator(const ExecAllocator* allocator);

// Devolve memoria RWX ou nullptr se a plataforma nao permitir.
void* exec_alloc(size_t size);
void exec_release(void* ptr, size_t size);

} // namespace playtendo::jit
