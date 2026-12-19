#!/usr/bin/env python3
"""Suite Canario do Pandora: roda os jogos de tests/pandora_canary_list.txt
e compara com tests/pandora_canary_baseline.tsv.

Uso:
  pandora_canary.py --out DIR [--jobs N] [--update] [--ares SCRIPT] [--only TEXTO]
                    PASTA [PASTA...]

PASTA: onde procurar as ROMs (arquivo .zip com a ROM dentro ou a ROM solta,
pelo nome da lista). Para cada jogo grava DIR/img/<nome>.png e uma linha em
DIR/report.tsv (status, hash da imagem do VI, cores, fps e tempo de quadro).
Status: ok, preto (imagem de uma cor so), erro (o pandora_run saiu com erro),
timeout, sem_rom.

--ares S   roda tambem o ares (S = script que executa o host headless dele,
           ex.: o gpu-run.sh da bancada, que usa a GPU) para comparar fps e
           tempo de quadro; a imagem vai para DIR/img/<nome>.ares.png. DIR
           precisa estar numa pasta que o container do ares enxerga.
--update   grava o resultado como novo baseline (depois de olhar as imagens).

Saida: 0 igual ou melhor, 1 regressao (um jogo que estava ok deixou de estar),
3 imagens mudaram sem regressao de status (conferir as imagens).
"""
import argparse
import concurrent.futures as cf
import os
import re
import subprocess
import sys
import tempfile
import time
import zipfile

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIST = os.path.join(REPO, 'tests', 'pandora_canary_list.txt')
BASE = os.path.join(REPO, 'tests', 'pandora_canary_baseline.tsv')
ROM_EXT = ('.z64', '.n64', '.v64')


def read_list():
    games = []
    for line in open(LIST, encoding='utf-8'):
        line = line.rstrip('\n')
        if not line.strip() or line.startswith('#'):
            continue
        name, frames, group, what = line.split('\t')
        games.append({'name': name, 'frames': int(frames), 'group': group, 'what': what})
    return games


def read_base():
    base = {}
    if os.path.exists(BASE):
        for line in open(BASE, encoding='utf-8'):
            if line.startswith('#') or not line.strip():
                continue
            name, status, h, colors = line.rstrip('\n').split('\t')
            base[name] = (status, h, colors)
    return base


def find_rom(name, folders, tmp):
    for d in folders:
        p = os.path.join(d, name)
        if not os.path.isfile(p):
            continue
        if p.lower().endswith(ROM_EXT):
            return p
        if p.lower().endswith('.zip'):
            with zipfile.ZipFile(p) as z:
                for n in z.namelist():
                    if n.lower().endswith(ROM_EXT):
                        out = os.path.join(tmp, safe(name) + os.path.splitext(n)[1].lower())
                        with open(out, 'wb') as f:
                            f.write(z.read(n))
                        return out
    return None


def safe(name):
    return re.sub(r'[^A-Za-z0-9]+', '_', os.path.splitext(name)[0]).strip('_')


def colors(png):
    try:
        from PIL import Image
        return len(set(Image.open(png).convert('RGB').getdata()))
    except Exception:
        return -1


def run_pandora(pandora, rom, frames, png):
    try:
        p = subprocess.run([pandora, rom, '--frames', str(frames), '--png', png, '--hash', '--time'],
                           capture_output=True, text=True, timeout=max(300, frames // 2))
    except subprocess.TimeoutExpired:
        return {'status': 'timeout'}
    out = p.stdout
    r = {'status': 'ok' if p.returncode == 0 else 'erro'}
    m = re.search(r'HASH ([0-9A-F]{8})', out)
    r['hash'] = m.group(1) if m else '-'
    m = re.search(r'FPS ([0-9.]+)', out)
    r['fps'] = m.group(1) if m else '-'
    m = re.search(r'FRAMETIME avg ([0-9.]+) p50 ([0-9.]+) p99 ([0-9.]+) max ([0-9.]+)', out)
    r['ft'] = '/'.join(m.groups()) if m else '-'
    return r


def run_ares(script, rom, frames, ppm):
    try:
        p = subprocess.run([script, '/build/tools/headless/ares-headless', 'n64', rom, str(frames), ppm],
                           capture_output=True, text=True, timeout=max(600, frames))
    except (subprocess.TimeoutExpired, OSError):
        return {'fps': '-', 'ft': '-'}
    m = re.search(r'FPS ([0-9.]+)', p.stdout)
    f = re.search(r'FRAMETIME avg ([0-9.]+) p50 ([0-9.]+) p99 ([0-9.]+) max ([0-9.]+)', p.stdout)
    if os.path.exists(ppm):
        try:
            from PIL import Image
            Image.open(ppm).save(ppm[:-4] + '.png')
            os.remove(ppm)
        except Exception:
            pass
    return {'fps': m.group(1) if m else '-', 'ft': '/'.join(f.groups()) if f else '-'}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('folders', nargs='+')
    ap.add_argument('--out', required=True)
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--update', action='store_true')
    ap.add_argument('--ares', default='')
    ap.add_argument('--only', default='')
    ap.add_argument('--pandora', default=os.path.join(REPO, 'build', 'pandora_run'))
    a = ap.parse_args()

    games = [g for g in read_list() if a.only.lower() in g['name'].lower()]
    base = read_base()
    os.makedirs(os.path.join(a.out, 'img'), exist_ok=True)
    tmp = tempfile.mkdtemp(prefix='canary_', dir=a.out)

    def job(g):
        rom = find_rom(g['name'], a.folders, tmp)
        if not rom:
            return g, {'status': 'sem_rom', 'hash': '-', 'fps': '-', 'ft': '-'}, -1, None
        png = os.path.join(a.out, 'img', safe(g['name']) + '.png')
        r = run_pandora(a.pandora, rom, g['frames'], png)
        c = colors(png) if r['status'] == 'ok' else -1
        if r['status'] == 'ok' and c == 1:
            r['status'] = 'preto'
        return g, r, c, rom

    t0 = time.time()
    results = []
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for g, r, c, rom in ex.map(job, games):
            results.append((g, r, c, rom))
            print('%-8s %-5s %-8s %6s fps  %s' % (r['status'], g['group'], r.get('hash', '-'), r.get('fps', '-'), g['name']), flush=True)

    ares = {}
    if a.ares:  # um por vez: a GPU e a CPU do ares nao dividem bem
        for g, r, c, rom in results:
            if rom:
                ares[g['name']] = run_ares(a.ares, rom, g['frames'], os.path.join(a.out, 'img', safe(g['name']) + '.ares.ppm'))
                print('ares %6s fps  %s' % (ares[g['name']]['fps'], g['name']), flush=True)

    regress, changed = [], []
    with open(os.path.join(a.out, 'report.tsv'), 'w', encoding='utf-8') as f:
        f.write('# jogo\tgrupo\tstatus\thash\tcores\tfps\tquadro_ms(avg/p50/p99/max)\tares_fps\tares_quadro_ms\tbaseline\n')
        for g, r, c, rom in results:
            b = base.get(g['name'])
            note = '-'
            if b:
                if b[0] == 'ok' and r['status'] != 'ok':
                    regress.append(g['name'])
                    note = 'REGRESSAO (%s)' % b[0]
                elif b[1] != r.get('hash', '-'):
                    changed.append(g['name'])
                    note = 'mudou (%s %s)' % (b[0], b[1])
                else:
                    note = 'igual'
            ar = ares.get(g['name'], {})
            f.write('\t'.join([g['name'], g['group'], r['status'], r.get('hash', '-'), str(c), r.get('fps', '-'),
                               r.get('ft', '-'), ar.get('fps', '-'), ar.get('ft', '-'), note]) + '\n')
    for name in os.listdir(tmp):
        os.remove(os.path.join(tmp, name))
    os.rmdir(tmp)

    counts = {}
    for g, r, c, rom in results:
        counts[r['status']] = counts.get(r['status'], 0) + 1
    print('canario: %s em %.0f s' % (', '.join('%s %d' % kv for kv in sorted(counts.items())), time.time() - t0))

    if a.update:
        with open(BASE, 'w', encoding='utf-8') as f:
            f.write('# Baseline da suite Canario do Pandora (tools/pandora_canary.py --update).\n')
            f.write('# jogo\tstatus\thash da imagem do VI no ultimo quadro\tcores\n')
            for g, r, c, rom in results:
                f.write('\t'.join([g['name'], r['status'], r.get('hash', '-'), str(c)]) + '\n')
        print('baseline atualizado')
        return 0
    if regress:
        print('REGRESSAO: ' + '; '.join(regress))
        return 1
    if changed:
        print('imagens mudaram: ' + '; '.join(changed))
        return 3
    return 0


if __name__ == '__main__':
    sys.exit(main())
