#pragma once
// Estado do Vega e serializado com memcpy (save state, Run-Ahead). Bytes de
// padding entrariam no save state com o lixo que estivesse na pilha quando a
// struct foi atribuida (x = T{}), e o mesmo jogo com as mesmas entradas
// geraria save states diferentes. Toda struct de estado declara o padding
// explicitamente e passa por estas checagens em tempo de compilacao.
#include <type_traits>

namespace playtendo::vega {

// Structs so de inteiros: o compilador prova que nao ha padding.
template <class T>
inline constexpr bool kPodStateOk = std::is_trivially_copyable_v<T> && std::has_unique_object_representations_v<T>;

} // namespace playtendo::vega
