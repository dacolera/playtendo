# Tempo da CPU do Pandora medido no console

Medidas do `tools/hwtest/hwsuite` num N64 NTSC sem Expansion Pak
(22/12/2026; CSVs em `tools/hwtest/hwsuite/console/`). Ticks do COUNT
(2 ciclos da CPU); cada teste roda 1024 vezes um laco curto.

## Memoria

| Teste | Console | Antes | Agora |
|---|---|---|---|
| leitura sem cache, 1024 palavras | 18649 | 2050 | 18434 |
| escrita sem cache, 1024 palavras | 8929 | 2050 | 8699 |
| falta de dados, 512 linhas | 10114 | 11623 | 10278 |
| linha suja de volta, 8 KB | 5682 | 11272 | 5640 |
| falta de instrucoes, 128 linhas | 3375 | 3586 | 3394 |

Modelo (`Cpu::dcache_access`, `Cpu::uncached_rdram` e os stubs do JIT):

- Leitura sem cache da RDRAM: 32 ciclos a mais.
- Escrita sem cache da RDRAM: entra num buffer de escrita que leva 17 ciclos
  para entregar. A escrita ou leitura sem cache seguinte espera o buffer
  esvaziar; espacadas, nao custam nada. O JIT calcula o ciclo exato no stub
  (`r11` = indice da instrucao no bloco), igual ao interpretador.
- Falta de dados 35, linha suja de volta 14, falta de instrucoes 45.
- A instrucao CACHE de dados custa 4 a mais.

## Instrucoes

| Teste | Console | Antes | Agora |
|---|---|---|---|
| cvt.s.w seguido de uso | 894 | 256 | 896 |
| trunc.w.s seguido de mfc1 | 894 | 256 | 896 |
| cache hit writeback invalidate | 640 | 128 | 640 |
| beql nao tomado | 281 | 129 | 256 |

## Efeito

- DK64 deixa de travar depois do carregamento (o quadro passava a acabar
  antes do retrace e uma divisao 0/0 da FPU matava a thread principal).
- SM64 na cabeca do Mario: 22 para 30 quadros por segundo, como no console.
- RDPTest CPU (PeterLemon): o STATUS do RDP e lido depois do fim da lista,
  como no console, porque o texto escrito sem cache agora custa o que custa.
- Nas ROMs de teste, 120 imagens mudaram: 118 sao o mesmo quadro um campo
  antes ou depois (telas entrelacadas), as outras 2 mostram contadores de tempo e uma descompressao em andamento.

## Disputa da RDRAM com o RDP

O RDP guarda, por trecho de tempo, que trafego faz na RDRAM (so escrita:
fill, copy, desenho sem Z; leitura e escrita: Z, leitura da imagem, cargas
da TMEM) e em quais bancos de 1 MB (`RdpTiming::traffic`, `Rdp::traffic_add`).
O core poe os trechos no relogio (`SysState::dp_seg_*`) e a CPU, enquanto o
RDP desenha (`CpuState::rdp_busy_until`), cobra cada acesso que vai a RDRAM
pela janela do trecho atual (`CpuState::cont_from`/`cont_to`, custos por
tipo e banco em `cont_pen`/`cont_loss`, montada por
`PandoraCore::rdram_window`), sem chamada fora dela; o JIT faz a conta em
linha. Ciclos a mais da CPU:

| Acesso | Outro banco, fill | Outro banco, Z | Mesmo banco, fill | Mesmo banco, Z |
|---|---|---|---|---|
| leitura sem cache | 1 | 5 | 18 | 14 |
| escrita sem cache | 13 | 13 | 28 | 21 |
| falta de dados | 1 | 3 | 16 | 14 |
| linha suja de volta | 8 | 10 | 24 | 17 |
| falta de instrucoes | 12 | 11 | 27 | 23 |

A falta de instrucoes no mesmo banco nao foi medida (a do outro banco mais
a diferenca entre os bancos na falta de dados). A falta de dados desconta
as linhas sujas da pilha que voltam no meio do teste.

O RDP perde, por ciclo de disputa da CPU, 28/16 (fill) e 18/16 (Z) ciclos
da CPU nas leituras, ajustado ao console. A perda se acumula na CPU
(`CpuState::rdp_loss`) e o RDP atrasa de uma vez na troca de janela e no
fim do lote:

| Teste (ciclos do RCP) | Console | Pandora |
|---|---|---|
| Z sozinho | 838624 | 843098 |
| Z com a CPU lendo no banco dele | 1066913 | 1071029 |
| fill sozinho | 361536 | 372606 |
| fill com a CPU lendo no banco dele | 630103 | 624942 |

Nas escritas a perda ainda nao foi medida: fica 8/16. Os RDPTest CPU e RSP
do PeterLemon, que escrevem texto sem cache no banco do fill e leem o
DPC_STATUS parado no console, pedem menos de 17/16. O hwsuite agora mede o
RDP com a CPU escrevendo e lendo nos dois bancos (linhas `rdp ... ucwrite`
e `ucread b0`, com o numero de acessos da CPU na ultima coluna).

Com isso todas as linhas de memoria do hwsuite ficam a menos de 4% do
console. Custo no host contra o #199: Indiana 2,6%, Rogue Squadron 4,7%,
SM64 6,1% (o SM64 passa a desenhar mais quadros).

START_VALID (DPC_STATUS 0x400) so fica ligado enquanto um DPC_START gravado
espera a lista anterior acabar. Antes qualquer DPC_END com o RDP ocupado o
ligava ate a fila inteira acabar: o microcodigo do Indiana Jones (anel de
comandos, espera o bit antes de dar a volta) parava o RSP por ~1,3 milhao
de ciclos, o yield chegava um quadro depois, a tarefa de audio rodava com a
lista ja sendo reescrita e gravava por DMA sobre o vetor de excecao
(0x80000180): o jogo travava na cena do jipe.

## Falta

- Perda do RDP nas escritas da CPU (proxima rodada do hwsuite).
- Load-use: no console o lw custa 1 e a espera do uso seguinte 1; o modelo
  cobra 1 em toda leitura.
- mfc0/mtc0, latencias da FPU (add.s, mul.s, mul.d), bal.
- SI (leitura da PIF), passo do AI_LEN, progresso do DMA do SP.
