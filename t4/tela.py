#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Jade BR: Jogar Junto nos Ports. Um Port não sabe jogar pela rede: o jogo roda num console só, e quem joga junto
vê a tela dele e segura mais um controle dele (o programa jadetela, src/jadetela). Quem entra não precisa ter o jogo:
é um celular na mesma casa, pela câmera, ou outro console com a Jade, na casa ou longe, com o código de 6 letras.

- ports(): os Ports do cartão, com os de 2 ou mais jogadores na mesma tela na frente;
- abrir(port, codigo, nome): liga o jadetela e devolve a sala: o endereço para a câmera do celular (o QR) e o PIN;
- estado(): quantos já entraram, os nomes, e se já dá para achar a sala de longe ("rede"); fechar(): desliga;
- qr(texto): o desenho do QR, linha por linha;
- abertas(codigos): as salas de Ports desta casa e as destes amigos; visitar(codigo, nome): entra numa delas.

O jogo começa depois, pelo sistema (/tmp/jade-jogar.txt), e o launch.sh avisa o jadetela quando ele começa e acaba.
Entre um e outro fica o `tela.py sala`: é ele quem liga o jadetela, recebe os outros consoles (encontro.py) e passa
para ele os que chegam. Acaba com ele."""
import fcntl
import json
import os
import re
import secrets
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

RAIZ = os.environ.get("JADE_CARTAO", "/mnt/SDCARD")
RAIZ2 = os.environ.get("JADE_CARTAO2", "/mnt/SDCARD2")
PROG = os.environ.get("JADE_TELA", "/usr/lib/zyperos/jadetela")
VER = os.environ.get("JADE_VER", "/usr/lib/zyperos/jadever")
AQUI = os.path.dirname(os.path.abspath(__file__))
PASTA = os.environ.get("JADE_TELA_PASTA", "/tmp")
LOG = os.environ.get("JADE_TELA_LOG", os.path.join(RAIZ, ".userdata/rg35xxsp/logs/jadetela.log"))

# Os Ports que se sabe que têm 2 ou mais jogadores na mesma tela, e quantos (até 4 aqui)
DOIS = [(re.compile(x, re.I), n) for x, n in (
    (r"sonic mania|sonic (the hedgehog )?[23]\b|sonic 3", 2), (r"cuphead", 2), (r"tenkaichi|budokai", 2), (r"horizon chase", 4), (r"cosmic invasion", 4),
    (r"rita.?s rewind|power rangers", 4), (r"mortal kombat|street fighter|tekken|king of fighters|guilty gear|blazblue|skullgirls|killer instinct|injustice", 2),
    (r"rayman (origins|legends)", 4), (r"sonic.*(racing|transformed|all.?stars)|mario kart|crash team|team sonic", 4), (r"street chaves|chaves", 2),
    (r"mario galaxy", 2), (r"shredder|tmnt|teenage mutant|tartarugas", 4), (r"simpsons", 4), (r"streets of rage|double dragon|final fight|battletoads|golden axe|river city|castle crashers", 2),
    (r"super smash|smash bros|brawlhalla|towerfall|nidhogg|gang beasts|stick fight", 4), (r"contra|metal slug|blazing chrome|broforce|huntdown|gunstar", 2),
    (r"overcooked|moving out|unravel|it takes two|lego |portal 2|borderlands|gears", 2), (r"new super mario|mario (bros|world|party)|kirby|donkey kong|snipperclips", 4),
    (r"bomberman|worms|puyo|tetris|puzzle bobble|bust.?a.?move|windjammers|fifa|pes |nba|rocket league|supertuxkart|super tux", 4),
    (r"shovel knight|enter the gungeon|binding of isaac|children of morta|spelunky|salt and sanctuary|guacamelee|full metal furies", 2))]
# O que fica na pasta dos Ports e não é jogo
NAO = re.compile(r"^(portmaster|instalar|install |loja|jade |jogar junto|oldbits|old bits|update|atualiza|teste|wi.?fi)|^(3ds|run|power|setup|config|install)\.sh$", re.I)


class Erro(Exception):
    """O motivo, do jeito que a tela mostra."""


def jogadores(nome):
    """Quantos jogam na mesma tela, pelo que se sabe do jogo; 0 quando não se sabe."""
    return next((n for r, n in DOIS if r.search(nome)), 0)


def ports():
    r, vistos = [], set()
    for d in (os.path.join(RAIZ, "Roms/Ports"), os.path.join(RAIZ, "Roms/PORTS"), os.path.join(RAIZ2, "Roms/Ports"), os.path.join(RAIZ2, "ports"), os.path.join(RAIZ2, "roms/ports")):
        try:
            ns = sorted(os.listdir(d), key=str.lower)
        except OSError:
            continue
        for n in ns:
            c = os.path.join(d, n)
            if not n.lower().endswith(".sh") or n.startswith(".") or NAO.search(n) or n.lower() in vistos or not os.path.isfile(c):
                continue
            vistos.add(n.lower())
            t = re.sub(r"\s+", " ", n[:-3].replace("_", " ")).strip()
            r.append({"caminho": c, "titulo": t, "selo": "Ports", "nucleo": "", "pasta": "Ports", "port": True, "gente": jogadores(t)})
    r.sort(key=lambda j: (not j["gente"], j["titulo"].lower()))
    return r


def meu_ip():
    """O endereço do console no Wi-Fi (ou no ponto de acesso dele), ou None."""
    if os.environ.get("JADE_TELA_IP"):
        return os.environ["JADE_TELA_IP"]
    k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    achei = []
    for _, i in socket.if_nameindex():
        try:
            e = socket.inet_ntoa(fcntl.ioctl(k.fileno(), 0x8915, struct.pack("256s", i.encode()[:15]))[20:24])     # SIOCGIFADDR
        except OSError:
            continue
        if not e.startswith(("127.", "0.", "169.254.")):
            achei.append((not i.startswith("wl"), i, e))
    k.close()
    return min(achei)[2] if achei else None


def _le(nome):
    try:
        with open(os.path.join(PASTA, nome), encoding="utf-8") as f:
            return f.read()
    except OSError:
        return ""


def _vivo():
    """O pid do jadetela que está ligado, ou 0."""
    try:
        p = int(_le("jade-tela.pid") or 0)
        with open("/proc/%d/comm" % p) as f:
            return p if p and f.read().startswith("jadetela") else 0
    except (OSError, ValueError):
        return 0


def fechar():
    p = _vivo()
    if p:
        try:
            os.kill(p, signal.SIGTERM)
        except OSError:
            return
        for _ in range(20):
            if not _vivo():
                return
            time.sleep(0.05)


def abrir(port, gente=0, codigo=None, nome="", internet=True):
    """Liga a sala deste Port. Devolve {ip, porta, pin, url}. Com o código, outro console também entra."""
    ip = meu_ip()
    if not ip:
        raise Erro("Ligue o Wi-Fi do console")
    if not os.access(PROG, os.X_OK):
        raise Erro("Esta versão da Jade ainda não tem isso")
    fechar()
    pin = "%04d" % secrets.randbelow(10000)
    n = max(2, min(4, gente or port.get("gente") or 2))
    os.makedirs(os.path.dirname(LOG), exist_ok=True)
    try:
        os.unlink(os.path.join(PASTA, "jade-tela-rede"))
    except OSError:
        pass
    cmd = [PROG, "--raiz", os.path.join(AQUI, "pagina"), "--ip", ip, "--pin", pin, "--titulo", port["titulo"], "--jogadores", str(n), "--pai", str(os.getpid()),
           "--pasta", PASTA] + os.environ.get("JADE_TELA_MAIS", "").split()
    if codigo:
        cmd = [sys.executable, "-B", os.path.abspath(__file__), "sala", json.dumps({"cmd": cmd, "codigo": codigo, "nome": nome, "titulo": port["titulo"], "gente": n, "internet": internet})]
    with open(LOG, "w") as l:                        # uma sessão própria: a loja fecha e ele fica para o jogo
        subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=l, stderr=l, start_new_session=True, close_fds=True)
    for _ in range(40):
        e = estado()
        if e and _vivo():
            porta = e["porta"]
            return {"ip": ip, "porta": porta, "pin": pin, "gente": n, "url": "http://%s%s/#%s" % (ip, "" if porta == 80 else ":%d" % porta, pin)}
        time.sleep(0.05)
    raise Erro("A sala não abriu. Tente de novo")


def estado():
    try:
        e = json.loads(_le("jade-tela-estado"))
    except ValueError:
        return None
    e["rede"] = _le("jade-tela-rede").strip()        # "" (só na casa), "ligando", "pronta" ou "nada"
    return e


def sala(o):
    """O que fica ligado enquanto a sala existe: o jadetela é filho dele, e quem chega entra por aqui."""
    import encontro as E
    p = subprocess.Popen(o["cmd"] + ["--convida"], stdin=subprocess.PIPE)
    tranca = threading.Lock()

    def entra(linha):
        with tranca:
            try:
                p.stdin.write(linha.encode())
                p.stdin.flush()
            except OSError:
                pass

    def livres(nome=""):
        e = estado() or {}
        # quem caiu e volta com o mesmo nome fica com o lugar que era seu
        return o["gente"] - 1 - e.get("gente", 0) + (nome in (e.get("quem") or []) if nome else 0)

    def rede(e):
        with open(os.path.join(PASTA, "jade-tela-rede.novo"), "w") as f:
            f.write(e)
        os.replace(os.path.join(PASTA, "jade-tela-rede.novo"), os.path.join(PASTA, "jade-tela-rede"))
    s = None
    try:
        s = E.Sala(o["codigo"], o["titulo"], o["nome"], entra, livres, rede, o["internet"])
    except Exception as e:                           # sem isso ainda há a sala do celular
        print("sala: sem outros consoles:", repr(e), flush=True)
    signal.signal(signal.SIGTERM, lambda *_: p.terminate())
    p.wait()
    try:
        os.unlink(os.path.join(PASTA, "jade-tela-rede"))
    except OSError:
        pass
    if s:
        s.fecha()


# ------------------------------------------------------------ do outro lado: entrar na sala de alguém
def abertas(codigos=()):
    """As salas de Ports que dá para entrar: as desta casa e as abertas destes códigos."""
    import encontro as E
    r = {s["c"]: dict(s, perto=True) for s in E.na_casa()}
    try:
        for c, s in (E.de_longe(codigos) if codigos else {}).items():
            r.setdefault(c, dict(s, perto=False))
    except OSError:
        pass
    return [s for s in r.values() if s["j"]]


def visitar(codigo, nome, diz=lambda e, s: None, parou=lambda: False, casa=None, fonte="", fundo=""):
    """Entra na sala deste código. Devolve (comando, ambiente) do jadever para quem chamou virar ele, None quando não
    há sala nenhuma, ou levanta Erro com o motivo."""
    import encontro as E
    if not os.access(VER, os.X_OK):
        raise Erro("Esta versão da Jade ainda não tem isso")
    r = E.visita(codigo, nome, diz, parou, casa)
    if r == "nada" or parou():
        return None
    if r == "muda":
        raise Erro("A sala não respondeu. Confira se ela ainda está aberta do outro lado")
    if r == "longe":
        raise Erro("As duas redes não deixaram ligar um console no outro. Costuma dar certo com um dos dois na internet do celular")
    if not r["cabe"]:
        raise Erro("A sala já está cheia")
    arq = os.path.join(PASTA, "jade-ver.txt")
    try:
        os.unlink(arq)
    except OSError:
        pass
    with os.fdopen(os.open(arq, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), "w", encoding="utf-8") as f:
        for k, v in (("ip", r["ip"]), ("porta", r["porta"]), ("minha", r["minha"]), ("chave", r["chave"]), ("titulo", r["titulo"]),
                     ("quem", "Na casa de " + r["quem"] if r["quem"] else ""), ("fonte", fonte), ("fundo", fundo)):
            f.write("%s=%s\n" % (k, v))
    return [VER, arq], {}


def qr(texto):
    """As linhas do QR, '1' escuro, sem a margem."""
    r = subprocess.run([PROG, "--qr", texto], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=5)
    return r.stdout.decode().split()


if __name__ == "__main__":
    if sys.argv[1:2] == ["ports"]:
        json.dump(ports(), sys.stdout, ensure_ascii=False, indent=1)
        print()
    elif sys.argv[1:2] == ["fechar"]:
        fechar()
    elif sys.argv[1:2] == ["sala"]:
        sala(json.loads(sys.argv[2]))
    else:
        print("tela.py ports | fechar | sala {...}", file=sys.stderr)
        sys.exit(2)
