#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Jade BR: pede ao roteador da casa que deixe passar a porta do jogo (UPnP, como os videogames fazem), e devolve o
favor no fim. Muitos têm isso ligado; o que não tem, não responde, e o jogo segue pelos outros caminhos."""
import http.client
import re
import socket
import struct
import time
import urllib.parse

SERVICOS = ("urn:schemas-upnp-org:service:WANIPConnection:2", "urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANPPPConnection:1")


def _saida():
    """O roteador, pela tabela de rotas."""
    try:
        with open("/proc/net/route") as f:
            for l in f.readlines()[1:]:
                c = l.split()
                if c[1] == "00000000" and int(c[3], 16) & 2:
                    return socket.inet_ntoa(struct.pack("<I", int(c[2], 16)))
    except (OSError, ValueError, IndexError):
        pass
    return None


def _procura(espera=1.5):
    """O endereço da descrição do roteador. Só dele: outro aparelho da casa não abre porta nenhuma."""
    casa = _saida()
    k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    k.settimeout(0.3)
    try:
        for st in ("urn:schemas-upnp-org:device:InternetGatewayDevice:1", "upnp:rootdevice"):
            for para in filter(None, ("239.255.255.250", casa)):
                try:
                    k.sendto(("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: %s\r\n\r\n" % st).encode(), (para, 1900))
                except OSError:
                    pass
        fim = time.monotonic() + espera
        while time.monotonic() < fim:
            try:
                b, de = k.recvfrom(2048)
            except OSError:
                continue
            m = re.search(rb"(?im)^location:\s*(http://\S+)", b)
            if m and (not casa or de[0] == casa) and urllib.parse.urlsplit(m[1].decode()).hostname == de[0]:
                return m[1].decode()
    except (OSError, ValueError):
        pass
    finally:
        k.close()
    return None


def _http(url, metodo="GET", corpo=None, h=None):
    u = urllib.parse.urlsplit(url)
    k = http.client.HTTPConnection(u.hostname, u.port or 80, timeout=3)
    try:
        k.request(metodo, u.path + ("?" + u.query if u.query else ""), corpo, h or {})
        r = k.getresponse()
        return r.status, r.read(1 << 18).decode("utf-8", "replace"), k.sock.getsockname()[0] if k.sock else None
    finally:
        k.close()


class Portao:
    def __init__(self):
        self.url = self.servico = self.porta = self.eu = None

    def _pede(self, acao, *campos):
        corpo = ('<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" s:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>'
                 '<u:%s xmlns:u="%s">%s</u:%s></s:Body></s:Envelope>' % (acao, self.servico, "".join("<%s>%s</%s>" % (a, b, a) for a, b in campos), acao))
        return _http(self.url, "POST", corpo.encode(), {"Content-Type": 'text/xml; charset="utf-8"', "SOAPAction": '"%s#%s"' % (self.servico, acao)})[0] == 200

    def abre(self, porta, segundos=7200):
        """True quando o roteador passou a mandar esta porta (UDP) para cá."""
        try:
            if not self.url:
                base = _procura()
                if not base:
                    return False
                _, x, _ = _http(base)
                k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                k.connect((urllib.parse.urlsplit(base).hostname, 1900))
                self.eu = k.getsockname()[0]
                k.close()
                for s in re.findall(r"(?s)<service>(.*?)</service>", x):
                    t, c = re.search(r"<serviceType>\s*(.*?)\s*<", s), re.search(r"<controlURL>\s*(.*?)\s*<", s)
                    if t and c and t[1] in SERVICOS:
                        raiz = re.search(r"<URLBase>\s*(http://.*?)\s*<", x)
                        u = urllib.parse.urljoin(raiz[1] if raiz else base, c[1])
                        if urllib.parse.urlsplit(u).hostname == urllib.parse.urlsplit(base).hostname:
                            self.url, self.servico = u, t[1]
                            break
                else:
                    return False
            for quanto in (segundos, 0):          # uns só sabem abrir sem prazo: o fecha() é quem devolve
                if self._pede("AddPortMapping", ("NewRemoteHost", ""), ("NewExternalPort", porta), ("NewProtocol", "UDP"), ("NewInternalPort", porta),
                              ("NewInternalClient", self.eu), ("NewEnabled", 1), ("NewPortMappingDescription", "Jogar Junto"), ("NewLeaseDuration", quanto)):
                    self.porta = porta
                    return True
        except (OSError, http.client.HTTPException, ValueError):
            pass
        return False

    def fecha(self):
        if self.porta:
            try:
                self._pede("DeletePortMapping", ("NewRemoteHost", ""), ("NewExternalPort", self.porta), ("NewProtocol", "UDP"))
            except (OSError, http.client.HTTPException):
                pass
            self.porta = None
