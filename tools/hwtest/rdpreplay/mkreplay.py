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
    """Listas do primeiro quadro da janela que se basta: configura a imagem de
    cor, o scissor e os modos antes do primeiro desenho (o estado do RDP de
    quadros anteriores nao vem na captura)."""
    d = open(path, "rb").read()
    i = 0
    frames = {}
    order = []
    cur = None
    while i < len(d):
        t, v = struct.unpack_from("<II", d, i)
        i += 8
        if t == ord("L"):
            if v not in frames:
                frames[v] = []
                order.append(v)
            frames[v].append([])
            cur = frames[v]
        else:
            cur[-1].extend(struct.unpack_from("<%dQ" % v, d, i))
            i += 8 * v
    for f in order:
        lists = [l for l in frames[f] if l]
        if lists and self_contained([w for l in lists for w in l]):
            return lists, f, order[0]
    # Jogos de 30 quadros por segundo entregam o quadro em listas pequenas que
    # atravessam dois campos: junta a janela toda e corta nos SYNC_FULL.
    seg = []
    for f in order:
        for l in frames[f]:
            i = 0
            while i < len(l):
                op = bits(l[i], 56, 6)
                n = cmd_words(op)
                seg.extend(l[i:i + n])
                i += n
                if op == 0x29:
                    if self_contained(seg):
                        return [seg], f, order[0]
                    seg = []
    return None, None, order[0] if order else None


def self_contained(words):
    seen = set()
    i = 0
    while i < len(words):
        op = bits(words[i], 56, 6)
        if op in (0x3F, 0x3E, 0x2D, 0x2F):
            seen.add(op)
        if 0x08 <= op <= 0x0F or op in (0x24, 0x25, 0x36):
            need = {0x3F, 0x2D, 0x2F}
            return need <= seen
        i += cmd_words(op)
    return False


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
            # Do endereco base da imagem: a realocacao e um deslocamento so por trecho.
            out.append((min(a, addr), b))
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


# Realocacao: cada banco de 1 MB do jogo vai para um banco proprio do
# console (o que dividia banco continua dividindo, o que estava separado
# continua separado), com os trechos juntos dentro dele (alinhamento de 4 KB
# mantido). Do console ficam de fora o comeco do banco 0 (codigo e heap da
# ROM) e o fim do ultimo banco (pilha).
ROM_RESERVED = 0x190000
STACK_RESERVED = 0x040000


def plan(segs, ram):
    banks = {}
    for s_, e_ in segs:
        # Um trecho que atravessa o fim do banco vai inteiro para o banco
        # onde comeca (a separacao de bancos so pesa no tempo do Z).
        banks.setdefault(s_ >> 20, []).append((s_, e_))
    nb = ram
    # A ROM (codigo, heap, telas) ocupa de 0 a ROM_RESERVED, que pode passar
    # do banco 0.
    free = {b: [max(b << 20, ROM_RESERVED), ((b + 1) << 20) - (STACK_RESERVED if b == nb - 1 else 0)] for b in range(nb)}
    free = {b: r for b, r in free.items() if r[1] > r[0]}
    order = sorted(banks, key=lambda b: -sum(e - s for s, e in banks[b]))
    mapping = []  # (antigo inicio, antigo fim, novo inicio)
    used = set()
    for gb in order:
        size = sum(e - s for s, e in banks[gb])
        cands = sorted((b for b in free if b not in used), key=lambda b: -(free[b][1] - free[b][0]))
        if not cands or free[cands[0]][1] - free[cands[0]][0] < size:
            # Sem banco proprio sobrando (a ROM ocupa o banco 0): divide um
            # banco com outro trecho, o que muda so a disputa de bancos do Z.
            cands = sorted((b for b in free if free[b][1] - free[b][0] >= size), key=lambda b: free[b][1] - free[b][0])
            if not cands:
                return None
        cb = cands[0]
        used.add(cb)
        at = free[cb][0]
        for s_, e_ in banks[gb]:
            mapping.append((s_, e_, at))
            at += e_ - s_
        free[cb][0] = at
    return mapping, free


def moved(addr, mapping):
    for s_, e_, n in mapping:
        if s_ <= addr < e_:
            return n + addr - s_
    return None


def relocate(words, mapping):
    """Leva os enderecos dos comandos de imagem para o lugar novo."""
    out = list(words)
    i = 0
    while i < len(out):
        w0 = out[i]
        op = bits(w0, 56, 6)
        if op in (0x3D, 0x3E, 0x3F):
            # Endereco que nenhum desenho nem carga usa fica como esta.
            n = moved(bits(w0, 0, 24), mapping)
            if n is not None:
                out[i] = (w0 & ~0xFFFFFF) | n
        i += cmd_words(op)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("capture")
    ap.add_argument("out")
    ap.add_argument("--info", action="store_true")
    ap.add_argument("--loose", action="store_true", help="aceita um quadro que nao e o primeiro da janela (a RDRAM e a do comeco)")
    ap.add_argument("--ram", type=int, default=4, choices=(4, 8), help="MB do console (4: sem Expansion Pak)")
    a = ap.parse_args()
    lists, frame, first = read_capture(a.capture)
    if lists is None:
        sys.exit("nenhum quadro da janela configura o RDP antes de desenhar")
    # Sem SYNC_FULL no fim (o quadro do jogo continua na janela seguinte) nao
    # ha interrupcao do DP: acrescenta um.
    if bits(lists[-1][-1], 56, 6) != 0x29:
        lists[-1].append(0x29 << 56)
    raw = open(a.capture + ".rdram", "rb").read()
    # A RDRAM do Pandora esta em palavras de 32 bits na ordem do host.
    n = len(raw) // 4
    rdram = struct.pack(">%dI" % n, *struct.unpack("<%dI" % n, raw))
    segs = ranges(lists, len(rdram))
    total = sum(len(l) for l in lists)
    need = (total * 8 + PAGE - 1) & ~(PAGE - 1)
    p = plan(segs, a.ram)
    if p is None:
        sys.exit("nao cabe na RAM do console")
    mapping, free = p
    # Buffer de comandos: no banco com mais sobra.
    fb = max(free, key=lambda b: free[b][1] - free[b][0])
    if free[fb][1] - free[fb][0] < need:
        sys.exit("sem lugar para os comandos")
    cmd_at = free[fb][0]
    # O RDRAM capturado e o do comeco da janela: so serve se o quadro
    # escolhido for o primeiro dela.
    if frame != first and not a.loose:
        sys.exit(f"o primeiro quadro que se basta ({frame}) nao e o primeiro da janela ({first})")
    # Na sequencia inteira: um comando pode atravessar o fim de uma lista.
    flat = relocate([w for l in lists for w in l], mapping)
    out, k = [], 0
    for l in lists:
        out.append(flat[k : k + len(l)])
        k += len(l)
    lists = out
    mem = bytearray(a.ram << 20)
    segs = []
    for s_, e_, n in mapping:
        mem[n : n + e_ - s_] = rdram[s_:e_]
        segs.append([n, n + e_ - s_])
    segs.sort()
    rdram = mem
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
