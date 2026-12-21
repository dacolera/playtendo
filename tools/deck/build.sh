#!/bin/sh
# Gera o pacote do Steam Deck: compila o pandora_play e o classic_play com o
# Zig (glibc 2.28, Zen 2) e monta OUT/playtendo-deck.tar.gz.
#   tools/deck/build.sh [BUILD_DIR] [OUT_DIR]
# Padrao: build-deck e dist na raiz do repositorio. Precisa dos headers do
# Vulkan (PLAYTENDO_VK_HEADER_DIR, padrao /usr/include). O binario so depende
# da glibc; SDL2 e Vulkan sao carregados em tempo de execucao (o SteamOS traz
# os dois).
set -e
here=$(dirname -- "$(readlink -f -- "$0")")
root=$(readlink -f -- "$here/../..")
build=${1:-$root/build-deck}
out=${2:-$root/dist}
jobs=${JOBS:-4}
cmake -S "$root" -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="$here/zig-cc" -DCMAKE_CXX_COMPILER="$here/zig-cxx" \
    -DPLAYTENDO_BUILD_TOOLS=ON -DPLAYTENDO_VK_HEADER_DIR="${PLAYTENDO_VK_HEADER_DIR:-/usr/include}" >/dev/null
nice -n 19 cmake --build "$build" -j "$jobs" --target pandora_play --target classic_play
stage=$(mktemp -d)
pkg="$stage/playtendo"
mkdir -p "$pkg/bin"
cp "$build/pandora_play" "$build/classic_play" "$pkg/bin/"
command -v strip >/dev/null 2>&1 && strip "$pkg/bin/pandora_play" "$pkg/bin/classic_play"
cp "$here/playtendo-n64.sh" "$here/playtendo-classic.sh" "$here/install.sh" "$here/README.txt" "$pkg/"
cp "$root/LICENSE" "$pkg/"
mkdir -p "$out"
tar -C "$stage" -czf "$out/playtendo-deck.tar.gz" playtendo
rm -rf "$stage"
echo "$out/playtendo-deck.tar.gz"
