# migOS — Sistema Operacional Educacional Bare-Metal x86 (IA-32)

O **migOS** (v0.6) é um sistema operacional monolítico de 32 bits desenvolvido inteiramente do zero (*bare-metal*) para a arquitetura x86, utilizando C (padrão GNU99 *freestanding*) e Assembly NASM.

O projeto foi concebido na disciplina de **Sistemas Operacionais (2026)** com o propósito de investigar, na prática, todas as camadas que sustentam o funcionamento de um computador moderno. Em vez de recorrer a bibliotecas prontas do sistema hospedeiro ou a gerenciadores de inicialização de terceiros, cada etapa — desde os primeiros 512 bytes executados pela BIOS até o escalonador de processos, o instalador gráfico em disco, a interface gráfica em Full HD e uma pilha de rede completa com firewall, privacidade e analisador de pacotes — foi projetada e implementada manualmente diretamente sobre o hardware.

Além da execução em máquina virtual (**QEMU**), o sistema evoluiu para suportar **computadores e notebooks reais x86** (BIOS Legacy), incluindo leitura de mapa real de memória via BIOS E820, detecção nativa de monitores modernos (como monitores widescreen de 27" em `1920x1080`) via **EDID**, aceleração de vídeo com **PAT Write-Combining + SSE2**, suporte a discos **IDE e SATA AHCI** e gravação em pendrive USB bootável.

> **Documentação Técnica e Artigo Acadêmico**:
> - [**Artigo Científico IEEE (LaTeX)**](docs/artigo_tutorial_ieee.tex) e [**PDF Compilado com Todas as Capturas de Tela**](docs/artigo_tutorial_ieee.pdf)
> - [**Guia Completo de Construção do Zero e Portabilidade (TUTORIAL.md)**](TUTORIAL.md)
> - [**Registro da Evolução v0.6 e do Instalador Gráfico**](docs/evolucao_v06_e_instalador.txt)
> - [**Catálogo das 30 Capturas de Tela Locais em 1920x1080**](docs/Prints/README_PRINTS.txt) *(as imagens `.png` em `docs/Prints/` ficam fora do controle de versão via `.gitignore` para não sobrecarregar o repositório, estando todas embutidas no PDF do artigo).*

---

## O Bootloader Próprio em Dois Estágios (MBR + Stage 2) e a Inicialização sem GRUB

Um dos diferenciais técnicos mais importantes do **migOS** é não depender do GRUB ou do protocolo Multiboot. Todo o processo de partida da máquina foi construído manualmente em Assembly NASM, evoluindo de um setor único para um **bootloader em dois estágios** capaz de lidar com kernels maiores, hardware físico real e monitores de alta resolução:

1. **Estágio 1 — MBR (`boot/boot.asm`, 512 bytes no LBA 0)**:
   Quando o processador inicia em **Modo Real de 16 bits** no endereço físico `0x7C00`, o MBR (encerrado pela assinatura `0xAA55`) preserva o número da unidade de boot fornecida pela BIOS (`DL`), inicializa os segmentos e a pilha e utiliza a extensão LBA da BIOS (`INT 0x13, AH=0x41` e `AH=0x42`) com uma estrutura **DAP (*Disk Address Packet*) de 16 bytes** para carregar os 8 setores do **Estágio 2** (4 KB, LBAs 1..8) em `0x7E00`.
2. **Estágio 2 — Descoberta de Hardware, Vídeo EDID e Carga em 1 MB (`boot/stage2.asm`, 4 KB)**:
   Livre do aperto de 512 bytes do MBR, o Stage 2 executa toda a preparação real da máquina ainda em Modo Real antes de passar o controle ao kernel:
   - **Desbloqueio da Linha A20**: ativa o *Fast A20 Gate* (porta `0x92` com fallback via controlador PS/2 `0x64`), liberando o acesso a endereços físicos acima de 1 MB sem envelopamento de endereço (*wrap-around*).
   - **Mapa Real de Memória Física (BIOS `INT 15h, AX=E820h`)**: consulta o firmware da placa-mãe para descobrir exatamente quais faixas da RAM são utilizáveis e quais pertencem a ACPI, ROM ou dispositivos MMIO, permitindo mapear até **4 GB de RAM** com segurança (gravando a tabela na estrutura `boot_info_t` em `0x5000`).
   - **Detecção Nativa do Monitor via VBE DDC / EDID (`INT 10h, AX=4F15h`)**: lê o bloco **EDID** de 128 bytes do monitor conectado para descobrir sua resolução física preferida (como `1920x1080` ou `2560x1440`) e percorre a tabela de modos VESA VBE 32-bit aplicando uma pontuação de encaixe widescreen 1:1 antes de ativar o *Linear Framebuffer*.
   - **Carga do Kernel no Endereço Físico de 1 MB (`0x00100000`)**: em vez de ficar preso ao teto de 640 KB da memória convencional, o Stage 2 lê o kernel em blocos LBA para um *bounce buffer* temporário e copia cada bloco acima de 1 MB em Modo Protegido, suportando um núcleo completo de até 480 KB (atualmente ~291 KB compilados em 47 módulos C + 5 arquivos Assembly).
   - **Configuração da GDT Inicial e Transição para 32 bits**: desativa interrupções da BIOS (`cli`), carrega a *Global Descriptor Table* (GDT) no registrador `GDTR`, ativa o bit `PE` em `CR0` e realiza o salto longo (`jmp 0x08:protected_mode_start`) para entrar em Modo Protegido de 32 bits e transferir a execução diretamente ao ponto de entrada do kernel (`kernel_entry.asm` → `kernel_main`).

---

## Arquitetura do Kernel e Pilares de Sistemas Operacionais

Uma vez em Modo Protegido de 32 bits, o núcleo do sistema assume o controle total do hardware e inicializa os subsistemas fundamentais estudados na literatura de Sistemas Operacionais e Redes de Computadores:

### 1. Gerenciamento de Memória (PMM via E820, Paginação VMM com PAT e KHeap)
A memória RAM é administrada em três níveis complementares:
- **Physical Memory Manager (PMM)**: utiliza um mapa de bits (*bitmap*) calibrado diretamente pelo mapa **BIOS E820** para controlar quadros físicos (*frames*) de 4 KB, protegendo automaticamente a memória baixa, o código do kernel em `1 MB` e regiões reservadas de hardware/MMIO.
- **Virtual Memory Manager (VMM), Paginação de Dois Níveis e PAT**: ativa a paginação por hardware no registrador `CR0` (`CR0.PG = 1`) e administra diretórios e tabelas de páginas via `CR3`. Além de isolar o espaço de endereçamento de cada processo em modo usuário, expõe a função `vmm_ioremap()` com controle de cache por página: utiliza **PAT Write-Combining (WC)** no registrador `MSR IA32_PAT` para acelerar transferências massivas ao *Linear Framebuffer* de vídeo Full HD e **Page Cache Disable (Uncacheable)** para registradores MMIO críticos de dispositivos PCI (como a placa de rede Intel `e1000` e o controlador SATA AHCI).
- **Alocador Dinâmico do Kernel (KHeap)**: implementa `kmalloc`, `kfree`, `kcalloc` e `krealloc` com estratégia *Next-Fit*, cabeçalhos validados por assinatura mágica (`0x1A2B3C4D`), divisão automática de blocos (*splitting*), fusão imediata de blocos livres adjacentes (*coalescing*) para evitar fragmentação externa e expansão dinâmica sob demanda junto ao PMM.

### 2. Multitarefa Preemptiva, Escalonamento e Telemetria de CPU
O sistema utiliza o temporizador programável **PIT 8254** configurado a **100 Hz** (uma interrupção `IRQ0` a cada 10 ms) para acionar o escalonador preemptivo (*Round-Robin*).
Cada tarefa é representada por um *Process Control Block* (`task_t` / PCB) que preserva o contexto completo dos registradores, estado de execução (`RUNNING`, `READY`, `SLEEPING`, `BLOCKED`, `ZOMBIE`), pilhas de execução e seu próprio diretório de páginas (`CR3`). A troca de contexto ocorre de forma atômica em Assembly durante o retorno da interrupção de relógio.

Complementando o controle da CPU, o módulo `kernel/arch/i386/cpu.c` executa varredura completa via **CPUID**, habilita instruções vetoriais **SSE / SSE2 de 128 bits** (usadas para aceleração de cópia de vídeo), calibra o contador **RDTSC** sobre o PIT 100 Hz, lê sensores térmicos digitais Intel (quando disponíveis via MSR) e oferece perfis de energia (`balanced`, `performance` e `powersave`).

### 3. Isolamento de Privilégio (Ring 0 vs. Ring 3) e Chamadas de Sistema
A arquitetura utiliza seis descritores na GDT e um *Task State Segment* (TSS) para separar o núcleo privilegiado (**Ring 0**) das aplicações de usuário (**Ring 3**):
- **Barreira de Syscalls (`int 0x80`)**: programas em Ring 3 não têm acesso direto ao hardware; eles solicitam serviços ao kernel por meio da interrupção de software `0x80` (configurada com `DPL = 3`), passando por validação estrita de ponteiros e limites de memória.
- **Isolamento de Falhas (*Fault Isolation*)**: se um processo em Ring 3 tentar executar uma instrução privilegiada (como `cli` ou `inb`) ou acessar páginas exclusivas do kernel, o processador dispara uma exceção (`#GP` ou `#PF`). O tratador de interrupções do migOS identifica que a falha partiu do modo usuário, exibe o diagnóstico técnico (incluindo o registrador `CR2`) e encerra **apenas o processo infrator** (*Segmentation Fault*), mantendo o sistema operacional e o terminal intactos.

### 4. Armazenamento Unificado (ATA/IDE + SATA AHCI), MIGFS e Instalador Gráfico (`migOS Setup`)
Em vez de operar apenas em memória volátil ou em um único disco fixo, o migOS possui uma camada unificada de discos (`kernel/drivers/disk/disk.c`) que abstrai múltiplos controladores:
- **ATA/IDE Multi-Drive (`ata.c`)**: detecta dinamicamente até quatro canais IDE (*Primary/Secondary Master/Slave*) via comando `0xEC IDENTIFY`, lendo e gravando setores LBA diretamente.
- **SATA AHCI com DMA EXT (`ahci.c`)**: localiza controladores SATA PCI (Classe `0x01`, Subclasse `0x06`), mapeia o `BAR5` (ABAR) via `vmm_ioremap` e realiza transferências de disco por DMA utilizando *Command List* e *FIS*, viabilizando execução em notebooks e desktops reais com HD/SSD SATA.
- **Sistema de Arquivos MIGFS (`migfs.c`) + VFS (`vfs.c`) + `/system.cfg`**: sobre o disco de boot opera o **MIGFS**, sistema de arquivos hierárquico persistente com suporte a diretórios (`mkdir`, `cd`, `pwd`, `mv`, `cp`, `rm`), timestamps reais obtidos pelo **CMOS/RTC** e arquivo de configuração persistente `/system.cfg` (que grava usuário, nome da máquina, resolução/escala de tela, modo do firewall, opções de privacidade e DNS preferido).
- **Instalador Disco-a-Disco (`kernel/installer/setup.c`)**: quando a mídia de inicialização traz a flag de instalação no superbloco (`MIGFS_SB_FLAG_INSTALL_MEDIA`), o migOS abre automaticamente o assistente gráfico **migOS Setup** em tela cheia (6 telas interativas: Boas-vindas, Verificação de Hardware, Seleção de Disco Destino com proteção por *checkbox*, Personalização de usuário/hostname, Gravação ao vivo do Stage 1 + Stage 2 + Kernel + MIGFS com barra de progresso, e Releitura de Verificação do setor MBR `0x55AA` e do superbloco). Concluída a instalação, o sistema passa a inicializar de forma autônoma exclusivamente a partir do HD instalado.

### 5. Drivers de Vídeo Full HD (VBE + BGA EDID Auto-Fit), Entrada e LibC Própria
Todo o suporte a periféricos foi escrito diretamente sobre portas de entrada/saída, MMIO PCI e interrupções remapeadas no controlador **PIC 8259A**:
- **Adaptador de Vídeo Universal e Full HD (`fb.c`, `bga.c`, `gpu.c`)**: além do modo selecionado pelo Stage 2 via VESA VBE/EDID, o driver no kernel também lê o EDID exposto pelo `BAR2` MMIO da VGA QEMU/Bochs e permite alternar a resolução em tempo real via BGA (`1920x1080`, `1600x900`, `1280x720`, `1024x768`, etc.) com `double buffering` em RAM, atualização por regiões alteradas (*dirty rects*), cópia vetorial **SSE2** e **PAT Write-Combining**, além de escala de fonte HiDPI (`1x` ou `2x`) no terminal para excelente legibilidade em monitores de 27 polegadas.
- **Teclado, Mouse e TouchPad PS/2 (`keyboard.c`, `mouse.c`)**: tratamento assíncrono via `IRQ1` e `IRQ12`, com decodificação de *scancodes* (incluindo teclas estendidas), pacotes de movimentação/clique, roda de rolagem (*IntelliMouse*) e inicialização compatível com *touchpads* de notebooks reais (Synaptics/ALPS).
- **Áudio via PC Speaker e Serial COM1**: síntese de ondas quadradas pelo Canal 2 do PIT 8254 (porta `0x61`) e saída serial de diagnóstico (`serial.c`).
- **Freestanding LibC**: implementação própria de funções essenciais da linguagem C (`printf`, `snprintf`, `sscanf`, `memcpy`, `memset`, `strcmp`, `strtol`, `qsort`, manipulação de tempo UNIX, entre outras) sem dependência de bibliotecas externas.

### 6. Subsistema de Rede Bare-Metal (Driver Intel `e1000` + Pilha TCP/IP), Firewall (`migFW`), Privacidade (`migShield`) e Análise de Pacotes (`migShark`)
A comunicação em rede é uma das camadas mais desafiadoras de um sistema operacional, pois exige combinar a programação direta de controladores PCI via **DMA** com o encapsulamento rigoroso de protocolos de rede padronizados. Inspirado na arquitetura do subsistema de rede do **Linux** (`drivers/net/ethernet/intel/e1000`) e no modelo de inspeção em camadas do **Wireshark (EPAN)**, o migOS implementa toda a cadeia de rede do zero:

- **Driver PCI Intel PRO/1000 (`kernel/drivers/net/e1000.c`)**:
  - **Descoberta PCI e MMIO sem Cache**: o scanner PCI (`pci.c`) identifica placas da classe de rede (`Class 0x02`, listando modelos Intel PRO/1000, Realtek RTL8139/RTL8168, Broadcom, Atheros e VirtIO), ativa *Bus Mastering* no PCI Command Register e mapeia o `BAR0` (128 KB) da placa **Intel `82540EM` (`0x8086:0x100E`)** com a flag `VMM_PAGE_CACHE_DISABLE`.
  - **Endereço MAC e Link Físico**: lê o endereço MAC de fábrica diretamente da EEPROM (`EERD 0x0014`) ou dos registradores `RAL0/RAH0` (`0x5400/0x5404`), preservando o valor original para restauração posterior, e consulta em tempo real o registrador `STATUS (0x0008)` para informar se o link físico está ativo e sua velocidade negociada (**1000 Mbps Full-Duplex**).
  - **Anéis de Descritores DMA (RX/TX)**: aloca fisicamente via `pmm_alloc_blocks()` um anel circular de **32 descritores de recepção (RX)** e **8 descritores de transmissão (TX)** com buffers de 2 KB alinhados em 4 KB, permitindo envio e recebimento de quadros Ethernet diretamente da RAM. No QEMU, o dispositivo `-netdev user,id=net0 -device e1000,netdev=net0` conecta a placa virtual diretamente à rede real do computador hospedeiro.

- **Pilha de Protocolos TCP/IP Lite (`kernel/net/net.c` — interface `eth0`)**:
  - **Ethernet II e ARP (RFC 826)**: enquadramento e despacho de quadros (`0x0806` ARP e `0x0800` IPv4), cache ARP dinâmico de 16 entradas, resolução ativa de endereços MAC na rede local e resposta automática a requisições ARP recebidas.
  - **IPv4 (RFC 791) e ICMP (RFC 792)**: construção e validação de cabeçalhos IPv4 com cálculo de *checksum* RFC 1071, resposta automática a *ICMP Echo Requests* e cliente `ping` com medição real de latência (RTT em milissegundos usando o contador do PIT 100 Hz) e estatísticas de perda de pacotes.
  - **UDP (RFC 768), Cliente DHCP 4-way (RFC 2131) e Resolvedor DNS (RFC 1035)**: no próprio boot do sistema, o kernel executa automaticamente a negociação completa `DHCPDISCOVER → DHCPOFFER → DHCPREQUEST → DHCPACK`, recebendo IPv4 (`10.0.2.15`), máscara (`255.255.255.0`), gateway (`10.0.2.2`) e servidor DNS (`10.0.2.3`). O resolvedor DNS real sobre UDP porta 53 permite traduzir nomes de domínio (`nslookup google.com`, `ping google.com`) diretamente do kernel.

- **Firewall Bare-Metal (`migFW` — `kernel/net/net_sec.c`)**:
  Inspirado em `iptables`/`ufw`, o `migFW` intercepta cada quadro nos ganchos `net_sec_inspect_rx()` e `net_sec_inspect_tx()` antes que ele seja entregue à pilha ou enviado ao controlador DMA:
  - **Perfis de Operação**: suporta os modos **`OFF`** (passagem livre), **`BALANCED`** (permite tráfego essencial e aplica regras personalizadas) e **`STRICT`** (bloqueia tráfego não autorizado por padrão).
  - **Tabela Dinâmica de Regras e Log**: permite adicionar até 16 regras de filtragem (`ALLOW`/`DROP` por direção `IN`/`OUT`/`ANY`, protocolo `ALL`/`ARP`/`ICMP`/`UDP`/`TCP`/`DHCP`/`DNS` e endereço IP opcional), contabilizando `PASS`, `DROP`, `hits` por regra e registrando os bloqueios em um log circular consultável no Terminal e na GUI.
  - **Proteção Anti-ARP Spoofing**: após a negociação DHCP, fixa o par `Gateway IP ↔ MAC` legítimo; caso algum host tente envenenar o cache ARP anunciando outro endereço MAC para o gateway, o quadro é descartado e registrado automaticamente.

- **Ferramenta de Privacidade e Mascaramento (`migShield` — `net_sec.c` + `e1000.c`)**:
  Projetada para reduzir exposição e rastreabilidade do dispositivo na rede local:
  - **MAC Address Spoofing Real em Hardware**: gera um endereço MAC unicast localmente administrado (bit `0x02` ativo, garantindo compatibilidade com switches e roteadores), reprograma diretamente os registradores `RAL0`/`RAH0` da placa Intel `e1000` e renova automaticamente o *lease* DHCP (obtendo inclusive um novo IP junto ao servidor DHCP, ex.: `10.0.2.15 → 10.0.2.16`), permitindo restaurar o MAC de fábrica a qualquer momento.
  - **Modo Stealth (Anti-Ping e Anti-Fingerprinting)**: descarta silenciosamente requisições `ICMP Echo Request` de entrada (tornando a máquina invisível a varreduras de ping) e randomiza o campo `IP ID` dos pacotes IPv4 enviados para dificultar *fingerprinting* passivo de sistema operacional.
  - **Hostname Cloaking**: omite a *Option 12 (Host Name)* nos pacotes DHCP para não divulgar o nome do computador na rede local.
  - **DNS Privado e Modo Pânico**: permite trocar o servidor DNS entre **Auto (DHCP)**, **Cloudflare (`1.1.1.1`)** e **Quad9 (`9.9.9.9`)**, além de oferecer um **Modo Pânico** (`privacy panic` ou botão dedicado na GUI) que em uma única ação randomiza o MAC, ativa Stealth + Cloaking, alterna para DNS privado, ativa o firewall e renova o IP. Todas as preferências podem ser salvas em `/system.cfg`.

- **Analisador de Pacotes em Camadas (`migShark` — `net_sec.c` + `app_net.c`)**:
  Inspirado na arquitetura de *dissectors* em camadas do **Wireshark**, o `migShark` captura até 64 quadros brutos (RX, TX e pacotes `DROP` barrados pelo firewall) em um anel circular em memória:
  - **Decodificação Estruturada**: disseca cada quadro camada por camada — `Frame (direção, tamanho, status PASS/DROP)` → `Ethernet II (MAC origem/destino, EtherType)` → `ARP` ou `IPv4 (TTL, IP ID, protocolo, checksum, IPs)` → `ICMP` / `UDP` / `TCP` → `DHCP` / `DNS`.
  - **CLI e GUI em 3 Painéis**: no terminal, os comandos `shark` (ou `tcpdump`) e `shark inspect <id>` exibem a lista colorida, a árvore decodificada e o *Hex + ASCII Dump* dos bytes brutos; na interface gráfica, a aba **migShark** reproduz o fluxo clássico de 3 painéis (lista filtrável por `ALL`/`ARP`/`ICMP`/`DHCP`/`DNS`/`DROP`, árvore de camadas e inspetor hexadecimal/ASCII em tempo real).

---

## Ambiente Gráfico Full HD, Aplicações e Emulação Bare-Metal

Para demonstrar todos os subsistemas — memória, vídeo acelerado, disco, entrada, multitarefa e rede — trabalhando simultaneamente sob carga real, o migOS oferece tanto um terminal avançado quanto um ambiente gráfico completo:

- **Interface Gráfica Inspirada no Mac OS System 7 em Full HD (`1920x1080 @ 32-bit`)**:
  Acessível pelo comando `gui` (ou diretamente a partir do `migOS Setup`), conta com uma barra de menus superior totalmente funcional — **`migOS`**, **`File`**, **`Edit`**, **`View`**, **`Special`**, **`Help`** (que abre a janela interativa de guia e atalhos), **`System Monitor`** integrado diretamente no topo com telemetria ao vivo de CPU/RAM/PAT WC e troca de perfil de energia, indicador de conectividade **`■ NET: ON/OFF`** com dropdown de status de `eth0`, e relógio em tempo real conectado ao **CMOS/RTC**.
  Sobre o desktop executam múltiplas janelas móveis simultâneas sem sobreposição:
  - **migOS HD**: gerenciador de arquivos gráfico conectado ao MIGFS.
  - **TextEdit**: editor de documentos com salvamento persistente em disco.
  - **Desenho**: aplicativo de pintura inspirado no *MacPaint* de 1984 (algoritmo de linha de Bresenham, borracha, ajuste de espessura e paleta de 16 cores).
  - **System Profile & System Monitor**: diagnóstico de hardware (CPU, RAM E820, GPU/EDID, discos) e gráficos de desempenho em tempo real.
  - **Network Security & migShark (`app_net.c`)**: central gráfica de rede em 4 abas (**Conexão**, **Firewall**, **Privacidade** e **migShark**) integrada ao cabeçalho, permitindo renovar DHCP, testar Ping/DNS, criar regras de firewall, mascarar o MAC em hardware e inspecionar pacotes ao vivo.
- **Emulador de Game Boy Bare-Metal**:
  O núcleo do emulador *Peanut-GB* foi portado e integrado diretamente ao ambiente *freestanding* do kernel, executando ROMs de Game Boy fornecidas pelo usuário (`build.ps1 -Rom`, nenhuma acompanha o projeto) a 60 FPS tanto em tela cheia quanto dentro de janela própria na GUI. O progresso salvo pelo jogador é gravado em arquivos `.sav` no MIGFS sobre o disco real, preservando o estado entre reinicializações.
- **Snake Clássico em Caracteres ASCII (Tela Cheia com PIT 100 Hz)**:
  Preservando toda a estética retrô original em caracteres ASCII (`+`, `-`, `|`, `@`, `o`, `*`, `$` e caixa azul de *Game Over*), o jogo adapta dinamicamente a arena à tela cheia (`1920x1080` com fonte retrô `2x`) e usa o contador real de *ticks* do **PIT 100 Hz** (180 ms/passo) para garantir ritmo clássico, estável e responsivo.
- **Terminal Interativo Modular e Ferramentas de Produtividade**:
  Opera em alta resolução (`240x67` em `1x` ou `120x33` no modo HiDPI `2x` via `display scale 2`) com histórico de rolagem, barra lateral controlada por mouse ou teclado, preenchimento automático com `Tab`, editor de texto em tela cheia (`edit` / `nano`), interpretador de scripts em lote (`run <script.txt>`) e avaliador de expressões matemáticas com analisador sintático descendente recursivo (`calc`).

---

## Diagrama Geral da Arquitetura

```mermaid
flowchart TD
    Boot["Bootloader 2 Estagios (boot.asm + stage2.asm)<br/>Leitura LBA • Linha A20 • BIOS E820 (4GB) • VBE DDC EDID (Full HD) • Kernel @1MB"] --> Entry["Entrada do Kernel (0x00100000)<br/>Configuracao de Pilha • Limpeza BSS • boot_info_t • kernel_main"]

    Entry --> Core["Nucleo da Arquitetura x86 (Ring 0)<br/>GDT/TSS • IDT/PIC 8259A • Syscalls (int 0x80) • CPUID / SSE2 / PAT WC"]

    Core --> Mem["Subsistema de Memoria<br/>PMM (Bitmap E820) • VMM 2 Niveis (PAT WC/UC) • Alocador KHeap Next-Fit"]
    Core --> Sched["Gerenciamento de Processos<br/>Scheduler Preemptivo (PIT 100Hz) • PCB • Isolamento de Falhas Ring 3"]
    Core --> Hal["Camada de Drivers de Hardware<br/>Video VBE/BGA EDID • PCI • ATA Multi-Drive & SATA AHCI • PS/2 & TouchPad • RTC • Speaker"]
    Core --> Net["Subsistema de Rede Bare-Metal<br/>Driver PCI Intel e1000 (MMIO + DMA RX/TX) • Ethernet/ARP/IPv4/ICMP/UDP/DHCP/DNS"]

    Hal --> FS["Sistema de Arquivos MIGFS + VFS + /system.cfg<br/>Diretorios Hierarquicos • Persistencia em Disco • Instalador migOS Setup"]
    Net --> NetSec["Seguranca e Inspecao de Trafego<br/>migFW (Firewall + Anti-ARP) • migShield (MAC Spoof/Stealth/DNS) • migShark (Dissector)"]

    Mem & Sched & FS & NetSec --> UserSpace["Camada Interativa e Aplicacoes"]

    UserSpace --> Desktop["Ambiente Grafico System 7 Full HD (1920x1080 32-bit)<br/>Header Completo (System Monitor + NET: ON + Help) • Network Security & migShark • migOS HD • TextEdit • Desenho"]
    UserSpace --> CLI["Shell Interativo Modular e Utilitarios<br/>Comandos POSIX • Rede/Firewall/Shark • Display/HWInfo • Editor • Scripts • Calculadora"]
    UserSpace --> BareMetalApps["Aplicacoes de Teste de Carga<br/>Emulador Game Boy (ROM do usuario, com Save em Disco) • Snake Classico Fullscreen"]
```

---

## Roteiro Sugerido para Demonstração e Avaliação

Ao iniciar o sistema pelo HD instalado (`.\build.ps1 -BootInstalled`) ou pela mídia de instalação (`.\build.ps1 -InstallTest`), os comandos abaixo permitem demonstrar na prática cada camada do sistema operacional:

1. **Instalação Real e Diagnóstico de Hardware (`migOS Setup` + Shell)**:
   - `.\build.ps1 -InstallTest` — Abre o instalador gráfico **migOS Setup** em `1920x1080`, grava o bootloader e o sistema no HD destino de 32 MB e verifica a assinatura MBR/MIGFS.
   - `hwinfo`, `cpuinfo`, `gpuinfo`, `lspci`, `e820`, `lsblk` — Exibem a auditoria completa de CPU (SSE2/RDTSC), mapa de memória E820, placa de vídeo/EDID, dispositivos PCI (incluindo a placa de rede Intel `e1000`) e discos IDE/SATA.
   - `display scale 2` / `display 1920x1080` — Demonstra o adaptador de monitor e o modo de fonte HiDPI `2x` para telas grandes.

2. **Rede Bare-Metal, Firewall (`migFW`), Privacidade (`migShield`) e Análise de Pacotes (`migShark`)**:
   - `ifconfig` (ou `ip`) e `arp` — Mostram a interface `eth0` ativa sobre a **Intel PRO/1000 MT (`82540EM`)** a `1000 Mbps`, o IP obtido automaticamente por DHCP (`10.0.2.15`) e a tabela ARP do gateway (`10.0.2.2`).
   - `ping 10.0.2.2 4` e `nslookup google.com` — Testam conectividade ICMP real (RTT `< 10 ms`, `0%` de perda) e resolução DNS via UDP/53 através da rede do computador hospedeiro.
   - `privacy mac random`, `privacy stealth on`, `privacy dns 1.1.1.1` — Reprogramam o MAC diretamente em hardware (`RAL0/RAH0`), renovam o IP via DHCP (`10.0.2.16`), ocultam a máquina de pings e trocam para DNS privado (ou use `privacy panic` para ativar tudo de uma vez).
   - `fw mode balanced` e `fw add drop out icmp` — Criam uma regra ativa no firewall; ao rodar `ping 10.0.2.2 1`, o pacote é bloqueado e contabilizado em `fw log`.
   - `shark` e `shark inspect <id>` — Exibem a lista colorida de pacotes capturados (incluindo os quadros `DROP`), a árvore *dissector* camada por camada e o *Hex + ASCII dump* dos bytes brutos.

3. **Inspeção de Processos, Paginação e Isolamento de Falhas (Ring 0 vs. Ring 3)**:
   - `ps` — Lista os processos ativos, seus identificadores (PID), estado, nível de privilégio (Ring 0/3) e diretório de páginas (`CR3`).
   - `pages` — Exibe o mapeamento ativo da paginação de dois níveis da arquitetura x86.
   - `ring3` — Inicia um processo em modo usuário restrito (Ring 3) que interage com o kernel exclusivamente via chamadas de sistema (`int 0x80`).
   - `faultdemo` e `gpfdemo` — Demonstram a proteção por hardware: um processo em Ring 3 tenta violar a memória do kernel (`#PF`) ou executar uma instrução privilegiada (`#GP`). O sistema operacional intercepta a exceção, exibe o relatório do registrador `CR2` e encerra apenas o processo infrator, mantendo o kernel estável.

4. **Interface Gráfica System 7 Full HD e Aplicações Visuais**:
   - `gui` — Inicia o ambiente gráfico `1920x1080` em 32 bits. No cabeçalho superior, teste o dropdown **System Monitor**, o menu **Help**, o indicador **NET: ON** e a janela **Network Security & migShark** (4 abas: Conexão, Firewall, Privacidade e migShark), além de abrir **migOS HD**, **TextEdit**, **Desenho** e **System Profile**.

5. **Persistência de Arquivos, Ferramentas de Terminal e Emulação Bare-Metal**:
   - `free` e `df` — Apresentam métricas detalhadas de ocupação da memória RAM (PMM/KHeap) e do disco rígido.
   - `mkdir`, `cd`, `ls`, `edit <arquivo>`, `cat <arquivo>` e `calc (25 + 15) * 4 / 2` — Demonstram persistência real no MIGFS e o analisador sintático matemático.
   - `snake` — Inicia o jogo Snake clássico em caracteres ASCII adaptado à tela cheia com controle real de tempo pelo PIT 100 Hz.
   - `pokemon` — Inicia o emulador de Game Boy diretamente no kernel. O projeto **não inclui ROMs**: compile com `.\build.ps1 -Rom caminho\jogo.gb` para usar um cartucho seu. Tem salvamento persistente em disco (`F5` para gravar e `Esc` para retornar ao sistema).

---

## Estrutura de Diretórios

```text
MigelSO/
├── boot/
│   ├── boot.asm            # Stage 1 MBR (512 bytes, LBA 0) -> carrega Stage 2 via DAP
│   └── stage2.asm          # Stage 2 (4 KB, LBAs 1..8): A20, BIOS E820, VBE DDC EDID e Kernel @1MB
├── include/                # Interfaces públicas e cabeçalhos (.h) de todos os subsistemas
├── kernel/
│   ├── kernel.c            # Ponto de entrada C (kernel_main) e orquestração de inicialização
│   ├── sysconfig.c         # Persistência de configurações (/system.cfg): usuário, tela, fw e privacidade
│   ├── arch/i386/          # CPU (CPUID/SSE2/MSR), GDT, TSS, IDT, ISRs, PIC 8259A, PIT 8254 e Reboot
│   ├── memory/             # Gerenciadores de memória física (PMM E820), virtual (VMM+PAT) e KHeap
│   ├── task/               # Escalonador preemptivo Round-Robin e controle de processos (PCB)
│   ├── syscall/            # Despachante de chamadas de sistema (int 0x80) e validação de buffers
│   ├── drivers/
│   │   ├── net/e1000.c     # Driver PCI Intel PRO/1000 (MMIO, DMA RX/TX e MAC Spoofing RAL0/RAH0)
│   │   ├── video/          # Framebuffer universal (VBE + BGA EDID Auto-Fit) e aceleração GPU (PAT WC)
│   │   ├── disk/           # ATA/IDE multi-drive, SATA AHCI com DMA EXT e camada unificada disk.c
│   │   ├── pci/            # Scanner e enumeração do barramento PCI
│   │   ├── bga/            # Registradores Bochs Graphics Adapter
│   │   ├── vga/            # Renderizador de texto em framebuffer com escala 1x/2x HiDPI
│   │   └── keyboard/mouse/ # Drivers PS/2 assíncronos + suporte a TouchPad Synaptics/ALPS
│   ├── net/
│   │   ├── net.c           # Pilha TCP/IP Lite: Ethernet II, ARP, IPv4, ICMP Ping, UDP, DHCP e DNS
│   │   └── net_sec.c       # Firewall migFW, Privacidade migShield e Dissector migShark
│   ├── installer/          # Assistente gráfico fullscreen disco-a-disco (migOS Setup)
│   ├── fs/                 # Sistema de arquivos hierárquico MIGFS e camada VFS
│   ├── gui/                # Desktop System 7 Full HD, System Monitor e Network Security & migShark
│   ├── emulator/           # Port bare-metal do emulador de Game Boy (Peanut-GB)
│   ├── editor/             # Editor de texto em tela cheia para o terminal
│   ├── interpreter/        # Interpretador de scripts .txt e avaliador de expressões aritméticas
│   └── games/              # Implementação clássica do jogo Snake adaptado à tela cheia
├── libc/                   # Biblioteca C freestanding (stdio, stdlib, string, time)
├── shell/                  # Interpretador de comandos modular (shell.c, readline.c, cmd_hw.c)
├── docs/
│   ├── artigo_tutorial_ieee.tex / .pdf  # Artigo acadêmico padrão IEEE com todas as figuras
│   ├── evolucao_v06_e_instalador.txt    # Documentação técnica da evolução v0.6
│   └── Prints/README_PRINTS.txt         # Catálogo das 30 capturas de tela locais (1920x1080)
├── linker.ld               # Script do GNU Linker para alinhamento de seções a partir de 0x00100000
├── create_usb.ps1          # Utilitário Windows para gravar migOS.img em pendrive USB real
└── build.ps1               # Automação de build, detecção automática de monitor e execução no QEMU
```

---

## Compilação e Execução

O projeto dispõe de um script de automação em PowerShell (`build.ps1`) que realiza a montagem dos arquivos Assembly com o NASM, compila os 47 módulos C com as flags `-m32 -ffreestanding -fno-builtin -nostdlib`, realiza a linkagem via `linker.ld`, constrói a imagem de disco unificada `build/migOS.img` (combinando MBR no LBA 0, Stage 2 nos LBAs 1..8, o binário do kernel alinhado e a partição MIGFS), detecta automaticamente a resolução nativa do monitor Windows para ajustar o EDID do QEMU e inicializa a máquina virtual já conectada à placa de rede **Intel `e1000`**.

### Pré-requisitos (Ambiente Windows)
- **GCC** com suporte a geração de código de 32 bits (`i686` / `-m32`) e **GNU Binutils** (`ld`, `objcopy`), disponíveis via `w64devkit`, MinGW-w64 ou MSYS2.
- **QEMU** (`qemu-system-i386` ou `qemu-system-x86_64`).
- **NASM** (o binário portátil `nasm.exe` já acompanha a raiz do projeto).

### Comandos de Execução

Para compilar tudo e testar o fluxo completo do instalador gráfico em tela cheia com um HD virtual destino de 32 MB e placa de rede `e1000`:

```powershell
.\build.ps1 -InstallTest
```

Para inicializar o migOS diretamente a partir do HD virtual já instalado (sem a mídia de instalação e com rede ativa):

```powershell
.\build.ps1 -BootInstalled
```

Para compilar e ir direto ao terminal interativo (pulando o instalador):

```powershell
.\build.ps1 -DirectBoot
```

Para executar em modo janela (`1280x720`) ou testar uma resolução específica:

```powershell
.\build.ps1 -BootInstalled -Windowed
.\build.ps1 -BootInstalled -Resolution 1600x900
```

Para apenas compilar todo o código-fonte do zero e gerar a imagem `build/migOS.img` sem abrir o emulador:

```powershell
.\build.ps1 -NoRun -Rebuild
```

Para gravar a imagem `build/migOS.img` em um pendrive USB bootável e executar em um PC ou notebook físico real (requer PowerShell como Administrador):

```powershell
.\create_usb.ps1
```

---

## Autor

Desenvolvido por **Miguel Pereira** (RA: 115333), sob orientação do **Prof. Dr. Maurício Acconcia Dias**, no curso de Engenharia da Computação da **FHO — Fundação Hermínio Ometto** como projeto prático da disciplina de **Sistemas Operacionais (2026)**, com foco na compreensão aprofundada de programação em baixo nível, arquitetura de processadores x86, gerência de memória, drivers de dispositivos, construção de sistemas operacionais e redes de computadores *bare-metal*.
