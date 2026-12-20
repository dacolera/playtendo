#!/usr/bin/env python3
"""Mede o tamanho da EEPROM de cada cartucho do N64 com o proprio Pandora.

O cabecalho das ROMs comerciais nao diz que memoria de save o cartucho tem, e
o jogo recusa a EEPROM do tamanho errado: identifica, ve o tipo que nao
espera e nunca le o save. Este script roda cada ROM com a EEPROM de 4 Kbit e
com a de 16 Kbit e anota com qual delas o jogo passa a ler a EEPROM.

    tools/pandora_savetype.py --out DIR [--jobs N] [--frames N] PASTA...

Saida: DIR/savetype.tsv (codigo, kbit, leituras com 4 e com 16, arquivo),
DIR/save_db.inc com as linhas da EEPROM para src/cores/pandora/save_db.cpp
e DIR/cart_db.inc com as do save no PI (SRAM e FlashRAM). Como o
padrao do core e 4 Kbit, so entram na tabela os jogos que precisam da de 16
ou que, lendo com as duas, gravam e leem mais com ela.
Aceita .z64/.n64/.v64 soltos ou dentro de .zip.
"""

import argparse
import concurrent.futures as cf
import os
import re
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROM_EXT = ('.z64', '.n64', '.v64')


def rom_bytes(path):
    if path.lower().endswith('.zip'):
        with zipfile.ZipFile(path) as z:
            for n in z.namelist():
                if n.lower().endswith(ROM_EXT):
                    return z.read(n)
        return None
    with open(path, 'rb') as f:
        return f.read()


def to_z64(d):
    if d[:4] == b'\x37\x80\x40\x12':
        return bytes(b for i in range(0, len(d) - 1, 2) for b in (d[i + 1], d[i]))
    if d[:4] == b'\x40\x12\x37\x80':
        return b''.join(d[i:i + 4][::-1] for i in range(0, len(d) - 3, 4))
    return d


def run(pandora, rom, kbit, frames):
    try:
        o = subprocess.run([pandora, rom, '--frames', str(frames), '--eeprom', str(kbit)],
                           capture_output=True, text=True, timeout=600).stdout
    except subprocess.TimeoutExpired:
        return None
    m = re.search(r'EEPROM kbit=\d+ ident=(\d+) reads=(\d+) writes=(\d+)', o)
    c = re.search(r'CARTSAVE sram_reads=(\d+) sram_writes=(\d+) flash_cmds=(\d+)', o)
    if not m or not c:
        return None
    return tuple(int(x) for x in m.groups() + c.groups())


def measure(job):
    path, pandora, frames, tmp = job
    try:
        d = rom_bytes(path)
    except Exception:
        return None
    if not d or len(d) < 0x1000:
        return None
    head = to_z64(d[:0x40])
    code = head[0x3B:0x3F].decode('latin-1')
    if not re.fullmatch(r'[A-Z0-9]{4}', code):
        return None
    rom = os.path.join(tmp, '%d%s' % (abs(hash(path)), os.path.splitext(path)[1] if not path.lower().endswith('.zip') else '.z64'))
    with open(rom, 'wb') as f:
        f.write(d)
    try:
        r4 = run(pandora, rom, 4, frames)
        r16 = run(pandora, rom, 16, frames)
    finally:
        os.remove(rom)
    if not r4 or not r16:
        return code, '?', r4, r16, os.path.basename(path)
    # Save no PI: quem manda comandos para a FlashRAM usa FlashRAM; quem grava
    # na SRAM, ou so a le sem ler a EEPROM, usa SRAM.
    if r4[5] or r16[5]:
        return code, 'flash', r4, r16, os.path.basename(path)
    if r4[4] or r16[4] or ((r4[3] or r16[3]) and not r4[1] and not r16[1]):
        return code, 'sram', r4, r16, os.path.basename(path)
    if r16[1] and not r4[1]:
        kbit = '16'
    elif r4[1] and not r16[1]:
        kbit = '4'
    elif r4[1] and r16[1]:
        # Le com as duas. Quem aceita o tipo formata o save, e quem se adapta
        # ao tamanho usa a de 16 inteira: mais gravacoes (e depois mais
        # leituras) com a de 16 dizem que o jogo foi feito para ela.
        if (r16[2], r16[1]) > (r4[2], r4[1]):
            kbit = '16'
        elif (r16[2], r16[1]) < (r4[2], r4[1]):
            kbit = '4'
        else:
            kbit = 'ambos'
    elif r4[0] or r16[0]:
        kbit = 'sem_leitura'
    else:
        kbit = 'nao_usa'
    return code, kbit, r4, r16, os.path.basename(path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--out', required=True)
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    ap.add_argument('--frames', type=int, default=1200)
    ap.add_argument('--pandora', default=os.path.join(HERE, '..', 'build', 'pandora_run'))
    ap.add_argument('dirs', nargs='+')
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    files = []
    for d in a.dirs:
        for n in sorted(os.listdir(d)):
            if n.lower().endswith(ROM_EXT + ('.zip',)):
                files.append(os.path.join(d, n))
    res = {}
    with tempfile.TemporaryDirectory(dir=a.out) as tmp, cf.ThreadPoolExecutor(a.jobs) as ex:
        for i, r in enumerate(ex.map(measure, [(f, a.pandora, a.frames, tmp) for f in files])):
            if not r:
                continue
            code, kbit, r4, r16, name = r
            print('%-5s %-11s 4:%s 16:%s %s' % (code, kbit, r4, r16, name), flush=True)
            # Mesmo codigo em mais de um arquivo (revisoes, traducoes): fica a
            # medicao conclusiva.
            if code not in res or res[code][0] not in ('4', '16', 'sram', 'flash'):
                res[code] = (kbit, r4, r16, name)
    with open(os.path.join(a.out, 'savetype.tsv'), 'w') as f:
        f.write('codigo\tkbit\tleituras4\tleituras16\tarquivo\n')
        for code in sorted(res):
            kbit, r4, r16, name = res[code]
            f.write('%s\t%s\t%s\t%s\t%s\n' % (code, kbit, r4[1] if r4 else '?', r16[1] if r16 else '?', name))
    with open(os.path.join(a.out, 'save_db.inc'), 'w') as f:
        for code in sorted(res):
            if res[code][0] == '16':
                f.write('    {"%s", 16},\n' % code)
    with open(os.path.join(a.out, 'cart_db.inc'), 'w') as f:
        for code in sorted(res):
            if res[code][0] in ('sram', 'flash'):
                f.write('    {"%s", CartSave::%s},\n' % (code, res[code][0].capitalize()))
    n = {k: sum(1 for v in res.values() if v[0] == k) for k in ('4', '16', 'sram', 'flash')}
    print('codigos %d: 4 Kbit %d, 16 Kbit %d, SRAM %d, FlashRAM %d' % (len(res), n['4'], n['16'], n['sram'], n['flash']))


if __name__ == '__main__':
    sys.exit(main())
