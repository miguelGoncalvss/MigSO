#include <kernel/task.h>
#include <kernel/pmm.h>
#include <kernel/kheap.h>
#include <kernel/vmm.h>
#include <kernel/sync.h>
#include <arch/i386/gdt.h>
#include <arch/i386/idt.h>
#include <arch/i386/timer.h>
#include <arch/i386/cpu.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <libc/string.h>
#include <libc/stdlib.h>

extern void yield_isr_wrapper(void);
extern char __rdata_start[];
extern char __rdata_end[];

static task_t tasks[MAX_TASKS];
static task_t* current_task = NULL;
static int current_task_index = 0;
static volatile int multitasking_active = 0;
static volatile int kernel_in_idle = 0;
static uint32_t next_pid = 1;
static uint32_t sched_window_ticks = 0;

static inline void __attribute__((target("sse"))) fxsave_ctx(uint8_t* area) {
    __asm__ volatile ("fxsave (%0)" : : "r"(area) : "memory");
}

static inline void __attribute__((target("sse"))) fxrstor_ctx(const uint8_t* area) {
    __asm__ volatile ("fxrstor (%0)" : : "r"(area) : "memory");
}

static void task_reap_slot(int idx) {
    if (idx <= 0 || idx >= MAX_TASKS) return;
    task_t* t = &tasks[idx];
    if (t == current_task) return;

    if (t->is_user) {
        if (t->user_stack_phys >= 0x00400000) {
            pmm_free_block((void*)t->user_stack_phys);
            t->user_stack_phys = 0;
        }
        if (t->page_directory && t->page_directory != vmm_get_kernel_directory()) {
            vmm_destroy_page_directory(t->page_directory);
            t->page_directory = NULL;
        }
    }

    if (t->kernel_stack_base >= 0x00400000) {
        pmm_free_block((void*)t->kernel_stack_base);
        t->kernel_stack_base = 0;
    }

    memset(t, 0, sizeof(task_t));
    t->state = TASK_UNUSED;
}

static void kthread_trampoline(void (*entry_point)(void)) {
    if (entry_point) {
        entry_point();
    }
    task_exit(0);
}

void task_init(void) {
    memset(tasks, 0, sizeof(tasks));

    // Inicializa a Tarefa 0 (Processo Principal do Kernel / Shell)
    tasks[0].pid = 0;
    strncpy(tasks[0].name, "kernel_main", 31);
    tasks[0].state = TASK_RUNNING;
    tasks[0].priority = 3;
    tasks[0].time_slice = DEFAULT_TIME_QUANTUM * 3;
    tasks[0].total_ticks = 0;
    tasks[0].sleep_ticks = 0;
    tasks[0].is_user = 0;
    tasks[0].exit_code = 0;
    tasks[0].page_directory = vmm_get_kernel_directory();

    // Configura a pilha inicial real de kernel da tarefa 0 (1 MB: 0x00300000..0x003FFFF0)
    tasks[0].kernel_stack_base = 0x00300000;
    tasks[0].esp0 = 0x003FFFF0;
    tasks[0].esp = 0;
    tasks[0].mem_pages = 256; // 1 MB stack + base kernel
    if (cpu_sse_is_enabled()) {
        fxsave_ctx(tasks[0].fxsave_area);
    }

    current_task = &tasks[0];
    current_task_index = 0;
    multitasking_active = 1;

    // Registra o vetor dedicado 48 (0x30) para yield/sleep/exit sem contaminar IRQ0/PIT
    idt_set_gate(48, (unsigned int)yield_isr_wrapper);
    tss_set_kernel_stack(tasks[0].esp0);
}

void task_set_kernel_idle(int is_idle) {
    kernel_in_idle = is_idle ? 1 : 0;
}

const task_t* task_get_slot(int index) {
    if (index < 0 || index >= MAX_TASKS) return NULL;
    return &tasks[index];
}

int task_get_active_count(void) {
    int cnt = 0;
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED) cnt++;
    }
    return cnt;
}

int task_set_priority(uint32_t pid, uint32_t priority) {
    if (priority < 1 || priority > 5) return -1;
    uint32_t flags = irq_save();
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state != TASK_UNUSED && tasks[i].pid == pid) {
            tasks[i].priority = priority;
            irq_restore(flags);
            return 0;
        }
    }
    irq_restore(flags);
    return -1;
}

void task_disable_multitasking(void) {
    multitasking_active = 0;
}

task_t* task_get_current(void) {
    return current_task;
}

int task_is_multitasking_active(void) {
    return multitasking_active;
}

task_t* task_create_kthread(const char* name, void (*entry_point)(void), uint32_t priority) {
    if (!entry_point) return NULL;

    uint32_t flags = irq_save();

    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) {
            slot = i;
            break;
        }
    }

    if (slot == -1) {
        irq_restore(flags);
        return NULL; // Limite de tarefas atingido
    }

    task_t* t = &tasks[slot];
    memset(t, 0, sizeof(task_t));

    // Aloca 1 frame fisico (4 KB) alinhado para a pilha de execucao do Kernel Thread
    void* kstack_frame = pmm_alloc_block();
    if (!kstack_frame) {
        t->state = TASK_UNUSED;
        irq_restore(flags);
        return NULL;
    }

    t->pid = next_pid++;
    strncpy(t->name, name ? name : "kthread", 31);
    t->priority = (priority > 0 && priority <= 5) ? priority : 3;
    t->time_slice = t->priority * DEFAULT_TIME_QUANTUM;
    t->is_user = 0;
    t->page_directory = vmm_get_kernel_directory();
    t->kernel_stack_base = (uint32_t)kstack_frame;
    t->esp0 = t->kernel_stack_base + KERNEL_STACK_SIZE;
    t->mem_pages = 1;
    if (cpu_sse_is_enabled()) {
        fxsave_ctx(t->fxsave_area);
    }

    // Configura os argumentos e endereco de retorno falso para o trampoline
    uint32_t* stack_ptr = (uint32_t*)t->esp0;
    *(--stack_ptr) = (uint32_t)entry_point; // Argumento passado para kthread_trampoline
    *(--stack_ptr) = 0;                     // Endereco de retorno ficticio

    // Monta o frame inicial de registradores para o iret da troca de contexto.
    // O iret de Ring 0 para Ring 0 nao desempilha useresp e ss: o frame tem 8 bytes a menos
    const size_t frame_size = sizeof(registers_t) - 8;
    registers_t* regs = (registers_t*)((uint32_t)stack_ptr - frame_size);
    memset(regs, 0, frame_size);

    regs->ds       = 0x10; // Kernel Data Segment
    regs->cs       = 0x08; // Kernel Code Segment
    regs->eip      = (uint32_t)kthread_trampoline;
    regs->eflags   = 0x0202; // IF = 1 (Interrupcoes habilitadas)
    regs->int_no   = 48;
    regs->err_code = 0;

    t->esp = (uint32_t)regs;
    t->state = TASK_READY;

    irq_restore(flags);
    return t;
}

task_t* task_create_user_process(const char* name, void (*entry_point)(void), uint32_t priority) {
    if (!entry_point) return NULL;

    uint32_t flags = irq_save();

    int slot = -1;
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) {
            slot = i;
            break;
        }
    }

    if (slot == -1) {
        irq_restore(flags);
        return NULL;
    }

    task_t* t = &tasks[slot];
    memset(t, 0, sizeof(task_t));

    // 1. Cria um Page Directory proprio e isolado (8 KB alinhados em 4 KB) para Ring 3
    page_directory_t* pdir = vmm_create_page_directory();
    if (!pdir) {
        t->state = TASK_UNUSED;
        irq_restore(flags);
        return NULL;
    }

    // 2. Aloca pilha de Kernel (Ring 0) usada pelo TSS nas interrupcoes/syscalls
    void* kstack_frame = pmm_alloc_block();
    if (!kstack_frame) {
        vmm_destroy_page_directory(pdir);
        t->state = TASK_UNUSED;
        irq_restore(flags);
        return NULL;
    }

    // 3. Aloca e mapeia a Pilha de Usuario (Ring 3) em 0xBFFF0000 (Topo: 0xBFFF0FF0)
    void* ustack_frame = pmm_alloc_block();
    if (!ustack_frame) {
        pmm_free_block(kstack_frame);
        vmm_destroy_page_directory(pdir);
        t->state = TASK_UNUSED;
        irq_restore(flags);
        return NULL;
    }
    memset(ustack_frame, 0, PAGE_SIZE);

    uint32_t user_stack_page = 0xBFFF0000;
    if (vmm_map_page(pdir, user_stack_page, (uint32_t)ustack_frame,
                     VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER) != 0) {
        pmm_free_block(ustack_frame);
        pmm_free_block(kstack_frame);
        vmm_destroy_page_directory(pdir);
        t->state = TASK_UNUSED;
        irq_restore(flags);
        return NULL;
    }

    // 4. Mapeia as paginas de codigo do entry_point como User Read-Only (clona PT0 de forma isolada)
    uint32_t entry_page = ((uint32_t)entry_point) & VMM_PAGE_FRAME_MASK;
    uint32_t phys_code = vmm_get_phys_addr(vmm_get_kernel_directory(), entry_page);
    if (!phys_code) phys_code = entry_page;
    vmm_map_page(pdir, entry_page, phys_code, VMM_PAGE_PRESENT | VMM_PAGE_USER);
    vmm_map_page(pdir, entry_page + PAGE_SIZE, phys_code + PAGE_SIZE, VMM_PAGE_PRESENT | VMM_PAGE_USER);

    // Mapeia tambem as paginas somente-leitura (.rdata) para permitir constantes literais em Ring 3
    uint32_t rdata_start = ((uint32_t)__rdata_start) & VMM_PAGE_FRAME_MASK;
    uint32_t rdata_end   = (((uint32_t)__rdata_end) + PAGE_SIZE - 1) & VMM_PAGE_FRAME_MASK;
    for (uint32_t addr = rdata_start; addr < rdata_end; addr += PAGE_SIZE) {
        uint32_t phys_r = vmm_get_phys_addr(vmm_get_kernel_directory(), addr);
        if (!phys_r) phys_r = addr;
        vmm_map_page(pdir, addr, phys_r, VMM_PAGE_PRESENT | VMM_PAGE_USER);
    }

    t->pid = next_pid++;
    strncpy(t->name, name ? name : "user_proc", 31);
    t->priority = (priority > 0 && priority <= 5) ? priority : 3;
    t->time_slice = t->priority * DEFAULT_TIME_QUANTUM;
    t->is_user = 1;
    t->page_directory = pdir;
    t->kernel_stack_base = (uint32_t)kstack_frame;
    t->esp0 = t->kernel_stack_base + KERNEL_STACK_SIZE;
    t->user_stack_phys = (uint32_t)ustack_frame;
    t->user_stack_top = user_stack_page + PAGE_SIZE - 16; // 0xBFFF0FF0 (dentro da pagina mapeada!)
    t->mem_pages = 5; // 2 paginas PDir + 1 kstack + 1 ustack + 1 PT privada
    if (cpu_sse_is_enabled()) {
        fxsave_ctx(t->fxsave_area);
    }

    // 5. Configura o frame de registradores na Pilha de Kernel para iret para Ring 3
    registers_t* regs = (registers_t*)(t->esp0 - sizeof(registers_t));
    memset(regs, 0, sizeof(registers_t));

    regs->ds       = 0x23; // User Data Segment (0x20 | 3)
    regs->cs       = 0x1B; // User Code Segment (0x18 | 3)
    regs->eip      = (uint32_t)entry_point;
    regs->eflags   = 0x0202; // IF = 1
    regs->useresp  = t->user_stack_top;
    regs->ss       = 0x23; // User Data Segment (0x20 | 3)
    regs->int_no   = 48;
    regs->err_code = 0;

    t->esp = (uint32_t)regs;
    t->state = TASK_READY;

    irq_restore(flags);
    return t;
}

void task_prepare_yield(void) {
    if (!current_task) return;
    current_task->time_slice = 0;
}

void task_prepare_sleep(uint32_t ms) {
    if (!current_task) return;
    if (ms == 0) {
        current_task->time_slice = 0;
        return;
    }

    uint32_t ticks = (ms * 100) / 1000;
    if (ticks == 0) ticks = 1;

    current_task->sleep_ticks = ticks;
    current_task->state = TASK_SLEEPING;
    current_task->time_slice = 0;
}

void task_prepare_exit(int code) {
    if (!current_task) return;
    current_task->exit_code = code;
    current_task->state = TASK_ZOMBIE;
    current_task->time_slice = 0;
    // Recursos (page_directory, user_stack_phys, kernel_stack_base) sao liberados
    // pelo reaper no scheduler APOS sair deste contexto e trocar o CR3!
}

void task_yield(void) {
    if (!multitasking_active || !current_task) return;
    task_prepare_yield();
    __asm__ volatile ("int $48");
}

void task_sleep(uint32_t ms) {
    if (!multitasking_active || !current_task) return;
    if (ms == 0) {
        task_yield();
        return;
    }
    task_prepare_sleep(ms);
    __asm__ volatile ("int $48");
}

void task_exit(int code) {
    if (!current_task) return;
    task_prepare_exit(code);

    if (multitasking_active) {
        __asm__ volatile ("int $48");
    }

    while (1) {
        __asm__ volatile ("hlt");
    }
}

int task_kill(uint32_t pid) {
    if (pid == 0) return -1; // Protege a thread principal do kernel

    uint32_t flags = irq_save();
    for (int i = 1; i < MAX_TASKS; i++) {
        if (tasks[i].pid == pid && tasks[i].state != TASK_UNUSED) {
            tasks[i].exit_code = -9;
            tasks[i].state = TASK_ZOMBIE;

            if (&tasks[i] == current_task) {
                irq_restore(flags);
                task_yield();
            } else {
                task_reap_slot(i);
                irq_restore(flags);
            }
            return 0;
        }
    }
    irq_restore(flags);
    return -1;
}

static uint32_t scheduler_switch_internal(registers_t* regs, int force_switch) {
    if (!multitasking_active || !current_task) {
        return (uint32_t)regs;
    }

    if (force_switch || current_task->time_slice == 0 || current_task->state != TASK_RUNNING) {
        // Salva o ESP corrente e o estado FPU/SSE no PCB da tarefa que sai
        task_t* prev_task = current_task;
        prev_task->esp = (uint32_t)regs;
        if (cpu_sse_is_enabled()) {
            fxsave_ctx(prev_task->fxsave_area);
        }

        if (prev_task->state == TASK_RUNNING) {
            prev_task->state = TASK_READY;
        }
        prev_task->time_slice = prev_task->priority * DEFAULT_TIME_QUANTUM;

        // Selecao da proxima tarefa pronta (Prioridade com Envelhecimento + Round-Robin)
        int current_idx = current_task_index;
        int next_idx = -1;
        uint32_t best_prio = 0;

        for (int i = 1; i <= MAX_TASKS; i++) {
            int candidate = (current_idx + i) % MAX_TASKS;
            if (tasks[candidate].state == TASK_READY) {
                uint32_t eff_prio = tasks[candidate].priority + tasks[candidate].wait_ticks / AGING_TICKS;
                if (next_idx == -1 || eff_prio > best_prio) {
                    next_idx = candidate;
                    best_prio = eff_prio;
                }
            }
        }

        if (next_idx == -1) {
            if (prev_task->state == TASK_READY) {
                next_idx = current_idx;
            } else {
                next_idx = 0; // Retorna sempre ao Kernel Main / Shell
                tasks[0].state = TASK_READY;
            }
        }

        current_task_index = next_idx;
        current_task = &tasks[next_idx];
        current_task->state = TASK_RUNNING;
        current_task->wait_ticks = 0;

        // Atualiza o TSS com a pilha de kernel (Ring 0) da nova tarefa
        tss_set_kernel_stack(current_task->esp0);

        // Troca o Page Directory (CR3) se necessario ANTES de coletar zombies
        if (current_task->page_directory && current_task->page_directory != vmm_get_current_directory()) {
            vmm_switch_page_directory(current_task->page_directory);
        }

        // Restaura contexto FPU/SSE da nova tarefa
        if (cpu_sse_is_enabled() && current_task != prev_task) {
            fxrstor_ctx(current_task->fxsave_area);
        }

        // Coleta tarefas ZOMBIE que nao estao mais em execucao (libera PageDir + stacks)
        for (int i = 1; i < MAX_TASKS; i++) {
            if (tasks[i].state == TASK_ZOMBIE && &tasks[i] != current_task) {
                task_reap_slot(i);
            }
        }

        return current_task->esp;
    }

    return (uint32_t)regs;
}

uint32_t scheduler_yield(registers_t* regs) {
    return scheduler_switch_internal(regs, 1);
}

uint32_t yield_handler_c(registers_t* regs) {
    return scheduler_switch_internal(regs, 1);
}

uint32_t scheduler_tick(registers_t* regs) {
    if (!multitasking_active || !current_task) {
        return (uint32_t)regs;
    }

    // 1. Envelhece as tarefas prontas e acorda processos adormecidos (TASK_SLEEPING)
    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_READY) {
            tasks[i].wait_ticks++;
        } else if (tasks[i].state == TASK_SLEEPING) {
            if (tasks[i].sleep_ticks > 0) {
                tasks[i].sleep_ticks--;
            }
            if (tasks[i].sleep_ticks == 0) {
                tasks[i].state = TASK_READY;
            }
        }
    }

    int is_idle = (current_task->pid == 0 && kernel_in_idle);
    cpu_record_tick(is_idle);

    if (!is_idle) {
        current_task->total_ticks++;
        current_task->window_ticks++;
    }

    sched_window_ticks++;
    if (sched_window_ticks >= 50) { // Recalcula % CPU por processo a cada 500ms
        for (int i = 0; i < MAX_TASKS; i++) {
            if (tasks[i].state != TASK_UNUSED) {
                tasks[i].cpu_pct = (tasks[i].window_ticks * 100) / sched_window_ticks;
                tasks[i].window_ticks = 0;
            }
        }
        sched_window_ticks = 0;
    }

    // 2. Decrementa o quantum do processo corrente
    if (current_task->state == TASK_RUNNING) {
        if (current_task->time_slice > 0) {
            current_task->time_slice--;
        }
    }

    // 3. Preempcao / Troca de Contexto se quantum expirou ou processo bloqueou/dormiu/morreu
    return scheduler_switch_internal(regs, 0);
}

void task_list_print(void) {
    char buf[32];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================ LISTA DE PROCESSOS (PREEMPTIVE SCHEDULER) ================\n");
    vga_puts(" PID   NOME             ESTADO       PRIO  TICKS CPU  RING   CR3 (DIR)    ESP0 (KERN)\n");
    vga_puts("-----------------------------------------------------------------------------\n");

    for (int i = 0; i < MAX_TASKS; i++) {
        if (tasks[i].state == TASK_UNUSED) continue;

        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        
        // PID
        itoa((int)tasks[i].pid, buf, 10);
        vga_puts(" "); vga_puts(buf);
        int plen = (int)strlen(buf);
        for (int s = 0; s < 5 - plen; s++) vga_putc(' ');

        // Nome
        vga_puts(tasks[i].name);
        int nlen = (int)strlen(tasks[i].name);
        for (int s = 0; s < 17 - nlen; s++) vga_putc(' ');

        // Estado
        switch (tasks[i].state) {
            case TASK_RUNNING:
                vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
                vga_puts("RUNNING     ");
                break;
            case TASK_READY:
                vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
                vga_puts("READY       ");
                break;
            case TASK_SLEEPING:
                vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
                vga_puts("SLEEPING    ");
                break;
            case TASK_BLOCKED:
                vga_set_color(VGA_COLOR_LIGHT_BROWN, VGA_COLOR_BLACK);
                vga_puts("BLOCKED     ");
                break;
            case TASK_ZOMBIE:
                vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
                vga_puts("ZOMBIE      ");
                break;
            default:
                vga_puts("UNKNOWN     ");
                break;
        }

        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);

        // Prioridade
        itoa((int)tasks[i].priority, buf, 10);
        vga_puts(buf); vga_puts("     ");

        // Ticks CPU
        itoa((int)tasks[i].total_ticks, buf, 10);
        vga_puts(buf);
        int tlen = (int)strlen(buf);
        for (int s = 0; s < 11 - tlen; s++) vga_putc(' ');

        // Ring
        if (tasks[i].is_user) {
            vga_set_color(VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
            vga_puts("Ring 3 ");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("Ring 0 ");
        }

        // CR3
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        itoa((int)tasks[i].page_directory, buf, 16);
        vga_puts("0x"); vga_puts(buf);
        int clen = (int)strlen(buf) + 2;
        for (int s = 0; s < 13 - clen; s++) vga_putc(' ');

        // ESP0
        itoa((int)tasks[i].esp0, buf, 16);
        vga_puts("0x"); vga_puts(buf);

        vga_putc('\n');
    }
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("=============================================================================\n");
}
