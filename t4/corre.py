#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""O outro lado de um teste a distancia: roda num computador da nuvem e faz o papel do segundo console.
corre.py sala CODIGO SEG    abre uma sala (imagem desenhada, um som baixinho) e conta os botoes que chegam
corre.py visita CODIGO SEG  entra na sala deste codigo quando ela abrir, joga (botoes marcados) e conta as imagens
Nenhum endereco e mostrado."""
import math
import mmap
import os
import re
import signal
import struct
import subprocess
import sys
import time

A = os.path.dirname(os.path.abspath(__file__))
PAPEL, COD, SEG = sys.argv[1], sys.argv[2], float(sys.argv[3])
P = "/tmp/jade-" + PAPEL
os.makedirs(P, exist_ok=True)
os.environ.update(JADE_TELA=A + "/x86/jadetela", JADE_VER=A + "/x86/jadever", JADE_TELA_PASTA=P, JADE_TELA_LOG=P + "/sala.log", JADE_TELA_IP="127.0.0.1",
                  JADE_TELA_CASA="55436" if PAPEL == "sala" else "55999", JADE_TELA_MAIS="--fonte sintetica --sem-pad --porta 8391 --som %s/som" % P)
sys.path.insert(0, A)
sys.dont_write_bytecode = True
import tela as T
import encontro as E

t0 = time.monotonic()


def diz(*a):
    print("[%s %5.1f]" % (PAPEL, time.monotonic() - t0), *a, flush=True)


def sem_ip(t):
    return re.sub(r"\d+\.\d+\.\d+\.\d+(:\d+)?|[0-9a-f]*:[0-9a-f:]{6,}", "(endereco)", t)


def rede():
    ks = E.soquetes()
    f = E.Fora(ks[4])
    f.pede()
    fim = time.monotonic() + 2
    while time.monotonic() < fim and len(f.agora) < 3:
        import select
        if select.select([ks[4]], [], [], 0.2)[0]:
            f.le(ks[4].recvfrom(2048)[0])
    diz("a rede daqui: %d respostas do STUN, %s, IPv6 %s" % (len(f.agora), "dificil" if f.dificil() else "comum", "sim" if 6 in ks else "nao"))
    for k in ks.values():
        k.close()


rede()
if PAPEL == "sala":
    T.abrir({"titulo": "Teste de longe", "caminho": "x", "gente": 2}, codigo=COD, nome="Nuvem")
    fim = time.monotonic() + SEG
    era = ""
    jogando = None
    while time.monotonic() < fim:
        e = T.estado() or {}
        r = "%s, %d dentro, jogando %s" % (e.get("rede"), e.get("gente", 0), e.get("jogando"))
        if r != era:
            era = r
            diz(r)
        if e.get("gente") and not jogando:
            time.sleep(5)
            os.kill(T._vivo(), signal.SIGUSR1)
            time.sleep(0.5)
            f = open(P + "/som", "r+b")
            m = mmap.mmap(f.fileno(), 0)
            struct.pack_into("<IIII", m, 4, 48000, 77, 1, 0)
            jogando, pos = time.monotonic(), 0
            notas = (262, 330, 392, 523, 392, 330)
        if jogando:
            quer = int((time.monotonic() - jogando) * 48000)
            while pos + 480 <= quer:
                b = bytearray()
                for i in range(480):
                    n = notas[(pos + i) // 24000 % 6]
                    q = (pos + i) % 24000
                    v = int(2600 * math.sin(2 * math.pi * n * (pos + i) / 48000) * math.exp(-q / 9000))
                    b += struct.pack("<hh", v, v)
                a = pos % 16384
                k = min(480, 16384 - a)
                m[64 + a * 4:64 + (a + k) * 4] = bytes(b[:k * 4])
                if k < 480:
                    m[64:64 + (480 - k) * 4] = bytes(b[k * 4:])
                pos += 480
                struct.pack_into("<I", m, 16, pos)
            time.sleep(0.005)
        else:
            time.sleep(0.1)
    T.fechar()
    time.sleep(1)
    l = open(P + "/sala.log").read().splitlines()
    for x in l:
        if not x.startswith("pad") and "http:" not in x:
            diz(sem_ip(x))
    pads = [x for x in l if x.startswith("pad 2")]
    diz("botoes que chegaram: %d mudancas; %s" % (len(pads), sorted({x.split()[2] for x in pads})[:14]))
else:
    fim = time.monotonic() + SEG
    c = None
    while time.monotonic() < fim and not c:
        t = time.monotonic()
        try:
            c = T.visitar(COD, "Nuvem", lambda e, s: diz(e, s["j"]))
        except T.Erro as e:
            diz("nao entrou:", e)
        except OSError as e:
            diz("sem recados:", sem_ip(repr(e)))
        if not c:
            time.sleep(4)
    if not c:
        diz("a sala nao abriu")
        sys.exit(0)
    diz("ENTROU em %.1f s" % (time.monotonic() - t))
    fifo = P + "/pad"
    if os.path.exists(fifo):
        os.unlink(fifo)
    os.mkfifo(fifo)
    v = subprocess.Popen(c[0], env=dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", JADEVER_PAD=fifo), stderr=open(P + "/ver.txt", "w"))
    pad = os.open(fifo, os.O_RDWR)
    X = {"cima": 0x220, "baixo": 0x221, "esquerda": 0x222, "direita": 0x223, "a": 0x131, "b": 0x130}

    def bota(nome, val):
        os.write(pad, struct.pack("llHHi", 0, 0, 1, X[nome], val) + struct.pack("llHHi", 0, 0, 0, 0, 0))
    # os menus do jogo sao de quem abriu a sala: os botoes daqui so depois de 72 s de imagens
    veio = 0
    while v.poll() is None and time.monotonic() - t0 < SEG + 240:
        n = [float(x) for x in re.findall(r"jadever: ([\d.]+) pictures", open(P + "/ver.txt").read())]
        if n and n[-1] > 5 and not veio:
            veio = time.monotonic()
            diz("as imagens comecaram")
        if veio and time.monotonic() - veio > 72:
            break
        time.sleep(0.3)
    diz("agora os botoes")
    ini = time.monotonic()
    # de 10 em 10 segundos: esquerda 1,6 s, direita 2,4 s, tres pulos, parado
    while v.poll() is None and time.monotonic() - t0 < SEG + 240:
        q = time.monotonic()
        for nome, seg in (("esquerda", 1.6), ("direita", 2.4)):
            bota(nome, 1)
            time.sleep(seg)
            bota(nome, 0)
        for _ in range(3):
            bota("b", 1)
            time.sleep(0.2)
            bota("b", 0)
            time.sleep(0.6)
        while v.poll() is None and time.monotonic() - q < 10:
            time.sleep(0.05)
    diz("o visor saiu com %s depois de %.0f s" % (v.returncode, time.monotonic() - ini))
    if v.poll() is None:
        v.terminate()
    for x in open(P + "/ver.txt"):
        diz(sem_ip(x.strip()))
