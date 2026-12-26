#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Teste no console: entra na sala deste codigo e vira o visor (jadever), como o Jogar Junto faz. vai.py CODIGO"""
import os
import sys
import time

P = "/tmp/tv"
os.makedirs(P, exist_ok=True)
os.environ.update(JADE_TELA_PASTA=P, JADE_VER="/tmp/t/jadever", JADE_TELA_CASA="55998")
sys.path.insert(0, "/tmp/t")
sys.dont_write_bytecode = True
sys.stdout = sys.stderr = open(P + "/vai.txt", "w", buffering=1)
import tela as T

t0 = time.monotonic()
for vez in range(12):
    try:
        c = T.visitar(sys.argv[1], "Console", lambda e, s: print("%5.1f %s %s" % (time.monotonic() - t0, e, s["j"])),
                      fonte="/mnt/SDCARD/ZyperOS/title.ttf", fundo="/usr/share/jade/loja/base/temas/jade-fundo.jpg")
    except (T.Erro, OSError) as e:
        print("%5.1f nao entrou: %r" % (time.monotonic() - t0, e))
        c = None
    if c:
        print("%5.1f ENTROU" % (time.monotonic() - t0))
        f = os.open(P + "/ver.txt", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o644)
        os.dup2(f, 2)
        os.execv(c[0][0], c[0])
    time.sleep(3)
print("desisti")
