# migOS (v0.6) — Sistema Operacional Educacional Bare-Metal x86 (IA-32)

O **migOS** é um sistema operacional monolítico de 32 bits desenvolvido inteiramente do zero (*bare-metal*) para a arquitetura x86, utilizando C (padrão GNU99 *freestanding*) e Assembly NASM — sem GRUB, sem Multiboot e sem bibliotecas do sistema hospedeiro.

Concebido na disciplina de **Sistemas Operacionais (2026)**, o projeto evoluiu para a versão **v0.6**, executando tanto no **QEMU** quanto diretamente em **computadores e notebooks reais pré-2015**, incorporando bootloader em dois estágios (E820 + VESA VBE/EDID Widescreen), aceleração de vídeo PAT Write-Combining + SSE2, armazenamento IDE/SATA AHCI, instalador gráfico estilo Windows (**migOS Setup**), gravador de pendrive USB, interface gráfica System 7 em **Full HD 1920x1080** e uma **pilha de rede bare-metal completa inspirada no Linux** (driver **Intel e1000 DMA**, Ethernet/ARP/IPv4/ICMP/UDP/DHCP/DNS, firewall **migFW**, privacidade **migShield** e analisador de pacotes **migShark** estilo Wireshark).

> **Documentação Técnica e Artigo IEEE**:
> - [**TUTORIAL.md — Guia Completo de Construção do Zero e Portabilidade entre Hardwares**](TUTORIAL.md)
> - [**docs/artigo_tutorial_ieee.tex — Artigo Científico em LaTeX (Padrão IEEE Conference)**](docs/artigo_tutorial_ieee.tex) ([PDF compilado](docs/artigo_tutorial_ieee.pdf))
> - [**docs/evolucao_v06_e_instalador.txt — Registro Completo de Evolução v0.6 e Instalador**](docs/evolucao_v06_e_instalador.txt)
> - [**docs/Prints/README_PRINTS.txt — Catálogo das 30 Capturas de Tela em 1920x1080**](docs/Prints/README_PRINTS.txt)

---

## Principais Subsistemas da Arquitetura (v0.6)

### 1. Bootloader Próprio em Dois Estágios (MBR + Stage 2 E820/VBE+EDID)
- **Stage 1 (`boot/boot.asm` — 512 bytes, LBA 0)**: carrega o Stage 2 via extensão LBA da BIOS (`INT 13h AH=42h`).
- **Stage 2 (`boot/stage2.asm` — 4 KB, LBAs 1..8)**:
  - Ativa a linha **A20** e consulta o mapa real de memória física via **BIOS `INT 15h AX=E820h`** (até 4 GB).
  - Carrega o kernel diretamente em **1 MB (`0x00100000`)** via *bounce buffer*, eliminando o teto de 640 KB da RAM baixa.
  - Lê o **EDID nativo do monitor** via VBE DDC (`INT 10h AX=4F15h`) e seleciona automaticamente o melhor modo gráfico linear 32-bit (**1920x1080**, **2560x1440**, **1600x900**, **1366x768**, **1280x720** ou **1024x768**), com adaptador imediato via PCI BAR2 EDID + BGA no kernel (`fb.c`) e suporte a troca dinâmica em tempo real (`display` / `res`).

### 2. Memória, CPU, Multitarefa e Isolamento Ring 0 / Ring 3
- **PMM + VMM (2 níveis) + KHeap Next-Fit**: gerenciamento real via E820, `vmm_ioremap()` com **PAT Write-Combining (WC)** para VRAM e *Uncacheable* para registradores MMIO PCI (`e1000`, `AHCI`).
- **Telemetria de CPU**: CPUID completo, ativação de **SSE/SSE2 128-bit**, calibração RDTSC via PIT 100 Hz, temperatura digital Intel MSR e perfis de energia (`balanced`, `performance`, `powersave`).
- **Multitarefa Preemptiva & Ring 3**: escalonador Round-Robin (PIT 100 Hz), syscalls (`int 0x80`) e isolamento de falhas (`#PF` / `#GP`) encerrando apenas processos infratores em modo usuário.

### 3. Armazenamento Unificado (IDE + SATA AHCI) e Instalador Gráfico (`migOS Setup`)
- Drivers **ATA/IDE multi-drive** (`0xEC IDENTIFY`) e **SATA AHCI com DMA EXT** unificados sob `disk.c` + **MIGFS** persistente + `/system.cfg`.
- Assistente gráfico fullscreen **migOS Setup** (`setup.c`) com 6 telas (Boas-vindas, Verificação de Hardware, Seleção de Disco com confirmação, Personalização, Gravação ao vivo com barra de progresso e Verificação MBR/MIGFS), além do gravador de pendrive USB no Windows (`create_usb.ps1`).

### 4. Subsistema de Rede, Firewall, Privacidade e Análise de Pacotes (Inspirado no Linux & Wireshark)
Todo o subsistema de rede opera em *bare-metal* diretamente sobre o barramento PCI, conectando-se à rede real do computador hospedeiro via QEMU (*user-mode networking* `-netdev user -device e1000`) ou diretamente em placas Intel PRO/1000 reais:

- **Driver PCI Intel PRO/1000 (`e1000.c`)**:
  - Varredura PCI (`Class 0x02`), identificação de placas (Intel PRO/1000 `82540EM`/I217-I219, Realtek RTL8139/RTL8168, Broadcom, Atheros, VirtIO), mapeamento MMIO `BAR0` sem cache, leitura do endereço **MAC real** da EEPROM/`RAL0`/`RAH0`, detecção de link físico (**1000 Mbps Full-Duplex**) e anéis **DMA** (32 descritores RX + 8 descritores TX).
- **Pilha TCP/IP Lite (`net.c` — interface `eth0`)**:
  - **Ethernet II** e **ARP (RFC 826)** com cache de 16 entradas, resolução ativa e resposta automática.
  - **IPv4 (RFC 791)** com checksum RFC 1071 e **ICMP (RFC 792)** com comando `ping` real (RTT via PIT 100 Hz) e resposta automática a pings.
  - **UDP (RFC 768)** + **Cliente DHCP 4-way (RFC 2131)** (`DISCOVER → OFFER → REQUEST → ACK`) obtendo automaticamente IPv4, Máscara, Gateway e DNS no boot.
  - **Resolvedor DNS real (RFC 1035 — UDP/53)** para consultas como `nslookup google.com` e `ping google.com`.
- **Firewall Bare-Metal (`migFW` — `net_sec.c`)**:
  - Filtragem real nos hooks `RX`/`TX` antes de qualquer entrega ou transmissão de quadros.
  - Modos **`OFF`**, **`BALANCED`** e **`STRICT`**, proteção **Anti-ARP Spoofing** (trava o par `Gateway IP ↔ MAC` contra falsificação na LAN), tabela de até 16 regras dinâmicas (`DROP`/`ALLOW` por direção, protocolo e IP), contadores `PASS`/`DROP`/`hits` e log circular de bloqueios.
- **Privacidade & Mascaramento (`migShield` — `net_sec.c` + `e1000.c`)**:
  - **MAC Address Spoofing real em hardware**: gera MAC unicast localmente administrado (`0x02`), reprograma diretamente `RAL0`/`RAH0` na placa `e1000` e renova o DHCP (guardando o MAC de fábrica para restauração).
  - **Modo Stealth**: descarta silenciosamente pings de entrada (`ICMP Echo Request`) e randomiza `IP ID` contra *fingerprinting* passivo de SO.
  - **Hostname Cloaking**: omite a *Option 12* no handshake DHCP para não expor o nome da máquina na rede local.
  - **DNS Privado**: alternância rápida entre **Auto (DHCP)**, **Cloudflare (`1.1.1.1`)** e **Quad9 (`9.9.9.9`)**, além do **Modo Pânico** (`privacy panic`) que renova toda a identidade em 1 comando/clique.
  - Persistência de `FW_MODE`, `PRIVACY_STEALTH`, `PRIVACY_CLOAK` e `DNS_PRESET` em `/system.cfg`.
- **Analisador de Pacotes estilo Wireshark (`migShark` — `net_sec.c` + `app_net.c`)**:
  - Pipeline de *dissectors* em camadas (`Frame → Ethernet II → ARP / IPv4 → ICMP / UDP / TCP → DHCP / DNS`), buffer circular de 64 quadros, filtros (`ALL`, `ARP`, `ICMP`, `DHCP`, `DNS`, `DROP`), pausar/limpar, árvore decodificada por camada e **Hex + ASCII Payload Inspector**, disponível tanto no Terminal (`shark` / `tcpdump`) quanto na GUI em 3 painéis coloridos.

---

## Galeria Visual e Passo a Passo Documentado (1920x1080)

### 1. Instalador Gráfico `migOS Setup` (`.\build.ps1 -InstallTest`)
O fluxo completo de instalação disco-a-disco (mídia 16 MB → HD destino vazio de 32 MB) executa nativamente em **1920x1080 Fullscreen** com verificação de hardware, proteção por checkbox, barra de progresso ao vivo e boot independente pelo HD instalado:

| Etapa 1 — Boas-vindas | Etapa 2 — Verificação de Hardware |
| :---: | :---: |
| ![Setup Boas-vindas](docs/Prints/01_setup_boas_vindas.png) | ![Setup Hardware](docs/Prints/02_setup_hardware.png) |

| Etapa 3 — Seleção de Disco Destino | Etapa 5 — Instalação Real ao Vivo (22%) |
| :---: | :---: |
| ![Setup Disco Destino](docs/Prints/03_setup_disco_destino.png) | ![Setup Progresso](docs/Prints/05_setup_instalacao_progresso.png) |

| Etapa 6 — Instalação Verificada | Boot Independente somente pelo HD 32 MB |
| :---: | :---: |
| ![Setup Concluído](docs/Prints/06_setup_concluido.png) | ![Boot HD Instalado](docs/Prints/07_boot_hd_instalado_shell.png) |

### 2. Interface Gráfica System 7 Full HD (`1920x1080`), Cabeçalho Completo e Aplicações
Todos os botões do cabeçalho superior (`migOS`, `File`, `Edit`, `View`, `Special`, `Help`, **`System Monitor`**, **`■ NET: ON`** e Relógio **CMOS RTC**) são interativos. O ambiente executa múltiplas janelas simultâneas com *Dirty Rects* + SSE2 + PAT WC, incluindo **migOS HD**, **TextEdit**, **Desenho**, **Pokemon Red (migBoy)** e o **Snake clássico em caracteres ASCII** adaptado à tela cheia com temporização real via PIT 100 Hz:

| Cabeçalho com System Monitor ao Vivo | Menu Help e Guia Interativo |
| :---: | :---: |
| ![Header System Monitor](docs/Prints/18_gui_header_system_monitor.png) | ![Menu Help](docs/Prints/21_gui_menu_help_e_guia.png) |

| Ecossistema Multi-Janelas (6 Apps + Pokémon Red) | Snake Clássico em Caracteres (Tela Cheia) |
| :---: | :---: |
| ![GUI Multi-Janelas](docs/Prints/17_gui_menu_special_multijanelas.png) | ![Snake Fullscreen](docs/Prints/22_snake_fullscreen_gameplay.png) |

### 3. Rede Bare-Metal (`e1000` + DHCP + Ping), Firewall (`migFW`), Privacidade (`migShield`) e `migShark`
Na inicialização, o kernel detecta a placa **Intel PRO/1000 MT (`82540EM`)**, conclui o handshake DHCP de 4 etapas (`IP 10.0.2.15`, `GW 10.0.2.2`, `DNS 10.0.2.3`), responde a pings ICMP (`0%` de perda) e permite mascarar o MAC diretamente em hardware (`22:ba:04:e4:b6:ca`, recebendo novo IP `10.0.2.16`), bloquear pacotes via `migFW` e inspecionar cada camada e byte bruto no `migShark`:

| Terminal: Boot DHCP, `ifconfig`, `arp` e `ping` | Terminal: `migShark` (Dissector + Hex Dump) |
| :---: | :---: |
| ![Rede Shell](docs/Prints/24_rede_shell_ifconfig_ping.png) | ![migShark CLI](docs/Prints/27_rede_shark_cli_dissector.png) |

| GUI: Indicador `NET: ON` no Cabeçalho | GUI: Network Manager + Ping OK |
| :---: | :---: |
| ![GUI Header Net](docs/Prints/25_gui_header_rede_dropdown.png) | ![GUI Network Manager](docs/Prints/26_gui_network_manager.png) |

| GUI: Firewall `migFW` (Regra + DROP Log) | GUI: Privacidade `migShield` (MAC Mascarado) |
| :---: | :---: |
| ![GUI Firewall](docs/Prints/28_gui_firewall_migfw.png) | ![GUI Privacidade](docs/Prints/29_gui_privacidade_migshield.png) |

| GUI: Analisador `migShark` (3 Painéis estilo Wireshark) |
| :---: |
| ![GUI migShark](docs/Prints/30_gui_migshark_pacotes.png) |

---

## Diagrama Geral da Arquitetura (v0.6)

```mermaid
flowchart TD
    Boot["Bootloader 2 Estagios (boot.asm + stage2.asm)<br/>BIOS E820 (ate 4GB) • VBE DDC EDID (1920x1080) • Kernel @1MB"] --> Core["Nucleo x86 IA-32 (Ring 0)<br/>GDT/TSS • IDT/PIC • Syscalls int 0x80 • CPUID/SSE2/PAT WC"]

    Core --> Mem["Memoria & Processos<br/>PMM (E820) • VMM 2-Niveis • KHeap Next-Fit • Scheduler PIT 100Hz"]
    Core --> Storage["Armazenamento & Instalador<br/>ATA Multi-Drive • SATA AHCI DMA • MIGFS + /system.cfg • migOS Setup"]
    Core --> Video["Video & Input<br/>VESA VBE / BGA Auto-Fit EDID • Teclado PS/2 • Mouse & TouchPad"]
    Core --> Net["Subsistema de Rede Bare-Metal<br/>Intel e1000 PCI DMA • Ethernet/ARP/IPv4/ICMP/UDP/DHCP/DNS"]

    Net --> NetSec["Seguranca & Analise de Trafego<br/>migFW (Firewall + Anti-ARP) • migShield (MAC Spoof/Stealth) • migShark (Dissector)"]

    Mem & Storage & Video & NetSec --> UI["Ambiente Interativo"]
    UI --> GUI["GUI System 7 Full HD (1920x1080)<br/>Header Completo • System Monitor • Network Security & migShark • migOS HD • TextEdit • Desenho • migBoy"]
    UI --> CLI["Shell Modular (240x67 / HiDPI 2x)<br/>ifconfig • ping • nslookup • fw • privacy • shark • display • hwinfo • setup • snake"]
```

---

## Comandos Principais (Shell & Automação)

### Comandos de Rede, Segurança e Análise dentro do migOS
- `ifconfig` / `ip` / `netinfo` — exibe status de `eth0`, placa PCI, MAC, link (Mbps), IPv4, Gateway, DNS e RX/TX.
- `dhcp` / `net connect` / `net down` — realiza handshake DHCP 4-way ou desconecta a interface.
- `ping <ip|dominio> [n]` — ping ICMP real com RTT e estatísticas de perda (ex.: `ping 10.0.2.2 4`).
- `nslookup <dominio>` / `dns <dominio>` — consulta DNS real via UDP/53 (ex.: `nslookup google.com`).
- `arp` — lista vizinhos ARP aprendidos na rede local.
- `fw` — firewall `migFW` (`fw mode off|balanced|strict`, `fw add drop out icmp`, `fw log`, `fw clear`, `fw save`).
- `privacy` / `shield` — privacidade `migShield` (`privacy mac random|restore`, `privacy stealth on|off`, `privacy cloak on|off`, `privacy dns auto|1.1.1.1|9.9.9.9`, `privacy panic`, `privacy save`).
- `shark` / `tcpdump` / `netlog` — analisador de pacotes (`shark [all|arp|icmp|dhcp|dns|drop]`, `shark inspect <id>`, `shark clear`).

### Comandos de Hardware, Display, Sistema e Apps
- `display` / `res` — adaptador de monitor (`display auto`, `display 1920x1080`, `display scale 1|2`, `display save`).
- `hwinfo`, `cpuinfo`, `gpuinfo`, `lspci`, `e820`, `lsblk`, `ahci`, `top`, `power`, `mouse`.
- `setup` / `install <disk_id>` — assistente gráfico ou CLI de instalação no HD/SSD.
- `gui`, `snake`, `pokemon`, `edit <arq>`, `run <script.txt>`, `calc <expr>`, `ps`, `pages`, `ring3`, `faultdemo`.

### Compilação e Execução no Windows (`build.ps1`)

```powershell
# Compilar e testar instalacao completa em tela cheia 1920x1080 + HD virtual 32 MB + Rede e1000
.\build.ps1 -InstallTest

# Dar boot independente direto pelo HD instalado (com rede conectada ao PC hospedeiro)
.\build.ps1 -BootInstalled

# Compilar e abrir direto no Shell (pulando o Setup)
.\build.ps1 -DirectBoot

# Rodar em modo janela (1280x720) ou escolher resolucao especifica
.\build.ps1 -BootInstalled -Windowed
.\build.ps1 -BootInstalled -Resolution 1600x900

# Apenas compilar tudo do zero (47 modulos C + 5 ASM) sem abrir QEMU
.\build.ps1 -NoRun -Rebuild

# Gravar migOS.img em pendrive USB real para hardware fisico (requer Admin)
.\create_usb.ps1
```

---

## Estrutura de Diretórios

```text
MigelSO/
├── boot/
│   ├── boot.asm            # Stage 1 MBR (512 bytes) -> carrega Stage 2
│   └── stage2.asm          # Stage 2 (4 KB): A20, BIOS E820, VBE DDC EDID Widescreen, Kernel @1MB
├── include/                # Cabecalhos (.h) de Kernel, Drivers, Rede, GUI, FS, LibC e Shell
├── kernel/
│   ├── kernel.c            # Orquestracao principal do kernel v0.6 (CPU, FB, VMM, Disk, Net, Setup/GUI/Shell)
│   ├── sysconfig.c         # Configuracao persistente (/system.cfg): user, host, display, fw, privacy
│   ├── arch/i386/          # CPUID/SSE2/MSR, GDT/TSS, IDT, ISRs, PIC 8259A, PIT 8254, Reboot
│   ├── memory/             # PMM (E820 ate 4 GB), VMM (2 niveis + PAT WC/UC), KHeap Next-Fit
│   ├── drivers/
│   │   ├── net/e1000.c     # Driver PCI Intel PRO/1000 (MMIO + DMA RX/TX + MAC Spoofing RAL0/RAH0)
│   │   ├── video/          # Framebuffer dinamico (VBE + BGA EDID Auto-Fit) e GPU (PAT WC)
│   │   ├── disk/           # ATA multi-drive, SATA AHCI DMA e camada unificada disk.c
│   │   ├── pci/            # Enumeracao PCI completa (GPU, Storage, Network)
│   │   └── keyboard/mouse/ # Drivers PS/2 desacoplados + TouchPad Synaptics/ALPS
│   ├── net/
│   │   ├── net.c           # Pilha Ethernet II, ARP, IPv4, ICMP Ping, UDP, DHCP 4-way e DNS (UDP/53)
│   │   └── net_sec.c       # Firewall migFW, Privacidade migShield e Dissector migShark (Wireshark-like)
│   ├── installer/setup.c   # Instalador grafico fullscreen "migOS Setup"
│   ├── gui/                # Desktop System 7 (1920x1080), System Monitor, Network Security & migShark
│   ├── fs/                 # MIGFS persistente + camada VFS
│   ├── emulator/           # Emulador bare-metal de Game Boy (Peanut-GB / Pokemon Red)
│   └── games/snake.c       # Snake classico em caracteres adaptado a tela cheia (PIT 100 Hz)
├── libc/                   # Biblioteca C freestanding propria
├── shell/                  # Shell modular (shell.c, readline.c, cmd_hw.c)
├── docs/
│   ├── artigo_tutorial_ieee.tex / .pdf  # Artigo academico IEEE completo com figuras
│   ├── Prints/                          # 30 capturas de tela 1920x1080 documentadas
│   └── evolucao_v06_e_instalador.txt    # Registro arquitetural v0.6
├── create_usb.ps1          # Utilitario grafico Windows para gravar pendrive bootavel
└── build.ps1               # Automacao de build, auto-deteccao de monitor e execucao no QEMU
```

---

## Autor e Orientação Acadêmica

- **Autor**: Miguel Pereira (RA: 115333) — `miguelpegasus8@alunos.fho.edu.br`
- **Orientador**: Prof. Dr. Maurício Acconcia Dias — `macdias@fho.edu.br`
- **Instituição**: Curso de Engenharia da Computação — **FHO (Fundação Hermínio Ometto)**

Desenvolvido na disciplina de **Sistemas Operacionais (2026)**, unindo engenharia de baixo nível em x86, sistemas operacionais bare-metal, segurança de redes e análise de pacotes.
