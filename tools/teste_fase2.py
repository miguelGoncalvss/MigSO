"""Fase 2: MIGFS. Todas as gravacoes sao feitas em copias, em build/testes.

  python tools/teste_fase2.py                      todos os casos
  python tools/teste_fase2.py cortes_exaustivos    so um caso
"""
import json
import os
import random
import re
import struct
import time
from concurrent.futures import ThreadPoolExecutor

import comum
from comum import (CONFIG, DADOS, PASTA, SETOR, SUPERBLOCO, TABELA, acrescenta, comando, conteudo, copia,
                   defeitos, fim_dos_dados, le, principal, tabela)


def vm(nome, img=None, extra=(), **kw):
    """o QEMU reserva 1 GB por maquina para o tradutor. Aqui ha ate 8 juntas, e 64 MB sobram para o migOS"""
    return comum.vm(nome, img, extra=(*extra, "-accel", "tcg,tb-size=64"), **kw)


def drive(no):
    """opcoes do disco de boot a partir de um no do QEMU"""
    return "file=" + ("json:" + json.dumps({"driver": "raw", "file": no})).replace(",", ",,")


def com_erro(img, evento, setor):
    """disco que devolve erro de E/S em um setor"""
    return drive({"driver": "blkdebug", "image": {"driver": "file", "filename": img},
                  "inject-error": [{"event": evento, "sector": setor, "errno": 5, "once": False}]}) \
        + ",werror=report,rerror=report"


def iguais(antes, d, exceto=()):
    depois = conteudo(d)
    return all(depois.get(n) == v for n, v in antes.items() if n not in exceto)


# ------------------------------------------------------------ tempo
def tempo_de_gravacao(r):
    """bench fs com e sem um arquivo de 1 MB no disco"""
    medias = []
    img = copia("benchfs")
    with vm("benchfs", img, gravar=True) as v:
        v.boot()
        for nome in ("com", "sem"):
            if nome == "sem":
                comando(v, "rm dados.bin")
            us = []
            for _ in range(3):
                m = re.search(r"media (\d+) us, max (\d+) us, (\d+) erros", comando(v, "bench fs", 40))
                r.info("%s o arquivo de 1 MB: media %s us, max %s us, %s erros" % ((nome,) + m.groups()))
                us.append(int(m.group(1)))
            medias.append(sorted(us)[1])
    os.remove(img)
    r.ok(medias[0] < 3 * medias[1] and medias[0] < 20000, "tempo parecido: %d us com e %d us sem" % tuple(medias))


# ------------------------------------------------------------ disco cheio
def disco_cheio(r):
    """so restam 2 setores livres: erros visiveis e nenhum arquivo antigo alterado"""
    d = le()
    ini = fim_dos_dados(d)
    acrescenta(d, "cheio.bin", random.Random(1).randbytes((len(d) // SETOR - ini - 2) * SETOR), ini)
    antes = conteudo(d)
    img = copia("cheio", d)
    with vm("cheio", img, gravar=True) as v:
        v.boot()
        for c, alvo in (("write a.txt um", "com sucesso"), ("write b.txt dois", "com sucesso"),
                        ("write c.txt tres", "Disco cheio"), ("cp demo.txt z.txt", "Disco cheio"),
                        ("cp dados.bin a.txt", "Disco cheio"), ("mkdir pasta", "com sucesso"),
                        ("write a.txt UM_NOVO", "com sucesso"), ("rm b.txt", "removido"),
                        ("write d.txt quatro", "com sucesso")):
            resp = comando(v, c)
            r.ok(alvo in resp, "%s -> %s" % (c, resp[:70]))
    d = le(img)
    novos = {n: x for n, x in conteudo(d).items() if n not in antes}
    r.ok(iguais(antes, d) and not defeitos(d), "arquivos antigos intactos no disco")
    r.ok(novos == {"a.txt": b"UM_NOVO", "d.txt": b"quatro", "pasta": b""}, "novos no disco: %s" % novos)
    with vm("cheio_boot", img) as v:
        v.boot()
        r.ok("UM_NOVO" in comando(v, "cat a.txt"), "conteudo mantido apos reiniciar")
    os.remove(img)


def encher_com_copias(r):
    """16 copias de 1 MB: toda copia anunciada precisa estar no disco"""
    d = le()
    antes = conteudo(d)
    cabem = (len(d) // SETOR - fim_dos_dados(d)) // 2048
    img = copia("copias")
    with vm("copias", img, gravar=True) as v:
        v.boot()
        resp = [comando(v, "cp dados.bin g%d" % i) for i in range(16)]
    d = le(img)
    c = conteudo(d)
    anunciadas = sum("Copiado" in x for x in resp)
    reais = sum(c.get("g%d" % i) == antes["dados.bin"] for i in range(16))
    cheio = sum("Disco cheio" in x for x in resp)
    r.ok(anunciadas == reais == cabem and cheio == 16 - cabem,
         "cabem %d: %d anunciadas, %d corretas no disco, %d avisos de disco cheio" % (cabem, anunciadas, reais, cheio))
    outros = {x for x in resp if "Copiado" not in x and "Disco cheio" not in x}
    if outros:
        r.info("outras respostas: %s" % outros)
    r.ok(iguais(antes, d) and not defeitos(d), "arquivos antigos intactos no disco")
    os.remove(img)


# ------------------------------------------------------------ falhas de disco
def disco_alheio(r):
    """boot por USB com um disco sem MIGFS: nenhum setor dele pode mudar"""
    padrao = b"\xAB" * (16 << 20)
    img = copia("alheio", padrao)
    with vm("alheio", img, gravar=True, extra=(
            "-device", "usb-ehci,id=e", "-drive", "if=none,id=u,format=raw,snapshot=on,file=" + CONFIG["img"],
            "-device", "usb-storage,bus=e.0,drive=u,bootindex=0")) as v:
        v.boot()
        comando(v, "write x.txt oi")
        r.ok("oi" in comando(v, "cat x.txt"), "arquivos funcionam na RAM")
    d = le(img)
    n = sum(d[i:i + SETOR] != padrao[:SETOR] for i in range(0, len(d), SETOR))
    r.ok(n == 0, "setores alterados no outro disco: %d" % n)
    os.remove(img)


def arquivo_ilegivel(r):
    """entrada que nao pode ser carregada: preservada, sem atrapalhar as outras"""
    d = le()
    o = TABELA * SETOR + acrescenta(d, "perdido.txt", b"", len(d) // SETOR + 100, 700) * 64
    img = copia("ilegivel", d)
    with vm("ilegivel", img, gravar=True) as v:
        v.boot()
        r.ok("ilegivel" in v.texto(), "aviso no boot")
        r.ok("ERRO" in comando(v, "write perdido.txt x"), "nao deixa sobrescrever")
        comando(v, "write novo.txt ola")
    d2 = le(img)
    r.ok(d2[o:o + 64] == d[o:o + 64], "entrada preservada no disco")
    r.ok(conteudo(d2).get("novo.txt") == b"ola", "outros arquivos gravados normalmente")
    os.remove(img)


def sem_memoria(r):
    """arquivo de 9 MB com 16 MB de RAM: nao carrega, mas nao some do disco"""
    d = le()
    grande = random.Random(2).randbytes(9 << 20)
    acrescenta(d, "grande.bin", grande, fim_dos_dados(d))
    img = copia("semmem", d)
    with vm("semmem", img, mem="16M", gravar=True) as v:
        v.boot()
        r.ok("ilegivel" in v.texto(), "aviso no boot")
        comando(v, "write novo.txt ola")
    c = conteudo(le(img))
    r.ok(c.get("grande.bin") == grande and c.get("novo.txt") == b"ola", "arquivo grande intacto e gravacao normal")
    os.remove(img)


def erro_de_leitura(r):
    """erro ao ler o superbloco ou a tabela: o disco nao pode ser formatado"""
    for setor in (SUPERBLOCO, TABELA):
        img = copia("leitura%d" % setor)
        antes = le(img)
        with vm("leitura%d" % setor, drive=com_erro(img, "read_aio", setor)) as v:
            v.boot()
            comando(v, "write x.txt oi")
        r.ok(le(img) == antes, "erro no setor %d: disco intacto" % setor)
        os.remove(img)


def erro_de_gravacao(r):
    """erro ao gravar o conteudo: a operacao falha sem efeito"""
    img = copia("escrita")
    d = le(img)
    antes = conteudo(d)
    with vm("escrita", drive=com_erro(img, "write_aio", fim_dos_dados(d))) as v:
        v.boot()
        resp = comando(v, "write demo.txt NOVO")
        r.ok("Falha no disco" in resp, "write -> " + resp[:70])
        r.ok("Demonstrativo" in comando(v, "cat demo.txt"), "conteudo antigo mantido na RAM")
    r.ok(conteudo(le(img))["demo.txt"] == antes["demo.txt"], "conteudo antigo mantido no disco")
    os.remove(img)


def disco_lento(r):
    """disco sem defeito, mas com so 5 gravacoes por segundo: nenhuma operacao pode falhar"""
    img = copia("lento")
    with vm("lento", drive="format=raw,file=%s,throttling.iops-write=5" % img) as v:
        v.boot()
        for c, alvo in (("write a.txt um", "com sucesso"), ("write b.txt dois", "com sucesso"), ("rm calc.txt", "removido")):
            resp = comando(v, c, 40)
            r.ok(alvo in resp, "%s -> %s" % (c, resp[:70]))
    c = conteudo(le(img))
    r.ok((c.get("a.txt"), c.get("b.txt"), "calc.txt" in c) == (b"um", b"dois", False), "disco com o conteudo esperado")
    os.remove(img)


# ------------------------------------------------------------ operacoes comuns
def operacoes(r):
    """criar, copiar, mover e apagar, com reinicio"""
    img = copia("operacoes")
    antes = conteudo(le(img))
    with vm("operacoes", img, gravar=True) as v:
        v.boot()
        for c in ("write a.txt um", "write a.txt dois maior", "mkdir p", "cp a.txt p/a2.txt", "mv p q", "mv a.txt b.txt",
                  "rmdir q", "cp docs/manual.txt m.txt", "rm calc.txt", "touch demo.txt", "rm readme.txt",
                  "write z.txt fim"):
            comando(v, c)
    d = le(img)
    c = conteudo(d)
    esperado = {n: x for n, x in antes.items() if n not in ("calc.txt", "system.cfg", "migsearch.idx")}
    esperado.update({"b.txt": b"dois maior", "q": b"", "q/a2.txt": b"dois maior", "m.txt": antes["docs/manual.txt"],
                     "z.txt": b"fim"})
    c = {n: x for n, x in c.items() if n not in ("system.cfg", "migsearch.idx")}
    r.ok(c == esperado and not defeitos(d), "disco com o conteudo esperado (%d arquivos)" % len(c))
    with vm("operacoes_boot", img) as v:
        v.boot()
        r.ok("dois maior" in comando(v, "cat b.txt"), "conteudo mantido apos reiniciar")
    os.remove(img)


# ------------------------------------------------------------ cortes de energia
CARGA = ["bench fs", "cp dados.bin g1", "write demo.txt NOVO", "rm calc.txt", "mv docs manuais", "mkdir x",
         "touch demo.txt"]
TOCADOS = {"calc.txt", "demo.txt", "docs", "docs/manual.txt"}


def problemas_apos_corte(d, base):
    """a carga so pode deixar cada arquivo na versao antiga ou na nova, inteira"""
    c = conteudo(d)
    e = defeitos(d) + ["alterado: " + n for n, x in base.items() if n not in TOCADOS and c.get(n) != x]
    novos = {"g1": base["dados.bin"], "demo.txt": b"NOVO", "manuais/manual.txt": base["docs/manual.txt"],
             "manuais": b"", "x": b""}
    for n, x in c.items():
        parcial_ok = n == "bench.tmp" and len(x) == 64 and len(set(x)) == 1
        if not (x == base.get(n) or x == novos.get(n) or parcial_ok):
            e.append("conteudo invalido: %s (%d bytes)" % (n, len(x)))
    if "demo.txt" not in c or not {"docs/manual.txt", "manuais/manual.txt"} & set(c):
        e.append("arquivo sumiu")
    return e


def analisa_cortes(nome="registro"):
    """registra cada escrita da CARGA e refaz o disco ate cada uma delas. Devolve um dicionario com o numero de
    cortes em ordem e com perda de escritas, quantos deixam o disco com problema e a lista de problemas"""
    base_d = le()
    base = conteudo(base_d)
    img, reg = copia(nome), os.path.join(PASTA, nome + ".bin")
    open(reg, "wb").close()
    no = {"driver": "blklogwrites", "file": {"driver": "file", "filename": img},
          "log": {"driver": "file", "filename": reg}, "log-sector-size": SETOR}
    with vm(nome, drive=drive(no)) as v:
        v.boot()
        for c in CARGA:
            comando(v, c, 90)

    log = le(reg)
    _, _, n, _ = struct.unpack_from("<QQQI", log, 0)    # formato dm-log-writes
    d, garantido, pendentes, erros = bytearray(base_d), None, [], {}
    r = {"cortes": 0, "cortes_ruins": 0, "perdas": 0, "perdas_ruins": 0}
    ruim = []                                           # problemas do disco no corte atual
    rnd, pos = random.Random(7), SETOR
    for k in range(n):
        setor, cont, flags, _ = struct.unpack_from("<QQQQ", log, pos)
        pos += SETOR
        if flags & 1:   # flush: o que veio antes esta garantido; antes dele, qualquer parte podia se perder
            for _ in range(6 if pendentes else 0):
                x = bytearray(garantido)
                for s, b in pendentes:
                    if rnd.random() < 0.5:
                        x[s * SETOR:s * SETOR + len(b)] = b
                e = problemas_apos_corte(x, base)
                r["perdas"] += 1
                r["perdas_ruins"] += bool(e)
                erros.update(dict.fromkeys(e))
            pendentes = []
        if cont and not flags & 4:
            b = bytes(log[pos:pos + cont * SETOR])
            pos += len(b)
            if not pendentes:
                garantido = bytearray(d)
            pendentes.append((setor, b))
            # escrita que repete o conteudo, ou em area livre, nao muda nenhum arquivo: o estado e o do corte anterior
            mudou = d[setor * SETOR:setor * SETOR + len(b)] != b and (
                setor < DADOS or any(ini < setor + cont and setor < ini + c for _, _, ini, c, _ in tabela(d)))
            d[setor * SETOR:setor * SETOR + len(b)] = b
            if mudou:
                ruim = problemas_apos_corte(d, base)
                erros.update(dict.fromkeys(ruim))
            r["cortes"] += 1
            r["cortes_ruins"] += bool(ruim)
    r.update(erros=list(erros), confere=d == le(img))
    os.remove(img)
    os.remove(reg)
    return r


def cortes_exaustivos(r):
    """registra cada escrita no disco e confere o estado apos todas elas, e com perda das pendentes"""
    a = analisa_cortes()
    r.ok(a["confere"], "a reproducao das %d escritas bate com o disco final" % a["cortes"])
    r.ok(a["cortes"] > 0 and not a["erros"], "%d de %d cortes em ordem e %d de %d com perda de escritas deixam problema%s"
         % (a["cortes_ruins"], a["cortes"], a["perdas_ruins"], a["perdas"], "".join("; " + e for e in a["erros"][:5])))


def cortes_reais(r):
    """encerra o QEMU em 40 momentos variados e confere o disco"""
    base = conteudo(le())

    def corte(k):
        rnd, op = random.Random(k), CARGA[k % 5]
        img = copia("corte%d" % k)
        with vm("corte%d" % k, img, gravar=True) as v:
            v.boot()
            v.digitar(op)
            time.sleep(rnd.uniform(0, 0.35 if k % 5 < 2 else 0.08))
            v.proc.kill()
            v.proc.wait()
        e = problemas_apos_corte(le(img), base)
        if k % 6 == 0:
            with vm("corte%d_boot" % k, img) as v:
                v.boot()
                e += ["aviso no novo boot"] if "AVISO" in v.texto() else []
        os.remove(img)
        return ["%s: %s" % (op, x) for x in e]
    with ThreadPoolExecutor(8) as ex:
        res = list(ex.map(corte, range(40)))
    ruins = [x for x in res if x]
    r.ok(not ruins, "%d de 40 cortes com problema %s" % (len(ruins), ruins[:3] or ""))


# ------------------------------------------------------------ instalador
def _confere_instalado(r, img, nome):
    d = le(img)
    r.ok(iguais(conteudo(le()), d, ("system.cfg", "migsearch.idx")) and not defeitos(d), "arquivos copiados para o destino")
    with vm(nome + "_boot1", img, gravar=True) as v:
        v.boot()
        comando(v, "write salvo.txt persistiu")
    with vm(nome + "_boot2", img) as v:
        v.boot()
        r.ok("persistiu" in comando(v, "cat salvo.txt"), "boot pelo disco instalado, que guarda arquivos")
    os.remove(img)


def _destino(nome):
    img = copia(nome, bytes(32 << 20))
    return img, ("-drive", "format=raw,index=1,media=disk,file=" + img)


def instalar_por_comando(r):
    """install 1 em um segundo disco vazio de 32 MB"""
    img, extra = _destino("instalado_cmd")
    with vm("instalar_cmd", extra=extra) as v:
        v.boot()
        r.ok("instalado com sucesso" in comando(v, "install 1 ana pc-ana", 40), "install 1")
    _confere_instalado(r, img, "instalado_cmd")


def instalar_pelo_assistente(r):
    """migOS Setup, pelo teclado, em um segundo disco vazio"""
    d = le()
    struct.pack_into("<I", d, SUPERBLOCO * SETOR + 20, 1)   # marca a imagem como midia de instalacao
    midia = copia("midia", d)
    img, extra = _destino("instalado_wiz")
    with vm("instalar_wiz", midia, extra=extra) as v:
        v.boot()
        time.sleep(2)
        for t in ("ret", "ret", "down", "spc", "ret", "ret"):
            v.monitor("sendkey " + t)
            time.sleep(0.8)
        r.ok(v.esperar("Instalacao concluida e verificada", 0, 40) is not None, "assistente terminou")
    os.remove(midia)
    _confere_instalado(r, img, "instalado_wiz")


if __name__ == "__main__":
    principal(__doc__, [(1, [tempo_de_gravacao]),   # mede tempo: roda sozinho
                        (6, [disco_cheio, encher_com_copias, disco_alheio, arquivo_ilegivel, sem_memoria, erro_de_leitura,
                             erro_de_gravacao, disco_lento, operacoes, cortes_exaustivos, instalar_por_comando,
                             instalar_pelo_assistente]),
                        (1, [cortes_reais])])       # ja usa 8 maquinas ao mesmo tempo
