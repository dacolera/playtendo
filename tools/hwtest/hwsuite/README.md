# hwsuite

Uma ROM que roda todas as baterias de medicao do console em sequencia e grava
cada uma num CSV na raiz do cartao SD (`pthw_<bateria>.csv`, pelo EverDrive) e
na RAM, entre `@@PTHW <bateria>@@` e `@@END@@` (no emulador:
`pandora_run hwsuite.z64 --rdram 4 --frames 4000 --rdram-dump RAM`).

| bateria | o que mede |
|---|---|
| `rdp` | os 52 testes da rdptime mais curva de largura, triangulos finos, cor de 8 e 32 bits, Z reprovado, CI8 com TLUT e os modos de um quadro do DK64 (contadores do DPC) |
| `mem` | CPU sem cache, falta e writeback do cache de dados, falta do cache de instrucoes, DMA do SP e do PI: com o RDP parado e desenhando; e o RDP com a CPU disputando |
| `cpu` | sequencias de instrucoes do VR4300 (ALU, mult/div, load-use, desvios, FPU) |
| `rsp` | microbenchmarks do RSP (`rsp_bench.S`), medidos no proprio RSP pelo DPC_CLOCK |
| `io` | periodo e linhas do VI em 320x240 e 640x480i, DMA e fila do AI, DMA do PI, SI e PIF |
| `replay` | quadros de jogos capturados no Pandora: tempo, CRC da cor e do Z, imagens em `pthw_img_<quadro>_c.bin` e `_z.bin` |
| `rdpsync` | roda por ultimo: lista com dois SYNC_FULL numa submissao so (o console para no primeiro e fica com status 0xC0, o que estraga os testes seguintes) |

Os quadros de jogos nao vao para o repositorio: `pack.sh` monta
`filesystem/rp/` a partir de capturas `pandora_run ROM --frames N+7 --pak
--rdp-capture N N+6 ARQ.cap` (o empacotador pega o primeiro quadro com
listas e cabe em 4 MB, sem Expansion Pak).

Compilar: libdragon (branch preview) com `make`, como as outras ROMs de
`tools/hwtest`. Com um arquivo vazio `only_replay.h` na pasta, a ROM roda so
os replays (hwreplay).

Cada execucao grava `pthw<N>_*.csv` (N = 1, 2, ...: console frio, depois
quente) e um diario `pthw<N>_log.txt`, fechado a cada passo, que sobrevive a
um travamento. Antes de cada replay a ROM espera o RDP parar, zera a TMEM e
espera todos os SYNC_FULL do quadro; se o RDP travar, registra onde e para.

## Resultados do console

`console/run<N>_<bateria>.csv`: NTSC, 4 MB (sem Expansion Pak), EverDrive 64,
22/12/2026; run1 frio, run2 e run3 quente. Os tempos do PI e dos saves medem o
EverDrive, nao o cartucho. Diferencas principais contra o Pandora nesse dia:

- leitura da RDRAM sem cache ~36 ciclos da CPU e escrita ~17 (Pandora: 1);
- a CPU e o RDP disputando o mesmo banco: CPU ate 50% e RDP 27% a 74% mais
  lentos (Pandora: sem disputa);
- writeback de 8 KB do cache de dados: metade do tempo do Pandora;
- leitura da PIF RAM (SI) ~28.500 ticks (Pandora: 3.013);
- AI_LEN cai de 8 em 8 bytes (Pandora: 4);
- RDP: erro medio de 7,8% em 104 testes; quadros de jogos entre -9% e +7%,
  GoldenEye -19%;
- o RDP le a lista adiantado entre 24 e 32 palavras (Pandora: a lista toda);
- o quadro capturado do Killer Instinct trava o RDP do console depois do
  primeiro SYNC_FULL.
