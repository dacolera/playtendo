#!/bin/sh
# Lancador do Pandora (N64) no Steam Deck: tela cheia, saves na pasta do
# EmuDeck quando ela existe. Uso: playtendo-n64.sh ROM [opcoes do pandora_play]
# PLAYTENDO_RDP=gpu|software escolhe o RDP (padrao: ver PLAYTENDO_RDP abaixo).
here=$(dirname -- "$(readlink -f -- "$0")")
if [ -d "$HOME/Emulation/saves" ]; then saves="$HOME/Emulation/saves/playtendo/n64"
else saves="$HOME/.local/share/playtendo/saves"; fi
rom=$1
[ -n "$rom" ] && shift
rdp=
[ "${PLAYTENDO_RDP:-gpu}" = gpu ] && rdp=--rdp-gpu
mkdir -p "$HOME/.local/share/playtendo"
# Tempos a cada 300 quadros no log, para diagnostico (PANDORA_STATS= desliga).
export PANDORA_STATS="${PANDORA_STATS-1}"
exec "$here/bin/pandora_play" "$rom" --fullscreen --saves "$saves" $rdp "$@" \
    2>"$HOME/.local/share/playtendo/last-run.log"
