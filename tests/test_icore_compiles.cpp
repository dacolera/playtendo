// Garante que o contrato compila sozinho em C++20 estrito.
#include "core_interface/icore.hpp"

static_assert(playtendo::kMaxPorts == 4);
int main() { return 0; }
