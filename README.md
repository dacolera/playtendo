# playtendo

Emulador unificado NES / SNES / N64 para PS5 (homebrew), com cores escritos do zero
em C++20, pipeline Vulkan e perfis automáticos por hash de ROM. Especificação
completa em [`docs/SPEC.md`](docs/SPEC.md).

## Compatibilidade

Listas de jogos testados, com filtros e a comparação das suítes de teste com o
Mesen2, publicadas no GitHub Pages:

- [Site do projeto](https://dacolera.github.io/playtendo/)
- [Vega (NES): compatibilidade](https://dacolera.github.io/playtendo/compat/vega.html)
- [Atlas (SNES): compatibilidade](https://dacolera.github.io/playtendo/compat/atlas.html)
- [Pandora (N64): compatibilidade](https://dacolera.github.io/playtendo/compat/pandora.html)

Os dados saem das varreduras automáticas (`tools/vega_sweep.sh`,
`tools/atlas_sweep.sh`) e das suítes de `tools/bench`, convertidos por
`tools/compat/build_compat.py` para `docs/compat/data/`. Nenhuma ROM, BIOS ou
imagem de jogo vai para o repositório.

## Cores

| Console | Core | Pasta | Estado |
| --- | --- | --- | --- |
| NES / Famicom | Vega | `src/cores/vega` | CPU, PPU e APU ciclo a ciclo; centenas de mappers, UNIF, Famicom Disk System, Vs. System, áudio de expansão (VRC6, VRC7, MMC5, N163, Sunsoft 5B, FDS) |
| SNES / Super Famicom | Atlas | `src/cores/atlas` | CPU, PPU, SMP e DSP; coprocessadores Super FX, SA-1, DSP-1 a 4 e ST010/011 (uPD7725/96050), Cx4, S-DD1, OBC1, ST018 (ARM) e MSU-1 |
| Nintendo 64 | Pandora | `src/cores/pandora` | Em construção: CPU VR4300 (COP0, TLB, FPU), RSP (unidade escalar e vetorial), RDP em software (triângulos, retângulos, texturas, TLUT, combiner, blender, Z-buffer), barramento, RDRAM, PI, SI/PIF, VI e AI; boot pelo IPL3 do cartucho. |

Todos seguem o contrato `src/core_interface/icore.hpp` (4 controles, timing,
firmwares, saves, save states, vibração e mídia externa) e priorizam emulação de
baixo nível: alto nível só quando a de baixo nível for impossível.

## Estado das outras partes

| Módulo | Status |
| --- | --- |
| `src/database` | Hash de ROM (CRC32, SHA-1, normalização iNES/SMC/N64) e banco de placas do NES por SHA-1 (`assets/db/nes_carts.tsv`) |
| `tools/` | `vega_run` e `atlas_run` (execução sem tela, capturas, traces, varreduras), `vega_probe` (detecção de placa), `romhash`, `bench` (comparação com Mesen2 e cores libretro) |
| `cmake/toolchains/ps5.cmake` | Placeholder, SDK ainda não definido |
| `platform_ps5`, `gfx_vulkan` | Vazios |

## Build de host (Linux)

Requer CMake 3.20+ e GCC 10+ ou Clang 14+. Sem compilador novo no sistema, o Zig
serve como toolchain (traz Clang e libc++): `pip install cmake ninja ziglang`.

```sh
cmake -S . -B build -G Ninja      # ou: CC="zig cc" CXX="zig c++" cmake ...
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/romhash caminho/da/rom.z64
./build/vega_run jogo.nes --frames 600 --png tela.png
./build/atlas_run jogo.sfc --frames 600 --png tela.png
```

## Steam Deck

`tools/deck/build.sh` compila o player do Pandora (`pandora_play`) com o Zig para
o Deck (glibc 2.28, Zen 2) e gera `dist/playtendo-deck.tar.gz`. No Deck:

```sh
tar xzf playtendo-deck.tar.gz && ./playtendo/install.sh
```

O instalador copia para `~/Applications/playtendo` e, com o ES-DE (EmuDeck),
registra o Pandora como emulador alternativo do Nintendo 64, sem mudar o padrão.
Lê ROMs soltas, `.zip` e `.7z`; Select + Start sai gravando os saves. Detalhes em
`tools/deck/README.txt`.

## Regras de identificação de ROM

A chave do banco é o SHA-1 da ROM normalizada:

- **NES:** remove o header iNES/NES 2.0 (16 bytes) e o trainer (512 bytes), quando houver.
- **SNES:** remove o header de copiadora (512 bytes) quando `tamanho % 1024 == 512`.
- **N64:** converte `.v64` e `.n64` para big-endian (`.z64`) antes do hash.

## Licença

BSD 3-Clause, copyright dacolera. Ver [`LICENSE`](LICENSE).
