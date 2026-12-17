# Tutorial Completo: Construindo o Sistema Operacional migOS do Zero (Bare-Metal x86) e Guia de Portabilidade entre Hardwares

Este documento é um tutorial passo a passo, acompanhado da fundamentação teórica de cada etapa, que explica como construir o **migOS** do zero utilizando exatamente o mesmo hardware de referência do projeto. Além disso, ao final de cada etapa, incluímos uma seção dedicada (**"Como adaptar para outro hardware"**) explicando o que você precisaria buscar nos manuais técnicos (*datasheets*) e quais partes do código precisariam ser modificadas caso queira portar o sistema para um computador real moderno (x86_64 / UEFI, SATA/NVMe, VESA/GOP) ou para outra arquitetura de processador (como ARM / Raspberry Pi).

> **Artigo em formato IEEE LaTeX**: O artigo acadêmico correspondente a este tutorial, formatado no padrão *IEEE Conference Template* (`IEEEtran`), encontra-se disponível em [`docs/artigo_tutorial_ieee.tex`](docs/artigo_tutorial_ieee.tex).

---

## Sumário

1. [Capítulo 1 — Especificação Detalhada do Hardware de Referência e Ambiente de Compilação](#capítulo-1--especificação-detalhada-do-hardware-de-referência-e-ambiente-de-compilação)
2. [Capítulo 2 — O Despertar da Máquina: Bootloader MBR de 512 Bytes e Transição 16-bit para 32-bit](#capítulo-2--o-despertar-da-máquina-bootloader-mbr-de-512-bytes-e-transição-16-bit-para-32-bit)
3. [Capítulo 3 — Comunicação com o Mundo Físico: Portas de E/S, LibC Freestanding e Terminal](#capítulo-3--comunicação-com-o-mundo-físico-portas-de-es-libc-freestanding-e-terminal)
4. [Capítulo 4 — Proteção e Eventos: Segmentação (GDT/TSS), Interrupções (IDT/PIC) e Isolamento de Falhas](#capítulo-4--proteção-e-eventos-segmentação-gdttss-interrupções-idtpic-e-isolamento-de-falhas)
5. [Capítulo 5 — Gerenciamento de Memória RAM: PMM (Frames), Paginação (VMM) e Heap Dinâmico (KHeap)](#capítulo-5--gerenciamento-de-memória-ram-pmm-frames-paginação-vmm-e-heap-dinâmico-kheap)
6. [Capítulo 6 — Multitarefa Preemptiva (PIT 100 Hz), Modo Usuário (Ring 3) e Syscalls (int 0x80)](#capítulo-6--multitarefa-preemptiva-pit-100-hz-modo-usuário-ring-3-e-syscalls-int-0x80)
7. [Capítulo 7 — Periféricos de Tempo, Áudio e Entrada: Relógio CMOS/RTC, PC Speaker, Teclado e Mouse PS/2](#capítulo-7--periféricos-de-tempo-áudio-e-entrada-relógio-cmosrtc-pc-speaker-teclado-e-mouse-ps2)
8. [Capítulo 8 — Armazenamento em Disco Rígido (ATA/IDE PIO) e Sistema de Arquivos Persistente (MIGFS)](#capítulo-8--armazenamento-em-disco-rígido-ataide-pio-e-sistema-de-arquivos-persistente-migfs)
9. [Capítulo 9 — Gráficos True Color (PCI BGA 32-bit), Double Buffering e Interface Mac OS System 7](#capítulo-9--gráficos-true-color-pci-bga-32-bit-double-buffering-e-interface-mac-os-system-7)
10. [Capítulo 10 — Aplicações de Alto Nível e Port Bare-Metal do Emulador de Game Boy (Pokémon Red)](#capítulo-10--aplicações-de-alto-nível-e-port-bare-metal-do-emulador-de-game-boy-pokémon-red)
11. [Matriz Geral de Portabilidade entre Arquiteturas](#matriz-geral-de-portabilidade-entre-arquiteturas)

---

## Capítulo 1 — Especificação Detalhada do Hardware de Referência e Ambiente de Compilação

### 1.1. A Máquina Alvo (Hardware que vamos programar)
Quando escrevemos um sistema operacional *bare-metal* (direto no metal, sem sistema hospedeiro por baixo), não existem drivers genéricos prontos: nós precisamos conversar com chips específicos em endereços exatos. A máquina de referência utilizada neste tutorial segue a arquitetura padrão **IBM PC AT / Intel IA-32 (x86 de 32 bits)**, emulada com precisão de registradores pelo **QEMU** (`qemu-system-i386` ou `qemu-system-x86_64`) ou executável em PCs físicos com suporte a BIOS Legacy:

| Subsistema | Chip / Controlador | Endereços / Portas de Hardware | Papel no Sistema |
| :--- | :--- | :--- | :--- |
| **Processador (CPU)** | Intel IA-32 (i386 / i686) | Registradores 16/32 bits, `CR0`, `CR2`, `CR3`, `GDTR`, `IDTR`, `TR` | Execução de instruções, paginação MMU e anéis de privilégio (Ring 0 a Ring 3) |
| **Memória RAM** | 64 MB SDRAM | `0x00000000` até `0x03FFFFFF` | Armazenamento do código do kernel, pilhas, tabelas de páginas e heap dinâmico |
| **Firmware de Partida** | BIOS Legacy PC | Carrega 512 bytes do setor LBA 0 para `0x7C00` | Autoteste inicial (POST) e serviços de disco em 16 bits (`INT 0x13`) |
| **Controlador de Interrupções** | Dual Intel 8259A PIC | Master: `0x20`/`0x21` \| Slave: `0xA0`/`0xA1` | Recebe sinais elétricos (IRQs 0–15) dos periféricos e notifica a CPU |
| **Temporizador de Sistema** | Intel 8254 PIT | Portas `0x40` a `0x43` (Clock base: 1.193.180 Hz) | Gera o pulso de 100 Hz (`IRQ0`) para o escalonador preemptivo e ondas sonoras |
| **Relógio em Tempo Real** | Motorola MC146818 (CMOS/RTC) | Porta de Índice `0x70` e Porta de Dados `0x71` | Mantém data e hora reais (BCD) alimentado pela bateria da placa-mãe |
| **Teclado e Mouse** | Intel 8042 PS/2 Controller | Porta de Dados `0x60` e Status/Comando `0x64` (`IRQ1` e `IRQ12`) | Recebe *scancodes* do teclado e pacotes de 3 bytes de movimento/clique do mouse |
| **Armazenamento em Disco** | Controlador ATA/IDE PIO | Barramento Primário: `0x1F0` a `0x1F7` | Leitura e gravação persistente de setores de 512 bytes via endereçamento LBA28 |
| **Placa de Vídeo** | Bochs/QEMU BGA (PCI) | PCI ID `0x1234:0x1111`, Portas `0x01CE`/`0x01CF`, LFB em `0xFD000000` | Exibição gráfica em alta resolução `640x480` com cores reais de 32 bits (ARGB) |
| **Áudio** | PC Speaker acoplado ao PIT | Porta do Sistema `0x61` + Canal 2 do PIT (`0x42`) | Síntese de efeitos sonoros e acorde de inicialização por onda quadrada |

### 1.2. Ambiente de Desenvolvimento e Linkagem (`build.ps1` e `linker.ld`)
Para transformar nosso código C e Assembly em uma imagem de disco inicializável (`migOS.img`), utilizamos no Windows:
1. **NASM (`nasm.exe`)**: Compila o bootloader em binário puro (`-f bin`) e os *stubs* de 32 bits em objetos ELF (`-f elf32`).
2. **GCC (32 bits)**: Compila cada arquivo `.c` usando as flags:
   ```powershell
   gcc -m32 -ffreestanding -fno-builtin -nostdlib -O2 -Wall -Wextra -Iinclude -c arquivo.c -o arquivo.o
   ```
   - `-m32`: Gera instruções x86 de 32 bits.
   - `-ffreestanding -nostdlib -fno-builtin`: Informa ao compilador que **não existe sistema operacional nem biblioteca C padrão** por baixo; nenhuma chamada externa oculta deve ser inserida.
3. **Linker Script ([`linker.ld`](linker.ld))**: Quando compilamos um programa comum, o Windows ou o Linux decide onde colocá-lo na memória. Como nós somos o próprio sistema operacional, precisamos dizer ao *GNU Linker* (`ld`) o endereço físico exato onde o nosso kernel viverá na memória RAM (`0x10000`, ou seja, na marca de 64 KB):
   ```ld
   ENTRY(_start)
   SECTIONS {
       . = 0x10000;
       .text ALIGN(4K) : {
           *kernel_entry.o(.text)
           *(.text*)
       }
       .rodata ALIGN(4K) : { *(.rodata*) }
       .data   ALIGN(4K) : { *(.data*) }
       .bss    ALIGN(4K) : {
           _bss_start = .;
           *(COMMON)
           *(.bss*)
           _bss_end = .;
       }
       _kernel_end = .;
   }
   ```
   Observe que exportamos os símbolos `_bss_start`, `_bss_end` e `_kernel_end`. Isso permite que o nosso código C saiba exatamente em qual endereço da memória RAM o binário do kernel termina, para não sobrescrever o próprio código ao alocar memória!

### 1.3. Como Adaptar para Outro Hardware (Ambiente e Linkagem)
> **E se você quiser aplicar este passo em outro hardware?**
> - **Para processadores x86_64 (64 bits)**: No script [`build.ps1`](build.ps1), substitua `-m32` por `-m64 -mno-red-zone -mcmodel=kernel` (a flag `-mno-red-zone` é obrigatória em kernels de 64 bits para impedir que a CPU use os 128 bytes abaixo do ponteiro de pilha `RSP`, o que corromperia a pilha durante uma interrupção de hardware). No [`linker.ld`](linker.ld), mude o formato de saída para `elf64-x86-64`.
> - **Para arquitetura ARM (ex.: Raspberry Pi 3 / 4)**: Você deve baixar a toolchain cruzada `arm-none-eabi-gcc` (32 bits) ou `aarch64-none-elf-gcc` (64 bits). Além disso, consulte a documentação de boot da Broadcom: o firmware da Raspberry Pi não carrega o kernel em `0x10000`, mas sim no endereço físico `0x8000` (em 32 bits) ou `0x80000` (em 64 bits). Portanto, no [`linker.ld`](linker.ld), basta alterar a linha `. = 0x10000;` para `. = 0x80000;`.

---

## Capítulo 2 — O Despertar da Máquina: Bootloader MBR de 512 Bytes e Transição 16-bit para 32-bit

- **Arquivo de referência no GitHub**: [`boot/boot.asm`](boot/boot.asm) e [`kernel/arch/i386/kernel_entry.asm`](kernel/arch/i386/kernel_entry.asm)

### 2.1. Fundamentação Teórica
Quando você aperta o botão de ligar de um computador x86, o processador não sabe que possui 32 ou 64 bits, nem sabe o que é um sistema de arquivos. Para manter compatibilidade com o processador **Intel 8086 de 1978**, toda CPU x86 inicia em **Modo Real de 16 bits**:
- Você só tem registradores de 16 bits (`AX`, `BX`, `CX`, `DX`, `SI`, `DI`, `SP`, `BP`).
- A memória é endereçada usando pares `Segmento:Offset`, calculados pela fórmula física:
  $$\text{Endereço Físico} = (\text{Segmento} \times 16) + \text{Offset}$$
- Como o offset tem 16 bits, cada segmento enxerga no máximo **64 KB** ($2^{16} = 65.536\text{ bytes}$), e o espaço total endereçável é de apenas **1 MB** (`0x00000` a `0xFFFFF`).

Após testar os componentes básicos (POST), a BIOS procura um disco inicializável, lê apenas o **primeiro setor físico do disco** (Setor LBA 0, com exatos **512 bytes**) e confere se os dois últimos bytes (posições 510 e 511) contêm a assinatura mágica `0xAA55`. Se contiverem, a BIOS copia esses 512 bytes para o endereço físico `0x7C00` da RAM e transfere a execução para lá (`jmp 0x0000:0x7C00`), passando o número do disco no registrador `DL`.

### 2.2. Implementação Passo a Passo no Nosso Hardware ([`boot/boot.asm`](boot/boot.asm))

Muitos tutoriais usam o GRUB para pular essa etapa. No **migOS**, nós escrevemos nosso próprio bootloader do zero em [`boot/boot.asm`](boot/boot.asm). Veja os 4 desafios que ele resolve em apenas 512 bytes:

#### Passo 1: Superar a barreira de 64 KB do Modo Real usando LBA em Chunks (DAP)
Nosso kernel completo (com interface gráfica, drivers e emulador) tem **512 KB** (1.024 setores de 512 bytes). Se pedirmos para a BIOS ler 512 KB de uma só vez em Modo Real de 16 bits, a operação falhará porque cruzará a fronteira de 64 KB do segmento de destino!
A solução implementada em [`boot/boot.asm`](boot/boot.asm) foi utilizar a extensão LBA da BIOS (`INT 0x13, AH=0x42`), que recebe uma tabela de 16 bytes na memória chamada **DAP (*Disk Address Packet*)**. Nós dividimos a leitura em **16 blocos (*chunks*) de 64 setores (32 KB por chamada)**. A cada bloco lido, avançamos o setor LBA em 64 e somamos `0x0800` ($32.768 / 16$) ao segmento de destino:

```nasm
CHUNK_SECTORS equ 64      ; 64 setores = 32 KB por leitura (nunca estoura 64 KB)
TOTAL_CHUNKS  equ 16      ; 16 * 32 KB = 512 KB carregados

disk_load_chunks:
    mov cx, TOTAL_CHUNKS
.chunk_loop:
    push cx
    mov si, dap
    mov ah, 0x42          ; Serviço BIOS: Extended Read Sectors via LBA
    mov dl, [boot_drive]
    int 0x13
    jc disk_error

    ; Avança o setor LBA (+64) e o segmento de memória (+0x0800 = +32 KB)
    add word [dap_lba_lo], CHUNK_SECTORS
    adc word [dap_lba_hi], 0
    add word [dap_segment], (CHUNK_SECTORS * 512) / 16
    pop cx
    loop .chunk_loop
    ret
```

#### Passo 2: Destravar a Linha de Endereço A20
Por compatibilidade com truques antigos do 8086, o 21º pino de endereço da CPU (Linha A20) nasce travado em zero, fazendo com que qualquer acesso acima de 1 MB dê a volta (*wrap-around*) para o início da RAM. Em [`boot/boot.asm`](boot/boot.asm), destravamos a linha A20 ativando o bit 1 da porta de sistema `0x92` (*Fast A20 Gate*):
```nasm
in al, 0x92
or al, 2
out 0x92, al
```

#### Passo 3: Carregar a GDT Inicial e Ligar o Modo Protegido de 32 bits
Para sair do Modo Real de 16 bits e ganhar acesso a 4 GB de memória RAM linear e registradores de 32 bits (`EAX`, `EBX`, `ESP`), precisamos:
1. Desativar as interrupções da BIOS (`cli`), pois os vetores de 16 bits da BIOS não funcionam em 32 bits.
2. Carregar uma *Global Descriptor Table* (GDT) básica na CPU com a instrução `lgdt [gdt_descriptor]`.
3. Ligar o bit 0 (`PE` — *Protection Enable*) do registrador de controle `CR0`.
4. Executar um **Salto Longo (`jmp 0x08:protected_mode_start`)**, que força o processador a esvaziar sua fila interna de instruções decodificadas em 16 bits e entrar oficialmente no Modo Protegido de 32 bits!

```nasm
cli
lgdt [gdt_descriptor]
mov eax, cr0
or eax, 1                 ; Ativa o bit PE (Protection Enable)
mov cr0, eax
jmp 0x08:protected_mode_start

BITS 32
protected_mode_start:
    mov ax, 0x10          ; Seletor do Segmento de Dados de 32 bits
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, 0x1FFFF0     ; Configura pilha temporária
    jmp 0x10000           ; Salta para o nosso Kernel (_start em kernel_entry.asm)
```

#### Passo 4: A Entrada do Kernel ([`kernel/arch/i386/kernel_entry.asm`](kernel/arch/i386/kernel_entry.asm))
No endereço `0x10000`, o código de [`kernel_entry.asm`](kernel/arch/i386/kernel_entry.asm) assume a execução, posiciona a pilha do kernel em `0x90000`, zera toda a seção `.bss` (garantindo que todas as variáveis globais não inicializadas em C comecem valendo `0`) e chama `kernel_main()` em [`kernel/kernel.c`](kernel/kernel.c).

### 2.3. Como Adaptar para Outro Hardware (Bootloader)
> **E se você quiser aplicar este passo em outro hardware?**
> - **Em um PC Físico Real via Pendrive (BIOS Legacy)**: Algumas placas-mãe reais recusam dar boot por um pendrive se os bytes `446` a `509` (`0x1BE` a `0x1FD`) do primeiro setor não contiverem uma Tabela de Partições MBR de 64 bytes com o byte `0x80` (partição ativa). Para rodar em um pendrive real sob BIOS, basta adicionar uma entrada de partição de 16 bytes antes do `dw 0xAA55` no final do [`boot/boot.asm`](boot/boot.asm).
> - **Em um PC Moderno com UEFI (x86_64 sem modo Legacy/CSM)**: Computadores modernos não usam mais a BIOS de 16 bits nem leem o setor `0x7C00`. Para portar o boot para UEFI:
>   1. Você descartará o [`boot/boot.asm`](boot/boot.asm) e escreverá um arquivo `efi_main.c` compilado como um executável PE32+ chamado `/EFI/BOOT/BOOTX64.EFI` dentro de um pendrive formatado em **FAT32**.
>   2. O firmware UEFI já entregará o processador em **64 bits (Long Mode)**, com a linha A20 ativa e paginação ligada!
>   3. No seu `efi_main.c`, você usará a tabela `SystemTable->BootServices` para carregar o binário do kernel na memória, obter o mapa de memória e chamar `ExitBootServices()` antes de saltar para `kernel_main()`.
> - **Em Arquitetura ARM (ex.: Raspberry Pi)**: Processadores ARM não têm Modo Real de 16 bits nem BIOS. Na Raspberry Pi, a própria GPU lê a partição FAT32 do cartão SD, carrega o seu arquivo `kernel8.img` diretamente na RAM no endereço `0x80000` e liga a CPU já em modo de 64 bits (`AArch64`). Você não precisará de [`boot/boot.asm`](boot/boot.asm), apenas de um [`kernel_entry.asm`](kernel/arch/i386/kernel_entry.asm) em assembly ARM que coloque os 3 núcleos secundários para dormir (`wfe`), limpe a seção `.bss` e salte para `kernel_main()`.

---

## Capítulo 3 — Comunicação com o Mundo Físico: Portas de E/S, LibC Freestanding e Terminal

- **Arquivos de referência no GitHub**: [`include/arch/i386/io.h`](include/arch/i386/io.h), [`libc/`](libc/) e [`kernel/drivers/vga/vga.c`](kernel/drivers/vga/vga.c)

### 3.1. Fundamentação Teórica
Como um programa em C conversa com um chip físico na placa-mãe? Existem duas arquiteturas clássicas na engenharia de computadores:
1. **Port-Mapped I/O (PMIO)**: Usada pela família x86 para dispositivos clássicos (PIC, PIT, PS/2, RTC, IDE, PCI). Além dos 4 GB de memória RAM, o processador possui um barramento lógico separado com **65.536 portas numeradas de `0x0000` a `0xFFFF`**. Para enviar um comando a um chip, usamos a instrução `out` (que coloca o número da porta no barramento de endereços de E/S e o valor no barramento de dados). Para ler o status de um chip, usamos a instrução `in`.
2. **Memory-Mapped I/O (MMIO)**: Usada por dispositivos de alta velocidade (como o Framebuffer de vídeo em `0xFD000000`) e por arquiteturas RISC (ARM/RISC-V). Nela, os registradores dos dispositivos aparecem como endereços físicos dentro do próprio espaço da memória RAM.

### 3.2. Implementação Passo a Passo no Nosso Hardware

#### Passo 1: As Primitivas de Porta ([`include/arch/i386/io.h`](include/arch/i386/io.h))
Como a linguagem C não possui palavras-chave nativas para as instruções `in` e `out` da CPU x86, criamos funções `static inline` com *inline assembly* em [`include/arch/i386/io.h`](include/arch/i386/io.h) para transferir 1 byte (`inb`/`outb`), 2 bytes (`inw`/`outw`) ou 4 bytes (`inl`/`outl`):
```c
static inline void outb(uint16_t port, uint8_t val) {
    __asm__ volatile ("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    __asm__ volatile ("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}
```
Essas seis pequenas funções são os "tijolos fundamentais" que todos os nossos drivers usarão nos capítulos seguintes.

#### Passo 2: Construindo nossa própria Biblioteca C ([`libc/`](libc/))
Como compilamos com `-nostdlib`, implementamos na pasta [`libc/`](libc/) todas as funções de base:
- [`libc/string.c`](libc/string.c): Funções `memcpy`, `memset`, `memmove`, `memcmp`, `strlen`, `strcpy`, `strcmp`, `strncmp`, `strchr`, `strstr`. Note que em [`libc/string.c`](libc/string.c) escrevemos `memcpy` copiando blocos de 32 bits (`uint32_t`) de 4 em 4 (16 bytes por ciclo de laço), o que torna a cópia de quadros de vídeo até 8 vezes mais rápida do que copiar byte a byte!
- [`libc/stdlib.c`](libc/stdlib.c): Conversões numéricas (`itoa`, `atoi`, `strtol`), ordenação `qsort` e gerador pseudoaleatório (`rand`/`srand`).
- [`libc/stdio.c`](libc/stdio.c): Implementação completa do formatador `vsnprintf` e `printf`, permitindo imprimir variáveis formatadas (`%d`, `%x`, `%s`, `%08X`) diretamente na tela.

#### Passo 3: O Terminal Gráfico com Histórico e Scrollbar ([`kernel/drivers/vga/vga.c`](kernel/drivers/vga/vga.c))
Em [`kernel/drivers/vga/vga.c`](kernel/drivers/vga/vga.c), construímos o terminal de texto do sistema operando sobre a resolução de `640x480` (80 colunas por 30 linhas, com fonte bitmap de `8x16` pixels), equipado com um buffer contínuo de 120 linhas, barra de rolagem lateral na coluna 79, espelhamento automático para a porta serial `COM1` (`0x3F8`) e suporte a acentuação UTF-8 convertida para a tabela IBM CP437.

### 3.3. Como Adaptar para Outro Hardware (Comunicação de E/S)
> **E se você quiser aplicar este passo em outro hardware?**
> - **Em Arquitetura ARM ou RISC-V**: Se você tentar compilar [`include/arch/i386/io.h`](include/arch/i386/io.h) para ARM, o compilador acusará erro porque as instruções `inb` e `outb` não existem em processadores ARM. Para adaptar qualquer driver para ARM:
>   1. Abra o *datasheet* do processador ARM alvo (por exemplo, o manual *BCM2835/BCM2837 ARM Peripherals* da Raspberry Pi) e localize o endereço físico base dos periféricos (ex.: `0x3F000000` na Pi 3 ou `0xFE000000` na Pi 4).
>   2. Substitua as funções de [`include/arch/i386/io.h`](include/arch/i386/io.h) por macros de leitura/escrita em memória volátil (*Memory-Mapped I/O*):
>      ```c
>      #define MMIO_WRITE32(addr, val) (*(volatile uint32_t *)(addr) = (val))
>      #define MMIO_READ32(addr)       (*(volatile uint32_t *)(addr))
>      ```

---

## Capítulo 4 — Proteção e Eventos: Segmentação (GDT/TSS), Interrupções (IDT/PIC) e Isolamento de Falhas

- **Arquivos de referência no GitHub**: [`kernel/arch/i386/gdt.c`](kernel/arch/i386/gdt.c), [`kernel/arch/i386/idt.c`](kernel/arch/i386/idt.c), [`kernel/arch/i386/pic.c`](kernel/arch/i386/pic.c), [`kernel/arch/i386/isr.c`](kernel/arch/i386/isr.c) e [`kernel/arch/i386/isr_asm.asm`](kernel/arch/i386/isr_asm.asm)

### 4.1. Fundamentação Teórica
Um sistema operacional não pode ficar perguntando o tempo todo para o teclado *"alguma tecla foi apertada agora?"* (*polling*), pois isso desperdiçaria 100% do tempo da CPU. Em vez disso, o hardware trabalha por **interrupções**: quando você aperta uma tecla ou move o mouse, o dispositivo envia um sinal elétrico para o chip **PIC 8259A**, que avisa o processador. O processador pausa o que estava fazendo, consulta a **Tabela de Descritores de Interrupção (IDT)**, executa a função do driver correspondente e depois retoma o programa exatamente de onde parou.

Além disso, o processador x86 possui **4 Anéis de Privilégio (Ring 0 a Ring 3)**:
- **Ring 0 (Modo Kernel / Supervisor)**: Acesso total a todas as instruções da CPU e a toda a memória.
- **Ring 3 (Modo Usuário)**: Modo restrito onde rodam os programas comuns. Se um código em Ring 3 tentar desligar as interrupções (`cli`), acessar uma porta de hardware (`inb`/`outb`) ou ler a memória do kernel, a CPU bloqueia a instrução no mesmo nanossegundo e dispara uma exceção de proteção para o kernel tratar!

```mermaid
sequenceDiagram
    autonumber
    participant App as Processo em Execução
    participant PIC as Chip PIC 8259A / CPU
    participant IDT as Tabela IDT (256 Portões)
    participant Stub as isr_asm.asm (Contexto)
    participant Handler as isr.c / Driver C

    PIC->>App: Interrupção de Hardware (IRQ) ou Exceção (#PF / #GP)
    App->>IDT: CPU salva EFLAGS, CS, EIP na pilha e consulta vetor na IDT
    IDT->>Stub: Salta para o stub Assembly correspondente
    Stub->>Stub: pusha (salva EAX..EDI) e garante segmento de dados Ring 0
    Stub->>Handler: Chama tratador em C passando ponteiro registers_t*
    Handler->>PIC: Processa evento / Isola falha Ring 3 e envia EOI (0x20)
    Stub->>App: popa + iret (Restaura registradores e retoma execução)
```

### 4.2. Implementação Passo a Passo no Nosso Hardware

#### Passo 1: GDT Definitiva de 6 Entradas e TSS ([`kernel/arch/i386/gdt.c`](kernel/arch/i386/gdt.c))
Substituímos a GDT provisória do bootloader por uma tabela completa de 6 descritores em [`kernel/arch/i386/gdt.c`](kernel/arch/i386/gdt.c):
1. `0x00`: Descritor Nulo (obrigatório pela arquitetura x86).
2. `0x08`: Código do Kernel (Ring 0, `DPL = 0`).
3. `0x10`: Dados do Kernel (Ring 0, `DPL = 0`).
4. `0x1B`: Código de Usuário (Ring 3, `DPL = 3`).
5. `0x23`: Dados de Usuário (Ring 3, `DPL = 3`).
6. `0x28`: **Task State Segment (TSS)** — uma estrutura vital (`tss_entry_t`) que guarda o campo `esp0`. Sempre que a CPU está executando um programa em Ring 3 e ocorre uma interrupção ou syscall, o hardware lê automaticamente o campo `esp0` do TSS para trocar a pilha de usuário por uma pilha limpa e segura do kernel!

#### Passo 2: Remapeamento do Controlador PIC 8259A ([`kernel/arch/i386/pic.c`](kernel/arch/i386/pic.c))
Por um erro histórico de projeto do IBM PC original, o chip PIC Master mapeia as interrupções de hardware `IRQ 0..7` nos vetores `8..15` da CPU. Porém, no Modo Protegido de 32 bits, os vetores `0..31` são reservados para exceções internas da própria CPU (por exemplo, o vetor 8 é *Double Fault* e o vetor 13 é *General Protection Fault*!). Se não remapearmos o PIC, toda vez que o relógio bater (`IRQ0`), a CPU achará que sofreu um *Double Fault*!
Em [`kernel/arch/i386/pic.c`](kernel/arch/i386/pic.c), enviamos as palavras de comando `ICW1` a `ICW4` para as portas `0x20`/`0x21` e `0xA0`/`0xA1`, deslocando as `IRQs 0..7` para os vetores **32..39** e as `IRQs 8..15` para os vetores **40..47**.

#### Passo 3: IDT e Isolamento de Falhas Ring 0 vs. Ring 3 ([`idt.c`](kernel/arch/i386/idt.c) e [`isr.c`](kernel/arch/i386/isr.c))
Em [`kernel/arch/i386/idt.c`](kernel/arch/i386/idt.c), preenchemos os 256 portões da IDT e carregamos a tabela com a instrução `lidt`. Já em [`kernel/arch/i386/isr.c`](kernel/arch/i386/isr.c), implementamos o isolamento de falhas (*Fault Isolation*):
```c
bool from_user = ((regs->cs & 0x3) == 3);
if (from_user) {
    /* A falha ocorreu em um programa de usuário (Ring 3)!
     * Não derrubamos o sistema operacional: exibimos o diagnóstico e
     * encerramos apenas o processo infrator com Segmentation Fault. */
    task_exit(-1);
    return;
}
/* Se a falha ocorreu em Ring 0 (dentro do próprio Kernel), dispara Kernel Panic */
```

### 4.3. Como Adaptar para Outro Hardware (Interrupções e Proteção)
> **E se você quiser aplicar este passo em outro hardware?**
> - **Em PCs Modernos Multicore / x86_64 (Local APIC e I/O APIC)**: O chip PIC 8259A só consegue entregar interrupções para um único núcleo de CPU. Se você quiser usar múltiplos núcleos (SMP) ou rodar em x86_64 moderno:
>   1. Desative o PIC 8259A mascarando todas as portas (`outb(0x21, 0xFF); outb(0xA1, 0xFF);`).
>   2. Procure na memória RAM pela tabela **ACPI MADT** (assinatura `"APIC"`), que informa o endereço físico do **Local APIC** (geralmente `0xFEE00000`) e do **I/O APIC** (`0xFEC00000`).
>   3. Substitua [`kernel/arch/i386/pic.c`](kernel/arch/i386/pic.c) por funções que escrevam nos registradores MMIO do I/O APIC para rotear as IRQs.
> - **Em Arquitetura ARM (Raspberry Pi / Cortex-A)**: Não existem GDT, TSS nem IDT de 256 portões. No ARM, os anéis de privilégio chamam-se **Exception Levels (`EL0` = Usuário, `EL1` = Kernel)**. Você deve substituir [`gdt.c`](kernel/arch/i386/gdt.c) e [`idt.c`](kernel/arch/i386/idt.c) por uma tabela de vetores de 16 entradas alinhada em 2048 bytes e gravar o endereço dela no registrador `VBAR_EL1` (`msr vbar_el1, x0`), além de substituir [`pic.c`](kernel/arch/i386/pic.c) por um driver para o controlador **ARM GIC (Generic Interrupt Controller)**.

---

## Capítulo 5 — Gerenciamento de Memória RAM: PMM (Frames), Paginação (VMM) e Heap Dinâmico (KHeap)

- **Arquivos de referência no GitHub**: [`kernel/memory/pmm.c`](kernel/memory/pmm.c), [`kernel/memory/vmm.c`](kernel/memory/vmm.c) e [`kernel/memory/kheap.c`](kernel/memory/kheap.c)

### 5.1. Fundamentação Teórica
Gerenciar a memória RAM de um computador exige resolver três problemas diferentes, que no **migOS** são divididos em três módulos:
1. **PMM (*Physical Memory Manager* — [`pmm.c`](kernel/memory/pmm.c))**: Olha para os 64 MB de memória RAM física como um grande loteamento dividido em terrenos fixos de **4 KB (4.096 bytes)** chamados *frames*. Ele usa um *bitmap* (mapa de bits) onde cada bit (`0` ou `1`) diz se aquele bloco de 4 KB está livre ou ocupado.
2. **VMM (*Virtual Memory Manager* / Paginação — [`vmm.c`](kernel/memory/vmm.c))**: Ativa a **MMU (*Memory Management Unit*)** do processador. Com a paginação ativa, os programas não enxergam os endereços físicos reais da RAM, mas sim **endereços virtuais** traduzidos por uma árvore de dois níveis (*Page Directory* $\rightarrow$ *Page Table* $\rightarrow$ *Frame Físico de 4 KB*). Isso permite:
   - Isolar processos: dois programas de usuário podem usar o mesmo endereço virtual (ex.: `0x08048000`) apontando para quadros físicos totalmente diferentes na RAM.
   - Proteger o kernel: páginas marcadas sem o bit `VMM_PAGE_USER` geram um *Page Fault* (`#PF`, vetor 14) imediato se um programa em Ring 3 tentar lê-las ou alterá-las.
3. **KHeap (*Kernel Dynamic Heap* — [`kheap.c`](kernel/memory/kheap.c))**: Quando o kernel precisa alocar apenas 64 bytes para uma string ou 300 bytes para uma janela, entregar um bloco inteiro de 4 KB seria um desperdício. O KHeap pede blocos grandes ao PMM e os fatia dinamicamente através das funções `kmalloc()`, `kcalloc()`, `krealloc()` e `kfree()`.

```mermaid
flowchart LR
    Virt["Endereço Virtual 32-bit<br/>[ Dir (10b) | Tab (10b) | Offset (12b) ]"] --> CR3["Registrador CR3<br/>(Page Directory)"]
    CR3 --> PD["Page Directory<br/>(1024 Entradas)"]
    PD --> PT["Page Table<br/>(1024 Entradas)"]
    PT --> Frame["Frame Físico (4 KB)<br/>Gerenciado pelo PMM"]
```

### 5.2. Implementação Passo a Passo no Nosso Hardware

#### Passo 1: Cuidado com o Limite de 640 KB e Inicialização do PMM ([`kernel/memory/pmm.c`](kernel/memory/pmm.c))
Nos PCs x86, a faixa de memória física entre `0xA0000` (640 KB) e `0xFFFFF` (1 MB) não é memória RAM comum: ela é conectada diretamente ao hardware de vídeo VGA (`0xA0000` e `0xB8000`) e à ROM da BIOS.
- Como nosso kernel começa em `0x10000` (64 KB), ele precisa terminar antes de `0xA0000`! Por isso, movemos grandes buffers (como a memória do emulador de Game Boy e do editor de texto) para serem alocados dinamicamente no Heap, mantendo o fim do kernel em `0x5D720` (com mais de 270 KB de folga).
- Ao iniciar o [`pmm.c`](kernel/memory/pmm.c), marcamos todo o primeiro 1 MB (`0x000000` a `0x100000`) como ocupado no bitmap para nunca sobrescrever a BIOS ou a memória VGA, e liberamos os frames de 4 KB acima disso para uso do sistema.

#### Passo 2: Construindo as Tabelas de Paginação de 2 Níveis ([`kernel/memory/vmm.c`](kernel/memory/vmm.c))
Em [`kernel/memory/vmm.c`](kernel/memory/vmm.c), criamos o diretório de páginas do kernel mapeando:
1. Os primeiros **128 MB de RAM** de forma idêntica (*identity mapping*: endereço virtual `0x00100000` aponta para o físico `0x00100000`) com permissão exclusiva de Supervisor (`U/S = 0`).
2. Os **4 MB do Linear Framebuffer de vídeo (`0xFD000000`)** da placa gráfica BGA. Sem mapear essa região nas tabelas de página, o primeiro pixel desenhado na tela após ligar a paginação causaria um *Page Fault*!
3. Carregamos o endereço físico do diretório no registrador `CR3` e ligamos o bit 31 (`PG`) do registrador `CR0`.

#### Passo 3: O Alocador `kmalloc` e `kfree` com Coalescência ([`kernel/memory/kheap.c`](kernel/memory/kheap.c))
Em [`kernel/memory/kheap.c`](kernel/memory/kheap.c), organizamos o Heap (iniciado na marca de 2 MB, `0x200000`) como uma lista duplamente encadeada de blocos precedidos pelo cabeçalho `kheap_block_t`:
- **Splitting (Divisão)**: Se você pedir `kmalloc(100)` e o bloco livre tiver `4096` bytes, o alocador fatia o bloco em um ocupado de `100` bytes e cria um novo bloco livre com o restante.
- **Coalescing (Fusão Imediata)**: Quando `kfree(ptr)` é chamado, o alocador olha para o vizinho da esquerda (`prev`) e da direita (`next`). Se estiverem livres, ele os funde em um único bloco grande novamente, evitando que a memória fique picotada (fragmentação externa).

### 5.3. Como Adaptar para Outro Hardware (Memória e MMU)
> **E se você quiser aplicar este passo em outro hardware?**
> - **Em um PC Físico Real (Mapa de Memória E820)**: Em uma máquina real, a memória RAM física pode conter regiões reservadas para placas PCI e tabelas ACPI no meio da RAM. Para descobrir exatamente onde estão os "buracos" da placa-mãe, adicione no [`boot/boot.asm`](boot/boot.asm) uma chamada à interrupção da BIOS `INT 0x15, EAX=0xE820` (ou `GetMemoryMap()` no UEFI) e passe a lista de regiões reservadas para a função `pmm_init()` em [`kernel/memory/pmm.c`](kernel/memory/pmm.c) marcar esses quadros como indisponíveis no bitmap.
> - **Em Arquitetura x86_64 (64 bits)**: O modo de 64 bits exige **Paginação de 4 Níveis** (`PML4` $\rightarrow$ `PDPT` $\rightarrow$ `Page Directory` $\rightarrow$ `Page Table`), onde cada entrada tem 64 bits (8 bytes) em vez de 32 bits, e cada tabela tem 512 entradas em vez de 1024. Você precisará adaptar as estruturas de [`include/kernel/vmm.h`](include/kernel/vmm.h) e [`kernel/memory/vmm.c`](kernel/memory/vmm.c) para percorrer 4 níveis antes de gravar a raiz no `CR3`.
> - **Em Arquitetura ARM (Raspberry Pi)**: Não existem registradores `CR0`, `CR2` ou `CR3`. No ARM, você deve alterar apenas o [`kernel/memory/vmm.c`](kernel/memory/vmm.c) para gravar o endereço base da tabela de páginas nos registradores `TTBR0_EL1` (usuário) e `TTBR1_EL1` (kernel), configurar os atributos de cache no `MAIR_EL1` e ativar o bit `M` (MMU Enable) no registrador de controle `SCTLR_EL1`. O [`pmm.c`](kernel/memory/pmm.c) e o [`kheap.c`](kernel/memory/kheap.c) são escritos em C puro e funcionam em ARM sem precisar alterar uma única linha!

---

## Capítulo 6 — Multitarefa Preemptiva (PIT 100 Hz), Modo Usuário (Ring 3) e Syscalls (int 0x80)

- **Arquivos de referência no GitHub**: [`kernel/arch/i386/timer.c`](kernel/arch/i386/timer.c), [`kernel/task/task.c`](kernel/task/task.c) e [`kernel/syscall/syscall.c`](kernel/syscall/syscall.c)

### 6.1. Fundamentação Teórica
Como um processador de um único núcleo consegue rodar vários processos ao mesmo tempo? A resposta é a **Multitarefa Preemptiva**:
1. Programamos o chip temporizador (**PIT 8254**) para disparar uma interrupção elétrica (`IRQ0`) a cada **10 milissegundos (100 vezes por segundo)**.
2. Mesmo que um programa esteja preso em um laço `while(1)` infinito, o pulso elétrico do `IRQ0` força a CPU a pausar o programa e entrar no tratador de relógio do kernel.
3. Quando a fatia de tempo (*time slice* / *quantum*) daquele processo acaba, o escalonador (**Scheduler Round-Robin**) salva o ponteiro da pilha atual (`ESP`) dentro da ficha cadastral daquele processo — o **PCB (*Process Control Block*, `task_t`)** — e carrega o `ESP` e o diretório de páginas (`CR3`) do próximo processo da fila!

### 6.2. Implementação Passo a Passo no Nosso Hardware

#### Passo 1: A Troca Atômica de Contexto ([`kernel/arch/i386/isr_asm.asm`](kernel/arch/i386/isr_asm.asm) e [`kernel/task/task.c`](kernel/task/task.c))
Veja como a troca de um processo para outro acontece em menos de 15 linhas de Assembly no arquivo [`kernel/arch/i386/isr_asm.asm`](kernel/arch/i386/isr_asm.asm):
```nasm
_timer_isr_wrapper:
    pusha                  ; 1. Salva EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI do processo A
    xor eax, eax
    mov ax, ds
    push eax               ; 2. Salva o seletor de segmento DS na pilha do processo A

    mov ax, 0x10           ; 3. Carrega segmentos de dados do Kernel (Ring 0)
    mov ds, ax
    mov es, ax

    push esp               ; 4. Passa o ponteiro da pilha atual (ESP) para o C
    call timer_handler_c   ; 5. O escalonador em C escolhe o processo B e retorna o novo ESP em EAX!
    mov esp, eax           ; 6. MÁGICA DA TROCA DE CONTEXTO: Agora estamos na pilha do processo B!

    pop eax                ; 7. Restaura o segmento DS do processo B
    mov ds, ax
    mov es, ax
    popa                   ; 8. Restaura os registradores do processo B
    iret                   ; 9. A CPU salta diretamente para onde o processo B havia parado!
```

#### Passo 2: Criando Processos em Ring 3 e a Barreira de Syscalls (`int 0x80`)
Em [`kernel/task/task.c`](kernel/task/task.c), a função `task_create_user()` cria um diretório de páginas exclusivo (`vmm_create_user_directory()`), aloca uma pilha de usuário em `0xBFFF0000` com permissão `VMM_PAGE_USER` e prepara na pilha de kernel um quadro de retorno contendo os seletores de Ring 3 (`SS = 0x23`, `CS = 0x1B`). Quando o escalonador executa `iret` para essa tarefa pela primeira vez, a CPU rebaixa seu nível de privilégio para **Ring 3**!

Para que esse programa em Ring 3 possa imprimir textos na tela, ler o teclado ou consultar o tempo de atividade sem tocar no hardware, criamos em [`kernel/syscall/syscall.c`](kernel/syscall/syscall.c) a interface de **Chamadas de Sistema via `int 0x80`** (com `DPL = 3` na IDT), incluindo validação de segurança (`syscall_validate_user_buffer`) que impede que o usuário passe ponteiros inválidos ou pertencentes à memória do kernel.

> **Como testar na prática**: No terminal do migOS, digite `ps` (para listar processos), `ring3` (para ver um processo de usuário fazendo chamadas `int 0x80`), `faultdemo` (para ver um processo Ring 3 tentar invadir a memória do kernel e ser encerrado por `#PF` sem travar o SO) e `gpfdemo` (para ver um processo Ring 3 tentar executar `cli` e ser interceptado por `#GP`).

### 6.3. Como Adaptar para Outro Hardware (Multitarefa e Syscalls)
> **E se você quiser aplicar este passo em outro hardware?**
> - **Em Arquitetura x86_64 (64 bits)**:
>   1. No `_timer_isr_wrapper` em [`isr_asm.asm`](kernel/arch/i386/isr_asm.asm), a instrução `pusha`/`popa` não existe em 64 bits; você deve empilhar manualmente os 15 registradores de 64 bits (`push rax`, `push rbx`, ..., `push r15`) e substituir `iret` por `iretq`.
>   2. Para chamadas de sistema mais rápidas, você pode configurar os registradores MSR `IA32_STAR` e `IA32_LSTAR` para usar a instrução `syscall` / `sysret` em vez de `int 0x80`.
> - **Em Arquitetura ARM (Raspberry Pi)**:
>   1. Substitua o temporizador PIT 8254 ([`timer.c`](kernel/arch/i386/timer.c)) pelo **ARM Generic Timer** embutido no próprio núcleo Cortex-A (registradores `CNTP_TVAL_EL0` e `CNTP_CTL_EL0`).
>   2. No wrapper de troca de contexto, salve os pares de registradores ARM (`stp x0, x1, [sp, #-16]!` até `x30`) e use a instrução `eret` (*Exception Return*) em vez de `iret`.
>   3. Substitua `int 0x80` pela instrução `svc #0` (*Supervisor Call*).

---

## Capítulo 7 — Periféricos de Tempo, Áudio e Entrada: Relógio CMOS/RTC, PC Speaker, Teclado e Mouse PS/2

- **Arquivos de referência no GitHub**: [`kernel/drivers/rtc/rtc.c`](kernel/drivers/rtc/rtc.c), [`kernel/drivers/sound/sound.c`](kernel/drivers/sound/sound.c), [`kernel/drivers/keyboard/keyboard.c`](kernel/drivers/keyboard/keyboard.c) e [`kernel/drivers/mouse/mouse.c`](kernel/drivers/mouse/mouse.c)

### 7.1. Fundamentação Teórica e Passo a Passo no Nosso Hardware

#### 1. Relógio em Tempo Real CMOS/RTC ([`kernel/drivers/rtc/rtc.c`](kernel/drivers/rtc/rtc.c))
A placa-mãe possui uma memória alimentada por bateria (CMOS) associada ao chip **RTC MC146818**, acessível pelas portas `0x70` (onde escrevemos qual registrador queremos ler) e `0x71` (de onde lemos o valor):
- **Evitando leituras corrompidas (Bit UIP)**: Se lermos a hora exatamente no microssegundo em que o relógio está mudando de `23:59:59` para `00:00:00`, leremos dados misturados. Por isso, em [`rtc.c`](kernel/drivers/rtc/rtc.c), lemos o Registrador de Status A (`0x0A`) e aguardamos o bit 7 (*Update In Progress*) ficar igual a `0`, lendo duas vezes seguidas até obter valores idênticos.
- **Decodificação BCD**: Os chips RTC antigos guardam os números em *Binary-Coded Decimal* (onde o byte `0x25` significa 25 segundos, e não 37!). Nós verificamos o bit 2 do Registrador de Status B (`0x0B`) e convertemos automaticamente: `bin = ((bcd >> 4) * 10) + (bcd & 0x0F)`.

#### 2. Driver de Áudio PC Speaker ([`kernel/drivers/sound/sound.c`](kernel/drivers/sound/sound.c))
Para produzir som sem precisar de uma placa de som complexa, usamos o **Canal 2 do chip PIT 8254** conectado ao alto-falante interno do PC:
- Calculamos o divisor para a frequência desejada em Hertz: $\text{Divisor} = 1.193.180 / \text{Frequência}$.
- Enviamos o byte de comando `0xB6` (modo gerador de onda quadrada) para a porta `0x43`, enviamos os 2 bytes do divisor para a porta `0x42` e ligamos os bits 0 e 1 da porta `0x61`. Com isso, construímos em [`sound.c`](kernel/drivers/sound/sound.c) o acorde de inicialização clássico (*Startup Chime*), cliques de interface, alerta *Sosumi* e som de lixeira!

#### 3. Teclado e Mouse PS/2 ([`keyboard.c`](kernel/drivers/keyboard/keyboard.c) e [`mouse.c`](kernel/drivers/mouse/mouse.c))
Ambos são gerenciados pelo controlador **Intel 8042** nas portas `0x60` (dados) e `0x64` (comando/status):
- **Teclado (`IRQ1`, Vetor 33)**: Cada tecla pressionada envia um *scancode* (ex.: `0x1E` para a letra `A`), e ao soltar envia o mesmo código somado a `0x80` (`0x9E`). Em [`keyboard.c`](kernel/drivers/keyboard/keyboard.c), traduzimos os scancodes para ASCII levando em conta `Shift`/`Caps Lock` e alimentamos tanto o buffer do terminal quanto uma fila circular de eventos para os jogos.
- **Mouse (`IRQ12`, Vetor 44)**: O mouse PS/2 inicia desativado. Em [`mouse.c`](kernel/drivers/mouse/mouse.c), habilitamos a porta auxiliar PS/2 (comando `0xA8` na porta `0x64`), ativamos a interrupção `IRQ12` no byte de configuração do 8042 e enviamos `0xF4` ao mouse. A partir daí, cada movimento dispara 3 interrupções consecutivas trazendo um pacote de 3 bytes (Byte 0: botões Esquerdo/Direito/Meio e bits de sinal; Byte 1: deslocamento $\Delta X$; Byte 2: deslocamento $\Delta Y$), atualizando as coordenadas $(X, Y)$ na tela de `0..639` e `0..479`.

### 7.2. Como Adaptar para Outro Hardware (Entrada, Tempo e Som)
> **E se você quiser aplicar este passo em outro hardware?**
> - **Usando Teclado e Mouse USB em um PC Físico Real**:
>   - **Dica de Ouro (Sem alterar código!)**: Quase todas as placas-mãe x86 possuem na BIOS/UEFI uma opção chamada **"USB Legacy Support"** ou **"Port 60/64 Emulation"**. Quando ativada, a própria placa-mãe intercepta seu teclado e mouse USB e finge para o sistema operacional que eles estão conectados nas portas `0x60` e `0x64` de um chip PS/2 8042! Assim, [`keyboard.c`](kernel/drivers/keyboard/keyboard.c) e [`mouse.c`](kernel/drivers/mouse/mouse.c) funcionam direto em hardware real.
>   - **Sem emulação da BIOS**: Caso queira escrever um driver USB nativo, você deve escaneá-lo no barramento PCI (Classe `0x0C`, Subclasse `0x03` — controlador **xHCI** para USB 3.0 ou **EHCI** para USB 2.0) e implementar o protocolo *USB HID Boot Protocol*.
> - **Em Notebooks/PCs Modernos sem PC Speaker Físico**: Muitos notebooks modernos não soldam mais o pequeno alto-falante piezoelétrico da porta `0x61` na placa-mãe. Para sair som nos alto-falantes normais ou fone de ouvido, você deve substituir [`sound.c`](kernel/drivers/sound/sound.c) por um driver para o controlador PCI **Intel High Definition Audio (HDA)** ou **AC'97**.

---

## Capítulo 8 — Armazenamento em Disco Rígido (ATA/IDE PIO) e Sistema de Arquivos Persistente (MIGFS)

- **Arquivos de referência no GitHub**: [`kernel/drivers/ata/ata.c`](kernel/drivers/ata/ata.c) e [`kernel/fs/migfs.c`](kernel/fs/migfs.c)

### 8.1. Fundamentação Teórica
Memória RAM é volátil: desligou a energia, tudo desaparece. Para criar um sistema operacional de verdade — onde pastas, textos e jogos salvos permanecem gravados após reiniciar a máquina — precisamos conversar com o disco rígido e projetar um **Sistema de Arquivos**.

O disco rígido enxerga sua superfície apenas como uma fita numerada de blocos de 512 bytes: Setor LBA 0, Setor LBA 1, Setor LBA 2... Já o usuário quer enxergar pastas (`/docs`, `/jogos`), nomes de arquivos (`nota.txt`), tamanhos e datas de modificação. O papel do nosso sistema de arquivos (**MIGFS**) é organizar esses blocos numéricos de 512 bytes em uma estrutura lógica hierárquica.

```mermaid
flowchart TD
    subgraph Layout do Disco Rígido ATA (migOS.img)
        S0["Setor LBA 0 (512 B)<br/>Bootloader MBR (0xAA55)"] --> S1["Setores LBA 1 a 1024 (512 KB)<br/>Binário do Kernel migOS"]
        S1 --> S1025["Setor LBA 1025<br/>Superbloco do MIGFS (Magic 0x4D494746)"]
        S1025 --> S1026["Setores LBA 1026+<br/>Tabela de Descritores (Inodes de 64 bytes)<br/>Nome, Tamanho, Tipo (Arq/Pasta), Pai, Timestamps RTC"]
        S1026 --> SData["Setores de Dados<br/>Conteúdo dos Arquivos .txt, Scripts e Saves .sav"]
    end
```

### 8.2. Implementação Passo a Passo no Nosso Hardware

#### Passo 1: Driver de Disco ATA/IDE PIO de 28 bits ([`kernel/drivers/ata/ata.c`](kernel/drivers/ata/ata.c))
Em [`kernel/drivers/ata/ata.c`](kernel/drivers/ata/ata.c), implementamos as funções `ata_read_sectors(lba, count, buffer)` e `ata_write_sectors(lba, count, buffer)` conversando diretamente com o canal IDE primário nas portas `0x1F0` a `0x1F7`:
1. Aguardamos o disco ficar livre checando se o bit 7 (`BSY` — *Busy*) da porta `0x1F7` vale zero.
2. Enviamos os 4 bits mais altos do endereço LBA somados a `0xE0` (Modo LBA, Drive Master) para a porta `0x1F6`.
3. Enviamos a contagem de setores para `0x1F2` e os 24 bits inferiores do número do setor LBA para as portas `0x1F3`, `0x1F4` e `0x1F5`.
4. Enviamos o comando `0x20` (*Read*) ou `0x30` (*Write*) para a porta `0x1F7`.
5. Assim que o disco sinaliza que os dados estão prontos (bit 3 `DRQ` ativo em `0x1F7`), transferimos 256 palavras de 16 bits (512 bytes) pela porta `0x1F0` com `inw(0x1F0)` ou `outw(0x1F0, word)`. Na escrita, enviamos ainda o comando `0xE7` (*Cache Flush*) para garantir a gravação física imediata.

#### Passo 2: O Sistema de Arquivos MIGFS ([`kernel/fs/migfs.c`](kernel/fs/migfs.c))
Como os setores `0` a `1024` guardam o bootloader e o kernel, nossa partição de arquivos começa no setor **LBA 1025**:
- **Superbloco**: Guarda a assinatura `0x4D494746` (`"MIGF"`). Durante o boot, `migfs_init()` lê o setor 1025: se encontrar essa assinatura, carrega automaticamente todas as pastas e arquivos que você havia criado na sessão anterior!
- **Árvore de Diretórios e Timestamps**: Cada entrada da tabela de arquivos guarda seu índice de diretório pai (`parent_index`) e os carimbos `created_time` e `modified_time` obtidos do nosso driver CMOS/RTC ([`rtc.c`](kernel/drivers/rtc/rtc.c)).

### 8.3. Como Adaptar para Outro Hardware (Discos SATA AHCI, NVMe e MicroSD)
> **E se você quiser aplicar este passo em outro hardware?**
> A grande vantagem da forma como construímos o **migOS** é que todo o sistema de arquivos ([`kernel/fs/migfs.c`](kernel/fs/migfs.c)) depende de **apenas duas funções** do arquivo [`kernel/drivers/ata/ata.c`](kernel/drivers/ata/ata.c): ler um setor LBA e escrever um setor LBA!
> - **Em PCs com Disco SATA (Modo AHCI)**:
>   - *Opção sem alterar código*: Entre na BIOS da placa-mãe e mude *SATA Operation Mode* de `AHCI` para `IDE / Legacy`. O hardware simulará as portas `0x1F0..0x1F7` e o [`ata.c`](kernel/drivers/ata/ata.c) funcionará sem mexer em nada!
>   - *Opção AHCI Nativo*: Localize o controlador SATA no barramento PCI (Classe `0x01`, Subclasse `0x06`), leia o endereço físico no registrador `BAR5` (`ABAR`) e substitua o corpo de `ata_read_sectors` e `ata_write_sectors` pelo envio de um pacote `FIS_REG_H2D` (comando DMA `0xC8` / `0xCA`) via memória.
> - **Em PCs Modernos com SSD M.2 NVMe**: Localize o SSD no barramento PCI Express (Classe `0x01`, Subclasse `0x08`, Interface `0x02`), mapeie o `BAR0` via MMIO, configure uma *Admin Queue* e uma *I/O Submission/Completion Queue* na RAM e envie os comandos NVMe `0x02` (Read) e `0x01` (Write) dentro de [`ata.c`](kernel/drivers/ata/ata.c).
> - **Em Arquitetura ARM (Cartão MicroSD na Raspberry Pi)**: Substitua o interior de [`ata.c`](kernel/drivers/ata/ata.c) por chamadas ao controlador **EMMC** da placa (enviando `CMD17` para ler 512 bytes e `CMD24` para gravar 512 bytes). O [`migfs.c`](kernel/fs/migfs.c) continuará funcionando exatamente igual!

---

## Capítulo 9 — Gráficos True Color (PCI BGA 32-bit), Double Buffering e Interface Mac OS System 7

- **Arquivos de referência no GitHub**: [`kernel/drivers/bga/bga.c`](kernel/drivers/bga/bga.c) e [`kernel/gui/gui.c`](kernel/gui/gui.c)

### 9.1. Fundamentação Teórica
Como desenhar janelas, ícones, sombras e um cursor de mouse suave a 60 quadros por segundo?
1. **Linear Framebuffer (LFB) em 32 bits**: Na resolução de `640x480` com 32 bits por pixel (formato `0x00RRGGBB`, onde cada canal Vermelho, Verde e Azul varia de `0x00` a `0xFF`, oferecendo 16,7 milhões de cores), a tela inteira é representada na memória como uma matriz linear de $640 \times 480 = 307.200\text{ inteiros de 32 bits}$ ($1.228.800\text{ bytes}$). Para acender um pixel na posição $(X, Y)$, basta calcular o índice:
   $$\text{Endereço do Pixel}(X, Y) = \text{Base do Framebuffer} + (Y \times 640 + X) \times 4$$
2. **Por que o Double Buffering é obrigatório?**: Se apagarmos a tela e redesenharmos as janelas diretamente no endereço da placa de vídeo (`0xFD000000`), o monitor mostrará metade da tela apagada enquanto a CPU ainda está desenhando a outra metade, causando forte cintilação (*flickering*). Para evitar isso, desenhamos tudo primeiro em um array na memória RAM (`backbuffer`) e, quando o quadro está 100% pronto, copiamos os 1,22 MB de uma só vez para a placa de vídeo!

### 9.2. Implementação Passo a Passo no Nosso Hardware

#### Passo 1: Escaneando o Barramento PCI para achar a Placa de Vídeo ([`kernel/drivers/bga/bga.c`](kernel/drivers/bga/bga.c))
O endereço físico do *Linear Framebuffer* não é fixo; ele é atribuído pela BIOS na inicialização e guardado dentro do registrador **BAR0 (*Base Address Register 0*)** da placa de vídeo no barramento PCI.
Em [`kernel/drivers/bga/bga.c`](kernel/drivers/bga/bga.c), fazemos uma varredura no barramento PCI usando as portas `0xCF8` (endereço) e `0xCFC` (dados) procurando pelo adaptador gráfico **Bochs/QEMU BGA (`Vendor ID = 0x1234`, `Device ID = 0x1111`)**:
```c
uint32_t pci_read_config_dword(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t address = (1U << 31) | ((uint32_t)bus << 16) |
                       ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    outl(0xCF8, address);
    return inl(0xCFC);
}
```
Assim que encontramos o dispositivo `0x1234:0x1111`, lemos o `BAR0` (offset `0x10`, limpando os 4 bits inferiores de sinalização) e obtemos o endereço físico exato (`0xFD000000`). Em seguida, enviamos para as portas de índice/dados do BGA (`0x01CE` e `0x01CF`) a resolução `640`, `480`, `32 bpp` e a flag `VBE_DISPI_LFB_ENABLED` (`0x41`).

#### Passo 2: Construindo o Desktop Mac OS System 7 e o App Desenho ([`kernel/gui/gui.c`](kernel/gui/gui.c))
Em [`kernel/gui/gui.c`](kernel/gui/gui.c), construímos todo o gerenciador de janelas e aplicações gráficas:
- **Estética Clássica**: Padrão de fundo pontilhado (*50% Gray Stipple*), barra de menus superior com relógio RTC ao vivo e menu suspenso, janelas arrastáveis com barras listradas (*pinstripes*) e botão de fechar.
- **Aplicações Integradas**:
  - **migOS HD**: Navegador de arquivos gráfico integrado ao MIGFS (criar pastas/arquivos, copiar, mover, excluir e abrir com duplo-clique).
  - **TextEdit**: Editor gráfico de documentos e scripts.
  - **Desenho (Estilo MacPaint)**: Software de pintura com canvas de 32 bits alocado no KHeap, paleta de 16 cores, borracha, 4 espessuras de traço e interpolação contínua pelo **Algoritmo de Linha de Bresenham** (para que movimentos rápidos do mouse formem traços contínuos em vez de pontos isolados).

### 9.3. Como Adaptar para Outro Hardware (Placas de Vídeo Reais: Intel, AMD, NVIDIA e ARM)
> **E se você quiser aplicar este passo em outro hardware?**
> **Atenção**: O chip BGA (`0x1234:0x1111` nas portas `0x01CE`/`0x01CF`) é um dispositivo virtual do QEMU/Bochs/VirtualBox. Em um computador físico real com placa NVIDIA, AMD ou Intel HD Graphics, esse dispositivo não existe! Veja como adaptar o [`kernel/drivers/bga/bga.c`](kernel/drivers/bga/bga.c) para qualquer placa de vídeo real **sem precisar alterar nenhuma linha do [`gui.c`](kernel/gui/gui.c)**:
> 1. **Em PCs Reais com BIOS Legacy (Usando VESA VBE 2.0/3.0)**:
>    Toda placa de vídeo real suporta o padrão universal VESA através da interrupção `INT 0x10` da BIOS (que só pode ser chamada enquanto ainda estamos em Modo Real de 16 bits no [`boot/boot.asm`](boot/boot.asm)!).
>    - No [`boot/boot.asm`](boot/boot.asm), antes do `lgdt`, adicione a chamada `mov ax, 0x4F01` / `mov cx, 0x112` / `int 0x10` para pedir à placa de vídeo informações do modo `640x480x32bpp` em uma área da RAM (ex.: `0x5000`), e em seguida chame `mov ax, 0x4F02` / `mov bx, 0x4112` / `int 0x10` para ativar o modo gráfico.
>    - No offset `0x28` da estrutura preenchida em `0x5000`, a BIOS terá gravado o endereço físico de 32 bits do *Linear Framebuffer* da sua placa NVIDIA/AMD/Intel!
>    - No [`kernel/drivers/bga/bga.c`](kernel/drivers/bga/bga.c), basta ler esse endereço de `*(uint32_t*)(0x5000 + 0x28)` e guardá-lo no ponteiro `lfb_ptr`! Todo o resto do sistema gráfico funcionará identicamente.
> 2. **Em PCs Modernos com UEFI (Usando UEFI GOP)**:
>    No seu bootloader UEFI, localize o protocolo `EFI_GRAPHICS_OUTPUT_PROTOCOL`, escolha o modo `640x480` e passe o endereço `Gop->Mode->FrameBufferBase` para o `bga.c`.
> 3. **Em Raspberry Pi (GPU VideoCore)**:
>    Substitua a função `bga_set_video_mode()` em [`bga.c`](kernel/drivers/bga/bga.c) pelo envio de uma estrutura *Mailbox Property Tag* alinhada em 16 bytes para o canal 8 da GPU VideoCore pedindo um framebuffer de `640x480` a `32 bpp`. A GPU preencherá na própria estrutura o endereço físico do framebuffer para você usar no `bga_blit()`.

---

## Capítulo 10 — Aplicações de Alto Nível e Port Bare-Metal do Emulador de Game Boy (Pokémon Red)

- **Arquivos de referência no GitHub**: [`shell/shell.c`](shell/shell.c), [`kernel/editor/editor.c`](kernel/editor/editor.c), [`kernel/interpreter/txt_interp.c`](kernel/interpreter/txt_interp.c) e [`kernel/emulator/gameboy.c`](kernel/emulator/gameboy.c)

### 10.1. Fundamentação Teórica
Quando um kernel oferece:
1. Alocação dinâmica de memória confiável (`kmalloc` / `kfree`),
2. Leitura e gravação de arquivos persistentes em disco (`migfs`),
3. Renderização gráfica rápida em 32 bits (`bga`),
4. Eventos assíncronos de teclado/mouse e temporização precisa (`timer` / `rtc`),

ele deixa de ser apenas um experimento de baixo nível e passa a ser uma **plataforma completa de execução de software**. Para provar isso, além de construir nosso próprio editor de texto (`edit`), interpretador de scripts (`run`) e calculadora com árvore sintática (`calc`), realizamos o port *bare-metal* de um emulador completo de **Nintendo Game Boy** ([`include/emulator/peanut_gb.h`](include/emulator/peanut_gb.h) e [`kernel/emulator/gameboy.c`](kernel/emulator/gameboy.c)) rodando o jogo comercial **Pokémon Red** diretamente no kernel!

### 10.2. Como Portamos um Emulador Complexo para Rodar Direto no Metal ([`kernel/emulator/gameboy.c`](kernel/emulator/gameboy.c))
Este passo serve como modelo caso você queira portar qualquer outra biblioteca em C (como *DOOM*, um interpretador *Lua* ou um decodificador de imagens) para o seu sistema operacional:
1. **Substituição de Alocação Estática por Alocação no KHeap**: A ROM do Pokémon Red e a RAM do cartucho ocupam centenas de kilobytes. Em [`kernel/emulator/gameboy.c`](kernel/emulator/gameboy.c), usamos `kmalloc()` para alocar as estruturas de estado e a RAM do cartucho dinamicamente nos 64 MB gerenciados pelo nosso Heap, mantendo o tamanho estático do kernel pequeno.
2. **Conexão do Vídeo (Scanline Renderer)**: O Game Boy original tem resolução de `160x144` pixels em 4 tons. Conectamos a função de callback `lcd_draw_line()` do emulador diretamente ao nosso `backbuffer` de 32 bits (`640x480`), aplicando uma paleta de cores e ampliando a imagem (*upscaling*) centralizada na tela.
3. **Mapeamento de Controles via Fila de Scancodes PS/2**: Lemos o estado em tempo real das teclas direcionais, `Z` (Botão A), `X` (Botão B), `Enter` (Start) e `Backspace` (Select) diretamente da tabela de estados mantida pela interrupção `IRQ1` do nosso driver [`keyboard.c`](kernel/drivers/keyboard/keyboard.c).
4. **Persistência Real de Save Game (`.sav`) no Disco ATA**: Quando o jogador abre o menu dentro do Pokémon Red e escolhe *"SAVE"* (ou pressiona `F5`), o migOS pega os 32 KB da bateria virtual do cartucho (MBC3) e grava um arquivo `.sav` real no disco rígido ATA através do **MIGFS**, recarregando-o automaticamente na próxima vez que o jogo é aberto!

---

## Matriz Geral de Portabilidade entre Arquiteturas

Para facilitar a consulta rápida caso você decida portar o **migOS** para outro hardware físico ou outra arquitetura de processador, a tabela abaixo resume exatamente o que deve ser mantido e o que deve ser modificado em cada diretório do projeto:

| Etapa / Subsistema | Arquivo no Nosso Projeto (GitHub) | PC Físico Real x86 (BIOS Legacy) | PC Moderno x86_64 (UEFI 64-bit) | Arquitetura ARM (Raspberry Pi 3/4) |
| :--- | :--- | :--- | :--- | :--- |
| **1. Bootloader** | [`boot/boot.asm`](boot/boot.asm) | Manter `boot.asm` + adicionar tabela de partição MBR (64 bytes antes de `0xAA55`) | Substituir por aplicação C UEFI (`BOOTX64.EFI`) em partição FAT32 | Remover `boot.asm`; firmware na partição FAT carrega `kernel8.img` em `0x80000` |
| **2. Portas de E/S** | [`include/arch/i386/io.h`](include/arch/i386/io.h) | **100% Idêntico** (`inb`, `outb`, `inw`, `outw`, `inl`, `outl`) | **100% Idêntico** + ponteiros MMIO para novos barramentos | Substituir `inb`/`outb` por leitura e escrita em ponteiros voláteis MMIO |
| **3. LibC Freestanding** | [`libc/`](libc/) | **100% Idêntico** (código C portátil) | **100% Idêntico** (ajustar tipos em `stdint.h` se necessário) | **100% Idêntico** (código C portátil) |
| **4. Proteção e IRQs** | [`gdt.c`](kernel/arch/i386/gdt.c), [`idt.c`](kernel/arch/i386/idt.c), [`pic.c`](kernel/arch/i386/pic.c) | **100% Idêntico** (ou migrar para Local APIC para múltiplos núcleos) | Descritores GDT/IDT de 64 bits + substituir `pic.c` por Local APIC / IO-APIC | Substituir por `VBAR_EL1` (16 vetores) e controlador de interrupções ARM GIC |
| **5. Memória RAM** | [`pmm.c`](kernel/memory/pmm.c), [`vmm.c`](kernel/memory/vmm.c), [`kheap.c`](kernel/memory/kheap.c) | Ler mapa de RAM da BIOS (`INT 0x15, EAX=0xE820`) para reservar áreas ACPI/PCI | Ler `GetMemoryMap()` da UEFI e expandir `vmm.c` para paginação de 4 níveis (`PML4`) | Ler *Device Tree* (DTB) e trocar `CR3`/`CR0` em `vmm.c` por `TTBR0_EL1`/`SCTLR_EL1` |
| **6. Multitarefa e Syscall** | [`timer.c`](kernel/arch/i386/timer.c), [`task.c`](kernel/task/task.c), [`syscall.c`](kernel/syscall/syscall.c) | **100% Idêntico** (PIT 8254 + `int 0x80`) | Salvar `RAX..R15` na troca de contexto e usar instrução `syscall` via MSRs | Usar *ARM Generic Timer*, salvar `X0..X30` e usar instrução `svc #0` |
| **7. Teclado e Mouse** | [`keyboard.c`](kernel/drivers/keyboard/keyboard.c), [`mouse.c`](kernel/drivers/mouse/mouse.c) | Ativar *USB Legacy Support* na BIOS (sem mudar código) ou criar driver USB xHCI | Implementar driver PCI para controlador USB **xHCI** (protocolo USB HID Boot) | Implementar driver USB DesignWare (DWC2/xHCI) ou usar console serial UART |
| **8. Disco e Arquivos** | [`ata.c`](kernel/drivers/ata/ata.c), [`migfs.c`](kernel/fs/migfs.c) | Modo IDE na BIOS (sem mudar código) ou adaptar `ata.c` para SATA AHCI (`BAR5`) | Trocar interior de `ata.c` por driver PCI **AHCI (SATA)** ou filas **NVMe** (`migfs.c` intacto!) | Trocar interior de `ata.c` por driver **EMMC / SDHOST** (`migfs.c` intacto!) |
| **9. Placa de Vídeo e GUI** | [`bga.c`](kernel/drivers/bga/bga.c), [`gui.c`](kernel/gui/gui.c) | Ativar modo VESA VBE (`INT 0x10, AX=0x4F02`) no `boot.asm` e passar LFB ao `bga.c` | Obter endereço do LFB via protocolo **UEFI GOP** e passar ao `bga.c` (`gui.c` intacto!) | Obter endereço do LFB via **Mailbox da GPU VideoCore** (`gui.c` intacto!) |

---

## Como Reproduzir o Projeto do Zero na Sua Máquina

1. Clone este repositório:
   ```powershell
   git clone https://github.com/miguelGoncalvss/MigSO.git
   cd MigSO
   ```
2. Certifique-se de ter o **GCC (MinGW-w64 / MSYS2)** e o **QEMU** instalados e disponíveis no `PATH` do Windows (o montador `nasm.exe` já está incluído na raiz do repositório).
3. Execute o script de construção e emulação:
   ```powershell
   .\build.ps1
   ```
4. Acompanhe no terminal do PowerShell cada etapa descrita neste tutorial sendo montada, compilada e vinculada na imagem `migOS.img`, até a abertura automática da janela do QEMU executando o sistema operacional!
