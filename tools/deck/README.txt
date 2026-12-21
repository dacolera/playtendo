playtendo no Steam Deck
=======================

Instalar (no Modo Desktop, ou por SSH):
  tar xzf playtendo-deck.tar.gz && ./playtendo/install.sh

Isso copia o emulador para ~/Applications/playtendo. Se o ES-DE (EmuDeck)
estiver instalado, os cores entram como emuladores alternativos, sem mudar o
padrao: "playtendo Pandora" no Nintendo 64, "playtendo Vega" no NES, Famicom
e Famicom Disk System, "playtendo Atlas" no SNES e Super Famicom. Para usar:
no ES-DE, menu do jogo ou Outras configuracoes > Emuladores alternativos >
sistema > "playtendo ...". O EmuDeck pode regravar a configuracao do ES-DE
ao atualizar: basta rodar o install.sh de novo.

Sem ES-DE: ~/Applications/playtendo/playtendo-n64.sh "ROM.z64" ou
~/Applications/playtendo/playtendo-classic.sh nes|snes "ROM" (ROMs soltas ou
em .zip/.7z), ou adicione o lancador como jogo nao Steam com a ROM nas
opcoes de inicializacao.

Controles (layout Xbox do Steam Input): analogico esquerdo = analogico,
direcional = direcional, A = A, X = B, B = C-baixo, Y = C-cima, analogico
direito = botoes C, L1/R1 = L/R, gatilhos = Z, Start = Start.
Select + Start = sair (grava os saves). "Sair do jogo" da Steam tambem grava.

Controles no NES e no SNES (botoes pela posicao do controle da Nintendo):
B = A, A = B, Y = X, X = Y, L1/R1 = L/R (moeda e servico nos jogos do
Vs. System), Select = Select, Start = Start, direcional ou analogico
esquerdo = direcional. Para sair, segure Select + Start por um segundo
(apertados rapido vao para o jogo).

Firmwares do NES e do SNES (nao vem no pacote): disksys.rom (Famicom Disk
System) e dsp1.rom, dsp1b.rom, dsp2.rom, dsp3.rom, dsp4.rom, st010.rom,
st011.rom, st018.rom, cx4.rom (coprocessadores do SNES), em
~/Emulation/bios/playtendo com EmuDeck, senao ~/.local/share/playtendo/firmware.

Saves: ~/Emulation/saves/playtendo/<sistema> com EmuDeck, senao
~/.local/share/playtendo/saves. Logs: um por jogo em
~/.local/share/playtendo/logs/<nome>.log, e last-run.log na mesma pasta
aponta para o da ultima execucao.

RDP: por padrao na GPU (Vulkan). PLAYTENDO_RDP=software nas opcoes de
inicializacao usa o RDP em software.

Clock: nos trechos pesados o player espera o audio acordado, para o Deck
manter a CPU em 3,5 GHz (dormindo, ele cai para 2,4 GHz e o som corta). Isso
gasta de 1 a 2,5 W a mais. PLAYTENDO_POWERSAVE=1 nas opcoes de inicializacao
volta a dormir sempre.

Desinstalar: ~/Applications/playtendo/install.sh --uninstall
