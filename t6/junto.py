#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Jade BR: Jogar Junto. Jogar retrô com alguém longe (ou na mesma casa) sem servidor nosso: as salas são as do
RetroArch (a lista pública do libretro e o servidor de passagem deles em São Paulo), e o que esta parte faz é
deixar isso num botão só:

- criar(): abre uma sala de um jogo do cartão, só para quem tem o código de quem abriu (6 letras, o mesmo sempre,
  como o código de amigo dos portáteis), aberta a todos, ou só para o Wi-Fi da casa;
- entrar com o código: a sala é achada na lista pela etiqueta do nome (feita do código, sem mostrar o código), a
  senha também sai do código, e o jogo é o mesmo do cartão, achado pelo conteúdo (CRC) ou pelo nome;
- salas(): as abertas, com as dos jogos que há no cartão na frente;
- vizinhos(): as da mesma casa, pelo Wi-Fi, sem internet.

Aqui não há tela: quem desenha é a loja (classe Junto). Nada fica ligado depois do jogo."""
import fcntl
import hashlib
import json
import os
import re
import secrets
import socket
import struct
import sys
import time
import urllib.request
import zipfile
import zlib

RAIZ = os.environ.get("JADE_CARTAO", "/mnt/SDCARD")
RAIZ2 = os.environ.get("JADE_CARTAO2", "/mnt/SDCARD2")
SALAS = os.environ.get("JADE_SALAS", "http://lobby.libretro.com/")
RA = os.path.join(RAIZ, "ZyperOS/retroarch")
CFG = os.environ.get("JADE_JUNTO_CFG", "/tmp/jade-junto.cfg")
CRCS = os.path.join(RAIZ, "Jade/junto-crc.json")
PORTA = 55435
LETRAS = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"        # sem I, O, 0 e 1, que se confundem

# Os núcleos que jogam online direito: guardam e voltam o estado inteiro e cabem no processador do console.
# arquivo -> (o nome com que o RetroArch anuncia, o selo na tela)
NUCLEOS = {
    "fceumm": ("FCEUmm", "NES"), "snes9x2010": ("Snes9x 2010", "SNES"), "snes9x": ("Snes9x", "SNES"),
    "genesis_plus_gx": ("Genesis Plus GX", ""), "picodrive": ("PicoDrive", ""), "fbneo": ("FinalBurn Neo", "Arcade"),
    "mednafen_pce_fast": ("Beetle PCE Fast", "PC Engine"), "stella2014": ("Stella 2014", "Atari 2600"), "prosystem": ("ProSystem", "Atari 7800"),
}
# outro núcleo do cartão que abre os mesmos jogos (quase todo mundo no PC usa o Snes9x)
TAMBEM = {"snes9x2010": ["snes9x"]}
SELOS = {"master system": "Master System", "mastersystem": "Master System", "genesis": "Mega Drive", "megadrive": "Mega Drive", "game gear": "Game Gear",
         "gamegear": "Game Gear", "sg-1000": "SG-1000", "sg1000": "SG-1000", "32x": "32X", "sega32x": "32X", "neo geo": "Neo Geo", "neogeo": "Neo Geo"}
SEM = {"game gear", "gamegear", "sega cd", "segacd", "megacd"}     # um jogador só na tela, ou CD que não cabe online
EXT = {".nes", ".fds", ".unf", ".unif", ".sfc", ".smc", ".md", ".gen", ".bin", ".smd", ".sms", ".sg", ".32x", ".pce", ".sgx", ".a26", ".a78", ".zip", ".7z"}


class Erro(Exception):
    """O motivo, do jeito que a tela mostra."""


# ------------------------------------------------------------ os jogos do cartão
def nucleos_das_pastas():
    """pasta (minúscula) -> núcleo, do cores.txt do RetroArch.sh: a mesma escolha do sistema."""
    r = {}
    try:
        with open(os.path.join(RA, "cores.txt"), encoding="utf-8") as f:
            for l in f:
                if "|" in l:
                    p, n = l.rstrip("\n").split("|", 1)
                    r.setdefault(p.lower(), n)
    except OSError:
        pass
    return r


def titulo(nome):
    """O nome do arquivo sem as marcas entre parênteses, com o artigo no lugar."""
    t = re.sub(r"\s*[\(\[][^\)\]]*[\)\]]", "", os.path.splitext(nome)[0]).replace("_", " ").strip(" -")
    t = re.sub(r"^(.*?), (The|A|An|O|Os|As)\b(.*)$", r"\2 \1\3", t)
    return re.sub(r"\s+", " ", t) or os.path.splitext(nome)[0]


def tem_nucleo(n):
    return os.path.exists(os.path.join(RAIZ, "ZyperOS/cores", n + "_libretro.so"))


def jogos():
    """Os jogos que dá para jogar online, dos dois cartões: [{caminho, titulo, nucleo, selo, pasta}]."""
    pastas = nucleos_das_pastas()
    r = []
    vistos = set()
    for raiz in (RAIZ, RAIZ2):
        roms = os.path.join(raiz, "Roms")
        try:
            ps = sorted(os.listdir(roms))
        except OSError:
            continue
        for p in ps:
            n = pastas.get(p.lower())
            if n not in NUCLEOS or p.lower() in SEM or not tem_nucleo(n):
                continue
            fila = [(os.path.join(roms, p), 0)]
            while fila:
                d, fundo = fila.pop()
                try:
                    es = sorted(os.scandir(d), key=lambda e: e.name.lower())
                except OSError:
                    continue
                for e in es:
                    if e.name.startswith("."):
                        continue
                    if e.is_dir():
                        if fundo < 2 and e.name.lower() not in ("images", "videos", "media", "manuals"):
                            fila.append((e.path, fundo + 1))
                        continue
                    ext = os.path.splitext(e.name)[1].lower()
                    if ext not in EXT or (n == "fbneo" and e.name.lower() in ("neogeo.zip", "pgm.zip", "qsound.zip")):
                        continue
                    chave = (n, e.name.lower())
                    if chave in vistos:
                        continue
                    vistos.add(chave)
                    r.append({"caminho": e.path, "titulo": titulo(e.name), "nucleo": n, "pasta": p,
                              "selo": SELOS.get(p.lower()) or NUCLEOS[n][1] or p})
    r.sort(key=lambda j: (j["titulo"].lower(), j["selo"]))
    return r


def crc(caminho, guarda={}):
    """O CRC do conteúdo como o RetroArch conta: o do arquivo de dentro, num .zip. Guardado no cartão."""
    if not guarda:
        guarda["_"] = 1
        try:
            with open(CRCS, encoding="utf-8") as f:
                guarda.update(json.load(f))
        except (OSError, ValueError):
            pass
    try:
        st = os.stat(caminho)
        k = "%s|%d|%d" % (caminho, st.st_size, int(st.st_mtime))
        if k in guarda:
            return guarda[k]
        c = 0
        if caminho.lower().endswith(".zip"):
            with zipfile.ZipFile(caminho) as z:
                i = [x for x in z.infolist() if not x.is_dir()]
            c = i[0].CRC if i else 0
        else:
            with open(caminho, "rb") as f:
                while True:
                    b = f.read(1 << 20)
                    if not b:
                        break
                    c = zlib.crc32(b, c)
        guarda[k] = c & 0xFFFFFFFF
        return guarda[k]
    except (OSError, zipfile.BadZipFile):
        return 0


def crc_guarda():
    g = {k: v for k, v in crc.__defaults__[0].items() if k != "_"}
    try:
        os.makedirs(os.path.dirname(CRCS), exist_ok=True)
        with open(CRCS + ".tmp", "w", encoding="utf-8") as f:
            json.dump(g, f)
        os.replace(CRCS + ".tmp", CRCS)
    except OSError:
        pass


def _limpo(t):
    return re.sub(r"[^a-z0-9]+", "", titulo(t).lower())


def meu_jogo(sala, js):
    """O jogo do cartão que é o desta sala, ou None: pelo conteúdo primeiro, depois pelo nome do arquivo."""
    ns = [n for n, (nome, _) in NUCLEOS.items() if nome.lower() == sala["nucleo"].lower()]
    if not ns:
        return None
    cs = [j for j in js if any(n == j["nucleo"] or n in TAMBEM.get(j["nucleo"], []) for n in ns)]
    n = next((n for n in ns if tem_nucleo(n)), None)
    if n is None:
        return None
    nome = sala["jogo"].lower()
    exato = [j for j in cs if os.path.splitext(os.path.basename(j["caminho"]))[0].lower() == nome]
    parecido = [j for j in cs if j not in exato and _limpo(os.path.basename(j["caminho"])) == _limpo(sala["jogo"] + ".x")]
    if sala["crc"] and n != "fbneo":
        for j in exato + parecido + [j for j in cs if j not in exato and j not in parecido]:
            if crc(j["caminho"]) == sala["crc"]:
                return dict(j, nucleo=n)
        return None
    # no arcade o nome do arquivo é o jogo; sem CRC anunciado, o nome é o que há
    return dict(exato[0], nucleo=n) if exato else None


# ------------------------------------------------------------ o código
def codigo_novo():
    return "".join(secrets.choice(LETRAS) for _ in range(6))


def codigo_certo(c):
    # I, O, 0 e 1 não existem num código: quem digitou um deles se enganou, e a tela avisa
    c = re.sub(r"[^A-Z0-9]", "", (c or "").upper())
    return c if len(c) == 6 and all(x in LETRAS for x in c) else None


def codigo_bonito(c):
    return c[:3] + " " + c[3:]


def etiqueta(c):
    return "#" + hashlib.sha256(b"jade-sala:" + c.encode()).hexdigest()[:4].upper()


def senha(c):
    return hashlib.sha256(b"jade-senha:" + c.encode()).hexdigest()[:16]


def nome_na_sala(nome, c=None):
    """O nome que os outros veem (31 letras no RetroArch), com a etiqueta quando a sala tem código."""
    n = re.sub(r"[\"\\\n\r#]", "", nome or "").strip() or "Jade"
    e = " " + etiqueta(c) if c else ""
    while len((n + e).encode()) > 31:
        n = n[:-1]
    return n + e


# ------------------------------------------------------------ as salas
def _pega(caminho, espera=8):
    q = urllib.request.Request(SALAS + caminho, headers={"User-Agent": "JogarJunto/1"})
    with urllib.request.urlopen(q, timeout=espera) as r:
        return r.read(4 << 20)


def salas():
    """As salas abertas agora no mundo. Sem internet: Erro."""
    try:
        d = json.loads(_pega("list").decode("utf-8", "replace"))
    except (OSError, ValueError):
        raise Erro("sem internet")
    r = []
    for x in d if isinstance(d, list) else []:
        f = x.get("fields") if isinstance(x, dict) else None
        if not isinstance(f, dict):
            continue
        try:
            passagem = int(f.get("host_method") or 0) == 3
            s = {"nome": str(f.get("username") or "")[:40], "jogo": str(f.get("game_name") or ""), "nucleo": str(f.get("core_name") or ""),
                 "versao": str(f.get("core_version") or ""), "pais": str(f.get("country") or "").lower()[:2], "crc": int(str(f.get("game_crc") or "0"), 16),
                 "tranca": bool(f.get("has_password")), "gente": max(1, int(f.get("player_count") or 1)), "casa": False,
                 "end": str((f.get("mitm_ip") if passagem else f.get("ip")) or ""), "porta": int((f.get("mitm_port") if passagem else f.get("port")) or PORTA),
                 "sessao": str(f.get("mitm_session") or "") if passagem else "", "da": bool(f.get("connectable", True)) or passagem}
        except (TypeError, ValueError):
            continue
        # o que vai para a linha de comando do RetroArch só passa se tiver a cara certa
        if not re.fullmatch(r"[A-Za-z0-9.:\-]{3,255}", s["end"]) or not 0 < s["porta"] < 65536 or not re.fullmatch(r"[A-Za-z0-9+/=]{0,64}", s["sessao"]):
            continue
        if passagem and not s["sessao"]:
            continue
        if (f.get("subsystem_name") or "N/A") != "N/A" or not s["jogo"] or s["jogo"] == "N/A":
            continue
        r.append(s)
    return r


def _todos(k):
    """Para onde perguntar "quem está aí?": o endereço de todos de cada rede em que o console está (o Wi-Fi,
    o ponto de acesso dele), e o geral. Só o geral não basta: sem internet não há caminho para ele."""
    if os.environ.get("JADE_JUNTO_REDE"):
        return [os.environ["JADE_JUNTO_REDE"]]
    r = ["255.255.255.255"]
    for _, i in socket.if_nameindex():               # do próprio kernel: /sys pode ser de outra rede
        try:
            b = fcntl.ioctl(k.fileno(), 0x8919, struct.pack("256s", i.encode()[:15]))           # SIOCGIFBRDADDR
        except OSError:
            continue                                 # sem endereço
        e = socket.inet_ntoa(b[20:24])
        if e not in r and not e.startswith(("0.", "127.")):
            r.append(e)
    return r


def vizinhos(espera=1.2):
    """As salas da mesma casa: a pergunta do próprio RetroArch (RANQ) para todo o Wi-Fi, e quem responde."""
    r = {}
    k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    k.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    k.settimeout(0.2)
    for para in _todos(k):
        try:
            k.sendto(b"RANQ", (para, PORTA))
        except OSError:                              # uma rede que não aceita: as outras perguntam
            pass
    fim = time.monotonic() + espera
    txt = lambda b: b.split(b"\0", 1)[0].decode("utf-8", "replace")
    while time.monotonic() < fim:
        try:
            b, quem = k.recvfrom(2048)
        except OSError:
            continue
        if len(b) < 688 or b[:4] != b"RANS":
            continue
        c, p, tr = struct.unpack(">IiI", b[4:16])
        r[quem[0]] = {"nome": txt(b[16:48]), "jogo": txt(b[176:432]), "nucleo": txt(b[80:112]), "versao": txt(b[112:144]), "pais": "", "crc": c,
                      "tranca": bool(tr & 1), "gente": 1, "casa": True, "end": quem[0], "porta": p if 0 < p < 65536 else PORTA, "sessao": "", "da": True}
    k.close()
    return list(r.values())


def _tem_saida(k):
    """Nos testes: há algum endereço que não é o do próprio console?"""
    try:
        k.connect(("192.168.255.254", 9))            # não manda nada: só pergunta por onde sairia
        return not k.getsockname()[0].startswith("127.")
    except OSError:
        return False


def rede():
    """'internet' (a lista das salas responde), 'casa' (há Wi-Fi, sem internet) ou 'nada'."""
    try:
        _pega("list", 6)
        return "internet"
    except OSError:
        pass
    k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    casa = len(_todos(k)) > 1 or "JADE_JUNTO_REDE" in os.environ and _tem_saida(k)
    k.close()
    return "casa" if casa else "nada"


def achar(c):
    """A sala deste código, ou None: na casa e na lista do mundo."""
    e = etiqueta(c)
    todas = vizinhos(0.8)
    try:
        todas += salas()
    except Erro:
        if not todas:
            raise
    return next((s for s in todas if s["nome"].endswith(e)), None)


# ------------------------------------------------------------ o RetroArch
def _comando(jogo, nome, c, extra, cfg):
    linhas = ['netplay_nickname = "%s"' % nome_na_sala(nome, c if "--host" in extra else None), 'netplay_password = "%s"' % (senha(c) if c else ""),
              'netplay_spectate_password = "%s"' % (senha(c) if c else ""), 'netplay_start_as_spectator = "false"', 'netplay_allow_slaves = "false"',
              'netplay_check_frames = "300"',
              # um pouco de espera no botão no lugar de refazer quadros: o que o processador do console aguenta
              'netplay_input_latency_frames_min = "2"', 'netplay_input_latency_frames_range = "3"', 'netplay_nat_traversal = "false"',
              'netplay_allow_pausing = "false"', 'savestate_auto_load = "false"', 'run_ahead_enabled = "false"',
              # nada disto fica nos ajustes do RetroArch da pessoa
              'config_save_on_exit = "false"'] + cfg
    with open(CFG, "w", encoding="utf-8") as f:
        f.write("\n".join(linhas) + "\n")
    return ["/bin/sh", os.path.join(RA, "RetroArch.sh"), jogo["caminho"], "--appendconfig=" + CFG] + extra, {"JADE_RA_CORE": jogo["nucleo"]}


def criar(jogo, nome, c=None, internet=True):
    """(comando, ambiente) de abrir a sala deste jogo: pela internet, com o servidor de passagem de São Paulo (nenhum
    roteador precisa de ajuste), ou só na casa, direto."""
    rel = os.environ.get("JADE_JUNTO_PASSAGEM", "saopaulo")
    p = ['netplay_mitm_server = "custom"', 'netplay_custom_mitm_server = "%s"' % rel] if ":" in rel else ['netplay_mitm_server = "%s"' % rel]
    return _comando(jogo, nome, c, ["--host"], ['netplay_public_announce = "%s"' % ("true" if internet else "false"),
                                                'netplay_use_mitm_server = "%s"' % ("true" if internet else "false")] + p)


def entrar(jogo, sala, nome, c=None):
    return _comando(jogo, nome, c, ["--connect=" + sala["end"], "--port=%d" % sala["porta"]] + (["--mitm-session=" + sala["sessao"]] if sala["sessao"] else []),
                    ['netplay_use_mitm_server = "false"'])


if __name__ == "__main__":
    a = sys.argv[1:]
    if a[:1] == ["jogos"]:
        json.dump(jogos(), sys.stdout, ensure_ascii=False, indent=1)
    elif a[:1] == ["salas"]:
        json.dump(vizinhos() + salas(), sys.stdout, ensure_ascii=False, indent=1)
    elif a[:1] == ["achar"] and len(a) == 2:
        json.dump(achar(codigo_certo(a[1])), sys.stdout, ensure_ascii=False, indent=1)
    else:
        print("junto.py jogos | salas | achar CODIGO", file=sys.stderr)
        sys.exit(2)
    print()
