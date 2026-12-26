#!/usr/bin/env python3
# No PC do dono: 1) monta as previas dos jogos sem video e poe na loja; 2) olha (so le) os Ports de 3DS do HD.
import concurrent.futures as cf, glob, json, os, re, shutil, struct, subprocess, sys, time, urllib.parse, urllib.request
AQUI = os.path.dirname(os.path.abspath(__file__)); RAIZ = r"H:\Backup do Console"; OUT = os.path.join(RAIZ, "_loja"); LOJA = r"C:\portatil\loja"
t0 = time.time(); diz = lambda *a: print("[%3.0f s]" % (time.time() - t0), *a, flush=True)
P, G = "Sony_-_PlayStation_2", "Nintendo_-_GameCube"; E5 = " (Europe) (En,Fr,De,Es,It)"; J = " (USA) (En,Ja,Fr,De,Es,It)"
FOTOS = {"black": [(P, "Black (USA)", "bts")], "crashwoc": [(G, "Crash Bandicoot - The Wrath of Cortex (USA)", "bts")], "gh2": [(P, "Guitar Hero II (USA)", "bts")],
         "mksm": [(P, "Mortal Kombat - Shaolin Monks (USA)", "bts")],
         "re4": [(P, "Resident Evil 4 (USA)", "bts"), (G, "Resident Evil 4 (USA) (Disc 1)", "ts"), (G, "Resident Evil 4" + E5 + " (Disc 1)", "s")],
         "riders": [(P, "Sonic Riders" + J, "bts"), (G, "Sonic Riders" + J, "ts")],
         "sunshine": [(G, "Super Mario Sunshine (USA)", "bts"), (G, "Super Mario Sunshine (Japan)", "s"), (G, "Super Mario Sunshine" + E5, "s")],
         "thug": [(P, "Tony Hawk's Underground (USA)", "bts"), (G, "Tony Hawk's Underground (USA)", "ts")],
         "usm": [(P, "Ultimate Spider-Man (USA)", "bts"), (G, "Ultimate Spider-Man (USA)", "ts"), (G, "Ultimate Spider-Man (Europe)", "s")],
         "ww": [(G, "Legend of Zelda, The - The Wind Waker (USA)", "bts"), (G, "Legend of Zelda, The - The Wind Waker" + E5, "s")]}
NOME = {"black": "black", "crashwoc": "crash-bandicoot-wrath-of-cortex", "gh2": "guitar-hero-ii", "mksm": "mortal-kombat-shaolin-monks", "re4": "resident-evil-4-pt-br", "riders": "sonic-riders",
        "sunshine": "super-mario-sunshine", "thug": "tony-hawk-s-underground", "usm": "ultimate-spider-man", "ww": "legend-of-zelda-wind-waker"}
TIPO = {"b": "Named_Boxarts", "t": "Named_Titles", "s": "Named_Snaps"}


def previas():
    ft = os.path.join(AQUI, "fotos"); sai = os.path.join(AQUI, "saida"); vd = os.path.join(OUT, "internet", "videos")
    for d in (ft, sai, vd): os.makedirs(d, exist_ok=True)
    pede = []
    for k, fontes in FOTOS.items():
        n = {}
        for repo, nome, tipos in fontes:
            for t in tipos:
                n[t] = n.get(t, 0) + 1
                pede.append(("https://raw.githubusercontent.com/libretro-thumbnails/%s/master/%s/%s.png" % (repo, TIPO[t], urllib.parse.quote(nome)), os.path.join(ft, "%s-%s%d.png" % (k, t, n[t]))))
    def baixa(p):
        if not os.path.exists(p[1]):
            with urllib.request.urlopen(p[0], timeout=40) as r: d = r.read()
            open(p[1], "wb").write(d)
        return 1
    with cf.ThreadPoolExecutor(10) as ex: diz(sum(ex.map(baixa, pede)), "fotos baixadas")
    falta = [k for k in FOTOS if not os.path.exists(os.path.join(sai, k + ".mp4"))]
    if falta:
        r = subprocess.run([sys.executable, os.path.join(AQUI, "previa.py"), ft, sai] + falta, capture_output=True, text=True, env=dict(os.environ, VEZES="6")); print((r.stdout + r.stderr)[-700:])
    copia = os.path.join(AQUI, "lista-antes-%s.json" % time.strftime("%d%H%M")); shutil.copy2(os.path.join(OUT, "lista.json"), copia); diz("lista guardada em", copia)
    for k, n in NOME.items():
        d = os.path.join(vd, n + ".mp4")
        if os.path.exists(d): print("  ja tinha video:", n); continue
        shutil.copyfile(os.path.join(sai, k + ".mp4"), d)
    for prog in ("trailers_pequenos.py", "colecao_indice.py"):
        r = subprocess.run([sys.executable, os.path.join(LOJA, prog)], capture_output=True, text=True, cwd=LOJA, encoding="utf-8", errors="replace", env=dict(os.environ, PYTHONIOENCODING="utf-8")); diz(prog, r.returncode); print((r.stdout + r.stderr)[-500:])
    js = json.load(open(os.path.join(OUT, "lista.json"), encoding="utf-8")); velha = json.load(open(copia, encoding="utf-8"))
    diz(len(js), "jogos (antes %d);" % len(velha), sum(bool(j.get("video")) for j in js), "com video (antes %d); sem video:" % sum(bool(j.get("video")) for j in velha), [j["titulo"] for j in js if not j.get("video")])
    print("  sem trailer pequeno:", [j["titulo"] for j in js if j.get("video") and not j.get("trailer")])


def abi(so):
    """O numero da versao do codigo do jogo (recomp_abi) dentro do title.so."""
    b = open(so, "rb").read()
    if b[:4] != b"\x7fELF": return "?"
    sh, = struct.unpack_from("<Q", b, 40); n, = struct.unpack_from("<H", b, 60); s = [struct.unpack_from("<IIQQQQIIQQ", b, sh + i * 64) for i in range(n)]
    for x in s:
        if x[1] != 11: continue
        st = s[x[6]]
        for o in range(x[4], x[4] + x[5], 24):
            nm, _, _, shn, val, _ = struct.unpack_from("<IBBHQQ", b, o); f = b.index(b"\0", st[4] + nm); q = b[st[4] + nm:f]
            if q == b"recomp_abi":
                for y in s:
                    if y[3] <= val < y[3] + y[5] and y[1] != 8 and y[3]: return struct.unpack_from("<I", b, y[4] + val - y[3])[0]
    return "?"


def ports():
    for pp in (os.path.join(RAIZ, "Jogos", "ports"), os.path.join(RAIZ, "roms", "ports"), r"H:\Backup-Ports-OldBits-2026-12-24\ports"):
        if not os.path.isdir(pp): continue
        for d in sorted(os.listdir(pp)):
            q = os.path.join(pp, d)
            if not os.path.isdir(q): continue
            achou = [os.path.join(r, "pocket-native") for r, ds, fs in os.walk(q) if "pocket-native" in fs and r.count(os.sep) - q.count(os.sep) < 4]
            if not achou and not re.search("3ds|3dland|tekken|smash|street|rayman", d, re.I): continue
            print("##", q, "|", [os.path.relpath(a, q) for a in achou])
            print("   ", sorted(os.listdir(q))[:40])
            for r, ds, fs in os.walk(q):
                for f in fs:
                    if f == "title.so" or f.endswith(".so") and "title" in f: c = os.path.join(r, f); print("    ", os.path.relpath(c, q), os.path.getsize(c) >> 20, "MB, abi", abi(c), "| ao lado:", sorted(os.listdir(r))[:14])
            for f in ("run.sh", "VERSION", "power.sh"):
                if os.path.isfile(os.path.join(q, f)): print("--- %s\n%s" % (f, open(os.path.join(q, f), encoding="utf-8", errors="replace").read()[:2600]))
        for f in sorted(os.listdir(pp)):
            if f.endswith(".sh") and re.search("mario|smash|street fighter|tekken|rayman", f, re.I): print("==", os.path.join(pp, f), "\n" + open(os.path.join(pp, f), encoding="utf-8", errors="replace").read()[:900])


for f in (sys.argv[1:] or ["previas", "ports"]):
    try: globals()[f]()
    except Exception as e:
        import traceback; traceback.print_exc(limit=3, file=sys.stdout)
diz("fim")
