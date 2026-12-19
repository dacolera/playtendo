#!/bin/sh
# Varredura da biblioteca de N64. Uso: tools/pandora_sweep.sh BUILD ROMDIR OUTDIR [JOBS] [QUADROS]
# Saida: OUTDIR/result.tsv (jogo, linha SWEEP do pandora_run) e OUTDIR/png/.
B=$(realpath "$1"); R=$2; O=$(realpath -m "$3"); J=${4:-6}; F=${5:-2400}
mkdir -p "$O/png" "$O/tmp"
export B O F
find "$R" -maxdepth 1 -iname '*.zip' -print0 | sort -z | xargs -0 -P "$J" -n 1 sh -c '
  z=$1; name=$(basename "$z" .zip); d=$(mktemp -d "$O/tmp/XXXXXX")
  unzip -q -o "$z" -d "$d" 2>/dev/null
  rom=$(find "$d" -type f \( -iname "*.z64" -o -iname "*.n64" -o -iname "*.v64" \) | head -1)
  if [ -z "$rom" ]; then line="NOROM"; else
    line=$(timeout 600 "$B/pandora_run" "$rom" --frames "$F" --sweep --png "$O/png/$name.png" 2>/dev/null | grep "^SWEEP")
    [ -z "$line" ] && line="SWEEP status=crash"
  fi
  rm -rf "$d"
  printf "%s\t%s\n" "$name" "$line"
' sh > "$O/result.tsv"
echo "total: $(wc -l < "$O/result.tsv")"
sed 's/.*status=\([a-z]*\).*/\1/; s/.*NOROM$/norom/' "$O/result.tsv" | sort | uniq -c | sort -rn
