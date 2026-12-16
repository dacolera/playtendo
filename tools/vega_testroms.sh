#!/bin/sh
# Roda as ROMs de teste do Vega.
# Uso: tools/vega_testroms.sh BUILD_DIR TESTROMS_DIR [--shots DIR]
B=${1:-build}; T=${2:-$PLAYTENDO_TESTROMS}/nes-test-roms; SHOTS=""
[ "$3" = "--shots" ] && SHOTS=$4 && mkdir -p "$SHOTS"
HERE=$(dirname "$0")/..
BASE=$HERE/tests/vega_testroms_baseline.tsv
pass=0; fail=0; other=0
while read -r kind a b; do
  case "$kind" in ''|\#*) continue;; esac
  if [ "$kind" = blargg ]; then
    rom=$a
    out=$(timeout 120 "$B/vega_run" "$T/$rom" --blargg --frames 7200 2>&1); rc=$?
  else
    rom=$b
    png=""; [ -n "$SHOTS" ] && png="--png $SHOTS/$(echo "$rom" | tr '/' '_').png"
    h=$(timeout 120 "$B/vega_run" "$T/$rom" --frames "$a" --hash $png 2>&1 | tail -1)
    want=$(awk -v r="$rom" '$1==r {print $2}' "$BASE")
    if [ -z "$want" ]; then rc=4; out="sem baseline (hash $h)"
    elif [ "$h" = "$want" ]; then rc=0
    else rc=1; out="hash $h, esperado $want"; fi
  fi
  case $rc in
    0) pass=$((pass+1)); echo "OK     $rom";;
    1) fail=$((fail+1)); echo "FALHOU $rom: $(echo "$out" | tr '\n' ' ' | cut -c1-150)";;
    *) other=$((other+1)); echo "ERRO$rc $rom: $(echo "$out" | tr '\n' ' ' | cut -c1-150)";;
  esac
done < "$HERE/tests/vega_testroms.txt"
echo "passou $pass, falhou $fail, outros $other"
[ $fail -eq 0 ]
