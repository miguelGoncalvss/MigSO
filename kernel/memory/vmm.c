#include <kernel/vmm.h>
#include <kernel/pmm.h>
#include <kernel/kheap.h>
#include <kernel/task.h>
#include <kernel/sync.h>
#include <arch/i386/idt.h>
#include <drivers/vga.h>
#include <drivers/fb.h>
#include <drivers/gpu.h>
#include <drivers/serial.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define KERNEL_IDENTITY_TABLES  16      // 16 tabelas estaticas = 64 MB base (+ mapeamento dinamico via E820)

static page_directory_t kernel_directory __attribute__((aligned(PAGE_SIZE)));
static page_table_t     kernel_tables[KERNEL_IDENTITY_TABLES] __attribute__((aligned(PAGE_SIZE)));
static page_directory_t* current_directory = &kernel_directory;
static spinlock_t vmm_lock = SPINLOCK_INIT;

static inline void vmm_invlpg(uint32_t addr) {
    __asm__ volatile ("invlpg (%0)" : : "r"(addr) : "memory");
}

void vmm_init(void) {
    memset(&kernel_directory, 0, sizeof(page_directory_t));

    // Mapeamento identidade dos primeiros 64 MB (Kernel, Stack, Heap, VGA, PMM)
    for (uint32_t t = 0; t < KERNEL_IDENTITY_TABLES; t++) {
        memset(&kernel_tables[t], 0, sizeof(page_table_t));

        for (uint32_t p = 0; p < PAGE_TABLE_ENTRIES; p++) {
            uint32_t phys_addr = (t * PAGE_TABLE_ENTRIES + p) * PAGE_SIZE;
            // Supervisor, Read/Write, Present
            kernel_tables[t].entries[p] = phys_addr | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
        }

        // Registra a tabela no Page Directory do Kernel
        kernel_directory.entries[t] = ((uint32_t)&kernel_tables[t]) | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;
        kernel_directory.tables[t]  = &kernel_tables[t];
    }

    current_directory = &kernel_directory;

    // Se a maquina real tiver mais de 64 MB (ex: 512 MB - 2 GB), mapeia identidade adicional (ate 512 MB)
    size_t ram_bytes = pmm_get_total_memory();
    if (ram_bytes > (KERNEL_IDENTITY_TABLES * 4U * 1024U * 1024U)) {
        size_t max_map = ram_bytes;
        if (max_map > (512U * 1024U * 1024U)) {
            max_map = 512U * 1024U * 1024U; // Mapeia ate 512 MB diretamente para o Kernel
        }
        uint32_t start_extra = KERNEL_IDENTITY_TABLES * 4U * 1024U * 1024U;
        for (uint32_t addr = start_extra; addr < max_map; addr += PAGE_SIZE) {
            vmm_map_page(&kernel_directory, addr, addr, VMM_PAGE_WRITABLE | VMM_PAGE_PRESENT);
        }
    }

    // Ativa PAT Write-Combining (WC) na CPU e mapeia o Framebuffer VBE/BGA com WC!
    int wc_ok = gpu_enable_pat_wc();
    uint32_t lfb_addr = fb_get_phys_addr();
    uint32_t lfb_size = fb_get_size_bytes();
    if (lfb_addr != 0) {
        if (lfb_size < (4U * 1024U * 1024U)) lfb_size = 4U * 1024U * 1024U;
        uint32_t fb_flags = VMM_PAGE_WRITABLE | VMM_PAGE_PRESENT | (wc_ok ? VMM_PAGE_WRITECOMBINE : 0);
        vmm_ioremap(lfb_addr, lfb_size, fb_flags);
    }

    // Carrega o CR3 com o endereco fisico do Page Directory e ativa a paginacao no CR0
    __asm__ volatile (
        "mov %0, %%cr3\n"
        "mov %%cr0, %%eax\n"
        "or $0x80000001, %%eax\n"
        "mov %%eax, %%cr0\n"
        : : "r"(&kernel_directory) : "eax", "memory"
    );
}

void* vmm_ioremap(uint32_t phys_addr, size_t size, uint32_t flags) {
    if (phys_addr == 0 || size == 0) return NULL;

    uint32_t start = phys_addr & VMM_PAGE_FRAME_MASK;
    uint32_t end   = (phys_addr + (uint32_t)size + PAGE_SIZE - 1) & VMM_PAGE_FRAME_MASK;
    uint32_t page_flags = flags | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE;

    for (uint32_t addr = start; addr < end; addr += PAGE_SIZE) {
        if (vmm_map_page(&kernel_directory, addr, addr, page_flags) != 0) {
            return NULL;
        }
        if (current_directory != &kernel_directory) {
            vmm_map_page(current_directory, addr, addr, page_flags);
        }
    }
    return (void*)phys_addr;
}

page_directory_t* vmm_get_kernel_directory(void) {
    return &kernel_directory;
}

page_directory_t* vmm_get_current_directory(void) {
    return current_directory;
}

page_directory_t* vmm_create_page_directory(void) {
    // page_directory_t ocupa 8 KB (entries[1024] + tables[1024]) e exige alinhamento de 4 KB para CR3
    size_t pages_needed = (sizeof(page_directory_t) + PAGE_SIZE - 1) / PAGE_SIZE;
    page_directory_t* dir = (page_directory_t*)pmm_alloc_blocks(pages_needed);
    if (!dir) return NULL;

    memset(dir, 0, sizeof(page_directory_t));

    // Clona as entradas do Kernel e dispositivos mapeados (como o LFB do BGA)
    for (int i = 0; i < PAGE_DIRECTORY_ENTRIES; i++) {
        if (kernel_directory.tables[i] != NULL) {
            dir->entries[i] = kernel_directory.entries[i];
            dir->tables[i]  = kernel_directory.tables[i];
        }
    }

    return dir;
}

void vmm_destroy_page_directory(page_directory_t* dir) {
    if (!dir || dir == &kernel_directory) return;

    spinlock_acquire(&vmm_lock);

    // Nunca destruir o Page Directory enquanto CR3 ainda aponta para ele
    if (current_directory == dir) {
        current_directory = &kernel_directory;
        __asm__ volatile ("mov %0, %%cr3" : : "r"(&kernel_directory) : "memory");
    }

    // Desaloca apenas tabelas privadas criadas para o processo (que nao pertencem ao Kernel)
    for (int i = 0; i < PAGE_DIRECTORY_ENTRIES; i++) {
        if (dir->tables[i] != NULL && dir->tables[i] != kernel_directory.tables[i]) {
            pmm_free_block(dir->tables[i]);
            dir->tables[i] = NULL;
            dir->entries[i] = 0;
        }
    }

    size_t pages_needed = (sizeof(page_directory_t) + PAGE_SIZE - 1) / PAGE_SIZE;
    pmm_free_blocks(dir, pages_needed);

    spinlock_release(&vmm_lock);
}

void vmm_switch_page_directory(page_directory_t* dir) {
    if (!dir) dir = &kernel_directory;
    current_directory = dir;

    __asm__ volatile (
        "mov %0, %%cr3\n"
        : : "r"(dir) : "memory"
    );
}

int vmm_map_page(page_directory_t* dir, uint32_t virt_addr, uint32_t phys_addr, uint32_t flags) {
    if (!dir) dir = current_directory;

    uint32_t pd_index = virt_addr >> 22;
    uint32_t pt_index = (virt_addr >> 12) & 0x03FF;

    spinlock_acquire(&vmm_lock);

    // Se a tabela de paginas ainda nao existir neste diretorio, cria uma nova alinhada em 4 KB
    if (dir->tables[pd_index] == NULL) {
        page_table_t* new_pt = (page_table_t*)pmm_alloc_block();
        if (!new_pt) {
            spinlock_release(&vmm_lock);
            return -1;
        }

        memset(new_pt, 0, sizeof(page_table_t));

        uint32_t pd_flags = VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | (flags & VMM_PAGE_USER);
        dir->entries[pd_index] = ((uint32_t)new_pt) | pd_flags;
        dir->tables[pd_index]  = new_pt;
    } else if (dir != &kernel_directory &&
               dir->tables[pd_index] == kernel_directory.tables[pd_index] &&
               (flags & VMM_PAGE_USER)) {
        // Isolamento: clona a Page Table do Kernel para este processo antes de marcar VMM_PAGE_USER,
        // evitando vazar permissoes de usuario para o kernel_directory global!
        page_table_t* cloned_pt = (page_table_t*)pmm_alloc_block();
        if (!cloned_pt) {
            spinlock_release(&vmm_lock);
            return -1;
        }
        memcpy(cloned_pt, kernel_directory.tables[pd_index], sizeof(page_table_t));
        dir->entries[pd_index] = ((uint32_t)cloned_pt) | VMM_PAGE_PRESENT | VMM_PAGE_WRITABLE | VMM_PAGE_USER;
        dir->tables[pd_index]  = cloned_pt;
    } else {
        // Se a pagina mapeada for de usuario, garante que a PDE permita acesso de usuario
        if (flags & VMM_PAGE_USER) {
            dir->entries[pd_index] |= VMM_PAGE_USER;
        }
    }

    page_table_t* pt = dir->tables[pd_index];
    pt->entries[pt_index] = (phys_addr & VMM_PAGE_FRAME_MASK) | flags | VMM_PAGE_PRESENT;

    if (dir == current_directory) {
        vmm_invlpg(virt_addr);
    }

    spinlock_release(&vmm_lock);
    return 0;
}

void vmm_unmap_page(page_directory_t* dir, uint32_t virt_addr) {
    if (!dir) dir = current_directory;

    uint32_t pd_index = virt_addr >> 22;
    uint32_t pt_index = (virt_addr >> 12) & 0x03FF;

    if (dir->tables[pd_index] != NULL) {
        page_table_t* pt = dir->tables[pd_index];
        pt->entries[pt_index] = 0;
        vmm_invlpg(virt_addr);
    }
}

uint32_t vmm_get_phys_addr(page_directory_t* dir, uint32_t virt_addr) {
    if (!dir) dir = current_directory;

    uint32_t pd_index = virt_addr >> 22;
    uint32_t pt_index = (virt_addr >> 12) & 0x03FF;
    uint32_t offset   = virt_addr & 0xFFF;

    if (dir->tables[pd_index] == NULL) {
        return 0;
    }

    page_table_t* pt = dir->tables[pd_index];
    if (!(pt->entries[pt_index] & VMM_PAGE_PRESENT)) {
        return 0;
    }

    return (pt->entries[pt_index] & VMM_PAGE_FRAME_MASK) | offset;
}

int vmm_is_mapped(page_directory_t* dir, uint32_t virt_addr) {
    return vmm_get_phys_addr(dir, virt_addr) != 0;
}

int vmm_check_user_access(page_directory_t* dir, uint32_t virt_addr, int write_check) {
    if (!dir) dir = current_directory;

    uint32_t pd_index = virt_addr >> 22;
    uint32_t pt_index = (virt_addr >> 12) & 0x03FF;

    if (dir->tables[pd_index] == NULL) {
        return 0;
    }

    uint32_t pde = dir->entries[pd_index];
    if (!(pde & VMM_PAGE_PRESENT) || !(pde & VMM_PAGE_USER)) {
        return 0;
    }
    if (write_check && !(pde & VMM_PAGE_WRITABLE)) {
        return 0;
    }

    page_table_t* pt = dir->tables[pd_index];
    uint32_t pte = pt->entries[pt_index];
    if (!(pte & VMM_PAGE_PRESENT) || !(pte & VMM_PAGE_USER)) {
        return 0;
    }
    if (write_check && !(pte & VMM_PAGE_WRITABLE)) {
        return 0;
    }

    return 1;
}

void vmm_page_fault_handler(registers_t* regs) {
    uint32_t faulting_address;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(faulting_address));

    int present  = !(regs->err_code & 0x1); // 0 = page not present
    int write    = regs->err_code & 0x2;   // 1 = write operation
    int user     = regs->err_code & 0x4;   // 1 = processor was in user mode (Ring 3)
    int reserved = regs->err_code & 0x8;   // 1 = overwritten CPU-reserved bits

    // Se o Page Fault ocorreu em espaco de usuario (Ring 3), encerra o processo infrator com segfault
    if (user) {
        task_t* cur = task_get_current();
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("\n[SEGMENTATION FAULT] Processo '");
        if (cur) {
            vga_puts(cur->name);
        } else {
            vga_puts("desconhecido");
        }
        vga_puts("' disparou violacao de acesso a memoria no endereco 0x");

        char hex_buf[16];
        itoa((int)faulting_address, hex_buf, 16);
        vga_puts(hex_buf);
        vga_puts(" (");
        if (present) vga_puts("Nao Presente, ");
        else vga_puts("Violacao de Permissao, ");
        if (write) vga_puts("Escrita");
        else vga_puts("Leitura");
        vga_puts(").\nEncerrando processo com segfault.\n");
        klog_hex("VMM", "Ring 3 Page Fault em CR2=", faulting_address);

        // Marca o processo para encerramento sem disparar interrupcao aninhada
        task_prepare_exit(-1);
        return;
    }

    // Se o Page Fault ocorreu no Kernel (Ring 0), desativa escalonamento e entra em Kernel Panic
    task_disable_multitasking();
    klog_hex("PANIC", "Kernel Page Fault CR2=", faulting_address);
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLUE);
    vga_clear();
    vga_puts("================================================================================\n");
    vga_puts("                     *** KERNEL PANIC: PAGE FAULT (#PF) ***                     \n");
    vga_puts("================================================================================\n\n");

    vga_puts(" Endereco Faltoso (CR2): 0x");
    char hex[16];
    itoa((int)faulting_address, hex, 16);
    vga_puts(hex);
    vga_puts("\n Causa da Falha: ");
    if (present) vga_puts("[Pagina Nao Mapeada] ");
    else vga_puts("[Violacao de Privilegio/Protecao] ");
    if (write) vga_puts("[Acesso de Escrita] ");
    else vga_puts("[Acesso de Leitura] ");
    if (user) vga_puts("[Modo Usuario] ");
    else vga_puts("[Modo Kernel] ");
    if (reserved) vga_puts("[Bits Reservados Sobrescritos]");

    vga_puts("\n\n Dump dos Registradores:\n");
    vga_puts(" EIP: 0x"); itoa((int)regs->eip, hex, 16); vga_puts(hex);
    vga_puts("  CS: 0x"); itoa((int)regs->cs, hex, 16); vga_puts(hex);
    vga_puts("  ESP: 0x"); itoa((int)regs->esp, hex, 16); vga_puts(hex);
    vga_puts("  EFLAGS: 0x"); itoa((int)regs->eflags, hex, 16); vga_puts(hex);
    vga_puts("\n EAX: 0x"); itoa((int)regs->eax, hex, 16); vga_puts(hex);
    vga_puts("  EBX: 0x"); itoa((int)regs->ebx, hex, 16); vga_puts(hex);
    vga_puts("  ECX: 0x"); itoa((int)regs->ecx, hex, 16); vga_puts(hex);
    vga_puts("  EDX: 0x"); itoa((int)regs->edx, hex, 16); vga_puts(hex);

    vga_puts("\n\n Sistema congelado para protecao de integridade da memoria.\n");
    while (1) {
        __asm__ volatile ("cli; hlt");
    }
}

void vmm_print_info(void) {
    uint32_t cr3_val = 0;
    uint32_t cr0_val = 0;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(cr3_val));
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0_val));

    char buf[32];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================ STATUS DA PAGINACAO x86 (VMM) ================\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Paginacao Hardware (CR0.PG bit 31): ");
    if (cr0_val & 0x80000000) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("ATIVADA (4 KB Paging)\n");
    } else {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("DESATIVADA\n");
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Diretorio de Paginas Corrente (CR3): 0x");
    itoa((int)cr3_val, buf, 16);
    vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts(buf);

    if (cr3_val == (uint32_t)&kernel_directory) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(" (Kernel Directory)\n");
    } else {
        vga_set_color(VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
        vga_puts(" (User Process Isolated Directory)\n");
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Estrutura: 2 Niveis (Page Directory: 1024 PDEs | Page Table: 1024 PTEs)\n");
    vga_puts(" Mapeamento do Kernel: 0x00000000 - 0x04000000 (64 MB Identidade, Ring 0)\n");
    vga_puts(" Isolamento Ring 3: Bit U/S (Bit 2) nas PDEs/PTEs protege nucleo contra Ring 3\n");
    vga_puts(" Falhas: #PF (ISR 14) isola erros em usuario com SegFault sem derrubar Kernel\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================================================================\n");
}

