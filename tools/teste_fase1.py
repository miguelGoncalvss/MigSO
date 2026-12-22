"""Fase 1: threads de kernel, escalonador e memoria.

  python tools/teste_fase1.py                 todos os casos
  python tools/teste_fase1.py escalonador     so um caso
"""
import re
import time

from comum import comando, panico, principal, vm

FIM_PS = "=" * 77 + "\n"


def ps(v):
    """({nome: ticks de CPU}, segundos ate responder)"""
    p = v.digitar("ps")
    t = v.esperar(FIM_PS, p + 1, 10)
    linhas = re.findall(r"^ (\d+)\s+(\S+)\s+[A-Z]+\s+\d\s+(\d+)\s+Ring", v.texto(p), re.M)
    return {n: int(k) for _, n, k in linhas}, 99 if t is None else t


def relogio(r):
    """o timer precisa dar 100 ticks por segundo de relogio"""
    def ticks():
        p = v.digitar("uptime")
        t = time.time()
        v.esperar("ticks do PIT)", p)
        return int(re.search(r"\((\d+) ticks", v.texto(p)).group(1)), t
    with vm("relogio") as v:
        v.boot()
        a, t0 = ticks()
        time.sleep(8)
        b, t1 = ticks()
    hz = (b - a) / (t1 - t0)
    r.ok(95 <= hz <= 105, "%.1f ticks por segundo (fora disso, nenhum tempo medido vale)" % hz)


def _vida(r, nice, maximo):
    with vm("vida_nice%d" % nice) as v:
        v.boot()
        v.digitar("spawn w1")
        t0 = time.time()
        time.sleep(0.2)
        if nice:
            v.digitar("nice 1 %d" % nice)
        vista = 0
        while time.time() - t0 < 15:
            tarefas, _ = ps(v)
            if "w1" not in tarefas:
                break
            vista = time.time() - t0
            time.sleep(0.1)
        r.ok(5.5 <= vista <= maximo, "a thread ficou no ps por %.1f s (esperado: cerca de 6)" % vista)


def thread(r):
    """spawn cria uma thread que vive cerca de 6 s"""
    _vida(r, 0, 7.5)


def thread_nice1(r):
    """a mesma thread com prioridade 1"""
    _vida(r, 1, 9)


def escalonador(r):
    """bench hog: as duas prioridades ganham CPU e o shell responde"""
    with vm("hog") as v:
        v.boot()
        v.digitar("bench hog")
        t0, amostras, piores = time.time(), [], []
        while time.time() - t0 < 12:
            time.sleep(1.5)
            tarefas, lat = ps(v)
            piores.append(lat)
            if "hog_p1" in tarefas and "hog_p5" in tarefas:
                amostras.append(tarefas)
        if len(amostras) < 2:
            return r.ok(False, "as threads nao apareceram no ps")
        for n in ("hog_p1", "hog_p5"):
            r.ok(amostras[-1][n] > amostras[0][n], "%s: %d -> %d ticks" % (n, amostras[0][n], amostras[-1][n]))
        r.ok(max(piores) < 2, "resposta mais lenta do ps: %.2f s" % max(piores))


def isolamento(r):
    """falhas em Ring 3 encerram so o processo, e threads nao vazam memoria"""
    def livres():
        return int(re.search(r"\(Livres: (\d+)\)", comando(v, "meminfo")).group(1))
    with vm("isolamento") as v:
        v.boot()
        antes = livres()
        for c, alvo in (("ring3", "sys_exit(0)"), ("faultdemo", "Ring 3 Page Fault em CR2=0x00100000"),
                        ("gpfdemo", "Processo encerrado com segfault")):
            p = v.digitar(c)
            r.ok(v.esperar(alvo, p, 15) is not None, c)
        for i in range(8):
            v.digitar("spawn t%d" % i)
        r.ok(len(ps(v)[0]) == 9, "8 threads ao mesmo tempo")
        time.sleep(9)
        r.ok(list(ps(v)[0]) == ["kernel_main"], "todas terminaram")
        depois = livres()
        r.ok(antes == depois, "frames livres antes e depois: %d e %d" % (antes, depois))
        r.ok(not panico(v), "sem panico")


def _memoria(r, mb):
    with vm("mem%d" % mb, mem="%dM" % mb) as v:
        v.boot()
        r.info(re.search(r"\[MEM\] ([^|]*)", v.texto()).group(1))
        for _ in range(2):
            p = v.digitar("bench mem")
            v.esperar(" erros\n", p, 30)
            m = re.search(r"NULL apos (\d+) blocos.*?(\d+) erros", v.texto(p))
            r.ok(bool(m) and m.group(2) == "0", m.group(0) if m else "nao terminou: " + v.texto(p)[-150:])
        p = v.digitar("ring3")
        r.ok(v.esperar("sys_exit(0)", p, 15) is not None, "ring3 depois do bench mem")
        r.ok(not panico(v), "sem panico")


def memoria_256(r):
    """bench mem com 256 MB"""
    _memoria(r, 256)


def memoria_1024(r):
    """bench mem com 1024 MB, acima dos 512 MB gerenciados"""
    _memoria(r, 1024)


def memoria_2048(r):
    """bench mem com 2048 MB"""
    _memoria(r, 2048)


if __name__ == "__main__":
    # Os que medem tempo rodam primeiro, sem os outros
    principal(__doc__, [(4, [relogio, thread, thread_nice1, escalonador]),
                        (4, [isolamento, memoria_256, memoria_1024, memoria_2048])])
