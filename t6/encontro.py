#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Jade BR: como dois consoles se acham para jogar um Port juntos, só com o código de 6 letras de quem abriu.

Na mesma casa: quem procura pergunta para todo o Wi-Fi (UDP, porta 55436), e a sala responde.

De longe não há servidor nosso. Cada lado descobre por onde aparece na internet (STUN, o que as chamadas de vídeo
usam) e deixa isso num serviço público de recados (RECADOS), num assunto tirado do código e fechado com ele: quem
passa por lá vê letras sem sentido. Depois os dois falam ao mesmo tempo um com o outro, os roteadores entendem que é
conversa deles, e a linha do jogo vai direto de um console para o outro. Quando um dos roteadores dá uma porta nova
para cada destino (internet de celular, provedor que divide o endereço), as portas são achadas por sorteio (Sorte).

Quem visita diz "oi" com uma chave nova, assinada com o código; a sala responde com a dela, e as duas juntas dão a
chave da linha (segredo.py). O jogo em si é dos programas jadetela (a sala) e jadever (a visita).

    oi        b"JDT1H" chave(32) nome(1 + n) prova(16)
    resposta  b"JDT1A" chave(32) cabe(1) título(1 + n) nome(1 + n) prova(16)"""
import base64
import fcntl
import functools
import http.client
import json
import os
import random
import re
import secrets
import select
import socket
import ssl
import struct
import threading
import time
import urllib.parse

import segredo as K
from portao import Portao

PORTA_CASA = int(os.environ.get("JADE_TELA_CASA", "55436"))
RECADOS = [x for x in os.environ.get("JADE_TELA_RECADOS", "https://ntfy.sh").split(",") if x]
STUN = [x for x in os.environ.get("JADE_TELA_STUN", "stun.l.google.com:19302,stun.cloudflare.com:3478,stun1.l.google.com:19302").split(",") if x]
OI, RESP, FURO = b"JDT1H", b"JDT1A", b"JDT1P"
RENOVA, VALE = 600, 1300                    # a sala diz de novo que está aberta a cada tanto; calada por mais que isso, acabou
PERGUNTA, AQUI = b"JDQ1", b"JDR1"
COMUM = b"\0" * 16                          # "que salas há nesta casa?", sem código


chaves = functools.lru_cache(64)(K.Codigo)


def log(*a):
    print("%s encontro:" % time.strftime("%H:%M:%S"), *a, flush=True)


# ------------------------------------------------------------ os endereços deste console
def enderecos():
    """[(endereço, o de todos na mesma rede)] de cada rede IPv4 em que ele está."""
    k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    r = []
    for _, i in socket.if_nameindex():
        q = struct.pack("256s", i.encode()[:15])
        try:
            e = socket.inet_ntoa(fcntl.ioctl(k.fileno(), 0x8915, q)[20:24])
            try:
                t = socket.inet_ntoa(fcntl.ioctl(k.fileno(), 0x8919, q)[20:24])
            except OSError:
                t = "0.0.0.0"
        except OSError:
            continue
        if not e.startswith(("127.", "0.", "169.254.")):
            r.append((e, t))
    k.close()
    return r


def ipv6():
    """Os IPv6 de verdade (o que não passa por roteador nenhum disfarçado), os que ainda valem."""
    r = []
    try:
        with open("/proc/net/if_inet6") as f:
            for l in f:
                h, _, _, onde, marca, i = l.split()
                if onde == "00" and i != "lo" and not int(marca, 16) & 0x60 and h[0] in "23":      # nem velho nem em prova
                    r.append(socket.inet_ntop(socket.AF_INET6, bytes.fromhex(h)))
    except (OSError, ValueError):
        pass
    return r[:3]


def abre_udp(porta=0, familia=socket.AF_INET, sozinho=False):
    k = socket.socket(familia, socket.SOCK_DGRAM)
    k.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    if not sozinho:                         # a mesma porta depois é da linha do jogo, com o destino certo
        k.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
    if familia == socket.AF_INET6:
        k.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
    k.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    k.bind(("", porta))
    k.setblocking(False)
    return k


# ------------------------------------------------------------ STUN (RFC 5389): por onde este console aparece
def stun_pede():
    n = os.urandom(12)
    return n, struct.pack(">HHI", 1, 0, 0x2112A442) + n


def stun_le(b, n):
    """(endereço, porta) da resposta ao pedido `n`, ou None."""
    if len(b) < 20 or b[:2] != b"\x01\x01" or b[4:20] != b"\x21\x12\xa4\x42" + n:
        return None
    i, r = 20, None
    while i + 4 <= len(b):
        t, q = struct.unpack(">HH", b[i:i + 4])
        v = b[i + 4:i + 4 + q]
        if t in (1, 0x20) and q == 8 and v[1] == 1:
            p, e = struct.unpack(">HI", v[2:8])
            x = (socket.inet_ntoa(struct.pack(">I", e ^ 0x2112A442)), p ^ 0x2112) if t == 0x20 else (socket.inet_ntoa(struct.pack(">I", e)), p)
            r = x if t == 0x20 or not r else r
        i += 4 + (q + 3 & ~3)
    return r


def resolve(lista):
    r = []
    for x in lista:
        h, _, p = x.rpartition(":")
        try:
            r.append(socket.getaddrinfo(h, int(p), socket.AF_INET, socket.SOCK_DGRAM)[0][4])
        except (OSError, ValueError):
            pass
    return r


# ------------------------------------------------------------ os recados (ntfy: um assunto, umas linhas de texto)
class Recados:
    """Um serviço de recados pela web. Só passam por ele textos fechados com o código."""

    def __init__(self, base):
        self.u = urllib.parse.urlsplit(base)
        self.k = None

    def _liga(self, espera):
        h, s = self.u.hostname, self.u.scheme == "https"
        proxy = os.environ.get("https_proxy" if s else "http_proxy") or ""
        c = ssl.create_default_context(cafile=next((x for x in (os.environ.get("SSL_CERT_FILE"), "/mnt/SDCARD/ZyperOS/cacert.pem") if x and os.path.exists(x)), None)) if s else None
        if proxy:
            q = urllib.parse.urlsplit(proxy)
            k = http.client.HTTPSConnection(q.hostname, q.port, timeout=espera, context=c) if s else http.client.HTTPConnection(q.hostname, q.port, timeout=espera)
            k.set_tunnel(h, self.u.port or (443 if s else 80))
            return k
        return http.client.HTTPSConnection(h, self.u.port or 443, timeout=espera, context=c) if s else http.client.HTTPConnection(h, self.u.port or 80, timeout=espera)

    def poe(self, assunto, dados, guarda=True):
        t = base64.urlsafe_b64encode(dados).decode().rstrip("=")
        h = {"User-Agent": "JogarJunto/1", "Content-Type": "text/plain", "Firebase": "no"}
        if not guarda:
            h["Cache"] = "no"
        k = self._liga(8)
        try:
            k.request("POST", "/" + assunto, t.encode(), h)
            r = k.getresponse()
            r.read()
            return r.status == 200
        finally:
            k.close()

    @staticmethod
    def _dado(linha):
        try:
            m = json.loads(linha)
            t = m.get("message") if m.get("event") == "message" else None
            return (m.get("topic"), float(m.get("time") or 0), base64.urlsafe_b64decode(t + "=" * (-len(t) % 4))) if t else None
        except (ValueError, TypeError, AttributeError):
            return None

    def le(self, assuntos, desde="12h"):
        """O que há: [(assunto, hora do serviço, dados)], do mais velho para o mais novo, e a hora de lá."""
        k = self._liga(8)
        try:
            k.request("GET", "/%s/json?poll=1&since=%s" % (",".join(assuntos), desde), headers={"User-Agent": "JogarJunto/1"})
            r = k.getresponse()
            b = r.read(1 << 20)
            if r.status != 200:
                raise OSError("recados: %d" % r.status)
            try:
                from email.utils import parsedate_to_datetime
                la = parsedate_to_datetime(r.getheader("Date")).timestamp()
            except (TypeError, ValueError):
                la = time.time()
            return [x for x in map(self._dado, b.decode("utf-8", "replace").splitlines()) if x], la
        finally:
            k.close()

    def ouve(self, assunto, faz, para):
        """Fica na linha e chama faz(dados) a cada recado novo, até para() dar certo ou a linha cair."""
        k = self.k = self._liga(70)         # ele diz que está vivo a cada 45 s
        try:
            k.request("GET", "/%s/json" % assunto, headers={"User-Agent": "JogarJunto/1"})
            r = k.getresponse()
            if r.status != 200:
                raise OSError("recados: %d" % r.status)
            while not para():
                l = r.readline(8192)
                if not l:
                    return
                d = self._dado(l)
                if d:
                    faz(d[2])
        finally:
            self.k = None
            k.close()

    def larga(self):
        k = self.k
        if k and k.sock:
            try:
                k.sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass


# ------------------------------------------------------------ a conversa de chegada
def _txt(t):
    b = (t or "").encode()[:60]
    while True:
        try:
            b.decode()
            return bytes([len(b)]) + b
        except UnicodeDecodeError:
            b = b[:-1]


def _tira(b, i):
    n = b[i]
    return b[i + 1:i + 1 + n].decode("utf-8", "replace"), i + 1 + n


def limpo(t):
    return re.sub(r"[\x00-\x1f\"\\=]", "", t or "").strip()[:40]


def caminhos(ks, fora, aberta=None):
    """O que contar ao outro lado: por onde falar com este console (na mesma rede, o IPv6, o que a internet vê), e o
    que se sabe do roteador daqui (o endereço de fora, as portas vistas, e se ele muda de porta a cada destino)."""
    p = [[e, ks[4].getsockname()[1]] for e, _ in enderecos()]
    if 6 in ks:
        p += [[e, ks[6].getsockname()[1]] for e in ipv6()]
    vi = fora.vi()
    if aberta and vi:                       # a que o roteador abriu a pedido (portao.py)
        vi = [(vi[-1][0], aberta)] + [e for e in vi if e[1] != aberta]
    p += [list(e) for e in vi if list(e) not in p]
    return {"p": p[:12], "f": [vi[-1][0], [q for _, q in vi][-3:]] if vi else None, "d": int(fora.dificil() and not aberta)}


def soquetes():
    ks = {4: abre_udp()}
    try:
        if ipv6():
            ks[6] = abre_udp(0, socket.AF_INET6)
    except OSError:
        pass
    return ks


def manda(ks, b, para):
    k = ks.get(6 if ":" in para[0] else 4)
    try:
        if k:
            k.sendto(b, tuple(para[:2]))
    except OSError:                         # um caminho que não existe daqui: os outros falam
        pass


class Fora:
    """Pergunta por onde este console aparece, a mais de um: respostas diferentes contam como é o roteador."""

    def __init__(self, k):
        self.k, self.n, self.servs, self.agora, self.antes = k, {}, None, {}, {}

    def pede(self):
        if not self.servs:
            self.servs = resolve(STUN)
        if self.agora:
            self.antes, self.agora = self.agora, {}
        self.n = {}
        for s in self.servs:
            n, b = stun_pede()
            self.n[n] = s
            try:
                self.k.sendto(b, s)
            except OSError:
                pass

    def le(self, b):
        """True quando `b` era uma resposta, e guarda o que ela disse."""
        s = self.n.get(b[8:20])
        e = stun_le(b, b[8:20]) if s else None
        if e:
            self.agora[s] = e
        return bool(s)

    def vi(self):
        return list(dict.fromkeys((self.agora if len(self.agora) >= len(self.antes) else self.antes).values()))

    def dificil(self):
        v = self.vi()
        return len(v) > 1 and len({e for e, _ in v}) == 1


class Sorte:
    """Um roteador que dá uma porta nova para cada destino não tem uma porta para se contar ao outro lado. Então o
    console de trás dele fala por 200 portas, e o outro vai tentando as de lá ao acaso: em uns 10 segundos duas se
    encontram. `la` é o que o outro contou (caminhos)."""

    def __init__(self, k, la, eu_dificil, seg=20):
        self.k, self.ip, self.fim, self.ult, self.extra, self.fila = k, str(la["f"][0]), time.monotonic() + seg, 0.0, [], []
        self.portas = [int(q) for q in la["f"][1]]
        if eu_dificil:
            try:
                for _ in range(200):
                    self.extra.append(abre_udp())
            except OSError:
                pass
        else:
            # Antes as vizinhas das que ele mostrou: há quem dê em ordem, ou de um pedaço só para cada casa
            perto = list({q for p in self.portas for d in range(1, 400) for q in (p + d, p - d) if 1024 <= q < 65536})
            tudo = random.sample(range(1024, 65536), 2200)
            random.shuffle(perto)
            self.fila = [q for par in zip(perto + tudo[1400:], tudo) for q in par]

    @staticmethod
    def precisa(la, eu_dificil):
        return bool(la.get("f")) and bool(la.get("d")) != bool(eu_dificil)

    def passo(self, b):
        """Uma vez a cada volta de quem escuta."""
        agora = time.monotonic()
        if self.extra:
            if agora - self.ult < 1.5:
                return
            self.ult = agora
            for k in self.extra:
                for q in self.portas:
                    self._manda(k, b, q)
        elif agora - self.ult >= 0.04:
            self.ult = agora
            for q in self.fila[:6]:
                self._manda(self.k, b, q)
            del self.fila[:6]

    def _manda(self, k, b, porta):
        try:
            k.sendto(b, (self.ip, porta))
        except OSError:
            pass

    def acabou(self):
        return time.monotonic() > self.fim

    def fecha(self):
        for k in self.extra:
            k.close()
        self.extra, self.fila = [], []


# ------------------------------------------------------------ a sala
class Sala:
    """O lado de quem tem o jogo. entra(texto) recebe a linha para o jadetela; livres() diz quantos ainda cabem."""

    def __init__(self, codigo, titulo, nome, entra, livres, aviso=lambda e: None, internet=True):
        self.c = chaves(codigo)
        self.codigo, self.titulo, self.nome, self.entra, self.livres, self.aviso = codigo, limpo(titulo), limpo(nome), entra, livres, aviso
        self.ks = soquetes()
        self.fim = threading.Event()
        self.id = secrets.token_hex(4)
        self.fora = Fora(self.ks[4])
        self.furos = {}                     # endereço -> até quando falar com ele
        self.sortes = []
        self.portao, self.aberta = Portao(), None
        self.jafoi = {}                     # chave de quem disse oi -> a resposta, para não abrir duas linhas
        self.disse = set()                  # a quem já respondeu nos recados
        self.rec = [Recados(u) for u in RECADOS] if internet else []
        self.publicado = None
        self.fios = [threading.Thread(target=f, daemon=True) for f in [self.linha, self.casa] + ([self.internet] if self.rec else [])]
        for f in self.fios:
            f.start()

    def fecha(self):
        self.fim.set()
        for r in self.rec:
            r.larga()
        if self.publicado is not None:
            self._recado({"fim": 1})
        self.portao.fecha()
        for f in self.fios[:2]:
            f.join(1)
        for x in self.sortes:
            x.fecha()
        for k in self.ks.values():
            k.close()

    # quem chega
    def _oi(self, k0, b, de):
        if len(b) < 54:
            return
        k = b[5:37]
        try:
            nome, i = _tira(b, 37)
        except IndexError:
            return
        if b[i:] != self.c.assina(b"oi", b[:i]):
            return
        if k not in self.jafoi:
            cabe = self.livres(limpo(nome) or "Jade") > 0
            p = K.Par()
            r = RESP + p.publica + bytes([cabe]) + _txt(self.titulo) + _txt(self.nome)
            r += self.c.assina(b"resposta", b[:i], r)
            comum = p.com(k)
            if not comum:
                return
            self.jafoi[k] = r
            self.furos.pop(de[:2], None)
            self._resp(k0, r, de)
            if cabe:
                perto = "perto" if de[0] in [e for e, _ in enderecos()] or self._mesma_rede(de[0]) else "longe"
                self.entra("entra %s %s %d %d %s %s %s\n" % (perto, de[0], de[1], k0.getsockname()[1], self.c.linha(comum, k, p.publica).hex(), r.hex(), limpo(nome) or "Jade"))
                log("alguém entrou,", perto)
        else:
            self._resp(k0, self.jafoi[k], de)

    @staticmethod
    def _resp(k, b, de):
        try:
            k.sendto(b, de)
        except OSError:
            pass

    @staticmethod
    def _mesma_rede(e):
        return any("." in e and e.rsplit(".", 1)[0] == m.rsplit(".", 1)[0] for m, _ in enderecos())

    def linha(self):
        """A porta do jogo: os ois, as respostas do STUN e os furos no roteador."""
        ult = 0.0
        while not self.fim.is_set():
            furando = bool(self.furos)
            todos = list(self.ks.values()) + [k for x in self.sortes for k in x.extra]
            for k in select.select(todos, [], [], 0.03 if self.sortes else 0.1 if furando else 0.5)[0]:
                for _ in range(50):
                    try:
                        b, de = k.recvfrom(2048)
                    except OSError:
                        break
                    if b.startswith(OI):
                        self._oi(k, b, de)
                    elif k is self.ks[4]:
                        self.fora.le(b)
            for x in list(self.sortes):
                x.passo(FURO)
                if x.acabou():
                    self.sortes.remove(x)
                    x.fecha()
            agora = time.monotonic()
            if furando and agora - ult >= 0.1:
                ult = agora
                for e, ate in list(self.furos.items()):
                    if agora > ate:
                        self.furos.pop(e, None)
                    else:
                        manda(self.ks, FURO, e)

    # na mesma casa
    def casa(self):
        try:
            k = abre_udp(PORTA_CASA)
        except OSError as e:
            log("a porta da casa:", e)
            return
        info = json.dumps({"c": self.codigo, "j": self.titulo, "n": self.nome, "i": self.id}, ensure_ascii=False).encode()
        while not self.fim.is_set():
            if not select.select([k], [], [], 0.5)[0]:
                continue
            try:
                b, de = k.recvfrom(256)
            except OSError:
                continue
            if b[:4] == PERGUNTA and b[4:20] in (COMUM, self.c.casa) and self.livres() > 0:
                try:
                    k.sendto(AQUI + b[4:20] + struct.pack(">H", self.ks[4].getsockname()[1]) + info, de)
                except OSError:
                    pass
        k.close()

    # de longe
    def _recado(self, d, guarda=True):
        d.update(v=1, i=self.id)
        b = K.fecha(self.c.recado, json.dumps(d, ensure_ascii=False).encode())
        foi = False
        for r in self.rec:
            try:
                foi |= r.poe(self.c.sala, b, guarda)
            except (OSError, http.client.HTTPException) as e:
                log("recado não foi:", repr(e)[:120])
        return foi

    def _visita(self, dados):
        d = K.abre(self.c.recado, dados)
        try:
            d = json.loads(d) if d else None
            if not d or d.get("i") != self.id:
                return
            agora = time.monotonic()
            for e in d["p"][:16]:
                self.furos[(str(e[0]), int(e[1]))] = agora + 14
            quem, meu = str(d.get("q"))[:16], caminhos(self.ks, self.fora, self.aberta)
            if quem not in self.disse and len(self.sortes) < 2 and Sorte.precisa(d, meu["d"]):
                self.sortes.append(Sorte(self.ks[4], d, meu["d"]))
        except (ValueError, KeyError, TypeError, IndexError):
            return
        log("alguém está chegando de longe", "(portas por sorteio)" if self.sortes else "")
        if quem not in self.disse:
            self.disse.add(quem)
            threading.Thread(target=self._recado, args=(dict(meu, q=quem), False), daemon=True).start()

    def _portao(self):
        p = self.ks[4].getsockname()[1]
        if not self.portao.abre(p):
            return
        if self.fim.is_set():               # fechou enquanto o roteador pensava
            self.portao.fecha()
        elif not self.aberta:
            self.aberta = p
            log("o roteador abriu a porta")

    def internet(self):
        """Publica por onde se fala com esta sala, mantém o caminho vivo e escuta quem quer entrar."""
        self.aviso("ligando")
        pediu = disse = abre = 0.0
        ouvindo = {}
        falhou = 0
        while not self.fim.is_set():
            agora = time.monotonic()
            if agora > abre:                # o roteador empresta a porta por duas horas
                abre = agora + 5400
                threading.Thread(target=self._portao, daemon=True).start()
            # um pedido a cada 15 s também não deixa o roteador esquecer esta porta
            if not pediu or agora - pediu > (15 if self.fora.vi() else 3):
                pediu = agora
                self.fora.pede()
                self.fim.wait(0.5)
            meus = caminhos(self.ks, self.fora, self.aberta)
            if meus["f"] and (meus != self.publicado or agora - disse > RENOVA) and agora - disse > min(60, 4 * falhou):
                disse = agora
                if self._recado(dict(meus, j=self.titulo, n=self.nome)):
                    self.publicado, falhou = meus, 0
                    self.aviso("pronta")
                else:
                    falhou += 1
                    self.aviso("nada")
            elif not meus["f"]:
                falhou += 1
                if falhou > 3:
                    self.aviso("nada")
            for r in self.rec:
                if r not in ouvindo or not ouvindo[r].is_alive() and self.publicado is not None:
                    def fica(r=r):
                        try:
                            r.ouve(self.c.visita, self._visita, self.fim.is_set)
                        except (OSError, http.client.HTTPException) as e:
                            if not self.fim.is_set():
                                log("a escuta caiu:", repr(e)[:120])
                                self.fim.wait(4)
                    ouvindo[r] = threading.Thread(target=fica, daemon=True)
                    ouvindo[r].start()
            self.fim.wait(1)


# ------------------------------------------------------------ a visita
def na_casa(espera=0.8, codigo=None):
    """As salas de Ports nesta casa: [{c, j, n, i, end, porta}]. Com código, só a dele."""
    marca = chaves(codigo).casa if codigo else COMUM
    k = abre_udp()
    r = {}
    for e in {"255.255.255.255", *(t for _, t in enderecos() if not t.startswith("0."))} if not os.environ.get("JADE_TELA_REDE") else {os.environ["JADE_TELA_REDE"]}:
        try:
            k.sendto(PERGUNTA + marca, (e, PORTA_CASA))
        except OSError:
            pass
    fim = time.monotonic() + espera
    while time.monotonic() < fim and not (codigo and r):
        if not select.select([k], [], [], max(0, fim - time.monotonic()))[0]:
            break
        try:
            b, de = k.recvfrom(2048)
            if b[:20] != AQUI + marca:
                continue
            d = json.loads(b[22:])
            r[d["i"]] = {"c": str(d["c"])[:6], "j": limpo(d["j"]), "n": limpo(d["n"]), "i": str(d["i"]), "end": de[0], "porta": struct.unpack(">H", b[20:22])[0]}
        except (OSError, ValueError, KeyError, TypeError):
            continue
    k.close()
    return list(r.values())


def de_longe(codigos):
    """As salas abertas de quem tem estes códigos: {código: {j, n, i, p}}. OSError sem internet."""
    cs = {c: chaves(c) for c in codigos}
    por = {k.sala: c for c, k in cs.items()}
    r, erro = {}, None
    for u in RECADOS:
        try:
            ms, la = Recados(u).le(list(por))
        except (OSError, http.client.HTTPException) as e:
            erro = e
            continue
        for a, hora, b in ms:               # o último recado de cada um é o que vale
            c = por.get(a)
            d = K.abre(cs[c].recado, b) if c else None
            try:
                d = json.loads(d) if d else None
                if not d:
                    continue
                if "q" in d:
                    continue
                if d.get("fim") or la - hora > VALE:
                    if not d.get("fim") or r.get(c, d)["i"] == d["i"]:
                        r.pop(c, None)
                else:
                    r[c] = {"c": c, "j": limpo(d["j"]), "n": limpo(d["n"]), "i": str(d["i"]), "p": [(str(e[0]), int(e[1])) for e in d["p"][:16]], "f": d.get("f"), "d": d.get("d")}
            except (ValueError, KeyError, TypeError, IndexError):
                continue
    if erro and not r and len(RECADOS) == 1:
        raise OSError(str(erro))
    return r


def bate(codigo, nome, para, ks, espera, chama=None, parou=lambda: False, sorte=lambda: None):
    """Diz oi por todos os caminhos até a resposta: {ip, porta, minha, chave, titulo, quem, cabe} ou None."""
    c = chaves(codigo)
    p = K.Par()
    oi = OI + p.publica + _txt(limpo(nome))
    oi += c.assina(b"oi", oi)
    fim, ult = time.monotonic() + espera, 0.0
    while time.monotonic() < fim and not parou():
        agora = time.monotonic()
        if agora - ult >= 0.15:
            ult = agora
            for e in para:
                manda(ks, oi, e)
            if chama:
                chama()
        x = sorte()
        if x:
            x.passo(oi)
        for k in select.select(list(ks.values()) + (x.extra if x else []), [], [], 0.03)[0]:
            for _ in range(50):
                try:
                    b, de = k.recvfrom(2048)
                except OSError:
                    break
                if b.startswith(FURO):
                    if k not in ks.values():
                        k.sendto(oi, de)        # uma das portas do sorteio saiu: por aqui passa
                    elif de[:2] not in para:
                        para.append(de[:2])     # o roteador de lá mudou a porta: é por aqui que ele fala
                if not b.startswith(RESP) or len(b) < 56 or b[-16:] != c.assina(b"resposta", oi[:-16], b[:-16]):
                    continue
                comum = p.com(b[5:37])
                if not comum:
                    continue
                titulo, i = _tira(b, 38)
                return {"ip": de[0], "porta": de[1], "minha": k.getsockname()[1], "chave": c.linha(comum, p.publica, b[5:37]).hex(), "titulo": titulo, "quem": _tira(b, i)[0], "cabe": bool(b[37])}
    return None


MUDAS = {}                                  # sala que não respondeu -> até quando não insistir nela


def visita(codigo, nome, diz=lambda e, s: None, parou=lambda: False, casa=None, espera=16):
    """O caminho inteiro de quem digitou um código: acha a sala, abre a linha. dict do bate(), "nada" (não há sala
    aberta), "muda" (há, mas ninguém respondeu nela), "longe" (respondeu, e as duas redes não deixaram ligar um
    console no outro) ou OSError sem internet."""
    ks = soquetes()
    sorte = []
    try:
        s = casa or next(iter(na_casa(0.8, codigo)), None)
        if s:
            diz("achei", s)
            r = bate(codigo, nome, [(s["end"], s["porta"])], ks, 5, parou=parou)
            if r:
                return dict(r, perto=True)
        fora = Fora(ks[4])
        fio = threading.Thread(target=fora.pede, daemon=True)
        fio.start()
        s = de_longe([codigo]).get(codigo)
        if not s or MUDAS.get(s["i"], 0) > time.monotonic():
            return "nada"
        diz("achei", s)
        c = chaves(codigo)
        fio.join(3)
        fim = time.monotonic() + 2.5
        outra = time.monotonic() + 0.8
        while time.monotonic() < fim and len(fora.agora) < len(fora.servs or STUN) and not parou():
            if select.select([ks[4]], [], [], 0.1)[0]:
                try:
                    fora.le(ks[4].recvfrom(2048)[0])
                except OSError:
                    pass
            if time.monotonic() > outra:
                if len(fora.agora) > 1:
                    break
                outra += 0.8
                fora.pede()

        eu, para, viva, meus = secrets.token_hex(4), list(s["p"]), [], caminhos(ks, fora)

        def sorteia(la):
            if not sorte and Sorte.precisa(la, meus["d"]):
                try:
                    sorte.append(Sorte(ks[4], la, meus["d"], espera + 8))
                except (ValueError, TypeError, IndexError):
                    pass
        def chegou(b):                      # a sala viu o recado: está viva, e estes são os caminhos dela agora
            d = K.abre(c.recado, b)
            try:
                d = json.loads(d) if d else {}
                if d.get("q") == eu:
                    viva.append(1)
                    para.extend(e for e in [(str(e[0]), int(e[1])) for e in d["p"][:16]] if e not in para)
                    sorteia(d)
            except (ValueError, KeyError, TypeError, IndexError):
                pass
        rec = [Recados(u) for u in RECADOS]

        def escuta(r):
            try:
                r.ouve(c.sala, chegou, lambda: bool(viva))
            except (OSError, http.client.HTTPException):
                pass

        def recado():
            b = K.fecha(c.recado, json.dumps({"v": 1, "i": s["i"], "q": eu, **meus}).encode())
            for u in RECADOS:
                try:
                    Recados(u).poe(c.visita, b, guarda=False)
                except (OSError, http.client.HTTPException) as e:
                    log("recado não foi:", repr(e)[:120])
        t0, vezes = time.monotonic(), []

        def chama():                        # o recado de novo no meio do caminho: a escuta de lá pode ter caído
            if len(vezes) < 2 and time.monotonic() - t0 >= 7 * len(vezes):
                vezes.append(1)
                threading.Thread(target=recado, daemon=True).start()
        for r in rec:
            threading.Thread(target=escuta, args=(r,), daemon=True).start()
        diz("ligando", s)
        sorteia(s)
        try:
            r = bate(codigo, nome, para, ks, espera + (8 if sorte else 0), chama, parou, lambda: sorte[0] if sorte else None)
        finally:
            viva or viva.append(0)
            for x in rec:
                x.larga()
        if r:
            return dict(r, perto=Sala._mesma_rede(r["ip"]))
        if not viva[0]:                     # um console que apagou sem fechar a sala: logo ela sai da lista
            MUDAS[s["i"]] = time.monotonic() + 90
        return "longe" if viva[0] else "muda"
    finally:
        for x in sorte:
            x.fecha()
        for k in ks.values():
            k.close()
