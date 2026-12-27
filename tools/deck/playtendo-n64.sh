#!/bin/sh
# Lancador do Pandora (N64) no Steam Deck: tela cheia, saves na pasta do
# EmuDeck quando ela existe. Uso: playtendo-n64.sh ROM [opcoes do pandora_play]
# PLAYTENDO_RDP=gpu|software escolhe o RDP (padrao: gpu).
# PLAYTENDO_POWERSAVE=1 sempre dorme na espera do audio: menos bateria, mas o
# Deck baixa o clock e os trechos pesados podem cortar o som.
here=$(dirname -- "$(readlink -f -- "$0")")
if [ -d "$HOME/Emulation/saves" ]; then saves="$HOME/Emulation/saves/playtendo/n64"
else saves="$HOME/.local/share/playtendo/saves"; fi
rom=$1
[ -n "$rom" ] && shift
opts=
[ "${PLAYTENDO_RDP:-gpu}" = gpu ] && opts=--rdp-gpu
[ "${PLAYTENDO_POWERSAVE:-0}" = 1 ] && opts="$opts --power-save"
logs="$HOME/.local/share/playtendo/logs"
mkdir -p "$logs"
# Um log por jogo (logs/<nome>.log), para testar varios jogos seguidos e
# ler tudo depois; last-run.log aponta para o da ultima execucao.
name=$(basename -- "$rom")
name=${name%.*}
ln -sfn "logs/$name.log" "$HOME/.local/share/playtendo/last-run.log"
# Tempos a cada 300 quadros no log, para diagnostico (PANDORA_STATS= desliga).
# Variaveis de teste (PLAYTENDO_PACER, PLAYTENDO_AWAKE...), uma por linha, sem
# precisar de teclado no Deck: ~/.config/playtendo/env.
[ -f "$HOME/.config/playtendo/env" ] && { set -a; . "$HOME/.config/playtendo/env"; set +a; }
export PANDORA_STATS="${PANDORA_STATS-1}"
exec "$here/bin/pandora_play" "$rom" --fullscreen --saves "$saves" $opts "$@" \
    2>"$logs/$name.log"
