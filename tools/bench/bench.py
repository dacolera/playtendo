#!/usr/bin/env python3
"""Banco de comparacao: roda as mesmas ROMs de teste no Vega/Atlas e no
Mesen2 (no conteiner) e compara a tela final e, no NES, o protocolo de
resultado dos testes blargg em $6000.

A tela e comparada pela estrutura: as cores sao renumeradas na ordem em que
aparecem, entao paletas diferentes entre emuladores nao contam como
diferenca; so conta onde os pixels mudam de cor.

Uso:
  bench.py prepare SISTEMA LISTA TRABALHO   cria os jobs (scripts Lua)
  bench.py ours    SISTEMA BUILD TRABALHO   roda o nosso core
  bench.py mesen   TRABALHO                 roda o Mesen2 no conteiner
  bench.py report  TRABALHO                 compara e escreve report.tsv
  bench.py retro   TRABALHO CORE...         roda cores libretro (retro_host)
  bench.py matrix  TRABALHO CORE...         cruza nosso core, Mesen2 e libretro

CORE: nome do arquivo em BENCH/cores sem "_libretro.so" (nestopia, fceumm,
mesen, bsnes, snes9x, mesen-s).

LISTA: TSV com rom (relativa a PLAYTENDO_TESTROMS), quadros e, opcional,
entradas no formato BOTOES@INI-FIM separadas por espaco.
"""
import concurrent.futures as cf
import hashlib
import json
import os
import re
import subprocess
import sys

TESTROMS = os.environ.get("PLAYTENDO_TESTROMS", "/media/dacolera/GAMES/playtendo-work/testroms")
BENCH = os.environ.get("PLAYTENDO_BENCH", "/media/dacolera/GAMES/playtendo-work/bench")
IMAGE = "playtendo-bench-mesen2j"
HERE = os.path.dirname(os.path.abspath(__file__))

LUA = r"""-- ROM {rom}
local F = {frames}
local holds = {{ {holds} }}
local names = {{"a","b","select","start","up","down","left","right","x","y","l","r"}}
local f = 0
emu.addEventCallback(function()
  local s = {{}}
  for _, n in ipairs(names) do s[n] = false end
  for _, h in ipairs(holds) do
    if f >= h[2] and f <= h[3] then for _, b in ipairs(h[1]) do s[b] = true end end
  end
  emu.setInput(s, 0)
end, emu.eventType.inputPolled)
emu.addEventCallback(function()
  f = f + 1
  if f == F then
    local sz = emu.getScreenSize()
    local buf = emu.getScreenBuffer()
    print("SIZE " .. sz.width .. " " .. sz.height)
    for y = 0, sz.height - 1 do
      local t = {{}}
      for x = 1, sz.width do t[x] = string.format("%06x", buf[y * sz.width + x] & 0xFFFFFF) end
      print("ROW " .. table.concat(t))
    end
    {mem}
    emu.stop(0)
  end
end, emu.eventType.endFrame)
"""
NES_MEM = """local m = {} for i = 0, 255 do m[#m + 1] = string.format("%02x", emu.read(0x6000 + i, emu.memType.nesDebug)) end print("MEM " .. table.concat(m))"""


def job_id(rom):
    return re.sub(r"[^A-Za-z0-9]+", "_", rom).strip("_")


def read_list(path):
    jobs = []
    for line in open(path):
        line = line.rstrip("\n")
        if not line or line.startswith("#"):
            continue
        parts = line.split("\t")
        rom, frames = parts[0], int(parts[1])
        holds = parts[2].split() if len(parts) > 2 and parts[2] else []
        jobs.append({"id": job_id(rom), "rom": rom, "frames": frames, "holds": holds})
    return jobs


def lua_holds(holds):
    out = []
    for h in holds:
        btn, rng = h.split("@")
        a, b = rng.split("-")
        names = ",".join('"%s"' % x.lower() for x in btn.split(","))
        out.append("{{%s}, %s, %s}" % (names, a, b))
    return ", ".join(out)


def prepare(system, lst, work):
    os.makedirs(work, exist_ok=True)
    jobs = read_list(lst)
    for j in jobs:
        rom = "/w/testroms/" + j["rom"]
        mem = NES_MEM if system == "nes" else ""
        with open(os.path.join(work, j["id"] + ".lua"), "w") as f:
            f.write(LUA.format(rom=rom, frames=j["frames"], holds=lua_holds(j["holds"]), mem=mem))
    json.dump({"system": system, "jobs": jobs}, open(os.path.join(work, "jobs.json"), "w"), indent=1)
    print("%d jobs em %s" % (len(jobs), work))


def run_ours_one(system, build, work, j):
    tool = os.path.join(build, "vega_run" if system == "nes" else "atlas_run")
    png = os.path.join(work, j["id"] + ".ours.png")
    cmd = [tool, os.path.join(TESTROMS, j["rom"]), "--frames", str(j["frames"]), "--png", png]
    for h in j["holds"]:
        cmd += ["--hold", h]
    if system == "nes":
        # Mesmas condicoes de partida do Mesen2 da referencia: RAM interna
        # zerada (RamPowerOnState AllZeros; o padrao do Vega e $FF) e a trava
        # do PPU no primeiro quadro (RestrictPpuAccessOnFirstFrame).
        cmd += ["--dump", "6000:100", "--ram", "00", "--ppu-warmup"]
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=600).stdout
    except subprocess.TimeoutExpired:
        out = "TIMEOUT"
    open(os.path.join(work, j["id"] + ".ours.txt"), "w").write(out)


def ours(system, build, work):
    meta = json.load(open(os.path.join(work, "jobs.json")))
    with cf.ThreadPoolExecutor(max_workers=os.cpu_count()) as ex:
        list(ex.map(lambda j: run_ours_one(system, build, work, j), meta["jobs"]))
    print("nosso core: %d jobs" % len(meta["jobs"]))


def mesen_no_frameskip(home):
    """Em velocidade maxima (o --testRunner) o Mesen2 deixa de desenhar os
    quadros do SNES que chegam menos de 10 ms depois do ultimo desenhado: a
    tela lida no quadro N pode ser de um quadro anterior, e qual depende do
    relogio. Com DisableFrameSkipping todo quadro e desenhado."""
    path = os.path.join(BENCH, home, ".config", "Mesen2", "settings.json")
    if not os.path.exists(path):
        print("aviso: %s nao existe; rode o Mesen2 uma vez e repita" % path)
        return
    d = json.load(open(path))
    snes = d.setdefault("Snes", {})
    if snes.get("DisableFrameSkipping") is not True:
        snes["DisableFrameSkipping"] = True
        json.dump(d, open(path, "w"), indent=2)


def mesen(work):
    work = os.path.abspath(work)
    rel = os.path.relpath(work, "/media/dacolera/GAMES/playtendo-work")
    home = os.environ.get("MESEN_HOME", "mesen2home")
    mesen_no_frameskip(home)
    cmd = ["docker", "run", "--rm", "--network", "none",
           "-v", "/media/dacolera/GAMES/playtendo-work:/w",
           "-v", HERE + ":/bench:ro",
           "-e", "HOME=/w/bench/" + home, IMAGE,
           "/bench/mesen_runner.sh", "/w/bench/mesen2/Mesen", "/w/" + rel]
    subprocess.run(cmd, check=False)


def retro(work, cores):
    """Roda os jobs em cada core libretro dentro do conteiner, com o mesmo
    numero de quadros e as mesmas entradas do nosso core."""
    work = os.path.abspath(work)
    meta = json.load(open(os.path.join(work, "jobs.json")))
    rel = "/w/" + os.path.relpath(work, BENCH.rsplit("/bench", 1)[0])
    for core in cores:
        lines = []
        for j in meta["jobs"]:
            out = "%s/%s.lr-%s" % (rel, j["id"], core)  # lr-: nao colide com .mesen.txt
            cmd = ["/w/bench/retro_host", "/w/bench/cores/%s_libretro.so" % core, "/w/testroms/" + j["rom"],
                   "--frames", str(j["frames"]), "--png", out + ".png", "--dir", "/w/bench/sysdir"]
            for h in j["holds"]:
                cmd += ["--hold", h]
            if meta["system"] == "nes":
                cmd += ["--peek", "6000:100"]
            lines.append("timeout 600 " + " ".join("'%s'" % c for c in cmd) + " > '%s.txt' 2>&1" % out)
        script = os.path.join(work, "retro_%s.sh" % core)
        open(script, "w").write("\n".join(lines) + "\n")
        subprocess.run(["docker", "run", "--rm", "--network", "none", "-v", BENCH.rsplit("/bench", 1)[0] + ":/w", IMAGE,
                        "sh", "-c", "tr '\\n' '\\0' < '%s/retro_%s.sh' | xargs -0 -P %d -n 1 sh -c" %
                        (rel, core, os.cpu_count() // 2)], check=False)
        print("%s: %d jobs" % (core, len(meta["jobs"])))


def parse_peek(path):
    for line in open(path, errors="replace"):
        if line.startswith("PEEK "):
            return bytes(int(x, 16) if x != "--" else 0 for x in line.split()[1:])
    return None


# ---------------------------------------------------------------- comparacao

def load_png(path):
    from PIL import Image
    im = Image.open(path).convert("RGB")
    return im.size, list(im.getdata())


def parse_mesen(path):
    size, px, mem = None, [], None
    for line in open(path, errors="replace"):
        if line.startswith("SIZE "):
            w, h = map(int, line.split()[1:3])
            size = (w, h)
        elif line.startswith("ROW "):
            row = line[4:].strip()
            px += [tuple(int(row[i + k:i + k + 2], 16) for k in (0, 2, 4)) for i in range(0, len(row), 6)]
        elif line.startswith("MEM "):
            mem = bytes.fromhex(line[4:].strip())
    return size, px, mem


def parse_dump(path):
    data = bytearray()
    for line in open(path, errors="replace"):
        m = re.match(r"^6[0-9A-F]{3}: ((?:[0-9A-F]{2} ?)+)$", line.strip())
        if m:
            data += bytes.fromhex(m.group(1).replace(" ", ""))
    return bytes(data) if data else None


def blargg(mem):
    """Resultado do protocolo blargg: None se nao ha assinatura."""
    if not mem or len(mem) < 5 or mem[1:4] != b"\xde\xb0\x61":
        return None
    text = mem[4:].split(b"\0")[0].decode("latin-1", "replace").strip().replace("\n", " | ")
    return "%02X %s" % (mem[0], text[:80])


def crop_to(size, px, w, h, top=0):
    sw, sh = size
    return [px[(y + top) * sw + x] for y in range(h) for x in range(w)]


def canonical(px):
    ids, out = {}, []
    for p in px:
        out.append(ids.setdefault(p, len(ids)))
    return out


def similarity(a, b):
    """Fracao de pixels iguais depois de mapear cada cor nossa para a cor
    mais comum correspondente no outro emulador."""
    from collections import Counter, defaultdict
    pairs = defaultdict(Counter)
    for x, y in zip(a, b):
        pairs[x][y] += 1
    same = sum(c.most_common(1)[0][1] for c in pairs.values())
    return same / max(1, len(a))


def normalize(size, px):
    """Tela SNES em alta resolucao (512 de largura ou 478 de altura) vira
    256x239 tomando um pixel de cada bloco; o NES fica como esta."""
    w, h = size
    sx = 2 if w >= 512 else 1
    sy = 2 if h >= 448 else 1
    if sx == 1 and sy == 1:
        return size, px
    nw, nh = w // sx, h // sy
    return (nw, nh), [px[(y * sy) * w + x * sx] for y in range(nh) for x in range(nw)]


def report(work):
    meta = json.load(open(os.path.join(work, "jobs.json")))
    rows, stats = [], {"igual": 0, "difere": 0, "faltou": 0}
    for j in meta["jobs"]:
        base = os.path.join(work, j["id"])
        res = {"rom": j["rom"]}
        try:
            osz, opx = normalize(*load_png(base + ".ours.png"))
            msz, mpx, mmem = parse_mesen(base + ".mesen.txt")
            msz, mpx = normalize(msz, mpx)
        except Exception as e:  # noqa: BLE001
            res.update(status="faltou", detail=str(e)[:80])
            stats["faltou"] += 1
            rows.append(res)
            continue
        w, h = min(osz[0], msz[0]), min(osz[1], msz[1])
        # O Mesen centraliza a imagem de 224 linhas do SNES numa tela de 239.
        otop = (osz[1] - h) // 2 if osz[1] - h <= 16 else 0
        mtop = (msz[1] - h) // 2 if msz[1] - h <= 16 else 0
        oc, mc = crop_to(osz, opx, w, h, otop), crop_to(msz, mpx, w, h, mtop)
        a, b = canonical(oc), canonical(mc)
        sim = similarity(oc, mc)
        ob = blargg(parse_dump(base + ".ours.txt")) if meta["system"] == "nes" else None
        mb = blargg(mmem) if meta["system"] == "nes" else None
        same_screen = a == b
        same_blargg = ob == mb
        status = "igual" if same_screen and same_blargg else "difere"
        stats[status] += 1
        res.update(status=status, tela="igual" if same_screen else "%.4f" % sim,
                   nosso_blargg=ob or "-", mesen_blargg=mb or "-",
                   hash_nosso=hashlib.sha1(bytes(str(a), "ascii")).hexdigest()[:10],
                   hash_mesen=hashlib.sha1(bytes(str(b), "ascii")).hexdigest()[:10])
        rows.append(res)
    cols = ["status", "rom", "tela", "nosso_blargg", "mesen_blargg", "detail"]
    with open(os.path.join(work, "report.tsv"), "w") as f:
        f.write("\t".join(cols) + "\n")
        for r in rows:
            f.write("\t".join(str(r.get(c, "")) for c in cols) + "\n")
    print("igual %(igual)d, difere %(difere)d, faltou %(faltou)d" % stats)


def matrix(work, cores):
    """Para cada job: resultado blargg (NES) e estrutura da tela de cada
    emulador. Escreve matrix.tsv e imprime o placar."""
    meta = json.load(open(os.path.join(work, "jobs.json")))
    nes = meta["system"] == "nes"
    names = ["vega" if nes else "atlas", "mesen2"] + list(cores)
    rows, passed, verdict_total = [], {n: 0 for n in names}, 0
    same_ref = {n: 0 for n in names}
    for j in meta["jobs"]:
        base = os.path.join(work, j["id"])
        res, screens = {}, {}
        for n in names:
            try:
                if n == names[0]:
                    size, px = load_png(base + ".ours.png")
                    mem = parse_dump(base + ".ours.txt") if nes else None
                elif n == "mesen2":
                    size, px, mem = parse_mesen(base + ".mesen.txt")
                else:
                    size, px = load_png(base + ".lr-" + n + ".png")
                    mem = parse_peek(base + ".lr-" + n + ".txt") if nes else None
                screens[n] = normalize(size, px)
                res[n] = blargg(mem) if nes else None
            except Exception:  # noqa: BLE001
                screens[n], res[n] = None, None
        if nes and any(res.values()):
            # Core que nao expoe $6000 (o Nestopia so mapeia a RAM do
            # cartucho quando o header a declara): herda o resultado de quem
            # terminou com a tela identica.
            def struct(n):
                sc = screens[n]
                return canonical(sc[1]) if sc else None
            for n in names:
                if res[n] is None and screens[n]:
                    for m in names:
                        if m != n and res[m] and screens[m] and screens[m][0] == screens[n][0] and struct(m) == struct(n):
                            res[n] = res[m][:2] + " (pela tela)"
                            break
            verdict_total += 1
            for n in names:
                passed[n] += bool(res[n]) and res[n].startswith("00 ")
        ref = screens.get("mesen2")
        row = {"rom": j["rom"]}
        for n in names:
            sc = screens[n]
            same = "-"
            if sc and ref:
                w, h = min(sc[0][0], ref[0][0]), min(sc[0][1], ref[0][1])
                st = (sc[0][1] - h) // 2 if sc[0][1] - h <= 16 else 0
                rt = (ref[0][1] - h) // 2 if ref[0][1] - h <= 16 else 0
                same = canonical(crop_to(sc[0], sc[1], w, h, st)) == canonical(crop_to(ref[0], ref[1], w, h, rt))
                same_ref[n] += same
            row[n] = (res[n][:2] if res[n] else "") + ("=" if same is True else "x" if same is False else "-")
        rows.append(row)
    with open(os.path.join(work, "matrix.tsv"), "w") as f:
        f.write("rom\t" + "\t".join(names) + "\n")
        for r in rows:
            f.write(r["rom"] + "\t" + "\t".join(r[n] for n in names) + "\n")
    json.dump({"system": meta["system"], "jobs": len(rows), "verdict_total": verdict_total,
               "passed": passed if nes else {}, "same_as_mesen2": {n: same_ref[n] for n in names if n != "mesen2"}},
              open(os.path.join(work, "matrix.json"), "w"), indent=1)
    if nes:
        print("blargg (passou / %d com resultado): " % verdict_total + ", ".join("%s %d" % (n, passed[n]) for n in names))
    print("tela igual ao Mesen2 (de %d): " % len(rows) + ", ".join("%s %d" % (n, same_ref[n]) for n in names if n != "mesen2"))


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    cmd = sys.argv[1]
    if cmd == "prepare":
        prepare(sys.argv[2], sys.argv[3], sys.argv[4])
    elif cmd == "ours":
        ours(sys.argv[2], sys.argv[3], sys.argv[4])
    elif cmd == "mesen":
        mesen(sys.argv[2])
    elif cmd == "report":
        report(sys.argv[2])
    elif cmd == "retro":
        retro(sys.argv[2], sys.argv[3:])
    elif cmd == "matrix":
        matrix(sys.argv[2], sys.argv[3:])
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
