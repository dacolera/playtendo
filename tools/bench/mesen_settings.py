#!/usr/bin/env python3
"""Ajusta o settings.json do Mesen2 para o banco de comparacao: controle
padrao ligado na porta 1 (NES e SNES) e todas as opcoes de acuracia extra do
NES ligadas, para comparar com o Mesen2 no seu modo mais fiel.

Uso: mesen_settings.py PASTA_HOME [PASTA_HOME...]
"""
import json
import sys

NES_ACCURACY = ["EnableOamDecay", "EnablePpuOamRowCorruption", "EnablePpuSpriteEvalBug",
                "EnablePpu2000ScrollGlitch", "EnablePpu2006ScrollGlitch",
                "RestrictPpuAccessOnFirstFrame", "EnableDmcSampleDuplicationGlitch"]

for home in sys.argv[1:]:
    path = home + "/.config/Mesen2/settings.json"
    s = json.load(open(path, encoding="utf-8-sig"))
    s["Nes"]["Port1"]["Type"] = "NesController"
    s["Nes"]["AutoConfigureInput"] = False
    for k in NES_ACCURACY:
        s["Nes"][k] = True
    s["Nes"]["DisableOamAddrBug"] = False
    s["Snes"]["Port1"]["Type"] = "SnesController"
    json.dump(s, open(path, "w", encoding="utf-8"), indent=2)
    print("ajustado:", path)
