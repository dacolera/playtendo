# PROJECT SPECIFICATION: Unified Retro Console Emulator for PS5 (NES / SNES / N64)

## 1. Visão Geral do Produto
Desenvolver um emulador nativo, unificado e de altíssima precisão para **PlayStation 5 (Jailbreak / FreeBSD-Orbis)** suportando **NES (8-bit)**, **SNES (16-bit)** e **Nintendo 64 (64-bit)**.

### Filosofia Central: "Zero-Config / Console-Grade UX"
* **Sem opções técnicas para o usuário:** O jogador não deve ver menus de cores, plugins, latência de áudio, sincronização de frames ou parâmetros de recompilação.
* **Inteligência Interna:** O sistema identifica cada jogo pelo hash da ROM e aplica silenciosamente o perfil perfeito de hardware, controles, overclock seguro, correções e pipeline gráfico.
* **Arquitetura Limpa e Proprietária:** Todos os três núcleos (cores) serão escritos **do zero** em C++ moderno (C++20/23), sem amarras com códigos legados (sem especificação de plugins Zilmar, sem abstrações pesadas estilo Libretro).

---

## 2. Premissas Técnicas Inegociáveis

1. **Acurácia Total (Cycle-Accurate / Low-Level Emulation):**
   * **NES & SNES:** Emulação estrita por ciclo/dot (nível *Mesen* / *bsnes*). Zero atalhos de renderização por scanline inteira para garantir suporte nativo a efeitos mid-scanline (ex.: *A.S.P.: Air Strike Patrol*). Suporte nativo aos chips de aprimoramento do SNES (Super FX, SA-1, S-DD1, DSP-1/2/3/4, CX4) e mappers complexos do NES.
   * **Nintendo 64:** Arquitetura monolítica sem plugins. Sincronização precisa entre CPU (NEC VR4300), barramento RDRAM, RSP e RDP. Emulação de baixo nível (LLE) para microcódigos customizados (ex.: *Factor 5*, *Boss Game Studios*) e efeitos de framebuffer (ex.: *Rare*, *Pokémon Stadium 2*).
   * **Regra geral: LLE sempre.** Todo componente é emulado em baixo nível, a não ser que isso seja impossível. HLE só entra como alternativa quando falta algo que não pode ser distribuído junto, e nunca como atalho de desempenho. Casos conhecidos:
     * Firmware interno de coprocessadores do SNES (DSP-1/2/3/4, ST010/ST011, ST018, CX4): LLE quando o usuário tiver o dump do firmware; HLE só sem ele.
     * Boot do N64 pela ROM do PIF: LLE com o dump; boot simulado só sem ele.
     * BIOS do Famicom Disk System: necessária para FDS.
     * Firmwares e BIOS nunca entram no repositório. São detectados automaticamente nas pastas de ROM, sem configuração do usuário.
2. **Run-Ahead Nativo (Zero Input Lag):**
   * Como o PS5 possui 8 núcleos Zen 2, os cores de **NES** e **SNES** devem suportar serialização de estado ultrarrápida (Save State em memória RAM na casa dos microssegundos) para executar **1 a 2 frames de Run-Ahead** em paralelo, entregando tempo de resposta superior ao hardware original em TVs modernas.
   * No **N64**, ativar Run-Ahead apenas quando o orçamento de frame permitir e a serialização de estado da RDRAM for determinística e rápida o suficiente para manter 60 FPS cravados.
3. **Elevação JIT (Just-In-Time) no PS5:**
   * Uso obrigatório de alocação de memória RWX (Read-Write-Execute) via syscalls/payload de elevação de privilégio do PS5 para o **Dynarec x86-64** do N64 (CPU MIPS VR4300 e vetores do RSP).
4. **Pipeline Gráfico Unificado em Vulkan:**
   * Todo o renderizador (UI + emulação) roda sobre **Vulkan** otimizado para a GPU RDNA 2 do PS5.
   * **2D (NES/SNES):** Upscaling 4K com *Integer Scaling* perfeito + shaders de preservação de borda / CRT calibrados para OLED/4K.
   * **3D (N64):** Emulação precisa do RDP via Vulkan Compute (estilo *paraLLEl-RDP*) combinada com upscaling interno de resolução (2x/4x) e remoção opcional do filtro bilinear de 3 pontos.

---

## 3. Arquitetura do Sistema (Monolítica & Modular)

```text
/playtendo
├── /src
│   ├── /platform_ps5          # Camada de abstração do SO (Orbis/FreeBSD)
│   │   ├── jit_allocator.cpp  # Gerenciamento de páginas RWX com elevação de privilégio
│   │   ├── dualsense.cpp      # Leitura de inputs, giroscópio (Zapper/Mouse) e haptics
│   │   ├── storage.cpp        # Leitura de ROMs via SSD interno (/data) e USB (/mnt/usb*)
│   │   └── audio_out.cpp      # Saída de áudio de baixa latência (48kHz dinâmico)
│   │
│   ├── /gfx_vulkan            # Motor Gráfico Unificado em Vulkan
│   │   ├── vk_context.cpp     # Inicialização Vulkan, Swapchain 4K e Command Buffers
│   │   ├── pipeline_2d.cpp    # Shaders de upscaling 2D (Pixel Perfect / CRT-OLED)
│   │   ├── pipeline_n64.cpp   # Compute Shaders RDP + Upscale 3D + Filtros VI
│   │   └── ui_renderer.cpp    # Interface minimalista 60 FPS (Capas e Menu Rápido)
│   │
│   ├── /core_interface        # Interface C++ pura e determinística para os cores
│   │   └── icore.hpp          # Contrato: reset(), run_frame(), serialize(), unserialize()
│   │
│   ├── /cores                 # Implementação 100% do zero (Zero Legado)
│   │   ├── /vega              # NES: CPU 6502 cycle-accurate, PPU dot-accurate, APU, Mappers
│   │   ├── /atlas             # SNES: CPU 65C816, PPU, SPC700, Coprocessadores (SA-1, SuperFX)
│   │   └── /pandora           # N64: VR4300 Dynarec, Bus/RDRAM timing, RSP Dynarec, RDP
│   │
│   ├── /database              # Motor de Identificação e Perfis Automáticos
│   │   ├── hash_scanner.cpp   # Cálculo rápido de CRC32 / SHA-1 (ignorando headers iNES/SMC)
│   │   └── profile_loader.cpp # Leitura do banco SQLite/JSON embutido
│   │
│   └── main.cpp               # Loop principal, gerenciamento de Run-Ahead e Audio Sync
│
├── /assets
│   ├── /db                    # Banco de dados de perfis (games.db)
│   └── /shaders               # Shaders GLSL/HLSL pré-compilados para SPIR-V
└── CMakeLists.txt             # Toolchain Clang/LLVM direcionado para x86_64-scei-ps5
```

### Codinomes dos cores
Internamente (pastas, namespaces, classes, logs e mensagens de commit) cada core usa um codinome:

| Console | Core |
| --- | --- |
| NES (Nintendinho) | **Vega** |
| SNES | **Atlas** |
| Nintendo 64 | **Pandora** |

O nome do console continua sendo usado onde o assunto é o sistema e não o core: coluna `system` do `games.db` (`'NES'`, `'SNES'`, `'N64'`), detecção de ROM e textos para o usuário.

---

## 4. Contrato dos Cores (`icore.hpp`)
Para que o sistema de **Run-Ahead** e o **Menu Rápido** funcionem de forma idêntica nos três consoles sem vazamento de memória ou dessincronização, todo core escrito do zero deve obedecer rigorosamente à interface em [`src/core_interface/icore.hpp`](../src/core_interface/icore.hpp) (namespace `playtendo`).

Versão 2 do contrato (16/12/2026). Em relação à versão original desta especificação:

* **Até 4 controles:** `run_frame` recebe um `InputFrame` com 4 portas (N64 e multitap do SNES).
* **Botões padronizados:** enum `Button` define o bitmask de `InputState::buttons`.
* **Timing:** `av_info()` informa quadros por segundo, taxa de áudio, resolução máxima e região (NTSC, PAL, Dendy).
* **Firmwares:** `set_firmware()` recebe dumps opcionais (BIOS do FDS, coprocessadores do SNES, PIF do N64), conforme a regra de LLE da premissa 1.
* **Saves do cartucho:** `battery_ram()` expõe SRAM, EEPROM ou FlashRAM para a plataforma gravar.
* **Formatos fixos:** vídeo em XRGB8888 (`const uint32_t*`); áudio estéreo intercalado em int16.
* **Vibração:** `rumble(port)` devolve a intensidade pedida pelo jogo.

Continuam valendo: `load_rom`, `reset`, `run_frame(input, render_video)`, `state_size`, `serialize` e `unserialize` sem alocação durante o jogo.

Determinismo do save state (obrigatório em todo core):

* **Mesmos bytes:** o mesmo jogo, a partir do power-on e com as mesmas entradas, gera exatamente os mesmos bytes em `serialize`. Replays e ferramentas como o ReplayBaker do retrox comparam estados bit a bit.
* **Sem padding:** estado serializado com `memcpy` não pode ter bytes de padding, que levariam lixo da pilha para o save state. No Vega, o padding é declarado explicitamente e conferido em tempo de compilação (`src/cores/vega/pod_state.hpp`).
* **`reset(true)` é um power cycle:** ligar depois de jogar dá o mesmo estado de ligar do zero, inclusive registradores do mapper. Só a RAM com bateria sobrevive.

### Extensão opcional: mapa de memória (`imemory_map.hpp`)

Ferramentas externas (conquistas, desafios, trapaças, depuração) leem e escrevem a RAM do jogo por uma interface separada, [`src/core_interface/imemory_map.hpp`](../src/core_interface/imemory_map.hpp). Ela **não faz parte do `ICore`**: o core implementa as duas interfaces, quem precisa descobre a extensão com `dynamic_cast<IMemoryMap*>`, e um core sem ela continua válido.

* **`memory_regions()`:** regiões no mapa lógico de cada console, o mesmo que o RetroAchievements usa depois de dobrar espelhos. No Vega, a RAM interna fica em `0x0000-0x07FF` e a RAM do cartucho em `0x6000`, quando existir.
* **`mem_read()`:** sem efeito colateral (não toca registro, barramento nem estado). Fora das regiões, devolve 0.
* **`mem_write()`:** muda só a memória, como uma trapaça. Fora das regiões, não faz nada.
* **Sem alocação** em `mem_read` e `mem_write`, que rodam a cada quadro junto do Run-Ahead.

> **Nota sobre `run_frame(input, render_video)`:** Quando `render_video == false` (durante os frames especulativos do *Run-Ahead*), o core pula a rasterização final de pixels na PPU/RDP, economizando ciclos de CPU/GPU enquanto atualiza toda a lógica de estado e áudio.

---

## 5. Estrutura do Banco de Dados de Perfis (`games.db`)
O banco de dados (SQLite embutido em modo read-only na memória) mapeia o **SHA-1** da ROM pura (sem headers de dump como `.smc` ou `.nes`) para as configurações ideais testadas.

Schema: ver [`assets/db/schema.sql`](../assets/db/schema.sql).

### Exemplos de Perfis Pré-Configurados no Banco
* **Super Mario World (SNES):** `run_ahead_frames = 2`, `cpu_overclock_pct = 100`, `input_profile = 'STANDARD'`.
* **Star Fox (SNES):** `run_ahead_frames = 1`, `cpu_overclock_pct = 180` (elimina quedas de FPS do Super FX mantendo velocidade do áudio), `input_profile = 'STANDARD'`.
* **A.S.P.: Air Strike Patrol (SNES):** `run_ahead_frames = 1`, renderização estrita por dot ativa para a sombra do avião.
* **GoldenEye 007 (N64):** `run_ahead_frames = 0`, `cpu_overclock_pct = 150`, `input_profile = 'N64_FPS'` (mapeia movimento no analógico esquerdo e mira no direito), `n64_upscale_factor = 4`.
* **Indiana Jones and the Infernal Machine (N64):** `run_ahead_frames = 0`, `n64_expansion_pak = 1`, `n64_upscale_factor = 2` (garante 100% de estabilidade no microcódigo customizado da Factor 5).

---

## 6. Experiência do Usuário (UX) e Controles no DualSense

### Fluxo de Uso
1. **Boot direto para a Biblioteca:** O app varre `/data/roms/` e `/mnt/usb0/roms/` automaticamente em background.
2. **Seleção com 1 Clique:** Ao clicar no jogo, o hash é calculado (< 15ms), o perfil é carregado do SQLite e o jogo inicia imediatamente em tela cheia.
3. **Menu Rápido (Overlay Translúcido via `L3 + R3` ou botão `Create`):**
   * **Continuar Jogo**
   * **Salvar Progresso** (3 slots visuais com screenshot)
   * **Carregar Progresso**
   * **Estilo de Imagem:** Alterna apenas entre *Nítido 4K (Moderno)* e *Tubo Clássico (CRT)*
   * **Proporção de Tela:** Alterna entre *Original (4:3)* e *Tela Cheia (16:9)*
   * **Reiniciar / Trocar de Jogo**
