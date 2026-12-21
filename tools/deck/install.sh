#!/bin/sh
# Instala o playtendo no Steam Deck (ou em outro Linux x86-64):
#   ./install.sh              copia para ~/Applications/playtendo e, se houver
#                             ES-DE, registra os cores como emuladores
#                             alternativos: Pandora em n64, Vega em nes,
#                             famicom e fds, Atlas em snes, sfc, snesna e
#                             satellaview
#   ./install.sh --uninstall  desfaz as duas coisas (saves ficam)
# No ES-DE: Configuracoes do jogo ou Outras configuracoes > Emuladores
# alternativos > sistema > "playtendo ...". O padrao nao muda.
set -e
src=$(dirname -- "$(readlink -f -- "$0")")
dest="$HOME/Applications/playtendo"
esde="$HOME/ES-DE/custom_systems/es_systems.xml"

esde_edit() {
    [ -f "$esde" ] || { [ "$1" = add ] && echo "ES-DE nao encontrado ($esde): so a copia foi feita"; return 0; }
    bundled=
    if [ "$1" = add ]; then
        # Entradas que vem dentro do ES-DE, para copiar as que ainda nao houver.
        for app in "$HOME"/Applications/ES-DE*.AppImage; do
            [ -x "$app" ] || continue
            tmp=$(mktemp -d)
            (cd "$tmp" && "$app" --appimage-extract usr/share/es-de/resources/systems/linux/es_systems.xml >/dev/null 2>&1) || true
            f="$tmp/squashfs-root/usr/share/es-de/resources/systems/linux/es_systems.xml"
            [ -f "$f" ] || f=$(find "$tmp" -name es_systems.xml | head -n 1)
            [ -n "$f" ] && [ -f "$f" ] && bundled="$tmp/bundled.xml" && cp "$f" "$bundled"
            break
        done
    fi
    cp "$esde" "$esde.playtendo.bak"
    python3 - "$1" "$esde" "$dest" "$bundled" <<'PY'
import re, sys
mode, path, dest, bundled = sys.argv[1:5]
s = open(path).read()
BEGIN, END = "<!-- playtendo:begin -->", "<!-- playtendo:end -->"
# Remove o que uma instalacao anterior colocou (bloco inteiro ou so os comandos).
s = re.sub(r"[ \t]*" + re.escape(BEGIN) + r".*?" + re.escape(END) + r"[ \t]*\n?", "", s, flags=re.S)
s = re.sub(r"[ \t]*<command label=\"playtendo [A-Za-z]+\">.*?</command>[ \t]*\n?", "", s)
if mode == "add":
    n64 = "/bin/sh %s/playtendo-n64.sh %%ROM%%" % dest
    nes = "/bin/sh %s/playtendo-classic.sh nes %%ROM%%" % dest
    snes = "/bin/sh %s/playtendo-classic.sh snes %%ROM%%" % dest
    targets = [("n64", "Pandora", n64), ("nes", "Vega", nes), ("famicom", "Vega", nes), ("fds", "Vega", nes),
               ("snes", "Atlas", snes), ("sfc", "Atlas", snes), ("snesna", "Atlas", snes), ("satellaview", "Atlas", snes)]
    b = open(bundled).read() if bundled else ""
    def find(text, name):
        return re.search(r"<system>(?:(?!</system>).)*?<name>" + name + r"</name>.*?</system>", text, flags=re.S)
    def with_cmd(block, label, cmd):
        # Comando novo depois do ultimo, com o recuo dele.
        i = block.rfind("<command")
        if i < 0:
            i = block.find("<platform>")
            i = block.rfind("\n", 0, i) + 1
        else:
            i = block.find("\n", block.find("</command>", i)) + 1
        prev = block[block.rfind("\n", 0, max(i - 1, 0)) + 1:i]
        indent = prev[:len(prev) - len(prev.lstrip())] or "\t"
        return block[:i] + indent + '<command label="playtendo %s">%s</command>\n' % (label, cmd) + block[i:]
    added = []
    for name, label, cmd in targets:
        m = find(s, name)
        if m:
            s = s[:m.start()] + with_cmd(m.group(0), label, cmd) + s[m.end():]
            continue
        m = find(b, name)
        if m:
            block = m.group(0)
        elif name == "n64":
            block = ("<system>\n\t<name>n64</name>\n\t<fullname>Nintendo 64</fullname>\n\t<path>%ROMPATH%/n64</path>\n"
                     "\t<extension>.n64 .N64 .v64 .V64 .z64 .Z64 .7z .7Z .zip .ZIP</extension>\n"
                     "\t<platform>n64</platform>\n\t<theme>n64</theme>\n</system>")
        else:
            continue
        added.append(with_cmd(block, label, cmd).strip())
    if added:
        k = s.rfind("</systemList>")
        s = s[:k] + "  " + BEGIN + "\n  " + "\n  ".join(added) + "\n  " + END + "\n" + s[k:]
open(path, "w").write(s)
PY
    [ -n "$bundled" ] && rm -rf "$(dirname "$bundled")"
    [ "$1" = add ] && echo "ES-DE: cores registrados em $esde (copia em $esde.playtendo.bak)"
    return 0
}

if [ "$1" = --uninstall ]; then
    esde_edit remove
    rm -rf "$dest"
    echo "removido $dest"
    exit 0
fi
mkdir -p "$dest/bin"
cp "$src/bin/pandora_play" "$src/bin/classic_play" "$dest/bin/"
cp "$src/playtendo-n64.sh" "$src/playtendo-classic.sh" "$src/install.sh" "$src/README.txt" "$dest/"
chmod +x "$dest/bin/pandora_play" "$dest/bin/classic_play" "$dest/playtendo-n64.sh" "$dest/playtendo-classic.sh" "$dest/install.sh"
echo "instalado em $dest"
esde_edit add
