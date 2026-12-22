#!/usr/bin/env python3
"""Monta o pacote de replay de um quadro do RDP para a ROM rdpreplay.

Entrada: a captura de `pandora_run --rdp-capture DE ATE ARQ` (ARQ e
ARQ.rdram). Saida: replay.bin, com os trechos da RDRAM que o quadro le ou
escreve (texturas, imagem de cor, Z) e as listas de comandos.

Formato (big endian): "RPLY", versao, n_trechos, n_listas, total_palavras,
endereco do buffer de comandos; cada trecho: endereco, tamanho, bytes; depois
o tamanho de cada lista (palavras) e as palavras de todas as listas.
"""
import argparse
import struct
import sys

PAGE = 4096


def bits(w, lo, n):
    return (w >> lo) & ((1 << n) - 1)


def read_capture(path):
    d = open(path, "rb").read()
    i = 0
    lists = []
    while i < len(d):
        t, v = struct.unpack_from("<II", d, i)
        i += 8
        if t == ord("L"):
            lists.append([])
        else:
            lists[-1].extend(struct.unpack_from("<%dQ" % v, d, i))
            i += 8 * v
    return [l for l in lists if l]


def cmd_words(op):
    if 0x08 <= op <= 0x0F:
        return 4 + (8 if op & 4 else 0) + (8 if op & 2 else 0) + (2 if op & 1 else 0)
    return 2 if op in (0x24, 0x25) else 1


def ranges(lists, rdram_size):
    """Trechos [a, b) que o RDP toca: leituras de textura, cor e Z."""
    out = []
    ti = (0, 0, 1)  # endereco, tamanho, largura
    ci = None
    zi = None
    sc_yl = 240
    words = [w for l in lists for w in l]
    i = 0
    while i < len(words):
        w0 = words[i]
        op = bits(w0, 56, 6)
        n = cmd_words(op)
        if op == 0x3D:
            ti = (bits(w0, 0, 24), bits(w0, 51, 2), bits(w0, 32, 10) + 1)
        elif op == 0x3F:
            ci = (bits(w0, 0, 24), bits(w0, 51, 2), bits(w0, 32, 10) + 1)
        elif op == 0x3E:
            zi = bits(w0, 0, 24)
        elif op == 0x2D:
            sc_yl = (bits(w0, 0, 12) + 3) >> 2
        elif op in (0x33, 0x34, 0x30):
            addr, size, width = ti
            bpp = [0.5, 1, 2, 4][size]
            if op == 0x33:
                sl, tl, sh = bits(w0, 44, 12), bits(w0, 32, 12), bits(w0, 12, 12)
                a = addr + int((tl * width + sl) * bpp)
                b = a + int((sh - sl + 1) * max(bpp, 1)) + 16
            else:
                s0, t0, s1, t1 = bits(w0, 44, 12) >> 2, bits(w0, 32, 12) >> 2, bits(w0, 12, 12) >> 2, bits(w0, 0, 12) >> 2
                a = addr + int((t0 * width + s0) * bpp)
                b = addr + int((t1 * width + s1 + 1) * max(bpp, 1)) + 16
            out.append((a, b))
        if 0x08 <= op <= 0x0F or op in (0x24, 0x25, 0x36):
            if ci:
                bpp = [0.5, 1, 2, 4][ci[1]]
                out.append((ci[0], ci[0] + int(ci[2] * sc_yl * max(bpp, 1))))
            if zi is not None:
                out.append((zi, zi + (ci[2] if ci else 320) * sc_yl * 2))
        i += n
    pages = set()
    for a, b in out:
        a = max(0, a) & ~(PAGE - 1)
        b = min(b, rdram_size)
        for p in range(a, b, PAGE):
            pages.add(p)
    segs = []
    for p in sorted(pages):
        if segs and segs[-1][1] == p:
            segs[-1][1] = p + PAGE
        else:
            segs.append([p, p + PAGE])
    return segs


# Realocacao: o primeiro MB fica para o codigo e o heap da ROM. Os
# deslocamentos sao multiplos de 1 MB (o banco da RDRAM), entao o que dividia
# um banco continua dividindo e o que estava separado continua separado.
# 8 MB: so o primeiro MB sobe 7 MB. 4 MB (sem Expansion Pak): o primeiro MB
# vai para o banco 3 e o resto desce 3 MB.
RULES = {8: [(0, 0x100000, 0x700000)], 4: [(0, 0x100000, 0x300000), (0x100000, 0x800000, -0x300000)]}


def moved(addr, rules):
    for lo, hi, d in rules:
        if lo <= addr < hi:
            return addr + d
    return addr


def relocate(words, rules):
    """Aplica as regras aos enderecos dos comandos de imagem."""
    out = list(words)
    i = 0
    while i < len(out):
        w0 = out[i]
        op = bits(w0, 56, 6)
        if op in (0x3D, 0x3E, 0x3F):
            out[i] = (w0 & ~0xFFFFFF) | moved(bits(w0, 0, 24), rules)
        i += cmd_words(op)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("capture")
    ap.add_argument("out")
    ap.add_argument("--info", action="store_true")
    ap.add_argument("--ram", type=int, default=4, choices=(4, 8), help="MB do console (4: sem Expansion Pak)")
    a = ap.parse_args()
    lists = read_capture(a.capture)
    raw = open(a.capture + ".rdram", "rb").read()
    # A RDRAM do Pandora esta em palavras de 32 bits na ordem do host.
    n = len(raw) // 4
    rdram = struct.pack(">%dI" % n, *struct.unpack("<%dI" % n, raw))
    segs = ranges(lists, len(rdram))
    rules = RULES[a.ram]
    # Na sequencia inteira: um comando pode atravessar o fim de uma lista.
    flat = relocate([w for l in lists for w in l], rules)
    out, k = [], 0
    for l in lists:
        out.append(flat[k : k + len(l)])
        k += len(l)
    lists = out
    mem = bytearray(a.ram << 20)
    new_segs = []
    for s, e in segs:
        t = moved(s, rules)
        if moved(e - 1, rules) != t + (e - s) - 1 or t < 0x100000 or e - s + t > len(mem):
            sys.exit(f"trecho {s:06X}-{e:06X} nao cabe")
        mem[t : t + e - s] = rdram[s:e]
        new_segs.append([t, t + e - s])
    segs = sorted(new_segs)
    rdram = mem
    total = sum(len(l) for l in lists)
    # Buffer de comandos: depois do ultimo trecho.
    need = (total * 8 + PAGE - 1) & ~(PAGE - 1)
    cmd_at = (max(e for _, e in segs) + 0xFFFF) & ~0xFFFF
    if cmd_at + need > len(rdram) - 0x40000:  # a pilha da ROM fica no fim
        sys.exit("sem lugar para os comandos")
    for s, e in segs:
        print(f"trecho {s:06X}-{e:06X} ({(e - s) // 1024} KB)", file=sys.stderr)
    print(f"{len(lists)} listas, {total} palavras; comandos em {cmd_at:06X}", file=sys.stderr)
    if a.info:
        return
    with open(a.out, "wb") as f:
        f.write(b"RPLY" + struct.pack(">IIIII", 1, len(segs), len(lists), total, cmd_at))
        for s, e in segs:
            f.write(struct.pack(">II", s, e - s))
            f.write(rdram[s:e])
        f.write(struct.pack(">%dI" % len(lists), *[len(l) for l in lists]))
        for l in lists:
            f.write(struct.pack(">%dQ" % len(l), *l))


if __name__ == "__main__":
    main()
