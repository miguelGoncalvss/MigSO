#ifndef KERNEL_PMM_H
#define KERNEL_PMM_H

#include <libc/stdint.h>
#include <libc/string.h>
#include <kernel/boot_info.h>

#define PMM_BLOCK_SIZE          4096                    // Frame fisico de 4 KB
#define PMM_BLOCKS_PER_BYTE     8                       // 8 frames por byte no bitmap
#define PMM_RESERVED_LOW_END    0x00400000U             // Primeiros 4 MB reservados (BIOS + Kernel @1MB + Stack 1MB)
#define PMM_DEFAULT_RAM_SIZE    (64 * 1024 * 1024)      // Fallback caso E820 nao esteja disponivel
#define PMM_MAX_MEMORY          (512U * 1024U * 1024U)  // Limite gerenciado: o VMM mapeia identidade ate aqui
#define PMM_MAX_BLOCKS          (PMM_MAX_MEMORY / PMM_BLOCK_SIZE)
#define PMM_BITMAP_SIZE         (PMM_MAX_BLOCKS / PMM_BLOCKS_PER_BYTE) // 16 KB

// Inicializacao a partir do mapa BIOS E820 real ou fallback fixo
void pmm_init(size_t mem_size);
void pmm_init_from_e820(const mig_boot_info_t* boot_info);
void pmm_print_e820(const mig_boot_info_t* boot_info);

// Alocacao e desalocacao de 1 bloco (4 KB)
void* pmm_alloc_block(void);
void  pmm_free_block(void* ptr);

// Alocacao e desalocacao de multiplos blocos contiguos
void* pmm_alloc_blocks(size_t count);
void  pmm_free_blocks(void* ptr, size_t count);

// Marcacao direta de regioes fisicas de memoria
void  pmm_mark_region_used(uint32_t base_addr, size_t size);
void  pmm_mark_region_free(uint32_t base_addr, size_t size);

// Estatisticas reais de memoria fisica
size_t pmm_get_detected_memory(void);   // RAM vista no E820 (abaixo de 4 GB)
size_t pmm_get_total_memory(void);      // RAM gerenciada (ate PMM_MAX_MEMORY)
size_t pmm_get_used_memory(void);
size_t pmm_get_free_memory(void);
size_t pmm_get_total_blocks(void);
size_t pmm_get_used_blocks(void);
size_t pmm_get_free_blocks(void);
size_t pmm_get_block_size(void);

#endif // KERNEL_PMM_H
