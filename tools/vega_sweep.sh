#!/bin/sh
# Varredura da biblioteca de NES. Uso: tools/vega_sweep.sh BUILD ROMDIR OUTDIR [JOBS]
# Saida: OUTDIR/result.tsv (jogo, status, quadros parados, cores) e OUTDIR/png/.
B=$(realpath "$1"); R=$2; O=$(realpath -m "$3"); J=${4:-8}
mkdir -p "$O/png" "$O/tmp"
export B O
find "$R" -maxdepth 1 -iname '*.zip' -print0 | sort -z | xargs -0 -P "$J" -n 1 sh -c '
  z=$1; name=$(basename "$z" .zip); d=$(mktemp -d "$O/tmp/XXXXXX")
  unzip -q -o "$z" -d "$d" 2>/dev/null
  rom=$(find "$d" -iname "*.nes" | head -1)
  if [ -z "$rom" ]; then line="NOROM"; else
    reg=ntsc; case "$name" in *"(E)"*|*"(Europe"*|*"(PAL)"*) reg=pal;; esac
    line=$(timeout 300 "$B/vega_run" "$rom" --region $reg --frames 2400 --sweep --png "$O/png/$name.png" 2>/dev/null | grep "^SWEEP")
    [ -z "$line" ] && line="SWEEP status=crash"
  fi
  rm -rf "$d"
  printf "%s\t%s\n" "$name" "$line"
' sh > "$O/result.tsv"
echo "total: $(wc -l < "$O/result.tsv")"
sed 's/.*status=\([a-z]*\).*/\1/; s/.*NOROM$/norom/' "$O/result.tsv" | sort | uniq -c | sort -rn
