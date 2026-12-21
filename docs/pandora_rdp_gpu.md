# RDP do Pandora em Vulkan compute

Plano do RDP em GPU (SPEC, item 4). O RDP em software (`src/cores/pandora/rdp.cpp`)
continua sendo a referencia: o resultado da GPU tem de ser igual bit a bit,
RDRAM e bits ocultos, e qualquer primitiva que a GPU ainda nao sabe fazer roda
no software, na ordem certa.

## Divisao do trabalho

A thread do RDP continua lendo a lista de comandos, guardando o estado, fazendo
as cargas da TMEM e a preparacao de cada primitiva (bordas das 4 sublinhas,
faixa de x, atributos no inicio da linha, contagem do ruido). O que vai para a
GPU e so o trabalho por pixel: cobertura, textura, combiner, blender, Z e
dither, a parte que hoje esta em `tri_row`, `span_pixel_t`, `fill_pixel` e
`copy_pixel`.

## Ordem dos pixels

Cada linha de tela vira uma lista de itens (uma linha de primitiva cada), na
ordem dos comandos. Um grupo de trabalho cuida de uma linha y; a thread t do
grupo e dona dos pixels com x = t (mod largura do grupo) e passa por todos os
itens da linha em ordem. Cada pixel e sempre tratado pela mesma thread, entao a
ordem por pixel e a do software, sem barreira entre itens.

A lista e quebrada em despachos separados (com barreira) quando a imagem de cor
ou de Z muda de endereco, largura ou tamanho, para que dois pixels diferentes
nunca caiam no mesmo endereco em threads diferentes.

## Memoria

A RDRAM e os bits ocultos ficam em memoria do host importada pela GPU
(`VK_EXT_external_memory_host`): a GPU le e grava direto, sem copia. No PS5
(memoria unificada) e o caso natural; no PC passa pelo PCIe. As marcas de pagina
do modo assincrono (`rdp_ld_`/`rdp_st_`) continuam valendo: a CPU que esbarra
numa marca chama `sync()`, que agora tambem espera a GPU.

Uma carga da TMEM que le memoria escrita por trabalho ainda na GPU espera a GPU
antes (render to texture).

## Estado por primitiva

Cada primitiva aponta para um registro de estado (modo do pixel, plano do
combiner, cores, tiles) e para uma versao da TMEM; os dois so sao copiados
quando mudam.

## Casos que ficam no software

- `COMBINED` como entrada do primeiro ciclo (depende do pixel anterior);
- ruido com sorteio extra (alpha compare aleatorio, dither com ruido);
- ruido numa linha cujos pixels cobertos nao sao contiguos.

Nesses casos a GPU termina o que tem na fila e a primitiva roda no software.

## Etapas

1. Infraestrutura Vulkan (contexto de compute, memoria importada, shaders em
   SPIR-V embutidos no binario), opcao `--rdp-gpu` e preenchimento (modo FILL).
2. Copia (modo COPY) em retangulos e triangulos.
3. Ciclo 1 e 2 sem textura: shade, combiner, blender, Z, cobertura, dither.
4. Textura: formatos, TLUT, filtro, LOD, conversor.
5. Ruido, casos de borda e desempenho (lotes, ocupacao).

Cada etapa compara a GPU com o software nos jogos do jitcheck e do benchmark
(hash do VI igual com e sem `--rdp-gpu`).

Andamento: etapa 1 no #155. Etapa 2: a TMEM vai inteira (4 KB) para a GPU a
cada envio; as cargas da TMEM ja esperam a GPU, entao ela nao muda dentro de um
lote. O registro de estado leva o tile e o other_modes; o item do retangulo
leva o canto, S, T, DsDx, DtDy e flip, e o do triangulo leva s, t e w no
primeiro x e no inicio da span (copia em grupos de 4 pixels). Para ver se um
caminho roda na GPU, desligar a gravacao dele no shader e conferir que hashes
passam a diferir (na copia: 18 ROMs de teste e 2 jogos do jitcheck).

Etapa 3: primitivas de 1 e 2 ciclos sem textura vao para a GPU nas mesmas
condicoes do caminho paralelo do software (Rdp::parallel_ok, conferido ate o
fim do scissor): um sorteio de ruido por pixel, sem COMBINED no primeiro
ciclo, cor e Z sem sobreposicao. A CPU conta os pixels cobertos por linha e
manda o estado do gerador no inicio de cada uma; dentro da linha a GPU soma
os cobertos antes de cada pixel (blocos de 64 com mascara em memoria
compartilhada). Cada item devolve o COMBINED do ultimo pixel, que vira s.comb
quando o lote termina. As primitivas que ficam no software esperam a GPU
antes (gpu_wait).

tests/test_pandora_rdp_gpu.cpp roda listas de comandos aleatorias no software
e na GPU e compara RDRAM, bits ocultos, ruido e COMBINED depois de cada uma;
pegou todas as mutacoes testadas (prefixo do ruido, COMBINED, correcao do
shade, precisao do Z), que os jogos e as ROMs de teste nao pegavam.

Desempenho nesta etapa: com --rdp-gpu os jogos ficam de 4% a 17% mais lentos,
porque as primitivas com textura ainda rodam no software e cada uma espera a
GPU. A etapa 4 (textura) e a 5 (lotes) resolvem isso.

Etapa 4: textura em 1 e 2 ciclos (formatos, TLUT, filtro de tres pontos,
mid texel, conversor e YUV, LOD com mipmap, detail e sharpen). O registro de
estado leva os 8 tiles, K0 a K3 e os parametros de LOD; o item do triangulo
leva s, t e w no primeiro x e, para o LOD de 1 ciclo, o inicio da span da
linha seguinte. O teste diferencial ganhou tiles com tamanho, nivel maximo e
coeficientes de textura moderados (os aleatorios saturavam o LOD); pegou as 8
mutacoes de textura tentadas.

Desempenho depois da etapa 4: com --rdp-gpu ficou de 18% a 130% mais lento,
com ate 67 envios por quadro, porque toda carga da TMEM espera a GPU. A etapa
5 troca isso por versoes da TMEM e so espera quando a carga le memoria que a
GPU ainda vai escrever.

Etapa 5 (primeira parte):
- Versoes da TMEM: cada registro de estado aponta para uma copia da TMEM no
  lote, tirada quando ela mudou desde a ultima (ate 256 por lote). As cargas
  (0x30, 0x33, 0x34) nao esperam a GPU, a nao ser que a faixa de RDRAM lida
  cruze o que o trabalho pendente escreve (RdpGpu::writes: cor e Z de cada
  trecho nas linhas usadas, conservador; em 4 e 8 bits a faixa comeca com 1
  byte por pixel e termina com 2; faixa que da a volta nos 24 bits conta
  como sobreposta).
- O RDP assincrono so espera a GPU no fim de uma lista se a fila estiver
  vazia ou a CPU estiver esperando; senao envia o lote e segue com a
  proxima, publicando o progresso das duas quando a GPU acabar.
- A espera consulta a fence por ate 250 us antes de dormir, e os buffers das
  listas ficam na memoria do sistema (cacheada), nao na da placa pela BAR.
- O teste diferencial compara tambem a TMEM e sorteia cargas entre as
  primitivas, inclusive da imagem de cor e de Z.

Resultado (900 quadros, software contra --rdp-gpu): F-Zero X 2,35 s contra
1,24 s; Pokemon Snap 6,05 s contra 3,91 s; Super Mario 64 2,62 s contra
2,82 s; Conker 2,19 s contra 2,34 s. Nos dois ultimos sobra o custo de cada
sincronizacao (o jogo faz a CPU esperar o RDP varias vezes por quadro e a
GPU leva dezenas de microssegundos por lote); o proximo passo e encurtar o
shader (sem o vetor local de 56 entradas e sem copiar o registro de estado
inteiro por item).

## Pendente de confirmar

Nao confirmei como o homebrew do PS5 da acesso a GPU. O SPEC preve Vulkan; os
shaders sao GLSL de compute comum, para facilitar levar a outra API se for o
caso.
