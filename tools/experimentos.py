"""Experimentos do artigo. Mede o migOS no QEMU e grava cada amostra em dados/*.csv.

  python tools/experimentos.py CASO [CASO...]

  compilacao   30 compilacoes completas em uma copia do projeto
  boot         30 inicializacoes: tempo, memoria usada e frequencia estimada pelo kernel
  nucleo       5 inicializacoes x 30 amostras: troca de contexto, disco e ping
  rede         30 downloads de cada tamanho, pela captura de pacotes
  variantes    cada mudanca da rede isolada, em downloads de 200 KB
  cortes       estado do disco apos cada escrita, com o corte de energia simulado
  estabilidade 4 maquinas por 30 minutos com operacoes variadas
  linhas       linhas de codigo por subsistema

Opcoes: --antes mede o codigo anterior as correcoes (commit ad5ae78), com o comando bench
acrescentado; --minutos N muda a duracao da estabilidade.

Os casos que medem tempo rodam um de cada vez: feche outros programas pesados antes.
Compilacao e variantes usam o build.ps1, que fecha qualquer QEMU aberto. Depois: python tools/analisar.py
"""
import argparse
import csv
import hashlib
import json
import os
import platform
import random
import re
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor

import teste_fase2
import teste_fase3
from comum import CONFIG, PASTA, comando, conteudo, le, panico, vm
from contar_linhas import do_migos
from qemu_teste import BOOT_OK, QEMU, RAIZ

DADOS = os.path.join(RAIZ, "dados")
ANTES = "ad5ae78"
REPETICOES = 30
SEM_JANELA = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "build.ps1", "-NoRun", "-DirectBoot"]


def grava(nome, linhas):
    """uma linha por amostra. As colunas vem das chaves do primeiro registro"""
    os.makedirs(DADOS, exist_ok=True)
    p = os.path.join(DADOS, nome + ".csv")
    with open(p, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, list(linhas[0]))
        w.writeheader()
        w.writerows(linhas)
    print("%d amostras em %s" % (len(linhas), os.path.relpath(p, RAIZ)), flush=True)


def saida(*args, **kw):
    return subprocess.run(args, capture_output=True, text=True, errors="replace", **kw).stdout.strip()


def extrai(commit, pasta):
    t = os.path.join(pasta, "fontes.tar")
    subprocess.run(["git", "archive", "-o", t, commit], cwd=RAIZ, check=True)
    with tarfile.open(t) as f:
        f.extractall(pasta, filter="data")
    os.remove(t)


def compila(pasta, *extra):
    b = subprocess.run(SEM_JANELA + list(extra), cwd=pasta, capture_output=True, text=True, errors="replace")
    if b.returncode:
        raise RuntimeError("falha ao compilar: " + (b.stdout + b.stderr)[-800:])


def imagem_antiga():
    """codigo anterior as correcoes, com o comando bench atual, para medir as duas versoes do mesmo jeito"""
    destino = os.path.join(PASTA, "antes.img")
    if os.path.exists(destino):
        return destino
    with tempfile.TemporaryDirectory(prefix="migos_") as tmp:
        extrai(ANTES, tmp)
        # a versao antiga empacotava um arquivo de 1 MB com outro nome: usa o dados.bin da imagem atual
        with open(os.path.join(tmp, "PokemonRed.gb"), "wb") as f:
            f.write(conteudo(le(os.path.join(RAIZ, "migOS.img")))["dados.bin"])
        for a in ("kernel/bench.c", "include/kernel/bench.h"):
            with open(os.path.join(RAIZ, a), "rb") as o, open(os.path.join(tmp, a), "wb") as d:
                d.write(o.read())
        for a, de, para in (
                ("build.ps1", '    "$BuildDir\\sysconfig.o",', '    "$BuildDir\\sysconfig.o",\n    "$BuildDir\\bench.o",'),
                ("build.ps1", "$Core_Sources = @(", '$Core_Sources = @(\n    @{ Src = "kernel\\bench.c"; Obj = "$BuildDir\\bench.o" },'),
                ("build.ps1", 'Name = "pokemon.gb"', 'Name = "dados.bin"'),
                ("shell/shell.c", "#include <kernel/sysconfig.h>", "#include <kernel/sysconfig.h>\n#include <kernel/bench.h>"),
                ("shell/shell.c", '{ "curl",     cmd_curl     },', '{ "bench",    cmd_bench    },\n        { "curl",     cmd_curl     },')):
            p = os.path.join(tmp, a)
            with open(p, encoding="utf-8-sig", newline="") as f:
                s = f.read()
            if s.count(de) != 1:
                raise RuntimeError("trecho nao encontrado em %s: %s" % (a, de))
            with open(p, "w", encoding="utf-8-sig" if a.endswith("ps1") else "utf-8", newline="") as f:
                f.write(s.replace(de, para))
        compila(tmp)
        os.makedirs(PASTA, exist_ok=True)
        os.replace(os.path.join(tmp, "migOS.img"), destino)
    return destino


# ------------------------------------------------------------ casos
def compilacao(versao):
    linhas = []
    with tempfile.TemporaryDirectory(prefix="migos_") as tmp:
        for a in saida("git", "ls-files", cwd=RAIZ).splitlines():
            if not a.startswith(("docs/", '"docs/', "dados/")):
                os.makedirs(os.path.dirname(os.path.join(tmp, a)), exist_ok=True)
                with open(os.path.join(RAIZ, a), "rb") as o, open(os.path.join(tmp, a), "wb") as d:
                    d.write(o.read())
        compila(tmp)                    # aquece o cache de arquivos
        for i in range(REPETICOES):
            t = time.perf_counter()
            compila(tmp, "-Rebuild")
            linhas.append({"versao": versao, "execucao": i + 1, "segundos": round(time.perf_counter() - t, 3),
                           "kernel_bytes": os.path.getsize(os.path.join(tmp, "build", "kernel.bin"))})
    grava("compilacao", linhas)


def boot(versao):
    linhas = []
    for i in range(REPETICOES):
        t0 = time.perf_counter()
        with vm("boot") as v:
            t_kernel = t_pronto = None
            while t_pronto is None:
                agora = time.perf_counter() - t0
                if v.pos():
                    t_kernel = t_kernel or agora
                    if BOOT_OK in v.texto():
                        t_pronto = agora
                if agora > 60:
                    raise RuntimeError("o boot nao terminou")
                time.sleep(0.001)
            time.sleep(1)
            m = comando(v, "meminfo")
            ram = re.search(r"RAM Usada/Res\.:\s+(\d+) KB", m)
            tsc = re.search(r"(\d+) kHz", comando(v, "bench tsc"))
            linhas.append({"versao": versao, "execucao": i + 1, "ate_kernel_ms": round(t_kernel * 1000, 1),
                           "ate_pronto_ms": round(t_pronto * 1000, 1), "ram_usada_kb": int(ram.group(1)),
                           "tsc_khz": int(tsc.group(1)),
                           "mhz_estimado_no_boot": int(re.search(r"\((\d+) MHz", v.texto()).group(1))})
    grava("boot_" + versao, linhas)


def nucleo(versao):
    linhas, erros = [], []
    for ex in range(1, 6):
        with vm("nucleo") as v:
            v.boot()
            khz = int(re.search(r"(\d+) kHz", comando(v, "bench tsc")).group(1))

            def soma(medida, parametro, valores, por=1):
                for k, x in enumerate(valores, 1):
                    linhas.append({"versao": versao, "execucao": ex, "amostra": k, "medida": medida,
                                   "parametro": parametro, "us": round(x * 1e6 / khz / por, 4)})

            # a versao antiga nao executa threads de kernel (defeito A)
            for n in (0,) if versao == "antes" else (0, 1, 2, 4, 8, 16, 24):
                t = comando(v, "bench ctx %d" % n, 60)
                am = [(int(a), int(b)) for a, b in re.findall(r"yields=(\d+) kciclos=(\d+)", t)]
                soma("yield", n, [b / a for a, b in am])
            soma("ping", 32, [int(x) for x in re.findall(r"ret=0 kciclos=(\d+)", comando(v, "bench ping", 60))])
            t = comando(v, "bench disk", 300)
            am = [tuple(map(int, x)) for x in re.findall(r"bytes=(\d+) escrita=(\d+) leitura=(\d+) ret=(-?\d+)", t)]
            if len(am) != 90:
                raise RuntimeError("bench disk: " + t[-300:])
            for tam in (4096, 65536, 1048576):              # operacao que falhou nao entra no tempo, mas e contada
                bons = [x for x in am if x[0] == tam and x[3] == 0]
                erros.append({"versao": versao, "execucao": ex, "bytes": tam, "operacoes": 30, "erros": 30 - len(bons)})
                soma("escrita", tam, [x[1] for x in bons])
                soma("leitura", tam, [x[2] for x in bons])
    grava("nucleo_erros_" + versao, erros)
    grava("nucleo_" + versao, linhas)


def rede(versao):
    linhas = []
    for tam in (4096, 65536, 204800, 500000):
        med, certo = teste_fase3.baixar("rede", tam, REPETICOES)
        if len(med) != REPETICOES:
            raise RuntimeError("%d downloads de %d" % (len(med), REPETICOES))
        for k, (total, pausa, repetidos) in enumerate(med, 1):
            linhas.append({"versao": versao, "bytes": tam, "amostra": k, "total_ms": round(total, 3),
                           "maior_pausa_ms": round(pausa, 3), "segmentos_repetidos": repetidos, "arquivo_correto": int(certo)})
        print(tam, teste_fase3.resumo(med), "correto" if certo else "ARQUIVO ERRADO", flush=True)
    grava("rede_" + versao, linhas)


def variantes(versao):
    """cada mudanca da rede isolada, com um nucleo compilado para cada uma"""
    linhas = []
    with tempfile.TemporaryDirectory(prefix="migos_") as tmp:
        for nome, trocas in teste_fase3.VARIANTES.items():
            teste_fase3._compila(os.path.join(tmp, nome), trocas)
        for nome in teste_fase3.VARIANTES:
            # sem o aviso de janela, cada download leva cerca de 15 s
            vezes = 10 if nome == "tudo_sem_aviso" else REPETICOES
            med, certo = teste_fase3.baixar("rede", vezes=vezes, img=os.path.join(tmp, nome, "migOS.img"))
            if len(med) != vezes or not certo:
                raise RuntimeError("%s: %d downloads, arquivo correto: %s" % (nome, len(med), certo))
            print(nome, teste_fase3.resumo(med), flush=True)
            linhas += [{"variante": nome, "bytes": 204800, "amostra": k, "total_ms": round(a, 3), "maior_pausa_ms": round(b, 3),
                        "segmentos_repetidos": c} for k, (a, b, c) in enumerate(med, 1)]
    grava("variantes", linhas)


def cortes(versao):
    """5 execucoes: na versao antiga, o numero de escritas depende da carga do hospedeiro (o driver desiste cedo)"""
    linhas = []
    for ex in range(1, 6):
        a = teste_fase2.analisa_cortes("cortes_" + versao)
        if not a["confere"]:
            raise RuntimeError("a reproducao nao bate com o disco final")
        a["erros"] = "; ".join(a["erros"])
        linhas.append({"versao": versao, "execucao": ex, **a})
        print("%d de %d cortes invalidos" % (a["cortes_ruins"], a["cortes"]), flush=True)
    grava("cortes_" + versao, linhas)


# operacao, comando, texto esperado. Cada uma so termina quando o texto aparece
OPERACOES = [
    ("gravação de arquivo", "write t{i}.txt texto{n}", "com sucesso"), ("cópia de 1 MB", "cp dados.bin c.gb", "Copiado"),
    ("atualização de data", "touch t{i}.txt", ":/> "), ("download de 64 KB", "curl {url} f.bin", "HTTP 200"),
    ("ping", "ping 10.0.2.2 2", "2 recebidos"), ("criação de thread", "spawn w{n}", "sucesso"),
    ("trocas de tarefa", "bench ctx 8", "threads=8"), ("processo no anel 3", "ring3", "Encerrando via Syscall sys_exit"),
    ("acesso inválido no anel 3", "faultdemo", "Page Fault em CR2=0x00100000"),
    ("instrução privilegiada no anel 3", "gpfdemo", "Processo encerrado com segfault")]


def estabilidade(versao, minutos=30):
    """cada maquina sorteia operacoes. Falha: texto esperado ausente em 60 s, panico ou queda da maquina"""
    fim = time.time() + minutos * 60
    srv = teste_fase3.servidor(bytes(range(256)) * 256)
    url = "http://10.0.2.2:%d/f" % srv.server_port
    trava, totais, falhas, memoria = threading.Lock(), {}, [], []

    def uma(k):
        rnd, n, t0, medido = random.Random(k), 0, time.time(), 0
        with vm("estabilidade%d" % k) as v:
            v.boot()
            while time.time() < fim:
                if time.time() - t0 >= medido * 60:         # uma vez por minuto, com as threads ja encerradas
                    time.sleep(8)
                    m = comando(v, "meminfo", 60)
                    f, h = re.search(r"Livres: (\d+)", m), re.search(r"Heap Usado:\s+(\d+)", m)
                    with trava:
                        memoria.append({"versao": versao, "maquina": k, "minuto": medido, "frames_livres": f and int(f.group(1)),
                                        "heap_usado": h and int(h.group(1))})
                    medido += 1
                n += 1
                nome, c, alvo = rnd.choice(OPERACOES)
                c = c.format(i=n % 5, n=n, url=url)
                ok = v.esperar(alvo, v.digitar(c), 60) is not None and not panico(v)
                with trava:
                    t = totais.setdefault(nome, [0, 0])
                    t[0] += 1
                    t[1] += not ok
                    if not ok:
                        falhas.append("maquina %d, operacao %d (%s): %s" % (k, n, c, v.texto()[-300:]))
                if panico(v) or v.proc.poll() is not None:
                    return
                time.sleep(0.3)

    with ThreadPoolExecutor(4) as ex:
        list(ex.map(uma, range(1, 5)))
    srv.shutdown()
    for f in falhas[:20]:
        print("FALHA", f)
    grava("estabilidade_" + versao, [{"versao": versao, "maquinas": 4, "minutos": minutos, "operacao": n, "execucoes": q,
                                      "falhas": f} for n, (q, f) in sorted(totais.items())])
    grava("estabilidade_memoria_" + versao, sorted(memoria, key=lambda x: (x["maquina"], x["minuto"])))
    print("total: %d operacoes, %d falhas" % (sum(q for q, _ in totais.values()), len(falhas)))


def linhas(versao):
    grava("linhas_" + versao, [{"subsistema": n, "linhas": v} for n, v in do_migos().items()])


def ambiente(versao, caso):
    """em que programa, imagem e computador cada caso foi medido"""
    os.makedirs(DADOS, exist_ok=True)
    env = dict(os.environ, PATH=r"C:\w64devkit\bin;" + os.environ["PATH"])
    a = {"data": time.strftime("%Y-%m-%d"), "commit": saida("git", "rev-parse", "HEAD", cwd=RAIZ),
         "sistema": platform.platform(), "qemu": saida(QEMU, "--version").split("\n")[0],
         "gcc": saida("cmd", "/c", "gcc --version", env=env).split("\n")[0], "python": platform.python_version(),
         "imagem_sha256": hashlib.sha256(open(CONFIG["img"], "rb").read()).hexdigest(),
         "processador": saida("powershell", "-NoProfile", "-Command", "(Get-CimInstance Win32_Processor).Name")}
    p = os.path.join(DADOS, "ambiente_%s.json" % versao)
    todos = {}
    if os.path.exists(p):
        with open(p, encoding="utf-8") as f:
            todos = json.load(f)
    todos[caso] = a
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        json.dump(todos, f, indent=2, ensure_ascii=False)


CASOS = {f.__name__: f for f in (compilacao, boot, nucleo, rede, variantes, cortes, estabilidade, linhas)}

if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("casos", nargs="+", choices=list(CASOS))
    ap.add_argument("--antes", action="store_true")
    ap.add_argument("--minutos", type=float, default=30)
    a = ap.parse_args()
    os.makedirs(PASTA, exist_ok=True)
    if a.antes:
        CONFIG["img"] = imagem_antiga()
    for c in a.casos:
        t0 = time.time()
        print("== " + c, flush=True)
        CASOS[c]("antes" if a.antes else "depois", **({"minutos": a.minutos} if c == "estabilidade" else {}))
        ambiente("antes" if a.antes else "depois", c)
        print("   %.0f s" % (time.time() - t0), flush=True)
