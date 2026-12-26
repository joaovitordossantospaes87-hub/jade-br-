#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Jade BR: o cartão de quem joga, para os amigos: o nome, o avatar e os últimos jogos.

Só quem tem o código de 6 letras da pessoa lê: ele vai fechado com uma chave tirada do código, para o mesmo serviço
público de recados das salas (encontro.py), num assunto que não diz o código a ninguém, e lá some sozinho em 12 horas.
E só sai do console de quem disse que sim: "cartao" na conta da loja (conta.json) é "tudo", "avatar" (sem os jogos) ou
"nao"; sem resposta, nada sai.

  cartao.py manda    o que o cofre faz depois de cada jogo (cofre.py guardar)"""
import hashlib
import hmac
import json
import os
import re
import sqlite3
import sys
import time

AQUI = os.path.dirname(os.path.abspath(__file__))
if AQUI not in sys.path:
    sys.path.insert(0, AQUI)
import encontro as E
import junto as J
import segredo as K

CONTA = os.environ.get("JADE_CONTA", "/mnt/SDCARD/Jade/loja/conta.json")
AVATAR = os.environ.get("JADE_AVATAR_TXT", "/mnt/SDCARD/Jade/avatar.txt")
JOGOS = os.environ.get("JADE_BIBLIOTECA", "/mnt/SDCARD/.userdata/shared/.zyperos/library.db")
MANDADO = os.environ.get("JADE_CARTAO_MANDADO", "/tmp/jade-cartao.json")
RENOVA = 6 * 3600          # o serviço guarda 12 horas: o mesmo cartão volta para lá na metade disso
MINIMO = 30                # menos que isso é um jogo que só abriu e fechou


def conta():
    try:
        with open(CONTA, encoding="utf-8") as f:
            c = json.load(f)
        return c if isinstance(c, dict) else {}
    except (OSError, ValueError):
        return {}


def _chave(codigo):
    """O assunto e a chave do cartão: outros que os das salas, tirados do mesmo código."""
    b = hmac.new(E.chaves(codigo).prova, b"jade-cartao-1", hashlib.sha512).digest()
    return "jd" + b[:12].hex(), b[32:64]


def ultimos(n=5):
    """Os últimos jogos, o mais novo na frente: [[título, sistema, quando acabou]]."""
    try:
        b = sqlite3.connect("file:%s?mode=ro" % JOGOS, uri=True, timeout=2)
    except sqlite3.Error:
        return []
    try:
        r, vistos = [], set()
        linhas = [(int(p[1]), p[3], v) for p, v in ((k.split(".", 3), v) for k, v in
                  b.execute("SELECT key, value FROM settings WHERE key LIKE 'sess.%' ORDER BY rowid DESC LIMIT 400")) if len(p) == 4 and p[1].isdigit()]
        for comeco, jogo, v in sorted(linhas, reverse=True):
            seg = v.split("\t")[0]
            if "\t" not in jogo or jogo in vistos or not seg.isdigit() or int(seg) < MINIMO:
                continue
            vistos.add(jogo)
            tag, arq = jogo.split("\t", 1)
            nome = ""
            for t in ("user_titles", "games"):
                try:
                    q = b.execute("SELECT title FROM %s WHERE file=? AND title<>'' LIMIT 1" % t, (arq,)).fetchone()
                except sqlite3.Error:
                    q = None
                if q:
                    nome = q[0]
                    break
            r.append([(E.limpo(nome) or E.limpo(J.titulo(os.path.basename(arq))))[:40], tag[:12], comeco + int(seg)])
            if len(r) == n:
                break
        return r
    except (sqlite3.Error, ValueError):
        return []
    finally:
        b.close()


def meu(c):
    """O que vai no cartão desta conta."""
    try:
        with open(AVATAR, encoding="utf-8") as f:
            a = [int(x) for x in f.readline().split()][:32]
    except (OSError, ValueError):
        a = []
    d = {"n": E.limpo(c.get("usuario"))[:20], "a": a}
    if c.get("cartao") == "tudo":
        d["g"] = ultimos()
    return d


def _poe(codigo, d):
    assunto, chave = _chave(codigo)
    b = K.fecha(chave, json.dumps(d, ensure_ascii=False, separators=(",", ":")).encode())
    foi = False
    for u in E.RECADOS:
        try:
            foi = E.Recados(u).poe(assunto, b) or foi
        except (OSError, E.http.client.HTTPException):
            pass
    return foi


def manda(c=None):
    """Deixa o cartão no serviço, se a pessoa quer e se ele mudou ou o de lá está para sumir. True: foi."""
    c = c if c is not None else conta()
    if c.get("cartao") not in ("tudo", "avatar") or not J.codigo_certo(c.get("codigo")):
        return False
    d = meu(c)
    marca = hashlib.sha256(json.dumps([c["codigo"], d], ensure_ascii=False).encode()).hexdigest()
    try:
        with open(MANDADO, encoding="utf-8") as f:
            v = json.load(f)
        if v["m"] == marca and 0 <= time.time() - v["t"] < RENOVA:
            return False
    except (OSError, ValueError, KeyError, TypeError):
        pass
    if not _poe(c["codigo"], d):
        return False
    try:
        with open(MANDADO, "w", encoding="utf-8") as f:
            json.dump({"m": marca, "t": time.time()}, f)
    except OSError:
        pass
    return True


def tira(codigo):
    """A pessoa não quer mais: um cartão vazio toma o lugar do que estava lá."""
    try:
        os.unlink(MANDADO)
    except OSError:
        pass
    return _poe(codigo, {"fim": 1})


def _certo(d):
    """O cartão de outra pessoa, só com o que se espera dele: ele veio de fora."""
    if not isinstance(d, dict):
        return None
    if d.get("fim"):
        return {}
    a = [x for x in d.get("a") or [] if type(x) is int and 0 <= x < 1000][:32] if isinstance(d.get("a"), list) else []
    g = []
    for x in d.get("g") if isinstance(d.get("g"), list) else []:
        if isinstance(x, list) and len(x) == 3 and isinstance(x[0], str) and isinstance(x[1], str) and type(x[2]) is int and E.limpo(x[0]):
            g.append([E.limpo(x[0])[:40], re.sub(r"[^A-Za-z0-9]", "", x[1])[:12], x[2]])
    return {"n": E.limpo(d.get("n") if isinstance(d.get("n"), str) else "")[:20], "a": a, "g": g[:5]}


def le(codigos):
    """Os cartões que há: {código: {n, a, g, t}}, t a hora em que veio; {} para quem o tirou. OSError sem internet."""
    por, r, erro = {}, {}, None
    for c in codigos:
        assunto, chave = _chave(c)
        por[assunto] = (c, chave)
    if not por:
        return r
    for u in E.RECADOS:
        try:
            ms, _ = E.Recados(u).le(list(por))
        except (OSError, E.http.client.HTTPException) as e:
            erro = e
            continue
        for a, hora, b in ms:                   # do mais velho para o mais novo: o último é o que vale
            if a not in por or len(b) > 3000:
                continue
            c, chave = por[a]
            x = K.abre(chave, b)
            try:
                d = _certo(json.loads(x)) if x else None
            except ValueError:
                d = None
            if d is not None and hora >= r.get(c, {}).get("t", 0):
                r[c] = dict(d, t=hora)
    if erro and not r and len(E.RECADOS) == 1:
        raise OSError(str(erro))
    return r


if __name__ == "__main__":
    if sys.argv[1:] == ["manda"]:
        print("cartao: foi" if manda() else "cartao: nada a mandar")
    else:
        print(__doc__)
