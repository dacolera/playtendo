#!/bin/sh
# Roda, dentro do conteiner do Mesen2, cada script Lua de uma pasta de
# trabalho: para cada JOB.lua grava JOB.mesen.txt com a saida do Mesen2.
# Uso (no conteiner): mesen_runner.sh MESEN_BIN PASTA_DOS_JOBS
MESEN=$1; DIR=$2
rm -f "$HOME/.config/Mesen2/mesen.lock"
Xvfb :9 -screen 0 640x480x24 >/dev/null 2>&1 &
export DISPLAY=:9
sleep 1
for lua in "$DIR"/*.lua; do
  job=${lua%.lua}
  [ -s "$job.mesen.txt" ] && continue
  rom=$(head -1 "$lua" | sed 's/^-- ROM //')
  timeout 300 "$MESEN" --testRunner "$rom" "$lua" > "$job.mesen.txt.tmp" 2>&1
  echo "EXIT $?" >> "$job.mesen.txt.tmp"
  mv "$job.mesen.txt.tmp" "$job.mesen.txt"
  rm -f "$HOME/.config/Mesen2/mesen.lock"
done
