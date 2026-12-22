"""Resume dados/*.csv: n, media, mediana, desvio padrao, minimo e maximo de cada medida.

  python tools/analisar.py           escreve dados/resumo.md e os numeros do artigo (docs/artigo_reic/medidas.tex)
  python tools/analisar.py --tela    so mostra
"""
import csv
import os
import statistics as st
import sys

RAIZ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DADOS = os.path.join(RAIZ, "dados")
ARTIGO = os.path.join(RAIZ, "docs", "artigo_reic", "medidas.tex")


def le(nome):
    p = os.path.join(DADOS, nome + ".csv")
    if not os.path.exists(p):
        return []
    with open(p, encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f))


def grupos(linhas, *chaves):
    g = {}
    for x in linhas:
        g.setdefault(tuple(x[c] for c in chaves), []).append(x)
    return g


def resumo(v):
    v = [float(x) for x in v]
    return {"n": len(v), "media": st.mean(v), "mediana": st.median(v), "dp": st.stdev(v) if len(v) > 1 else 0.0,
            "min": min(v), "max": max(v)}


def medidas():
    """[(medida, unidade, resumo)] de todos os experimentos com repeticao"""
    r = []
    b = le("boot_depois")
    for c, u in (("ate_kernel_ms", "ms"), ("ate_pronto_ms", "ms"), ("ram_usada_kb", "KB"), ("mhz_estimado_no_boot", "MHz")):
        if b:
            r.append(("boot: " + c, u, resumo(x[c] for x in b)))
    if b:
        r.append(("boot: kernel ate pronto", "ms", resumo(float(x["ate_pronto_ms"]) - float(x["ate_kernel_ms"]) for x in b)))
    for ver in ("antes", "depois"):
        for (m, p), ls in grupos(le("nucleo_" + ver), "medida", "parametro").items():
            r.append(("%s: %s %s" % (ver, m, p), "us", resumo(x["us"] for x in ls)))
            if m in ("escrita", "leitura"):
                r.append(("%s: taxa de %s %s" % (ver, m, p), "MB/s", resumo(int(p) / float(x["us"]) for x in ls)))
        for (t,), ls in grupos(le("rede_" + ver), "bytes").items():
            r.append(("%s: download %s" % (ver, t), "ms", resumo(x["total_ms"] for x in ls)))
            r.append(("%s: vazao %s" % (ver, t), "Mbit/s", resumo(int(t) * 8 / 1000 / float(x["total_ms"]) for x in ls)))
            r.append(("%s: maior pausa %s" % (ver, t), "ms", resumo(x["maior_pausa_ms"] for x in ls)))
            r.append(("%s: repetidos %s" % (ver, t), "segmentos", resumo(x["segmentos_repetidos"] for x in ls)))
    c = le("compilacao")
    if c:
        r.append(("compilacao completa", "s", resumo(x["segundos"] for x in c)))
        r.append(("tamanho do kernel", "bytes", resumo(x["kernel_bytes"] for x in c)))
    return r


def texto():
    s = ["# Resumo das medidas", "", "Gerado por `tools/analisar.py` a partir dos CSV desta pasta.", "",
         "| Medida | Unidade | n | Média | Mediana | Desvio padrão | Mínimo | Máximo |", "|---|---|---|---|---|---|---|---|"]
    s += ["| %s | %s | %d | %s |" % (m, u, x["n"], " | ".join("%.4g" % x[k] if abs(x[k]) < 1e4 else "%.0f" % x[k]
                                                            for k in ("media", "mediana", "dp", "min", "max"))) for m, u, x in medidas()]
    for nome in ("cortes_antes", "cortes_depois", "estabilidade_depois", "linhas_depois"):
        ls = le(nome)
        if ls:
            s += ["", "## " + nome, "", "| " + " | ".join(ls[0]) + " |", "|" + "---|" * len(ls[0])]
            s += ["| " + " | ".join(x.values()) + " |" for x in ls]
    return "\n".join(s) + "\n"


def numero(x):
    """tres algarismos significativos, ou milhares separados por ponto"""
    if x == int(x) or abs(x) >= 100:
        return "{:,.0f}".format(x).replace(",", ".")
    s = "%.*f" % (1 if abs(x) >= 10 else 2, x)
    return s.replace(".", ",")


def latex():
    """valores citados no artigo como \\med{chave}"""
    v, linha = {}, {}

    def poe(chave, valores, escala=1.0):
        r = resumo(float(x) * escala for x in valores)
        linha[chave] = r["n"]
        for k in ("media", "mediana", "dp", "min", "max"):
            v[chave + "." + k] = r[k]
        v[chave + ".n"] = r["n"]

    c, b = le("compilacao"), le("boot_depois")
    poe("compilacao", [x["segundos"] for x in c])
    poe("boot.kernel", [x["ate_kernel_ms"] for x in b])
    poe("boot.nucleo", [float(x["ate_pronto_ms"]) - float(x["ate_kernel_ms"]) for x in b])
    poe("mhz", [x["mhz_estimado_no_boot"] for x in b])
    for nome, linhas, campo in (("tamanho do kernel", c, "kernel_bytes"), ("memoria no boot", b, "ram_usada_kb")):
        if len({x[campo] for x in linhas}) != 1:
            raise SystemExit("o artigo afirma que nao varia: " + nome)
    v["kernel.bytes"], v["ram.mb"] = int(c[0]["kernel_bytes"]), int(b[0]["ram_usada_kb"]) / 1024
    tam = {"4096": "4k", "65536": "64k", "204800": "200k", "500000": "500k", "1048576": "1m"}
    troca = []
    for ver in ("depois", "antes"):
        pre = "" if ver == "depois" else "antes."
        for (m, p), ls in grupos(le("nucleo_" + ver), "medida", "parametro").items():
            us = [float(x["us"]) for x in ls]
            if m == "yield":
                poe(pre + "troca" + p, us)
                if ver == "depois":
                    q = st.quantiles(us, n=4)
                    troca.append("%s %.4f %.4f %.4f" % (p, q[1], q[2] - q[1], q[1] - q[0]))
            elif m == "ping":
                poe(pre + "ping", us)
            else:
                if ver == "depois":
                    poe(m + tam[p], [int(p) / x for x in us])
                poe(ver + "." + m + tam[p], us, 0.001)
        for (t,), ls in grupos(le("rede_" + ver), "bytes").items():
            poe(pre + "rede" + tam[t], [x["total_ms"] for x in ls])
            poe(ver + ".rede" + tam[t], [x["total_ms"] for x in ls])
            poe(pre + "vazao" + tam[t], [int(t) * 8 / 1000 / float(x["total_ms"]) for x in ls])
            poe(pre + "pausa" + tam[t], [x["maior_pausa_ms"] for x in ls])
            v["%s.repetidos%s" % (ver, tam[t])] = st.median(int(x["segmentos_repetidos"]) for x in ls)
        c = le("cortes_" + ver)
        for chave, campo in (("total", "cortes"), ("ruins", "cortes_ruins"), ("perdas", "perdas"), ("perdasruins", "perdas_ruins")):
            v["cortes.%s.%s" % (ver, chave)] = sum(int(x[campo]) for x in c)
        v["cortes.%s.ensaios" % ver] = len(c)
        pct = [100 * int(x["cortes_ruins"]) / int(x["cortes"]) for x in c]
        v["cortes.%s.pctmin" % ver], v["cortes.%s.pctmax" % ver] = min(pct), max(pct)
    n = {x["subsistema"]: int(x["linhas"]) for x in le("linhas_depois")}
    for chave, partes in (("boot", ["Inicializacao"]), ("cpu", ["Processador e interrupcoes"]), ("memoria", ["Memoria"]),
                          ("tarefas", ["Tarefas e chamadas de sistema"]), ("fs", ["Sistema de arquivos"]), ("drivers", ["Drivers"]),
                          ("rede", ["Rede e TLS"]), ("total", list(n)), ("nucleo", list(n)[:5]),
                          ("apps", ["Interface grafica e navegador", "Biblioteca C e shell", "Aplicacoes, busca e instalador"])):
        v["linhas." + chave] = sum(n[p] for p in partes)
    for (nome,), ls in grupos(le("variantes"), "variante").items():
        poe("var." + nome, [x["total_ms"] for x in ls])
        poe("var.%s.pausa" % nome, [x["maior_pausa_ms"] for x in ls])
    def barras(medida, tamanhos):
        r = []
        for nome, t in tamanhos:
            x, y = v["antes.%s%s.mediana" % (medida, t)], v["depois.%s%s.mediana" % (medida, t)]
            v["razao.%s%s" % (medida, t)] = x / y
            r.append("%s; %.4f; %s; %.4f; %s" % (nome, x, numero(x), y, numero(y)))
        return r
    escrita = barras("escrita", (("4 KB", "4k"), ("64 KB", "64k"), ("1 MB", "1m")))
    rede = barras("rede", (("4 KB", "4k"), ("64 KB", "64k"), ("200 KB", "200k"), ("500 KB", "500k")))
    e = le("estabilidade_depois")
    v["estab.minutos"] = float(e[0]["minutos"])
    v["estab.total"], v["estab.falhas"] = sum(int(x["execucoes"]) for x in e), sum(int(x["falhas"]) for x in e)
    s = ["% gerado por tools/analisar.py a partir de dados/*.csv: nao editar",
         "\\makeatletter",
         "\\newcommand{\\med}[1]{\\ifcsname m@#1\\endcsname\\csname m@#1\\endcsname\\else\\GenericError{}{valor ausente: #1}{}{}\\fi}",
         "\\newcommand{\\meden}[1]{\\ifcsname e@#1\\endcsname\\csname e@#1\\endcsname\\else\\GenericError{}{valor ausente: #1}{}{}\\fi}",
         "\\newcommand{\\linha}[2]{#1 & \\med{#2.n} & \\med{#2.media} & \\med{#2.mediana} & \\med{#2.dp} \\\\}"]
    for k, x in sorted(v.items()):
        pt = numero(x)
        s.append("\\@namedef{m@%s}{%s}" % (k, pt))
        s.append("\\@namedef{e@%s}{%s}" % (k, pt.translate(str.maketrans(",.", ".,"))))
    s += ["\\makeatother", "\\pgfplotstableread{", "n mediana mais menos"] + troca + ["}\\dadosTroca"]
    s += ["\\pgfplotstableread[col sep=semicolon]{", "t; antes; rantes; depois; rdepois"] + escrita + ["}\\dadosEscrita"]
    s += ["\\pgfplotstableread[col sep=semicolon]{", "t; antes; rantes; depois; rdepois"] + rede + ["}\\dadosRede"]
    s += ["\\newcommand{\\linhasEstab}{%"]
    s += ["%s & %s & %s \\\\" % (x["operacao"][0].upper() + x["operacao"][1:], numero(int(x["execucoes"])), x["falhas"]) for x in e] + ["}"]
    return "\n".join(s) + "\n"


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    t = texto()
    print(t)
    if "--tela" not in sys.argv:
        with open(os.path.join(DADOS, "resumo.md"), "w", encoding="utf-8", newline="\n") as f:
            f.write(t)
        with open(ARTIGO, "w", encoding="utf-8", newline="\n") as f:
            f.write(latex())
