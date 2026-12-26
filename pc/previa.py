#!/usr/bin/env python3
# Previa animada de um jogo que nao tem video livre: a caixa, a tela de titulo e fotos de verdade do jogo, em movimento.
# previa.py PASTA_DAS_FOTOS SAIDA [chave ...]       fotos: chave-b1.png (caixa), chave-t1.png (titulo), chave-s1.png, s2… (jogo)
# Feito so com o Pillow e o ffmpeg: 854x480, 24 quadros por segundo, uns 20 segundos.
import concurrent.futures as cf
import glob
import math
import os
import subprocess
import sys
from PIL import Image, ImageDraw, ImageFilter

W, H, FPS = 854, 480, 24
SUAVE = lambda x: max(0.0, min(1.0, x)) ** 2 * (3 - 2 * max(0.0, min(1.0, x)))


def limpa(im):
    """Tira as faixas pretas de cima e de baixo (jogos em tela larga) e a borda."""
    im = im.convert("RGB")
    g = im.convert("L").resize((64, im.height), Image.BOX)
    p = g.tobytes()
    medias = [max(p[y * 64:(y + 1) * 64]) for y in range(im.height)]
    a = 0
    while a < im.height // 4 and medias[a] < 14:
        a += 1
    b = im.height
    while b > im.height * 3 // 4 and medias[b - 1] < 14:
        b -= 1
    return im.crop((0, a, im.width, b)) if a > 4 or b < im.height - 4 else im


def enche(im, f=1.0):
    """A foto grande o bastante para encher a tela com folga para o movimento."""
    e = max(W * 1.12 * f / im.width, H * 1.12 * f / im.height)
    return im.resize((round(im.width * e), round(im.height * e)), Image.LANCZOS)


def olha(im, cx, cy, zoom):
    """Um pedaco da foto, com o centro (0 a 1) e o zoom, sem tremer: a conta e feita com fracao de pixel."""
    larg, alt = W / zoom, H / zoom
    if larg > im.width:
        larg, alt = im.width, im.width * H / W
    if alt > im.height:
        larg, alt = im.height * W / H, im.height
    x = (im.width - larg) * cx
    y = (im.height - alt) * cy
    return im.transform((W, H), Image.AFFINE, (larg / W, 0, x, 0, alt / H, y), Image.BICUBIC)


def cartao(im, raio=16):
    """Caixa ou tela com cantos redondos e sombra."""
    m = Image.new("L", (im.width * 2, im.height * 2), 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, m.width - 1, m.height - 1), raio * 2, fill=255)
    m = m.resize(im.size, Image.LANCZOS)
    b = 26
    r = Image.new("RGBA", (im.width + 2 * b, im.height + 2 * b), (0, 0, 0, 0))
    s = Image.new("L", r.size, 0)
    s.paste(m.point(lambda v: v * 150 // 255), (b, b + 8))
    r.putalpha(s.filter(ImageFilter.GaussianBlur(11)))
    r.paste(im.convert("RGB"), (b, b), m)
    a = r.getchannel("A")
    a.paste(255, (b, b), m)
    r.putalpha(a)
    return r


def poe(fundo, im, cx, cy, esc=1.0, giro=0.0):
    """Poe o cartao com o centro em (cx, cy), escala e um leve giro, sem tremer."""
    c, s = math.cos(math.radians(giro)) / esc, math.sin(math.radians(giro)) / esc
    x0, y0 = im.width / 2, im.height / 2
    t = im.transform((W, H), Image.AFFINE, (c, s, x0 - c * cx - s * cy, -s, c, y0 + s * cx - c * cy), Image.BICUBIC)
    fundo.paste(t, (0, 0), t)


def faz(pasta, saida, k):
    le = lambda q: [limpa(Image.open(f)) if q != "b" else Image.open(f).convert("RGB") for f in sorted(glob.glob("%s/%s-%s*.png" % (pasta, k, q)))]
    caixa, titulos, fotos = le("b")[0], le("t"), le("s")
    # a caixa e a tela de titulo sobre a primeira foto, desfocada
    base = enche(fotos[0], 1.08).filter(ImageFilter.GaussianBlur(16))
    base = Image.blend(base, Image.new("RGB", base.size, (6, 26, 20)), 0.42)
    ac = 356
    cx1 = cartao(caixa.resize((round(caixa.width * ac / caixa.height), ac), Image.LANCZOS), 9)
    t = titulos[0]
    lt = 440
    tit = cartao(t.resize((lt, round(lt * t.height / t.width)), Image.LANCZOS), 14)
    grandes = [enche(f) for f in fotos]
    # com uma foto so, ela aparece em dois enquadramentos diferentes
    vistas = [(g, ((0.18, 0.42), (0.82, 0.58), 1.0, 1.10) if i % 2 == 0 else ((0.80, 0.30), (0.24, 0.66), 1.12, 1.0)) for i, g in enumerate(grandes)]
    if len(vistas) == 1:
        vistas.append((grandes[0], ((0.62, 0.62), (0.36, 0.34), 1.55, 1.30)))
        vistas.append((grandes[0], ((0.30, 0.50), (0.60, 0.50), 1.02, 1.16)))
    elif len(vistas) == 2:
        vistas.append((grandes[0], ((0.70, 0.60), (0.35, 0.40), 1.48, 1.28)))
    ABRE, CADA, FECHA, TROCA = 5.4, 4.2, 3.4, 0.55
    total = ABRE + CADA * len(vistas) + FECHA

    def abertura(s, d):
        q = olha(base, 0.5 + 0.10 * math.sin(s * 0.5), 0.5, 1.0 + 0.02 * s)
        e = SUAVE(s / 0.9)
        poe(q, cx1, 232 - 130 * (1 - e), 236 + 3 * math.sin(s * 1.3), 0.94 + 0.06 * e, -3.2 + 2.0 * e + 0.5 * math.sin(s * 0.9))
        e = SUAVE((s - 0.35) / 0.9)
        poe(q, tit, 594 + 150 * (1 - e), 240 - 3 * math.sin(s * 1.1), (0.92 + 0.08 * e) * (1 + 0.008 * s), 0.8 * (1 - e))
        return q

    def vista(i):
        g, (a, b, z0, z1) = vistas[i]
        def f(s, d):
            u = s / d
            return olha(g, a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u, z0 + (z1 - z0) * u)
        return f

    def fim(s, d):
        q = olha(base, 0.5, 0.5, 1.12 - 0.02 * s)
        poe(q, cx1, W / 2, 238, 1.0 + 0.05 * SUAVE(s / d), 1.4 * math.sin(s * 1.1))
        return q
    cenas = [(0.0, ABRE, abertura)] + [(ABRE + CADA * i, CADA, vista(i)) for i in range(len(vistas))] + [(total - FECHA, FECHA, fim)]
    arq = os.path.join(saida, k + ".mp4")
    p = subprocess.Popen(["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % (W, H), "-r", str(FPS), "-i", "-",
                          "-c:v", "libx264", "-profile:v", "main", "-preset", "medium", "-crf", "21", "-pix_fmt", "yuv420p", "-movflags", "+faststart", arq + ".tmp.mp4"], stdin=subprocess.PIPE)
    n = round(total * FPS)
    for f in range(n):
        s = f / FPS
        i = max(j for j, c in enumerate(cenas) if s >= c[0])
        ini, d, faz_q = cenas[i]
        q = faz_q(s - ini, d + TROCA)
        if i and s - ini < TROCA:                   # a cena de antes some dentro da nova
            a, da, antes = cenas[i - 1]
            q = Image.blend(antes(s - a, da + TROCA), q, SUAVE((s - ini) / TROCA))
        if s < 0.4 or total - s < 0.5:
            q = Image.blend(Image.new("RGB", (W, H)), q, SUAVE(min(s / 0.4, (total - s) / 0.5)))
        p.stdin.write(q.tobytes())
    p.stdin.close()
    if p.wait() == 0:
        os.replace(arq + ".tmp.mp4", arq)
        return "%s: %.0f s, %.1f MB" % (k, total, os.path.getsize(arq) / 1e6)
    return k + ": ERRO"


if __name__ == "__main__":
    pasta, saida = sys.argv[1:3]
    ks = sys.argv[3:] or sorted({os.path.basename(f).rsplit("-", 1)[0] for f in glob.glob(pasta + "/*-b1.png")})
    os.makedirs(saida, exist_ok=True)
    with cf.ProcessPoolExecutor(int(os.environ.get("VEZES") or max(1, min(6, (os.cpu_count() or 4) - 2)))) as ex:
        for r in ex.map(faz, [pasta] * len(ks), [saida] * len(ks), ks):
            print(r, flush=True)
