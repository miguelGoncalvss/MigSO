"""Testa o migOS no QEMU sem janela: digita comandos com "sendkey" e procura
o texto esperado na serial.

Uso:
  python tools/qemu_teste.py [--mem 256M] [--img migOS.img] [--log build/serial.log] PASSO...

Cada PASSO e um destes:
  "comando"             digita o comando e Enter
  "comando => texto"    digita e espera o texto aparecer depois do comando
  "comando =>! texto"   digita e exige que o texto NAO apareca em 3 s
  "@2.5"                espera 2,5 segundos

Sai com codigo 0 se tudo passou. Cada execucao usa porta e log proprios, entao
varias podem rodar ao mesmo tempo (menos as que medem tempo). A imagem e aberta
com snapshot=on; use --gravar para testar persistencia, sempre numa copia.
"""
import argparse
import os
import socket
import subprocess
import sys
import time

QEMU = os.environ.get("QEMU", r"C:\Program Files\qemu\qemu-system-i386.exe")
RAIZ = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BOOT_OK = "inicializado com sucesso"

TECLAS = {" ": "spc", "\n": "ret", "-": "minus", "=": "equal", ".": "dot", ",": "comma",
          "/": "slash", ";": "semicolon", "'": "apostrophe", "\\": "backslash",
          "[": "bracket_left", "]": "bracket_right", "`": "grave_accent"}
COM_SHIFT = dict(zip('!@#$%^&*()_+:"<>?|{}~', "1234567890-=;',./\\[]`"))


def tecla(c):
    if c in COM_SHIFT:
        return "shift-" + tecla(COM_SHIFT[c])
    if c.isupper():
        return "shift-" + c.lower()
    return TECLAS.get(c, c)


class VM:
    _portas = set()     # ja usadas neste processo: duas maquinas abertas juntas nao podem escolher a mesma

    def __init__(self, img=None, mem="256M", log=None, gravar=False, extra=(), drive=None):
        self.img = img or os.path.join(RAIZ, "migOS.img")
        self.porta = None
        while self.porta is None or self.porta in VM._portas:
            with socket.socket() as s:
                s.bind(("127.0.0.1", 0))
                self.porta = s.getsockname()[1]
        VM._portas.add(self.porta)
        self.log = log or os.path.join(RAIZ, "build", "serial_%d.log" % self.porta)
        if os.path.exists(self.log):
            os.remove(self.log)
        # drive: opcoes proprias do disco de boot (ex.: registro de escritas, erro simulado)
        drive = drive or "format=raw,file=" + self.img + ("" if gravar else ",snapshot=on")
        self.proc = subprocess.Popen(
            [QEMU, "-m", mem, "-vga", "none",
             "-device", "VGA,vgamem_mb=32,edid=on,xres=1280,yres=720",
             "-netdev", "user,id=net0", "-device", "e1000,netdev=net0",
             # Sem o audio dsound, o QEMU no Windows entrega ~65 ticks/s do PIT em vez de 100
             "-audiodev", "dsound,id=snd0", "-machine", "pcspk-audiodev=snd0",
             "-drive", drive, "-serial", "file:" + self.log,
             "-monitor", "tcp:127.0.0.1:%d,server,nowait" % self.porta,
             "-display", "none", "-no-reboot", *extra])
        self.mon = None
        for _ in range(100):
            try:
                self.mon = socket.create_connection(("127.0.0.1", self.porta), 1)
                break
            except OSError:
                if self.proc.poll() is not None:
                    raise RuntimeError("o QEMU fechou ao iniciar")
                time.sleep(0.1)
        if not self.mon:
            self.fechar()
            raise RuntimeError("sem conexao com o monitor do QEMU")

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.fechar()

    def texto(self, inicio=0):
        try:
            with open(self.log, "rb") as f:
                f.seek(inicio)
                return f.read().decode("latin-1").replace("\r", "")
        except FileNotFoundError:
            return ""

    def pos(self):
        return os.path.getsize(self.log) if os.path.exists(self.log) else 0

    def monitor(self, linha):
        self.mon.sendall((linha + "\n").encode())

    def digitar(self, texto):
        """Digita o texto e Enter. Devolve a posicao do log logo antes do Enter."""
        for c in texto:
            self.monitor("sendkey %s 20" % tecla(c))
            time.sleep(0.04)
        time.sleep(0.1)
        p = self.pos()
        self.monitor("sendkey ret 20")
        return p

    def esperar(self, alvo, inicio=0, limite=20):
        """Espera o alvo na serial. Devolve os segundos esperados, ou None."""
        t0 = time.time()
        while time.time() - t0 < limite:
            if alvo in self.texto(inicio):
                return time.time() - t0
            if self.proc.poll() is not None:
                return time.time() - t0 if alvo in self.texto(inicio) else None
            time.sleep(0.05)
        return None

    def boot(self, limite=60):
        t = self.esperar(BOOT_OK, 0, limite)
        if t is None:
            raise RuntimeError("o boot nao terminou em %d s" % limite)
        time.sleep(1)  # shell_init e o primeiro prompt
        return t

    def fechar(self):
        """Encerra so o QEMU que este objeto abriu."""
        try:
            if self.mon:
                self.monitor("quit")
            self.proc.wait(5)
        except (OSError, subprocess.TimeoutExpired):
            self.proc.kill()
            self.proc.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--mem", default="256M")
    ap.add_argument("--img")
    ap.add_argument("--log")
    ap.add_argument("--gravar", action="store_true", help="sem snapshot (use numa copia)")
    ap.add_argument("--limite", type=float, default=20, help="segundos por espera")
    ap.add_argument("passos", nargs="*")
    a = ap.parse_args()
    falhas = 0
    with VM(a.img, a.mem, a.log, a.gravar) as vm:
        print("[OK] boot em %.1f s (-m %s)" % (vm.boot(), a.mem))
        for passo in a.passos:
            if passo.startswith("@"):
                time.sleep(float(passo[1:]))
                continue
            cmd, sep, alvo = passo.partition(" =>")
            negado = alvo.startswith("!")
            alvo = alvo.lstrip("!").strip()
            p = vm.digitar(cmd)
            if not sep:
                time.sleep(0.5)
                continue
            t = vm.esperar(alvo, p, 3 if negado else a.limite)
            ok = (t is None) == negado
            falhas += not ok
            print("[%s] %s%s" % ("OK" if ok else "FALHA", passo,
                                 "" if t is None else " (%.1f s)" % t))
        time.sleep(0.3)
        print("----- serial -----")
        print(vm.texto())
    return 1 if falhas else 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    sys.exit(main())
