# Guia Rápido de Apresentação — Arquitetura e Código do migOS

Este documento é um **resumo direto ao ponto** para consulta rápida durante a apresentação, sem slides: mostra o fluxo completo do sistema (do clique no power até a GUI/Shell) e o que responder se o professor perguntar sobre qualquer arquivo ou conceito.

---

## 1. Visão Geral em 30 Segundos (O "Pitch" do Sistema)

O **migOS** é um Sistema Operacional **x86 (IA-32, 32 bits)** feito do zero em **Assembly (NASM)** e **C freestanding** (sem depender de sistema operacional hospedeiro ou biblioteca padrão pronta).

**Camadas principais:**
1. **Bootloader (`boot/boot.asm`)**: 512 bytes em Assembly 16-bit (Modo Real) que carrega o kernel do disco via LBA, habilita a linha A20, configura uma GDT inicial e chaveia a CPU para **Modo Protegido 32-bit**.
2. **Entrada e Núcleo (`kernel_entry.asm` + `kernel.c`)**: Zera a seção `.bss`, inicializa tabelas da CPU (**GDT, TSS, IDT, PIC, PIT**), drivers (**VGA, BGA, Teclado/Mouse PS/2, ATA, RTC, PC Speaker**), memória (**PMM, KHeap, VMM**), multitarefa (**Scheduler Round-Robin**), **Syscalls (`int 0x80`)** e o sistema de arquivos **MIGFS**.
3. **Espaço de Aplicação**: **Shell CLI**, **GUI estilo Mac OS System 7**, editor de texto, interpretador de scripts `.txt`, jogo Snake e **emulador de Game Boy (Peanut-GB)** bare-metal rodando *Pokémon Red* com save persistente em disco.

---

## 2. Fluxo de Boot e Mapa de Memória (Do Power ao Shell)

```text
[BIOS] (lê setor 0 do disco -> 0x7C00)
   │
   ▼
[boot/boot.asm] (16-bit Real Mode)
   ├─ 1. Zera segmentos e ajusta stack em 0x7C00
   ├─ 2. Lê 1024 setores (512 KB) do disco via INT 13h (LBA) -> 0x10000
   ├─ 3. Habilita linha A20 (porta 0x92) para acessar RAM > 1 MB
   ├─ 4. Carrega GDT provisória (lgdt) e ativa bit PE no CR0
   └─ 5. Far Jump (jmp 0x08:protected_mode_start) -> Modo Protegido 32-bit
   │
   ▼
[kernel_entry.asm] (32-bit, em 0x10000 via linker.ld)
   ├─ 1. Configura pilha (ESP/EBP = 0x1FFFF0)
   ├─ 2. Limpa seção .bss com zeros (rep stosb)
   └─ 3. Chama kernel_main() em C
   │
   ▼
[kernel/kernel.c -> kernel_main()]
   ├─ Hardware & CPU: vga_init -> gdt_init -> idt_init -> isr_init -> syscall_init
   ├─ Periféricos:    pic_remap -> timer_init(100Hz) -> rtc -> sound -> keyboard -> mouse -> ata
   ├─ Memória:        pmm_init -> kheap_init -> vmm_init (ativa paginação CR3/CR0.PG)
   ├─ Processos & FS: task_init (Scheduler) -> migfs_init (lê disco LBA 1025+)
   └─ Loop principal: shell_init() -> sti -> som de boot -> while(1) { shell_update(); hlt; }
```

### Mapa Rápido de Memória Física e Disco
| Endereço / Local | O que fica ali | Por quê |
| :--- | :--- | :--- |
| `0x00000000 – 0x000FFFFF` | Primeiro 1 MB (Reservado no PMM) | Protege IVT da BIOS, Bootloader (`0x7C00`), Kernel (`0x10000`) e VGA (`0xB8000`) |
| `0x00007C00` | Bootloader (`boot.bin` - 512 B) | Endereço fixo onde a BIOS carrega o MBR |
| `0x00010000` | Kernel (`_start` definido no `linker.ld`) | Onde o bootloader descarrega os 512 KB do kernel |
| `0x001FFFF0` | Pilha inicial do Kernel / TSS `esp0` | Topo da stack configurada na entrada |
| `0x00200000` | **KHeap** (`4 MB` iniciais) | Alocação dinâmica (`kmalloc`/`kfree`), expansível via PMM |
| `0xFD000000` (ou BAR0 PCI) | Framebuffer Linear (**BGA**) | Vídeo gráfico True Color `640x480` |
| **Disco LBA 0** | Bootloader (1 setor) | Setor de inicialização |
| **Disco LBA 1 – 1024** | Kernel (1024 setores = 512 KB) | Imagem compilada com padding (`build.ps1`) |
| **Disco LBA 1025+** | Sistema de arquivos **MIGFS** | LBA 1025 = Superbloco (`"MIGF"`), 1026–1033 = Tabela de Arquivos, 1035+ = Dados |

---

## 3. Bootloader em Assembly (`boot/boot.asm`) — Explicação Fácil

O bootloader tem **exatos 512 bytes** (1 setor) e faz 4 tarefas essenciais antes de entregar o controle ao C:

### Passo A: Setup do Modo Real (`BITS 16`, `ORG 0x7C00`)
* A BIOS sempre carrega o primeiro setor do disco no endereço `0x7C00`. O `ORG 0x7C00` avisa o montador NASM para calcular todos os rótulos a partir desse endereço.
* `cli` desliga interrupções enquanto os registradores de segmento (`ds`, `es`, `ss`) são zerados e a pilha (`sp`) é apontada para `0x7C00` (crescendo para baixo).
* Salva `dl` em `[boot_drive]`, pois a BIOS coloca em `dl` o número do disco que deu boot.

### Passo B: Leitura do Kernel em Chunks LBA (`disk_load_chunks`)
* Em vez de usar a leitura antiga por Cilindro/Cabeça/Setor (CHS), o código usa **Extensões LBA da BIOS (`INT 13h`)**:
  1. Chama `AH = 0x41` com `BX = 0x55AA` para verificar se a BIOS suporta LBA.
  2. Em loop (`TOTAL_CHUNKS equ 16`), chama `AH = 0x42` passando a estrutura **DAP** (*Disk Address Packet*):
     * Lê **64 setores por vez** (`CHUNK_SECTORS = 64` = `32 KB` por chamada, um tamanho seguro que não estoura limites de segmento 16-bit da BIOS).
     * Começa no **`LBA 1`** (logo após o bootloader, que está no LBA 0) e grava em `0x1000:0x0000` (endereço linear `0x10000`).
     * A cada iteração, soma `64` no LBA e `0x0800` no segmento de destino (`32 KB / 16`), imprimindo um `.` na tela via `INT 10h` (`AH=0x0E`).
     * Total lido: `16 × 64 = 1024 setores = 512 KB`.

### Passo C: Linha A20 e Transição para Modo Protegido (32-bit)
* **Fast A20 (portas `0x92`)**: Em processadores x86 antigos, o bit 20 de endereço ficava desligado por compatibilidade com o 8086. As instruções `in al, 0x92 / or al, 2 / out 0x92, al` habilitam a linha A20 para a CPU enxergar memória acima de 1 MB.
* **GDT provisória no boot (`gdt_start`)**: Contém 3 descritores:
  * `0x00`: Nulo (obrigatório pela arquitetura x86).
  * `0x08`: Código 32-bit (Base `0`, Limite `4 GB`, leitura/execução, `Access=0x9A`, `Gran=0xCF`).
  * `0x10`: Dados 32-bit (Base `0`, Limite `4 GB`, leitura/escrita, `Access=0x92`, `Gran=0xCF`).
* **Ativação**:
  1. `cli` (interrupções da BIOS não funcionam em 32-bit!).
  2. `lgdt [gdt_descriptor]` carrega a GDT na CPU.
  3. Seta o bit 0 (**PE — Protection Enable**) de `CR0`: `mov eax, cr0 / or eax, 1 / mov cr0, eax`.
  4. **`jmp 0x08:protected_mode_start`**: Um *Far Jump* obrigatório para atualizar o registrador `CS` para o seletor `0x08` e limpar o pipeline de instruções 16-bit.

### Passo D: Entrada em 32-bit (`BITS 32`) e Assinatura
* Atualiza os segmentos de dados (`ds, es, ss, fs, gs`) para `0x10`, posiciona a pilha (`esp`, `ebp`) em `0x1FFFF0` e executa `jmp 0x10000` (entrando no kernel compilado em C).
* No final do arquivo: `times 510 - ($ - $$) db 0` e `dw 0xAA55` garantem exatamente **512 bytes** e a assinatura mágica `0xAA55` que a BIOS exige para reconhecer o disco como bootável.

---

## 4. Linkagem, Build e Entrada do Kernel

* **`linker.ld`**: Define o ponto de entrada `_start` e o endereço base `. = 0x10000`. Exporta `__bss_start` e `__bss_end` para sabermos onde limpar variáveis globais não inicializadas.
* **`kernel/arch/i386/kernel_entry.asm`**: Deve ser o **primeiro arquivo objeto** na linkagem (garantido pelo `build.ps1`) para que `_start` fique exatamente em `0x10000`. Ele ajusta a stack em `0x1FFFF0`, zera toda a `.bss` com `rep stosb` e chama `_kernel_main`.
* **`build.ps1`**: Monta os `.asm` com `nasm`, compila todos os `.c` com `gcc -m32 -ffreestanding -O2`, linka com `ld`, converte para binário puro com `objcopy -O binary`, preenche o kernel até 512 KB, injeta os arquivos iniciais (como `readme.txt`, scripts e `PokemonRed.gb`) no sistema MIGFS a partir do LBA 1025 e cria `migOS.img` (16 MB) para rodar no QEMU.

---

## 5. Resumo Rápido dos Módulos do Kernel

### Arquitetura x86 (`kernel/arch/i386/`)
* **GDT e TSS (`gdt.c`, `gdt_asm.asm`)**: Substitui a GDT simples do boot por uma GDT definitiva de **6 entradas**: Null (`0x00`), Kernel Code (`0x08`, Ring 0), Kernel Data (`0x10`, Ring 0), User Code (`0x1B`, Ring 3), User Data (`0x23`, Ring 3) e **TSS (`0x28`)**.
  * *Por que tem TSS?* Quando um processo rodando em **Ring 3 (usuário)** sofre interrupção ou faz syscall, a CPU precisa saber qual pilha de **Ring 0 (kernel)** usar — ela lê `ss0` (`0x10`) e `esp0` diretamente da TSS.
* **IDT e ISRs (`idt.c`, `isr.c`, `isr_asm.asm`)**: Tabela com **256 vetores** de interrupção (`lidtl`):
  * Vetores `0–31`: Exceções da CPU (Divisão por zero, GPF `#GP 13`, Page Fault `#PF 14`).
  * `isr_asm.asm`: Usa macros (`ISR_NOERRCODE` / `ISR_ERRCODE`) que salvam todos os registradores (`pusha` + `ds`), chamam o handler em C e restauram o contexto com `iret`.
  * **Isolamento de Falhas (`isr.c`)**: Se uma exceção ocorrer em **Ring 3** (`(regs->cs & 0x03) == 3`), o kernel mata apenas o processo infrator (`task_exit(-1)`) sem derrubar o SO. Se ocorrer em **Ring 0**, entra na **Tela Azul (Kernel Panic)** com dump dos registradores e reinicia após 30s.
* **PIC (`pic.c`)**: Remapeia o controlador de interrupções 8259A (`pic_remap()`): IRQs `0–7` vão para os vetores `32–39` e IRQs `8–15` vão para `40–47`. Isso evita conflito com as exceções `0–31` da própria CPU Intel.
* **Timer PIT (`timer.c`)**: Configura o chip PIT 8254 (`timer_init(100)`) para **100 Hz** (1 tick a cada 10 ms) no IRQ 0 (vetor 32). A cada tick, chama `scheduler_tick(regs)` para preempção.

### Gerenciamento de Memória (`kernel/memory/`)
* **PMM (`pmm.c`) — Memória Física**: Divide a RAM em blocos (frames) de **4 KB** e usa um **bitmap estático de 4 KB** (suporta até 128 MB, padrão 64 MB no QEMU), onde cada bit = 1 frame (`1` ocupado, `0` livre). O primeiro 1 MB (`0x0`–`0x100000`) fica permanentemente reservado.
* **KHeap (`kheap.c`) — Alocação Dinâmica**: Implementa `kmalloc`, `kfree`, `kcalloc` e `krealloc`. Começa em `0x00200000` (2 MB) com 4 MB iniciais. Usa uma **lista duplamente encadeada** de blocos alinhados a 8 bytes, com `magic = 0x1A2B3C4D` para detectar corrupção, divisão de blocos (*splitting*) e expansão automática pedindo frames ao PMM.
* **VMM (`vmm.c`) — Memória Virtual / Paginação**: Paginação x86 de **2 níveis** (*Page Directory* -> *Page Tables* de 1024 entradas × 4 KB). Mapeia os primeiros 64 MB em *identity mapping* (`virt == phys`) + 4 MB do framebuffer do BGA, grava o diretório em `CR3` e ativa o bit `PG` (`0x80000000`) no `CR0`. Cada processo Ring 3 ganha seu próprio `page_directory` isolado.

### Multitarefa e Chamadas de Sistema (`kernel/task/`, `kernel/syscall/`)
* **Escalonador Preemptivo (`task.c`)**: Algoritmo **Round-Robin** com até `32` processos (`task_t` / PCB), prioridades `1..5` e quantum padrão de `2 ticks` (`20 ms`). Suporta `kthreads` (Ring 0) e processos de usuário (`Ring 3` com pilha própria e `page_directory` isolado).
  * *Como ocorre a troca de contexto?* No retorno das ISRs (`timer_isr_wrapper`, `syscall_isr_wrapper`), o código Assembly executa `mov esp, eax`: o escalonador simplesmente devolve o `esp` salvo na pilha da próxima tarefa, e o `popa` + `iret` restaura automaticamente o contexto do outro processo!
* **Syscalls (`syscall.c`)**: Registrada no vetor **`0x80` (128)** com `DPL=3` para permitir chamadas de Ring 3. Segue convenção estilo Linux x86: `EAX` = ID da syscall, `EBX/ECX/EDX` = argumentos. Antes de ler/escrever buffers em `SYS_WRITE`/`SYS_READ`, valida as páginas do ponteiro com `syscall_validate_user_buffer()` para impedir que o usuário acesse memória inválida ou do kernel.

### Sistema de Arquivos e Drivers (`kernel/fs/`, `kernel/drivers/`)
* **MIGFS (`migfs.c`)**: Sistema de arquivos próprio híbrido (**RAMDisk + persistência em disco ATA**). Suporta até 64 arquivos/diretórios, nomes de 32 chars e timestamps via RTC.
  * No disco: LBA `1025` guarda o Superbloco (`magic = 0x4D494746`), LBAs `1026–1033` guardam a tabela de 64 entradas (64 bytes cada) e os dados começam no LBA `1035`. Alterações podem ser sincronizadas (`migfs_sync_to_disk`) via driver ATA PIO.
* **Drivers**:
  * **Vídeo (`vga.c`, `bga.c`)**: Modo texto `80x25` com buffer de 120 linhas no terminal e driver **BGA (Bochs Graphics Adapter)** para modo gráfico `640x480` True Color 32-bit via portas `0x01CE`/`0x01CF` e LFB PCI.
  * **Entrada (`keyboard.c`, `mouse.c`)**: Teclado PS/2 (IRQ 1) com mapeamento de scancodes/Shift/Caps/setas e Mouse PS/2 (IRQ 12) com decodificação de pacotes de 3/4 bytes.
  * **Armazenamento, Tempo e Som (`ata.c`, `rtc.c`, `sound.c`)**: Disco ATA/IDE primário em modo PIO, relógio CMOS RTC para data/hora UNIX e áudio via PC Speaker (PIT Canal 2 / porta `0x61`).

### Aplicações Embutidas
* **Shell (`shell/shell.c`)**: Terminal com histórico, comandos de arquivo (`ls`, `cd`, `cat`, `mkdir`, `rm`, `cp`, `mv`), comandos de sistema/debug e testes de isolamento Ring 3.
* **GUI (`kernel/gui/gui.c`)**: Desktop estilo **Mac OS System 7** com *double buffering* (`backbuffer` em memória antes de copiar para o LFB), janelas arrastáveis, barra de menu e gerenciador de arquivos visual.
* **Utilitários & Jogos**: Editor de texto (`editor.c`), interpretador de scripts `.txt` (`txt_interp.c`), Snake (`snake.c`) e Emulador de Game Boy (`gameboy.c` + `peanut_gb.h`) com persistência de `.sav` no MIGFS.

---

## 6. Respostas Rápidas para Perguntas do Professor (Q&A)

1. **"Por que o bootloader tem que ser em Assembly 16-bit e limitado a 512 bytes?"**
   > Porque a CPU x86 liga em **Modo Real (16-bit)** por compatibilidade retroativa, e a BIOS carrega apenas o primeiro setor do disco (512 bytes, terminando em `0xAA55`) no endereço `0x7C00`. O trabalho dele é justamente carregar o resto do sistema da mídia, ativar a linha A20 e chavear o `CR0` para 32-bit para rodar código C.

2. **"Por que vocês remapeiam o PIC?"**
   > Por padrão da época do IBM PC, o PIC mapeia as IRQs de hardware (`0–15`) nos vetores `8–15`, que colidem com as exceções internas da CPU Intel (`0–31`, como Double Fault e Page Fault). O `pic_remap()` move as IRQs para os vetores `32–47`.

3. **"Como funciona a multitarefa preemptiva sem o programa ajudar?"**
   > O chip PIT gera uma interrupção de hardware (IRQ 0) a **100 Hz** (cada 10 ms). A CPU interrompe o processo atual à força, salva os registradores na pilha e entra no `timer_handler_c`, que chama o escalonador Round-Robin. O escalonador devolve o `ESP` da próxima tarefa, e a instrução `iret` retoma a execução da outra tarefa transparentemente.

4. **"Qual a diferença entre PMM, KHeap e VMM no código?"**
   > O **PMM** gerencia a RAM física bruta em blocos fixos de 4 KB usando um bitmap. O **KHeap** entrega alocação dinâmica de tamanho variável (`kmalloc`/`kfree`) usando uma lista encadeada em cima de blocos do PMM. Já o **VMM** ativa a paginação da CPU (`CR3` e `CR0.PG`) com tabelas de 2 níveis para traduzir endereços virtuais em físicos e isolar memória de usuário (Ring 3) e kernel (Ring 0).

5. **"Como vocês garantem que um programa de usuário não derruba o kernel?"**
   > Por três mecanismos em conjunto: (1) segmentos **Ring 3** na GDT e bit `VMM_PAGE_USER` nas páginas, impedindo acesso direto a endereços de kernel ou instruções privilegiadas como `cli`; (2) troca automática para a pilha segura do kernel via **TSS (`esp0`)** nas interrupções; (3) validação de ponteiros nas syscalls (`syscall_validate_user_buffer`) e tratamento isolado em `isr.c`, que mata apenas o processo infrator em caso de falha em Ring 3.

6. **"Os arquivos somem quando fecha o QEMU?"**
   > Não. O **MIGFS** trabalha rápido em RAM (RAMDisk), mas sincroniza o superbloco (LBA 1025), a tabela de arquivos e os setores de dados diretamente na imagem de disco via driver **ATA PIO**, preservando arquivos editados e até o `.sav` do *Pokémon Red* entre reinicializações.

---

## 7. Mapa "Onde Mostrar no Código" (Se o professor pedir para abrir o arquivo)

| Se o professor perguntar sobre... | Arquivo e Linhas exatas para abrir | O que apontar na tela |
| :--- | :--- | :--- |
| **Boot / Modo Real -> 32-bit** | `boot/boot.asm` (L12–46, L52–86, L152–172) | Leitura em chunks LBA (`INT 13h AH=0x42`), Fast A20 (`0x92`), `lgdt`, `CR0 |= 1`, `jmp 0x08` e `0xAA55`. |
| **Entrada em C / Limpeza de `.bss`** | `linker.ld` (L1–15) e `kernel/arch/i386/kernel_entry.asm` (L11–29) | `_start` em `0x10000`, `rep stosb` zerando `.bss` e `call _kernel_main`. |
| **Ordem de inicialização do SO** | `kernel/kernel.c` (L21–78) | `kernel_main()`: GDT -> IDT -> ISR -> Syscall -> PIC -> PIT -> Drivers -> PMM/KHeap/VMM -> Task -> MIGFS -> `sti`. |
| **GDT, Ring 0/3 e TSS** | `kernel/arch/i386/gdt.c` (L29–68) e `gdt_asm.asm` (L9–32) | 6 entradas (Kernel `0x08/0x10`, User `0x1B/0x23`, TSS `0x28`), `lgdt` e `ltr ax`. |
| **Interrupções, Syscall e Isolamento** | `kernel/arch/i386/isr_asm.asm` (L62–121, L190–217) e `isr.c` (L114–240) | `pusha`, `mov esp, eax` (troca de pilha/tarefa), Ring 3 mata só o processo (`task_exit(-1)`), Ring 0 gera Blue Screen. |
| **Remapeamento do PIC e Timer** | `kernel/arch/i386/pic.c` (L4–38) e `timer.c` (L13–46) | `pic_remap()` movendo IRQs para `32–47` e PIT 8254 a `100 Hz` chamando `scheduler_tick`. |
| **Memória Física (Bitmap)** | `kernel/memory/pmm.c` (L4–21, L99–120) | `pmm_bitmap`, blocos de 4 KB e reserva do primeiro 1 MB (`0x100000`). |
| **Heap Dinâmico (`kmalloc`/`kfree`)** | `kernel/memory/kheap.c` (L12–120) | Lista duplamente encadeada (`kheap_block_t`), `magic 0x1A2B3C4D`, split e `kheap_expand` via PMM. |
| **Paginação e Page Fault** | `kernel/memory/vmm.c` (L21–59, L114–146, L184–253) | 2 níveis (`CR3` + `CR0 |= 0x80000001`), *identity map* de 64 MB + LFB BGA e `vmm_page_fault_handler` lendo `CR2`. |
| **Multitarefa Preemptiva e Ring 3** | `kernel/task/task.c` (L117–198, L272–354) | `task_create_user_process` (`CR3` próprio, pilha Ring 3 em `0xBFFF0000`, `iret` com `CS=0x1B`) e `scheduler_tick` (Round-Robin + troca de `ESP` e `CR3`). |
| **Chamadas de Sistema (`int 0x80`)** | `kernel/syscall/syscall.c` (L15–147) | `idt_set_gate_user(128, ...)`, `syscall_validate_user_buffer()` e switch por `regs->eax`. |
| **Sistema de Arquivos e Disco ATA** | `kernel/fs/migfs.c` (L16–120, L287+) e `kernel/drivers/disk/ata.c` (L49–120) | Superbloco LBA 1025 (`0x4D494746`), `migfs_sync_to_disk`, leitura/escrita ATA PIO. |

### Comandos ao vivo no Shell para impressionar o professor
* `ps` — mostra processos ativos, estado, ticks, Ring (`0` ou `3`) e `CR3`.
* `ring3` — cria um processo isolado em **Ring 3** usando syscalls (`int 0x80`).
* `faultdemo` — dispara um processo em Ring 3 tentando escrever em `0x00100000` (Kernel): a MMU gera `#PF`, mata só o processo infrator e o shell continua vivo.
* `gpfdemo` — dispara processo em Ring 3 tentando executar `cli`: gera `#GP`, isola a falha e mantém o SO de pé.
* `free` / `vmm` — mostra estatísticas do PMM, KHeap e paginação.
* `df` — mostra uso do MIGFS e persistência em disco ATA.
* `gui` / `pokemon` — demonstra o driver BGA 640×480, mouse PS/2 e emulador bare-metal.

