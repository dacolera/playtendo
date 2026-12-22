#!/usr/bin/env python3
"""Compara o tempo do RDP de um emulador com a medida do console.

Uso: compare.py RDRAM.bin [console.csv]
RDRAM.bin vem de `pandora_run rdptime.z64 --frames 200 --rdram-dump RDRAM.bin`.
Mostra PIPEBUSY do console (minimo), do emulador e o erro de cada teste.
Saida 1 se algum teste passar de --tol (padrao 15%).
"""
import argparse
import csv
import io
import math
import os
import sys


def table(text):
    rows = [l for l in text.splitlines() if l and not l.startswith("#")]
    return {r["test"]: r for r in csv.DictReader(io.StringIO("\n".join(rows)))}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("rdram")
    ap.add_argument("console", nargs="?", default=os.path.join(os.path.dirname(__file__), "console.csv"))
    ap.add_argument("--tol", type=float, default=0.15)
    a = ap.parse_args()
    d = open(a.rdram, "rb").read()
    i = d.find(b"@@RDPTIME-CSV@@\n#")
    if i < 0:
        sys.exit("CSV do rdptime nao encontrado na RDRAM")
    j = d.find(b"@@END@@", i)
    emu = table(d[i + 16 : j].decode())
    con = table(open(a.console).read())
    bad = 0
    logs = []
    print(f"{'teste':20} {'console':>8} {'emul':>8} {'erro':>7}  px")
    for name, c in con.items():
        e = emu.get(name)
        if not e:
            continue
        cv, ev = int(c["pipe_min"]), int(e["pipe_min"])
        err = (ev - cv) / cv if cv else 0.0
        logs.append(math.log(max(ev, 1) / max(cv, 1)))
        flag = ""
        if abs(err) > a.tol:
            flag = " <<"
            bad += 1
        if c["px"] != e["px"]:
            flag += f" px {e['px']} != {c['px']}"
        print(f"{name:20} {cv:8} {ev:8} {err*100:+6.1f}%{flag}")
    gm = math.exp(sum(abs(x) for x in logs) / len(logs)) - 1
    print(f"\n{len(logs)} testes, erro medio {gm*100:.1f}%, {bad} acima de {a.tol*100:.0f}%")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
