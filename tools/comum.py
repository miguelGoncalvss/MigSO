"""Partes comuns dos testes por fase: execucao dos casos, comandos no shell e leitura do MIGFS."""
import argparse
import os
import shutil
import struct
import sys
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

from qemu_teste import RAIZ, VM

PASTA = os.path.join(RAIZ, "build", "testes")   # logs e copias das imagens (ignorada pelo git)
CONFIG = {"img": os.path.join(RAIZ, "migOS.img")}
SETOR = 512
SUPERBLOCO, TABELA, DADOS = 1025, 1026, 1035
MAGIC = 0x4D494746


# ------------------------------------------------------------ execucao dos casos
class Relato:
    def __init__(self):
        self.linhas, self.falhas = [], 0

    def info(self, texto):
        self.linhas.append("       " + texto)

    def ok(self, passou, texto):
        self.falhas += not passou
        self.linhas.append(("[OK]    " if passou else "[FALHA] ") + texto)


def _executa(caso):
    r = Relato()
    try:
        caso(r)
    except Exception:
        r.ok(False, "erro no teste: " + traceback.format_exc())
    return r


def principal(descricao, grupos, extras=()):
    """grupos: lista de (casos em paralelo, [casos]). extras: casos que so rodam se pedidos pelo nome."""
    todos = {c.__name__: c for _, casos in grupos for c in casos}
    todos.update({c.__name__: c for c in extras})
    ap = argparse.ArgumentParser(description=descricao, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("casos", nargs="*", help="so estes casos: " + ", ".join(todos))
    ap.add_argument("--img", help="imagem a testar (padrao: migOS.img compilada com -DirectBoot)")
    a = ap.parse_args()
    ruins = [c for c in a.casos if c not in todos]
    if ruins:
        ap.error("caso desconhecido: " + ", ".join(ruins))
    if a.img:
        CONFIG["img"] = os.path.abspath(a.img)
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    os.makedirs(PASTA, exist_ok=True)
    if a.casos:
        grupos = [(n, [c for c in casos if c.__name__ in a.casos]) for n, casos in grupos]
        grupos.append((1, [c for c in extras if c.__name__ in a.casos]))

    falhas, t0 = 0, time.time()
    for paralelos, casos in grupos:
        with ThreadPoolExecutor(paralelos) as ex:
            for caso, r in zip(casos, ex.map(_executa, casos)):
                print("== %s: %s" % (caso.__name__, (caso.__doc__ or "").strip()))
                print("\n".join(r.linhas), flush=True)
                falhas += r.falhas
    print("\n%s em %.0f s" % ("TUDO OK" if not falhas else "%d FALHA(S)" % falhas, time.time() - t0))
    sys.exit(1 if falhas else 0)


# ------------------------------------------------------------ maquina virtual
def log(nome):
    return os.path.join(PASTA, nome + ".log")


def copia(nome, dados=None):
    """copia gravavel da imagem testada, ou imagem nova com os dados passados"""
    p = os.path.join(PASTA, nome + ".img")
    if dados is None:
        shutil.copyfile(CONFIG["img"], p)
    else:
        with open(p, "wb") as f:
            f.write(dados)
    return p


def vm(nome, img=None, **kw):
    return VM(img=img or CONFIG["img"], log=log(nome), **kw)


def comando(v, c, limite=20):
    """executa no shell e devolve a resposta em uma linha"""
    p = v.digitar(c)
    fim = time.time() + limite
    while time.time() < fim:
        linhas = v.texto(p).split("\n")[1:]
        if linhas and linhas[-1].endswith(":/> "):
            return " | ".join(x for x in linhas[:-1] if x)
        if v.proc.poll() is not None:
            break
        time.sleep(0.02)
    return "SEM RESPOSTA: " + v.texto(p)[-200:]


def panico(v):
    return "PANIC" in v.texto()


# ------------------------------------------------------------ MIGFS dentro da imagem
def le(caminho=None):
    with open(caminho or CONFIG["img"], "rb") as f:
        return bytearray(f.read())


def tabela(d):
    """[(nome, tamanho, setor inicial, setores, posicao)] dos arquivos em uso"""
    r = []
    for i in range(64):
        o = TABELA * SETOR + i * 64
        tam, _, ini, cont, uso = struct.unpack_from("<5I", d, o + 32)
        if uso:
            r.append((d[o:o + 32].split(b"\0")[0].decode("latin-1"), tam, ini, max(cont, (tam + 511) // 512), i))
    return r


def conteudo(d):
    return {n: bytes(d[ini * SETOR:ini * SETOR + t]) if t else b"" for n, t, ini, _, _ in tabela(d)}


def defeitos(d):
    """erros de estrutura do MIGFS: assinatura, limites e arquivos sobrepostos"""
    e = []
    if struct.unpack_from("<I", d, SUPERBLOCO * SETOR)[0] != MAGIC:
        e.append("superbloco invalido")
    ext = sorted((ini, ini + c, n) for n, _, ini, c, _ in tabela(d) if c)
    e += ["fora do disco: " + n for a, b, n in ext if a < DADOS or b > len(d) // SETOR]
    e += ["sobrepostos: %s e %s" % (x[2], y[2]) for x, y in zip(ext, ext[1:]) if x[1] > y[0]]
    return e


def acrescenta(d, nome, dados, setor, tamanho=None):
    """cria um arquivo direto na imagem. Devolve a posicao da entrada na tabela"""
    tamanho = len(dados) if tamanho is None else tamanho
    i = min(set(range(64)) - {x[4] for x in tabela(d)})
    o = TABELA * SETOR + i * 64
    d[o:o + 64] = nome.encode().ljust(32, b"\0") + struct.pack("<8I", tamanho, 0, setor, (tamanho + 511) // 512, 1, 1, 1, 0)
    d[setor * SETOR:setor * SETOR + len(dados)] = dados
    return i


def fim_dos_dados(d):
    return max(ini + c for _, _, ini, c, _ in tabela(d))
