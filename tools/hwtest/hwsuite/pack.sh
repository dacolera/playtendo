#!/bin/sh
# Empacota capturas do Pandora (pandora_run --rdp-capture) em filesystem/rp/
# para a bateria de replay. Uso: pack.sh CAPTURA.cap [...]; o nome do quadro
# na ROM e o nome do arquivo sem .cap, na ordem dada. Quadros de jogos nao vao
# para o repositorio (filesystem/ esta no .gitignore).
set -e
here=$(dirname "$0")
mkdir -p "$here/filesystem/rp"
: > "$here/filesystem/rp/index.txt"
for c in "$@"; do
    n=$(basename "$c" .cap)
    if python3 "$here/../rdpreplay/mkreplay.py" "$c" "$here/filesystem/rp/$n.bin" 2>/dev/null; then
        echo "$n" >> "$here/filesystem/rp/index.txt"
        echo "ok  $n"
    else
        rm -f "$here/filesystem/rp/$n.bin"
        echo "nao $n"
    fi
done
