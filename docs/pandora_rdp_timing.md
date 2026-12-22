# Tempo de execucao do RDP (Pandora)

O RDP do Pandora desenha cada lista na hora em que ela chega, mas no console o
desenho leva milissegundos. Jogos dependem disso: o Donkey Kong 64, depois do
carregamento da abertura do jogo novo, mede quantos retracos do VI passaram
desde o quadro anterior e divide por esse numero. Com o RDP instantaneo o
quadro acaba antes do retraco seguinte, a conta da 0/0 com a excecao de
operacao invalida ligada e a thread principal morre (tela preta com audio). O
ares trava no mesmo ponto; o console nao.

`RdpTiming` (src/cores/pandora/rdp_timing.cpp) calcula, na thread principal e
na ordem dos comandos, quantos ciclos do RDP (62,5 MHz) cada comando ocupa. O
core usa isso para:

- atrasar a interrupcao do DP de cada SYNC_FULL ate o desenho chegar nele;
- mostrar no DPC_STATUS o pipe e o buffer de comandos ocupados (e o START
  pendente enquanto a lista anterior nao acaba);
- contar DPC_BUFBUSY e DPC_PIPEBUSY;
- avancar o DPC_CURRENT comando a comando.

Listas novas entram na fila depois do que o RDP ainda estiver desenhando.

## Modelo

Pixels em 1 e 2 ciclos custam o maior entre o pipeline (1 ou 2 ciclos por
pixel) e a memoria. A memoria, com imagem de 16 bits:

| fluxo | ciclos por pixel |
|---|---|
| escrita de cor (sempre) | 1,03 |
| leitura da imagem (image_read) | +1,10 |
| leitura do Z (z_compare) | +0,38 |
| escrita do Z (z_update) | +1,53 |
| cor e Z no mesmo banco de 1 MB | +0,64 |

A soma reproduz as medidas de console listadas abaixo, inclusive a maior
(4,69 com tudo ligado no mesmo banco) e o empate entre 1 e 2 ciclos com Z.
Cor de 32 e de 8 bits escala os termos da cor (estimativa).

| custo | valor | fonte |
|---|---|---|
| por linha | 4 (1 ciclo), 6 (2 ciclos) | medido |
| por primitiva | 12 | medido |
| G_PM_1PRIMITIVE | 35 depois da primitiva | manual: 30 a 40 |
| linha acima do scissor | 1 | n64brew |
| fill | 64 bits por ciclo | manual e n64brew |
| copy | 4 pixels por ciclo | manual |
| SYNC_PIPE, SYNC_TILE, SYNC_LOAD | 50, 33, 25 | n64brew |
| demais comandos de estado | 1 | n64brew |
| LOAD_BLOCK, LOAD_TILE, LOAD_TLUT | 64 bits por ciclo, 4 por linha, 12 fixos | estimativa |

## Fontes

- Thar0, RDP-Timing-Tests: retangulos de 320x240 em RGBA16, 1000 execucoes no
  console, contadores PIPEBUSY e BUFBUSY. https://github.com/Thar0/RDP-Timing-Tests
  (sample_results.txt). Os numeros de pixel, linha e primitiva acima saem
  dessas medidas, convertidos para ciclos de 62,5 MHz.
- Nintendo 64 Programming Manual, cap. 12 (taxas de pico por modo e
  G_PM_1PRIMITIVE).
- n64brew, Reality Display Processor: Interface, Pipeline e Commands
  (contadores, ciclos dos syncs, linhas fora do scissor).

## A medir

Nao ha medida publica do setup de triangulo, das cargas da TMEM nem do atraso
entre o ultimo pixel e a interrupcao. Um teste no console com os contadores do
DPC, no metodo do Thar0, fecharia essas tres estimativas.
