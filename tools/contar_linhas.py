"""Conta linhas de codigo por subsistema, sem linhas em branco nem comentarios.

  python tools/contar_linhas.py                    migOS, so o que o build.ps1 compila
  python tools/contar_linhas.py PASTA [PASTA...]   qualquer outra arvore de fontes

A mesma regra vale para todos os sistemas comparados no artigo.
"""
import os
import re
import sys

RAIZ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
C, ASM = (".c", ".h", ".cc"), (".asm", ".s")

# subsistema: prefixos dos arquivos. O primeiro que casar vence
SUBSISTEMAS = [
    ("Inicializacao", ("boot/", "kernel/kernel.c", "include/kernel/boot_info.h", "include/kernel/kernel.h")),
    ("Processador e interrupcoes", ("kernel/arch/", "include/arch/")),
    ("Memoria", ("kernel/memory/", "include/kernel/pmm.h", "include/kernel/vmm.h", "include/kernel/kheap.h")),
    ("Tarefas e chamadas de sistema", ("kernel/task/", "kernel/syscall/", "include/kernel/task.h",
                                       "include/kernel/syscall.h", "include/kernel/sync.h")),
    ("Sistema de arquivos", ("kernel/fs/", "include/fs/")),
    ("Drivers", ("kernel/drivers/", "include/drivers/")),
    ("Rede e TLS", ("kernel/net/", "include/net/")),
    ("Interface grafica e navegador", ("kernel/gui/", "include/gui/")),
    ("Biblioteca C e shell", ("libc/", "shell/", "include/libc/", "include/shell/")),
    ("Aplicacoes, busca e instalador", ("kernel/", "include/")),
]
FORA = ("kernel/doom/", "include/doom/", "include/emulator/peanut_gb.h")   # codigo de terceiros


def linhas(caminho):
    with open(caminho, encoding="utf-8", errors="replace") as f:
        t = f.read()
    if caminho.lower().endswith(ASM):
        t = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group().count("\n"), t, flags=re.S)
        t = re.sub(r"(;|//|^\s*#(?!\s*(include|define|if|else|endif|undef))).*", "", t, flags=re.M)
    else:
        # comentarios fora de textos entre aspas
        t = re.sub(r"\"(?:\\.|[^\"\\\n])*\"|'(?:\\.|[^'\\\n])*'|/\*.*?\*/|//[^\n]*",
                   lambda m: m.group() if m.group()[0] in "\"'" else "\n" * m.group().count("\n"), t, flags=re.S)
    return sum(1 for x in t.split("\n") if x.strip())


def arquivos(pasta):
    for d, _, nomes in os.walk(pasta):
        for n in sorted(nomes):
            if n.lower().endswith(C + ASM):
                yield os.path.join(d, n)


def do_migos():
    """{subsistema: linhas} dos arquivos proprios"""
    r = {n: 0 for n, _ in SUBSISTEMAS}
    for pasta in ("boot", "kernel", "libc", "shell", "include"):
        for a in arquivos(os.path.join(RAIZ, pasta)):
            rel = os.path.relpath(a, RAIZ).replace(os.sep, "/")
            if not rel.startswith(FORA):
                r[next(n for n, p in SUBSISTEMAS if rel.startswith(p))] += linhas(a)
    return r


if __name__ == "__main__":
    if len(sys.argv) > 1:
        for p in sys.argv[1:]:
            v = [linhas(a) for a in arquivos(p)]
            print("%7d linhas em %3d arquivos  %s" % (sum(v), len(v), p))
    else:
        r = do_migos()
        for n, v in r.items():
            print("%7d  %s" % (v, n))
        print("%7d  total" % sum(r.values()))
