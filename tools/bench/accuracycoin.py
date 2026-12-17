#!/usr/bin/env python3
"""Le os resultados do AccuracyCoin (100thCoin) a partir de um dump da RAM
$0300-$04FF e da tabela de testes do fonte AccuracyCoin.asm.

Uso: accuracycoin.py ASM DUMP [DUMP2]
DUMP: texto com linhas "ADDR: XX XX ..." (vega_run --dump) ou "MEM hex"
(saida do Mesen2, comecando em $0300). Com dois dumps, mostra lado a lado.
Byte de resultado: bit 0 = passou; codigo de erro = byte >> 2; $FF = pulado.
"""
import re
import sys


def parse_asm(path):
    addr, tests, suite = {}, [], None
    for line in open(path, errors="replace"):
        m = re.match(r"^(result_\w+)\s*=\s*\$([0-9A-Fa-f]+)", line)
        if m:
            addr[m.group(1)] = int(m.group(2), 16)
        m = re.match(r'^\s*\.byte\s+"([^"]+)",\s*\$FF', line)
        if m:
            suite = m.group(1)
        # table "Nome", $FF, result_X, TESTE  ou  tblfN "Nome", ..., $FF, result_X, TESTE
        m = re.match(r'^\s*(?:table|tblf\d)\s+"([^"]+)".*\$FF,\s*(result_\w+)', line)
        if m:
            tests.append((suite, m.group(1), m.group(2)))
    return [(s, n, addr.get(r)) for s, n, r in tests]


def parse_dump(path):
    mem = {}
    for line in open(path, errors="replace"):
        line = line.strip()
        m = re.match(r"^([0-9A-Fa-f]{4}): ((?:[0-9A-Fa-f]{2} ?)+)$", line)
        if m:
            base = int(m.group(1), 16)
            for i, b in enumerate(m.group(2).split()):
                mem[base + i] = int(b, 16)
        elif line.startswith("MEM "):
            data = bytes.fromhex(line[4:])
            for i, b in enumerate(data):
                mem[0x300 + i] = b
    return mem


def verdict(v):
    if v is None:
        return "?"
    if v == 0xFF:
        return "PULADO"
    if v == 0:
        return "NAO RODOU"
    return "PASS" if v & 1 else "FAIL %X" % (v >> 2)


def main():
    tests = parse_asm(sys.argv[1])
    dumps = [parse_dump(p) for p in sys.argv[2:]]
    totals = [0] * len(dumps)
    for suite, name, a in tests:
        if a is None or a < 0x300:
            continue
        cells = []
        for i, d in enumerate(dumps):
            v = verdict(d.get(a))
            totals[i] += v == "PASS"
            cells.append(v)
        mark = "  " if len(set(cells)) == 1 else "<>"
        print("%s %-28s %-34s %s" % (mark, suite[:28], name[:34], "  ".join("%-10s" % c for c in cells)))
    print("total PASS: " + "  ".join(str(t) for t in totals) + " de %d" % sum(1 for t in tests if t[2] and t[2] >= 0x300))


if __name__ == "__main__":
    main()
