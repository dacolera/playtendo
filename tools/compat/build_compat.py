#!/usr/bin/env python3
"""Gera os dados das paginas de compatibilidade (docs/compat/data/*.json).

Entrada: as varreduras de vega_sweep.sh / atlas_sweep.sh / pandora_sweep.sh (result.tsv) e os
relatorios das suites de teste (tools/bench). Nenhuma ROM nem imagem entra no
repositorio: so o nome do arquivo, o status automatico e o chip.

Uso:
  build_compat.py --out docs/compat/data \\
      --vega biblioteca=SWEEP_DIR --vega emuelec=SWEEP_DIR --vega fds=SWEEP_DIR \\
      --atlas biblioteca=SWEEP_DIR --atlas emuelec=SWEEP_DIR \\
      --nes-report RUN/report.tsv --snes-identical N --snes-total M \\
      --accuracycoin TOTAL:vega=N,mesen2=N,... \\
      --pandora biblioteca=SWEEP_DIR --pandora emuelec=SWEEP_DIR \\
      --n64-captures IGUAIS:TOLERANCIA:TOTAL[:ARES_IGUAIS:ARES_TOLERANCIA]
      --n64-systemtest PASSAM:TOTAL[:ARES_PASSAM]

So os cores com varredura informada sao regravados.
"""
import argparse
import csv
import datetime
import json
import os
import re

# Status da varredura -> chave estavel usada pela pagina.
STATUS = {"ok", "frozen", "black", "jam", "crash", "unsupported", "copro", "nofw"}

# Byte $FFD6 do cabecalho do SNES: nibble alto = familia do coprocessador
# (so conta quando o nibble baixo e 3 ou mais). Tabela da documentacao.
SNES_CHIP = {0x0: "DSP", 0x1: "Super FX", 0x2: "OBC1", 0x3: "SA-1", 0x4: "S-DD1",
             0x5: "S-RTC", 0xE: "Outro", 0xF: "Custom"}


def snes_chip(code):
    if code is None:
        return ""
    v = int(code, 16)
    if (v & 0x0F) < 3:
        return ""
    return SNES_CHIP.get(v >> 4, "?")


REGION = {"japan": "JP", "j": "JP", "usa": "US", "u": "US", "ju": "JP", "jue": "JP", "ue": "US",
          "europe": "EU", "e": "EU", "germany": "EU", "france": "EU", "spain": "EU", "italy": "EU",
          "uk": "EU", "sweden": "EU", "netherlands": "EU", "australia": "EU", "korea": "KR", "k": "KR",
          "china": "CN", "ch": "CN", "taiwan": "CN", "asia": "AS", "as": "AS", "brazil": "BR", "b": "BR",
          "world": "WD", "w": "WD"}


def region(name):
    """Primeira regiao reconhecida nas etiquetas No-Intro ou GoodTools."""
    for tag in re.findall(r"\(([^)]*)\)", name):
        for token in tag.split(","):
            r = REGION.get(token.strip().lower())
            if r:
                return r
    return ""


def read_sweep(path, source, system):
    games = []
    with open(os.path.join(path, "result.tsv"), encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            if "\t" not in line:
                continue
            name, rest = line.split("\t", 1)
            m = re.search(r"status=([a-z]+)", rest)
            if not m:
                continue  # NOROM: zip sem ROM
            status = m.group(1)
            if status not in STATUS:
                status = "crash"
            g = {"n": name, "s": status, "o": source}
            r = region(name)
            if r:
                g["r"] = r
            if system == "snes":
                c = re.search(r"chip=([0-9A-Fa-f]{2})", rest)
                k = re.search(r"copro=(\S+)", rest)
                # Nome do chip que o core detectou; sem ele (varredura antiga
                # ou chip sem suporte), a familia pelo byte $FFD6.
                if k and k.group(1) not in ("none", "unsupported"):
                    chip = k.group(1).replace("-", " ")
                elif k and k.group(1) == "none":
                    chip = ""
                else:
                    chip = snes_chip(c.group(1) if c else None)
                if chip:
                    g["c"] = chip
            if system == "nes" and source == "fds":
                g["c"] = "FDS"
            games.append(g)
    return games


def nes_suite(report):
    rows = list(csv.DictReader(open(report, encoding="utf-8"), delimiter="\t"))
    both = ours = mesen = 0
    total = 0
    for r in rows:
        o, m = r["nosso_blargg"].strip(), r["mesen_blargg"].strip()
        if o in ("-", "") and m in ("-", ""):
            continue
        total += 1
        po, pm = o.startswith("00 "), m.startswith("00 ")
        ours += po
        mesen += pm
        both += po and pm
    screens = sum(r["status"] == "igual" for r in rows)
    return {"total": total, "ours": ours, "mesen": mesen, "screens_same": screens, "screens_total": len(rows)}


def summary(games):
    s = {}
    for g in games:
        s[g["s"]] = s.get(g["s"], 0) + 1
    return s


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--vega", action="append", default=[])
    ap.add_argument("--atlas", action="append", default=[])
    ap.add_argument("--nes-report")
    ap.add_argument("--nes-matrix", help="matrix.json do bench (Vega, Mesen2 e cores libretro)")
    ap.add_argument("--snes-matrix", help="matrix.json do bench (Atlas, Mesen2 e cores libretro)")
    ap.add_argument("--snes-identical", type=int)
    ap.add_argument("--snes-total", type=int)
    ap.add_argument("--accuracycoin")
    ap.add_argument("--pandora", action="append", default=[])
    ap.add_argument("--n64-captures", help="IGUAIS:TOLERANCIA:TOTAL[:ARES_IGUAIS:ARES_TOLERANCIA] das capturas de console do PeterLemon")
    ap.add_argument("--n64-systemtest", help="PASSAM:TOTAL[:ARES_PASSAM] do n64-systemtest")
    ap.add_argument("--commit", default="")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    today = datetime.date.today().isoformat()

    for core, system, specs in (("vega", "nes", a.vega), ("atlas", "snes", a.atlas), ("pandora", "n64", a.pandora)):
        if not specs:
            continue
        games = []
        for spec in specs:
            source, path = spec.split("=", 1)
            games += read_sweep(path, source, system)
        games.sort(key=lambda g: (g["n"].lower(), g["o"]))
        data = {"core": core, "date": today, "commit": a.commit, "summary": summary(games),
                "sources": {s.split("=", 1)[0]: sum(g["o"] == s.split("=", 1)[0] for g in games) for s in specs},
                "games": games, "tests": {}}
        if core == "vega":
            if a.nes_report:
                data["tests"]["nes_suite"] = nes_suite(a.nes_report)
            if a.accuracycoin:
                # TOTAL:emulador=n,emulador=n  (ex.: 147:vega=134,nestopia=147)
                total, rest = a.accuracycoin.split(":", 1)
                by = {k: int(v) for k, v in (kv.split("=") for kv in rest.split(","))}
                data["tests"]["accuracycoin"] = {"total": int(total), "by": by}
        if core == "vega" and a.nes_matrix:
            m = json.load(open(a.nes_matrix))
            data["tests"]["nes_suite"] = {"total": m["verdict_total"], "by": m["passed"]}
        if core == "atlas" and a.snes_matrix:
            m = json.load(open(a.snes_matrix))
            data["tests"]["snes_suite"] = {"total": m["jobs"], "by": m["same_as_mesen2"]}
        elif core == "atlas" and a.snes_identical is not None:
            data["tests"]["snes_suite"] = {"same": a.snes_identical, "total": a.snes_total}
        if core == "pandora" and a.n64_captures:
            v = [int(x) for x in a.n64_captures.split(":")]
            data["tests"]["n64_captures"] = {"same": v[0], "near": v[1], "total": v[2]}
            if len(v) == 5:
                data["tests"]["n64_captures"]["by"] = {"pandora": [v[0], v[1]], "ares": [v[3], v[4]]}
        if core == "pandora" and a.n64_systemtest:
            v = [int(x) for x in a.n64_systemtest.split(":")]
            data["tests"]["n64_systemtest"] = {"passed": v[0], "total": v[1]}
            if len(v) == 3:
                data["tests"]["n64_systemtest"]["by"] = {"pandora": v[0], "ares": v[2]}
        with open(os.path.join(a.out, core + ".json"), "w", encoding="utf-8") as f:
            json.dump(data, f, ensure_ascii=False, separators=(",", ":"))
        print(core, len(games), data["summary"])


if __name__ == "__main__":
    main()
