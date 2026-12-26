#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Jade BR: as chaves dos Ports a dois entre dois consoles, com a libcrypto que o sistema já tem (sem outra biblioteca).

Do código de 6 letras saem o assunto dos recados, que não diz o código a ninguém, e as chaves que só quem tem o
código sabe. A chave da linha do jogo é outra, nova a cada encontro (X25519), e o código só prova quem é quem."""
import ctypes
import ctypes.util
import hashlib
import hmac
import os

for _n in ("libcrypto.so.3", ctypes.util.find_library("crypto"), "libcrypto.so"):
    try:
        C = ctypes.CDLL(_n) if _n else None
        if C:
            break
    except OSError:
        C = None
if C is None:
    raise ImportError("libcrypto")
P, I, Z, S = ctypes.c_void_p, ctypes.c_int, ctypes.c_size_t, ctypes.c_char_p
for _f, _r, _a in (("EVP_CIPHER_CTX_new", P, []), ("EVP_CIPHER_CTX_free", None, [P]), ("EVP_chacha20_poly1305", P, []),
                   ("EVP_EncryptInit_ex", I, [P, P, P, S, S]), ("EVP_EncryptUpdate", I, [P, P, P, S, I]), ("EVP_EncryptFinal_ex", I, [P, P, P]),
                   ("EVP_DecryptInit_ex", I, [P, P, P, S, S]), ("EVP_DecryptUpdate", I, [P, P, P, S, I]), ("EVP_DecryptFinal_ex", I, [P, P, P]),
                   ("EVP_CIPHER_CTX_ctrl", I, [P, I, I, P]), ("EVP_PKEY_new_raw_private_key", P, [I, P, S, Z]), ("EVP_PKEY_new_raw_public_key", P, [I, P, S, Z]),
                   ("EVP_PKEY_get_raw_public_key", I, [P, P, P]), ("EVP_PKEY_CTX_new", P, [P, P]), ("EVP_PKEY_derive_init", I, [P]),
                   ("EVP_PKEY_derive_set_peer", I, [P, P]), ("EVP_PKEY_derive", I, [P, P, P]), ("EVP_PKEY_free", None, [P]), ("EVP_PKEY_CTX_free", None, [P])):
    _g = getattr(C, _f)
    _g.restype, _g.argtypes = _r, _a
X25519 = 1034
PEGA, POE = 0x10, 0x11                  # EVP_CTRL_AEAD_GET_TAG, SET_TAG


def fecha(chave, dados):
    """O selo: 12 bytes de número, o texto cifrado, 16 de prova."""
    n = os.urandom(12)
    c = C.EVP_CIPHER_CTX_new()
    b = ctypes.create_string_buffer(len(dados) + 16)
    t, k = ctypes.create_string_buffer(16), ctypes.c_int()
    try:
        if C.EVP_EncryptInit_ex(c, C.EVP_chacha20_poly1305(), None, chave, n) != 1 or C.EVP_EncryptUpdate(c, b, ctypes.byref(k), dados, len(dados)) != 1:
            raise OSError("libcrypto")
        q = k.value
        C.EVP_EncryptFinal_ex(c, ctypes.byref(b, q), ctypes.byref(k))
        C.EVP_CIPHER_CTX_ctrl(c, PEGA, 16, t)
        return n + b.raw[:q + k.value] + t.raw
    finally:
        C.EVP_CIPHER_CTX_free(c)


def abre(chave, dados):
    """O que estava no selo, ou None quando não foi feito com esta chave."""
    if len(dados) < 28:
        return None
    n, x, t = dados[:12], dados[12:-16], dados[-16:]
    c = C.EVP_CIPHER_CTX_new()
    b, k = ctypes.create_string_buffer(len(x) + 16), ctypes.c_int()
    try:
        if C.EVP_DecryptInit_ex(c, C.EVP_chacha20_poly1305(), None, chave, n) != 1 or C.EVP_DecryptUpdate(c, b, ctypes.byref(k), x, len(x)) != 1:
            return None
        q = k.value
        C.EVP_CIPHER_CTX_ctrl(c, POE, 16, ctypes.create_string_buffer(t, 16))
        return b.raw[:q] if C.EVP_DecryptFinal_ex(c, ctypes.byref(b, q), ctypes.byref(k)) == 1 else None
    finally:
        C.EVP_CIPHER_CTX_free(c)


class Par:
    """Um par de chaves para um encontro só."""

    def __init__(self, segredo=None):
        self.k = C.EVP_PKEY_new_raw_private_key(X25519, None, segredo or os.urandom(32), 32)
        b, n = ctypes.create_string_buffer(32), Z(32)
        if not self.k or C.EVP_PKEY_get_raw_public_key(self.k, b, ctypes.byref(n)) != 1:
            raise OSError("libcrypto")
        self.publica = b.raw

    def com(self, deles):
        """O segredo dos dois, ou None para uma chave que não presta."""
        o = C.EVP_PKEY_new_raw_public_key(X25519, None, deles, 32) if len(deles) == 32 else None
        if not o:
            return None
        c = C.EVP_PKEY_CTX_new(self.k, None)
        b, n = ctypes.create_string_buffer(32), Z(32)
        try:
            certo = C.EVP_PKEY_derive_init(c) == 1 and C.EVP_PKEY_derive_set_peer(c, o) == 1 and C.EVP_PKEY_derive(c, b, ctypes.byref(n)) == 1
            return b.raw if certo and any(b.raw) else None
        finally:
            C.EVP_PKEY_CTX_free(c)
            C.EVP_PKEY_free(o)

    def __del__(self):
        if getattr(self, "k", None):
            C.EVP_PKEY_free(self.k)
            self.k = None


class Codigo:
    """O que sai das 6 letras: caro de calcular de propósito, para não ser adivinhado aos milhões."""

    def __init__(self, codigo):
        k = hashlib.pbkdf2_hmac("sha256", codigo.encode(), b"jade-ports-1", 60000, 104)
        self.sala, self.visita = "jd" + k[:12].hex(), "jd" + k[12:24].hex()     # os dois assuntos dos recados
        self.casa = k[24:40]                                                    # como a sala se conhece no Wi-Fi da casa
        self.recado, self.prova = k[40:72], k[72:104]

    def assina(self, *partes):
        return hmac.new(self.prova, b"".join(len(p).to_bytes(4, "little") + p for p in partes), "sha256").digest()[:16]

    def linha(self, comum, dele, meu):
        """A chave da linha do jogo: a pública de quem visita primeiro, nos dois lados."""
        return hashlib.sha256(b"jade-tela-1" + comum + dele + meu + self.prova).digest()


if __name__ == "__main__":
    # a chave do Bob, RFC 7748, 6.1
    a, b = Par(), Par(bytes.fromhex("5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb"))
    assert b.publica.hex() == "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f"
    assert a.com(b.publica) == b.com(a.publica) and Par().com(b.publica) != a.com(b.publica) and a.com(bytes(32)) is None
    k = os.urandom(32)
    x = fecha(k, b"oi")
    assert abre(k, x) == b"oi" and abre(os.urandom(32), x) is None and abre(k, x[:-1] + bytes([x[-1] ^ 1])) is None and abre(k, fecha(k, b"")) == b""
    print("segredo: certo")
