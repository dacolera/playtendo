#!/bin/sh
# Lancador do Vega (NES, Famicom, FDS) e do Atlas (SNES) no Steam Deck: tela
# cheia, saves e firmwares nas pastas do EmuDeck quando elas existem.
# Uso: playtendo-classic.sh nes|snes ROM [opcoes do classic_play]
# Firmwares (nao vem no pacote): disksys.rom (FDS) e dsp1.rom, dsp1b.rom,
# dsp2.rom, dsp3.rom, dsp4.rom, st010.rom, st011.rom, st018.rom, cx4.rom
# (coprocessadores do SNES) em ~/Emulation/bios/playtendo, ou em
# ~/.local/share/playtendo/firmware sem EmuDeck.
# PLAYTENDO_POWERSAVE=1 sempre dorme na espera do audio.
here=$(dirname -- "$(readlink -f -- "$0")")
system=$1
rom=$2
[ $# -ge 2 ] && shift 2
if [ -d "$HOME/Emulation/saves" ]; then saves="$HOME/Emulation/saves/playtendo/$system"
else saves="$HOME/.local/share/playtendo/saves"; fi
if [ -d "$HOME/Emulation/bios" ]; then fw="$HOME/Emulation/bios/playtendo"
else fw="$HOME/.local/share/playtendo/firmware"; fi
opts=
[ "${PLAYTENDO_POWERSAVE:-0}" = 1 ] && opts=--power-save
logs="$HOME/.local/share/playtendo/logs"
mkdir -p "$logs"
# Um log por jogo (logs/<nome>.log), para testar varios jogos seguidos e
# ler tudo depois; last-run.log aponta para o da ultima execucao.
name=$(basename -- "$rom")
name=${name%.*}
ln -sfn "logs/$name.log" "$HOME/.local/share/playtendo/last-run.log"
# Variaveis de teste (PLAYTENDO_PACER, PLAYTENDO_AWAKE...), uma por linha, sem
# precisar de teclado no Deck: ~/.config/playtendo/env.
[ -f "$HOME/.config/playtendo/env" ] && { set -a; . "$HOME/.config/playtendo/env"; set +a; }
export PLAYTENDO_STATS="${PLAYTENDO_STATS-1}"
exec "$here/bin/classic_play" "$rom" --system "$system" --fullscreen --saves "$saves" --firmware "$fw" $opts "$@" \
    2>"$logs/$name.log"
