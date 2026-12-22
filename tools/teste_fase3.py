"""Fase 3: rede. Baixa arquivos de um servidor HTTP local e mede pela captura de pacotes.

  python tools/teste_fase3.py              downloads, carga e rede basica (precisa de internet)
  python tools/teste_fase3.py variantes    mede cada mudanca isolada (compila 5 kernels, leva alguns minutos)

"variantes" usa o build.ps1, que fecha qualquer QEMU aberto.
"""
import http.server
import os
import re
import shutil
import struct
import subprocess
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor

from comum import CONFIG, PASTA, comando, conteudo, copia, le, principal, vm
from qemu_teste import RAIZ


def servidor(dados):
    class Resposta(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def do_GET(self):
            self.send_response(200)
            self.send_header("Content-Length", str(len(dados)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(dados)

        def log_message(self, *_):
            pass
    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Resposta)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s


def conexoes(captura, porta):
    """le o pcap e devolve, por conexao, tempo total e maior pausa (ms) e segmentos repetidos"""
    d, pos, por_porta = le(captura), 24, {}
    while pos + 16 <= len(d):
        s, us, tam, _ = struct.unpack_from("<IIII", d, pos)
        q = d[pos + 16:pos + 16 + tam]
        pos += 16 + tam
        if len(q) < 54 or q[12:14] != b"\x08\x00" or q[23] != 6:
            continue                                        # so TCP sobre IPv4
        ip = (q[14] & 15) * 4
        orig, dest, seq, _, desl = struct.unpack_from(">HHIIB", q, 14 + ip)
        dados = struct.unpack_from(">H", q, 16)[0] - ip - (desl >> 4) * 4
        if porta in (orig, dest):
            por_porta.setdefault(dest if orig == porta else orig, []).append((s * 1000 + us / 1000, orig == porta, seq, dados))
    r = []
    for pacotes in por_porta.values():
        dados = [p for p in pacotes if p[1] and p[3] > 0]
        if dados:
            t = [pacotes[0][0]] + [p[0] for p in dados]
            r.append((t[-1] - t[0], max(b - a for a, b in zip(t, t[1:])), len(dados) - len({p[2] for p in dados})))
    return r


def baixar(nome, tamanho=200 * 1024, vezes=10, antes=None, img=None):
    """(conexoes medidas, arquivo no disco igual ao enviado)"""
    dados = bytes((i * 7 + i // 251) & 255 for i in range(tamanho))
    srv = servidor(dados)
    porta = srv.server_port
    cap = os.path.join(PASTA, nome + ".pcap")
    disco = copia(nome, le(img) if img else None)
    with vm(nome, disco, gravar=True,
            extra=("-object", "filter-dump,id=f0,netdev=net0,file=" + cap.replace("\\", "/"))) as v:
        v.boot()
        if antes:
            comando(v, antes)
        for _ in range(vezes):
            comando(v, "curl http://10.0.2.2:%d/f f.bin" % porta, 40)
    srv.shutdown()
    med, certo = conexoes(cap, porta), conteudo(le(disco)).get("f.bin") == dados
    os.remove(cap)
    os.remove(disco)
    return med, certo


def mediana(v):
    return sorted(v)[len(v) // 2]


def resumo(med):
    return "%d downloads: mediana %.0f ms, maximo %.0f ms, maior pausa %.0f ms, repetidos por download %d" % (
        len(med), mediana([m[0] for m in med]), max(m[0] for m in med), max(m[1] for m in med), mediana([m[2] for m in med]))


def downloads(r):
    """10 downloads de 200 KB sem pausa acima de 200 ms"""
    med, certo = baixar("downloads")
    r.ok(len(med) == 10 and max(m[1] for m in med) <= 200, resumo(med))
    r.ok(certo, "arquivo no disco igual ao enviado, byte a byte")


def downloads_com_carga(r):
    """os mesmos downloads com o bench hog ocupando a CPU (a pausa inclui a vez do shell no escalonador)"""
    med, certo = baixar("carga", antes="bench hog")
    r.info(resumo(med))
    r.ok(len(med) == 10 and certo, "todos completos e arquivo correto")


def rede_basica(r):
    """DHCP, ping, nslookup e HTTPS"""
    with vm("rede_basica") as v:
        v.boot()
        r.ok("CONECTADO" in v.texto(), "DHCP no boot")
        for c, alvo in (("ping 10.0.2.2", "4 recebidos"), ("nslookup example.com", "Endereco IPv4"),
                        ("curl https://example.com", "HTTP 200"), ("dhcp", "DHCPACK confirmado")):
            resp = comando(v, c, 30)
            r.ok(alvo in resp, c + ("" if alvo in resp else " -> " + resp[:150]))


# ------------------------------------------------------------ cada mudanca isolada
DRIVER, CABECALHO, TCP = "kernel/drivers/net/e1000.c", "include/drivers/e1000.h", "kernel/net/tcp.c"
SEM_IRQ = (DRIVER, "uint8_t irq = g_nic.irq_line;", "uint8_t irq = 0xFF;")
ANEL_32 = (CABECALHO, "E1000_NUM_RX_DESC   256", "E1000_NUM_RX_DESC   32")
VAGAS_4 = (TCP, "TCP_OOO_SLOTS 48", "TCP_OOO_SLOTS 4")
SEM_AVISO = (TCP, "if (tcp_is_open(sock) &&", "if (0 && tcp_is_open(sock) &&")
VARIANTES = {"so_interrupcao": (ANEL_32, VAGAS_4), "so_vagas": (SEM_IRQ, ANEL_32), "so_anel": (SEM_IRQ, VAGAS_4),
             "tudo_sem_interrupcao": (SEM_IRQ,), "tudo_sem_aviso": (SEM_AVISO,)}


def _compila(pasta, trocas):
    for arq in subprocess.run(["git", "ls-files"], cwd=RAIZ, capture_output=True, text=True, check=True).stdout.splitlines():
        if not arq.startswith(('docs/', '"docs/', "DOOM1.WAD")):
            os.makedirs(os.path.dirname(os.path.join(pasta, arq)), exist_ok=True)
            shutil.copy2(os.path.join(RAIZ, arq), os.path.join(pasta, arq))
    for arq, de, para in trocas:
        p = os.path.join(pasta, arq)
        with open(p, encoding="utf-8", newline="") as f:
            s = f.read()
        if s.count(de) != 1:
            raise RuntimeError("trecho nao encontrado em %s: %s" % (arq, de))
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(s.replace(de, para))
    b = subprocess.run(["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "build.ps1", "-NoRun", "-DirectBoot"],
                       cwd=pasta, capture_output=True, text=True, errors="replace")
    if b.returncode:
        raise RuntimeError("falha ao compilar: " + (b.stdout + b.stderr)[-500:])


def variantes(r):
    """efeito de cada mudanca da Fase 3, com um kernel compilado para cada uma"""
    with tempfile.TemporaryDirectory(prefix="migos_") as tmp:
        with ThreadPoolExecutor(3) as ex:
            list(ex.map(lambda n: _compila(os.path.join(tmp, n), VARIANTES[n]), VARIANTES))
        for nome in [*VARIANTES, "tudo"]:
            img = CONFIG["img"] if nome == "tudo" else os.path.join(tmp, nome, "migOS.img")
            # sem o aviso de janela cada download leva cerca de 15 s: bastam 3
            med, certo = baixar(nome, vezes=3 if nome == "tudo_sem_aviso" else 10, img=img)
            r.ok(certo, "%-21s %s" % (nome, resumo(med)))
            if nome.startswith("tudo") and nome != "tudo_sem_aviso":
                r.info("%-21s 300 bytes: %s" % ("", resumo(baixar(nome, 300, img=img)[0])))


if __name__ == "__main__":
    principal(__doc__, [(1, [downloads, downloads_com_carga, rede_basica])], extras=[variantes])
