#!/usr/bin/env python3
"""O cartao dos amigos pelo servico de verdade, entre dois consoles de mentira com codigos sorteados agora.
Nada de pessoa nenhuma: nomes e jogos inventados."""
import json, os, random, sqlite3, sys, tempfile, time
D = tempfile.mkdtemp(); A = os.path.join(D, "a"); os.makedirs(A)
os.environ.update(JADE_CONTA=A + "/conta.json", JADE_AVATAR_TXT=A + "/avatar.txt", JADE_BIBLIOTECA=A + "/library.db", JADE_CARTAO_MANDADO=A + "/mandado.json")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cartao as C, junto as J
erros = 0
def ok(c, t):
    global erros
    erros += not c; print("  ok   " if c else "  FAIL ", t, flush=True)
def sorteia():
    while True:
        c = "".join(random.SystemRandom().choice("ABCDEFGHJKLMNPQRSTUVWXYZ23456789") for _ in range(6))
        if J.codigo_certo(c): return c
cod, outro = sorteia(), sorteia()
def conta(cartao): json.dump({"usuario": "Nuvem", "codigo": cod, "cartao": cartao}, open(A + "/conta.json", "w"))
open(A + "/avatar.txt", "w").write(" ".join(str(i % 5) for i in range(16)) + "\nNuvem\n")
b = sqlite3.connect(A + "/library.db"); b.execute("CREATE TABLE settings (key TEXT PRIMARY KEY, value TEXT)"); b.execute("CREATE TABLE games (file TEXT, title TEXT)")
t0 = int(time.time()) - 3000
def jogou(n, tag, titulo, comeco, seg):
    arq = "/x/%d.bin" % n; b.execute("INSERT INTO settings VALUES (?, ?)", ("sess.%d.1.%s\t%s" % (comeco, tag, arq), "%d\tok" % seg)); b.execute("INSERT INTO games VALUES (?, ?)", (arq, titulo)); b.commit()
jogou(1, "PORTS", "Jogo Um", t0, 600); jogou(2, "GBA", "Jogo Dois", t0 + 900, 300)
def espera(cond, seg=20):
    fim = time.monotonic() + seg; v = None
    while time.monotonic() < fim:
        v = C.le([cod, outro])
        if cond(v): return v, True
        time.sleep(1)
    return v, False
conta("nao"); ok(C.manda() is False, "quem disse que nao: nada sai")
conta("tudo"); a = time.monotonic(); ok(C.manda() is True, "o cartao foi para o servico de verdade")
v, bom = espera(lambda v: cod in v); ok(bom, "o amigo le o cartao pelo codigo, %.1f s depois" % (time.monotonic() - a))
d = v.get(cod) or {}
ok(d.get("n") == "Nuvem" and d.get("a") == [i % 5 for i in range(16)], "com o nome e o avatar certos")
ok([x[:2] for x in d.get("g", [])] == [["Jogo Dois", "GBA"], ["Jogo Um", "PORTS"]], "e os ultimos jogos, o mais novo na frente: %s" % [x[0] for x in d.get("g", [])])
ok(outro not in v, "com outro codigo nao aparece ninguem")
ok(C.manda() is False, "sem nada de novo, nao manda outra vez")
time.sleep(1.2); jogou(3, "SNES", "Jogo Tres", t0 + 2000, 200); ok(C.manda() is True, "depois de mais um jogo, manda")
v, bom = espera(lambda v: (v.get(cod) or {}).get("g", [[""]])[0][0] == "Jogo Tres"); ok(bom, "e o amigo ve o jogo novo na frente")
time.sleep(1.2); conta("avatar"); C.manda(); v, bom = espera(lambda v: cod in v and not v[cod].get("g")); ok(bom and v[cod]["n"] == "Nuvem", "so o avatar: os jogos somem")
time.sleep(1.2); ok(C.tira(cod) is True, "nada: o cartao sai"); v, bom = espera(lambda v: cod in v and set(v[cod]) == {"t"}); ok(bom, "e o amigo fica sem ele")
print("amigos:", "tudo certo" if not erros else "%d falhas" % erros); sys.exit(1 if erros else 0)
