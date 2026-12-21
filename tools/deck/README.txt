playtendo no Steam Deck
=======================

Instalar (no Modo Desktop, ou por SSH):
  tar xzf playtendo-deck.tar.gz && ./playtendo/install.sh

Isso copia o emulador para ~/Applications/playtendo. Se o ES-DE (EmuDeck)
estiver instalado, o Pandora (N64) entra como emulador alternativo do sistema
Nintendo 64, sem mudar o padrao. Para usar: no ES-DE, menu do jogo ou
Outras configuracoes > Emuladores alternativos > Nintendo 64 >
"playtendo Pandora". O EmuDeck pode regravar a configuracao do ES-DE ao
atualizar: basta rodar o install.sh de novo.

Sem ES-DE: ~/Applications/playtendo/playtendo-n64.sh "ROM.z64" (ou .zip/.7z),
ou adicione o lancador como jogo nao Steam com a ROM nas opcoes de
inicializacao.

Controles (layout Xbox do Steam Input): analogico esquerdo = analogico,
direcional = direcional, A = A, X = B, B = C-baixo, Y = C-cima, analogico
direito = botoes C, L1/R1 = L/R, gatilhos = Z, Start = Start.
Select + Start = sair (grava os saves). "Sair do jogo" da Steam tambem grava.

Saves: ~/Emulation/saves/playtendo/n64 com EmuDeck, senao
~/.local/share/playtendo/saves. Log da ultima execucao:
~/.local/share/playtendo/last-run.log.

RDP: por padrao na GPU (Vulkan). PLAYTENDO_RDP=software nas opcoes de
inicializacao usa o RDP em software.

Clock: nos trechos pesados o player espera o audio acordado, para o Deck
manter a CPU em 3,5 GHz (dormindo, ele cai para 2,4 GHz e o som corta). Isso
gasta de 1 a 2,5 W a mais. PLAYTENDO_POWERSAVE=1 nas opcoes de inicializacao
volta a dormir sempre.

Desinstalar: ~/Applications/playtendo/install.sh --uninstall
