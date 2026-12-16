# playtendo

Emulador unificado NES / SNES / N64 para PS5 (homebrew), com cores escritos do zero
em C++20, pipeline Vulkan e perfis automáticos por hash de ROM. Especificação
completa em [`docs/SPEC.md`](docs/SPEC.md).

## Estado atual

| Módulo | Status |
| --- | --- |
| `src/core_interface/icore.hpp` | Contrato v2: 4 controles, timing, firmwares, saves, vibração |
| `src/database/hash_scanner` | Pronto: CRC32, SHA-1, normalização iNES/SMC/N64, com testes |
| `assets/db/schema.sql` | Schema da spec + índice por CRC32 |
| `tools/romhash` | Gera CRC32/SHA-1 de dumps para alimentar o `games.db` |
| `cmake/toolchains/ps5.cmake` | Placeholder, SDK ainda não definido |
| `platform_ps5`, `gfx_vulkan`, `cores/{vega,atlas,pandora}` | Vazios |

## Cores

| Console | Core | Pasta |
| --- | --- | --- |
| NES | Vega | `src/cores/vega` |
| SNES | Atlas | `src/cores/atlas` |
| Nintendo 64 | Pandora | `src/cores/pandora` |

## Build de host (Linux)

Requer CMake 3.20+ e GCC 10+ ou Clang 14+. Sem compilador novo no sistema, o Zig
serve como toolchain (traz Clang e libc++): `pip install cmake ninja ziglang`.

```sh
cmake -S . -B build -G Ninja      # ou: CC="zig cc" CXX="zig c++" cmake ...
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/romhash caminho/da/rom.z64
```

## Regras de identificação de ROM

A chave do banco é o SHA-1 da ROM normalizada:

- **NES:** remove o header iNES/NES 2.0 (16 bytes) e o trainer (512 bytes), quando houver.
- **SNES:** remove o header de copiadora (512 bytes) quando `tamanho % 1024 == 512`.
- **N64:** converte `.v64` e `.n64` para big-endian (`.z64`) antes do hash.

## Licença

BSD 3-Clause, copyright dacolera. Ver [`LICENSE`](LICENSE).
