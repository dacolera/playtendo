# Tempo de execucao do RDP (Pandora)

O RDP do Pandora desenha cada lista na hora em que ela chega, mas no console o
desenho leva milissegundos. Jogos dependem disso: o Donkey Kong 64, depois do
carregamento da abertura do jogo novo, mede quantos retracos do VI passaram
desde o quadro anterior e divide por esse numero. Com o RDP instantaneo o
quadro acaba antes do retraco seguinte, a conta da 0/0 com a excecao de
operacao invalida ligada e a thread principal morre (tela preta com audio). O
ares trava no mesmo ponto.

`RdpTiming` (src/cores/pandora/rdp_timing.cpp) calcula, na thread principal e
na ordem dos comandos, quantos ciclos do RDP (62,5 MHz) cada comando ocupa. O
core usa isso para:

- atrasar a interrupcao do DP de cada SYNC_FULL ate o desenho chegar nele;
- mostrar no DPC_STATUS o pipe e o buffer de comandos ocupados (e o START
  pendente enquanto a lista anterior nao acaba);
- contar DPC_BUFBUSY e DPC_PIPEBUSY (leem 0 antes do primeiro clear, como na
  captura de console do RDPTest).

Listas novas entram na fila depois do que o RDP ainda estiver desenhando; com o
RDP parado, a lista leva 54 ciclos para comecar.

## Medida no console

A ROM `tools/hwtest/rdptime` (libdragon) monta 52 listas de comandos a mao,
roda cada uma 3 vezes e le os contadores do DPC. O resultado de um N64 NTSC
(4 MB, EverDrive) esta em `tools/hwtest/rdptime/console.csv`. A ROM tambem
deixa o CSV na RAM; `compare.py` confere o Pandora contra o console:

```
pandora_run rdptime.z64 --frames 200 --rdram-dump /tmp/rdram.bin
tools/hwtest/rdptime/compare.py /tmp/rdram.bin
```

Erro medio atual: 4,2%. Fora da tolerancia (15%) ficam dois casos que o modelo
nao preve: Z que reprova (o modelo conta a escrita, que o console pula) e
triangulos de uma linha so (o console os faz quase de graca).

## Quadro real no console

`tools/hwtest/rdpreplay` executa no console as listas de um quadro de jogo
capturado no Pandora, com as texturas, a imagem e o Z no lugar:

```
pandora_run JOGO --frames N --rdp-capture Q Q cap.bin     # quadro Q
tools/hwtest/rdpreplay/mkreplay.py cap.bin filesystem/replay.bin [--ram 8]
make    # na pasta da ROM, com a libdragon
```

O pacote tem dados do jogo: fica so na maquina e no cartao do flashcart, nunca
no repositorio. Os enderecos sao realocados em multiplos de 1 MB (o banco),
para caber em 4 MB sem mudar quais buffers dividem banco.

Donkey Kong 64, quadro depois do carregamento do jogo novo (219 listas): o
console leva 917.630 ciclos com o VI ligado (907.390 desligado); o Pandora,
944.361 (+2,9%).

## DPC_CURRENT

O DPC_CURRENT acompanha a busca dos comandos (DMA para a fila interna do RDP),
nao a execucao: chega no fim da lista bem antes do desenho acabar (n64brew; a
captura de console do RDPTest mostra o fim com o fill ainda correndo). A fila
interna ainda nao e modelada: o DPC_CURRENT chega no fim na hora.

## Modelo

Ciclos do RDP, ajustados as medidas:

| custo | valor |
|---|---|
| cada palavra de 64 bits da lista | 2,7 |
| preparo de primitiva, alem das palavras | 11 |
| G_PM_1PRIMITIVE | 48 depois da primitiva |
| SYNC_PIPE, SYNC_TILE, SYNC_LOAD | 50, 33, 25 |
| linha em fill | 13,3 + 0,2823 por byte escrito |
| linha em copy | 8 + 0,29 por byte escrito |
| linha em 1 e 2 ciclos | base + pixels x max(pipeline, memoria) |
| LOAD_BLOCK | 15 + 0,43 por byte |
| LOAD_TILE, por linha | 6 + max(0,43 por byte, 20,6) |
| LOAD_TLUT | 54 + 1 por entrada |
| linha acima do scissor | 1 (n64brew) |

Linha em 1 e 2 ciclos: o pipeline faz 1 pixel por ciclo (2 ciclos: 1 a cada
2). A memoria custa por pixel, com cor de 16 bits:

| fluxo | ciclos por pixel |
|---|---|
| escrita da cor | 0,92 |
| leitura da imagem (image_read) | +1,13 |
| leitura do Z | +1,31 |
| escrita do Z | +0,61 |
| cor e Z no mesmo banco de 1 MB | +0,75 |

Os termos da cor escalam com o tamanho do pixel. A base da linha e 14, mais 12
com leitura da imagem e 8 com Z; com Z uma linha nunca custa menos de 62
ciclos, o que domina os triangulos pequenos dos jogos 3D.

## Outras fontes

- Thar0, RDP-Timing-Tests (https://github.com/Thar0/RDP-Timing-Tests): as
  mesmas medidas de retangulos de tela cheia, que conferem com as nossas.
- Nintendo 64 Programming Manual, cap. 12; n64brew, Reality Display Processor
  (contadores, ciclos dos syncs, linhas fora do scissor).

## SYNC_FULL no meio de uma submissao

No console (22/12/2026, quadros do Paper Mario e do Killer Instinct), o RDP
termina tudo ate um SYNC_FULL, le umas 30 palavras adiante e para com
DPC_STATUS 0x140 (cmd busy e DMA busy) se o resto do quadro estiver no mesmo
buffer: so segue com uma submissao nova. Os jogos sempre submetem o que vem
depois de um SYNC_FULL numa lista nova, por isso nunca travam. O Pandora segue
executando o mesmo buffer. A hwsuite (`synccont` em rdpx) mede o que destrava
o RDP: nada, confirmar a interrupcao, reescrever DP_END ou submeter de novo.

## A medir

Cor de 8 bits, texturas de 4 e 8 bits, a fila interna de comandos (para o
DPC_CURRENT) e a disputa da RDRAM com a CPU e o RSP. O quadro do DK64 acima
ainda termina antes do retraco no Pandora (15,8 ms contra mais de 16,7 no
console), com o RDP certo: a diferenca esta fora dele, provavelmente nessa
disputa.
