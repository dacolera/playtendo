#!/bin/sh
# Instala o playtendo no Steam Deck (ou em outro Linux x86-64):
#   ./install.sh              copia para ~/Applications/playtendo e, se houver
#                             ES-DE, registra o Pandora como emulador
#                             alternativo do sistema n64
#   ./install.sh --uninstall  desfaz as duas coisas (saves ficam)
# No ES-DE: Configuracoes do jogo ou Outras configuracoes > Emuladores
# alternativos > Nintendo 64 > "playtendo Pandora". O padrao nao muda.
set -e
src=$(dirname -- "$(readlink -f -- "$0")")
dest="$HOME/Applications/playtendo"
esde="$HOME/ES-DE/custom_systems/es_systems.xml"

esde_edit() {
    [ -f "$esde" ] || { [ "$1" = add ] && echo "ES-DE nao encontrado ($esde): so a copia foi feita"; return 0; }
    bundled=
    if [ "$1" = add ]; then
        # Entrada n64 que vem dentro do ES-DE, para copiar se ainda nao houver uma.
        for app in "$HOME"/Applications/ES-DE*.AppImage; do
            [ -x "$app" ] || continue
            tmp=$(mktemp -d)
            (cd "$tmp" && "$app" --appimage-extract usr/share/es-de/resources/systems/linux/es_systems.xml >/dev/null 2>&1) || true
            f="$tmp/squashfs-root/usr/share/es-de/resources/systems/linux/es_systems.xml"
            [ -f "$f" ] || f=$(find "$tmp" -name es_systems.xml | head -n 1)
            [ -n "$f" ] && [ -f "$f" ] && bundled="$tmp/n64.xml" && cp "$f" "$bundled"
            break
        done
    fi
    cp "$esde" "$esde.playtendo.bak"
    python3 - "$1" "$esde" "$dest/playtendo-n64.sh" "$bundled" <<'PY'
import re, sys
mode, path, launcher, bundled = sys.argv[1:5]
s = open(path).read()
BEGIN, END = "<!-- playtendo:begin -->", "<!-- playtendo:end -->"
# Remove o que uma instalacao anterior colocou (bloco inteiro ou so o comando).
s = re.sub(r"[ \t]*" + re.escape(BEGIN) + r".*?" + re.escape(END) + r"[ \t]*\n?", "", s, flags=re.S)
s = re.sub(r"[ \t]*<command label=\"playtendo Pandora\">.*?</command>[ \t]*\n?", "", s)
if mode == "add":
    line = '<command label="playtendo Pandora">/bin/sh %s %%ROM%%</command>\n' % launcher
    def with_cmd(block, i):
        # Comando novo na posicao i, com o recuo da linha anterior.
        prev = block[block.rfind("\n", 0, max(i - 1, 0)) + 1:i]
        indent = prev[:len(prev) - len(prev.lstrip())] or "\t"
        return block[:i] + indent + line + block[i:]
    m = re.search(r"<system>(?:(?!</system>).)*?<name>n64</name>.*?</system>", s, flags=re.S)
    if m:
        block = m.group(0)
        i = block.rfind("<command")
        j = block.find("\n", block.find("</command>", i)) + 1
        s = s[:m.start()] + with_cmd(block, j) + s[m.end():]
    else:
        n64 = None
        if bundled:
            b = open(bundled).read()
            m = re.search(r"<system>(?:(?!</system>).)*?<name>n64</name>.*?</system>", b, flags=re.S)
            n64 = m.group(0) if m else None
        if n64 is None:
            n64 = ("<system>\n\t<name>n64</name>\n\t<fullname>Nintendo 64</fullname>\n\t<path>%ROMPATH%/n64</path>\n"
                   "\t<extension>.n64 .N64 .v64 .V64 .z64 .Z64 .7z .7Z .zip .ZIP</extension>\n"
                   "\t<platform>n64</platform>\n\t<theme>n64</theme>\n</system>")
            i = n64.find("\t<platform>")
        else:
            i = n64.rfind("<command")
            i = n64.find("\n", n64.find("</command>", i)) + 1
        n64 = with_cmd(n64, i)
        k = s.rfind("</systemList>")
        s = s[:k] + "  " + BEGIN + "\n  " + n64.strip() + "\n  " + END + "\n" + s[k:]
open(path, "w").write(s)
PY
    [ -n "$bundled" ] && rm -rf "$(dirname "$bundled")"
    [ "$1" = add ] && echo "ES-DE: Pandora registrado em $esde (copia em $esde.playtendo.bak)"
    return 0
}

if [ "$1" = --uninstall ]; then
    esde_edit remove
    rm -rf "$dest"
    echo "removido $dest"
    exit 0
fi
mkdir -p "$dest/bin"
cp "$src/bin/pandora_play" "$dest/bin/"
cp "$src/playtendo-n64.sh" "$src/install.sh" "$src/README.txt" "$dest/"
chmod +x "$dest/bin/pandora_play" "$dest/playtendo-n64.sh" "$dest/install.sh"
echo "instalado em $dest"
esde_edit add
