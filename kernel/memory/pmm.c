#include <kernel/pmm.h>
#include <kernel/sync.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <libc/string.h>
#include <libc/stdlib.h>

// Bitmap estatico em BSS: 16 KB cobrem a memoria gerenciada (PMM_MAX_MEMORY)
static uint8_t pmm_bitmap[PMM_BITMAP_SIZE];
static spinlock_t pmm_lock = SPINLOCK_INIT;

static size_t pmm_detected_memory = 0;
static size_t pmm_total_memory = 0;
static size_t pmm_total_blocks = 0;
static size_t pmm_used_blocks  = 0;
static size_t pmm_search_hint  = (PMM_RESERVED_LOW_END / PMM_BLOCK_SIZE) / 32;

static inline void pmm_set_bit(uint32_t bit) {
    pmm_bitmap[bit / 8] |= (uint8_t)(1U << (bit % 8));
}

static inline void pmm_unset_bit(uint32_t bit) {
    pmm_bitmap[bit / 8] &= (uint8_t)~(1U << (bit % 8));
}

static inline int pmm_test_bit(uint32_t bit) {
    return (pmm_bitmap[bit / 8] & (1U << (bit % 8))) != 0;
}

static int pmm_find_first_free_block(void) {
    uint32_t* dwords = (uint32_t*)pmm_bitmap;
    size_t dword_count = pmm_total_blocks / 32;

    for (int pass = 0; pass < 2; pass++) {
        size_t start_dw = (pass == 0) ? pmm_search_hint : 0;
        size_t end_dw   = (pass == 0) ? dword_count : pmm_search_hint;

        for (size_t i = start_dw; i < end_dw; i++) {
            if (dwords[i] != 0xFFFFFFFF) {
                for (int j = 0; j < 32; j++) {
                    uint32_t bit = (uint32_t)(i * 32 + (size_t)j);
                    if (bit < pmm_total_blocks && !pmm_test_bit(bit)) {
                        pmm_search_hint = i;
                        return (int)bit;
                    }
                }
            }
        }
    }

    for (size_t bit = dword_count * 32; bit < pmm_total_blocks; bit++) {
        if (!pmm_test_bit((uint32_t)bit)) {
            return (int)bit;
        }
    }

    return -1;
}

static int pmm_find_first_free_blocks(size_t count) {
    if (count == 0) return -1;
    if (count == 1) return pmm_find_first_free_block();

    const uint32_t* dwords = (const uint32_t*)pmm_bitmap;
    size_t dword_count = pmm_total_blocks / 32;

    size_t free_streak = 0;
    size_t start_bit = 0;
    size_t bit = PMM_RESERVED_LOW_END / PMM_BLOCK_SIZE;

    while (bit < pmm_total_blocks) {
        if ((bit % 32) == 0 && (bit / 32) < dword_count) {
            uint32_t dw = dwords[bit / 32];
            if (dw == 0xFFFFFFFF) {
                free_streak = 0;
                bit += 32;
                continue;
            }
            if (dw == 0x00000000 && free_streak == 0) {
                start_bit = bit;
                free_streak = 32;
                if (free_streak >= count) {
                    return (int)start_bit;
                }
                bit += 32;
                continue;
            }
        }

        if (!pmm_test_bit((uint32_t)bit)) {
            if (free_streak == 0) start_bit = bit;
            free_streak++;
            if (free_streak == count) {
                return (int)start_bit;
            }
        } else {
            free_streak = 0;
        }
        bit++;
    }

    return -1;
}

void pmm_init(size_t mem_size) {
    spinlock_init(&pmm_lock);
    if (mem_size == 0) {
        mem_size = PMM_DEFAULT_RAM_SIZE;
    }

    pmm_detected_memory = mem_size;
    size_t blocks = mem_size / PMM_BLOCK_SIZE;
    if (blocks > PMM_MAX_BLOCKS) {
        blocks = PMM_MAX_BLOCKS;
    }

    pmm_total_blocks = blocks;
    pmm_total_memory = blocks * PMM_BLOCK_SIZE;
    memset(pmm_bitmap, 0xFF, sizeof(pmm_bitmap));
    pmm_used_blocks = pmm_total_blocks;
    pmm_search_hint = (PMM_RESERVED_LOW_END / PMM_BLOCK_SIZE) / 32;

    if (pmm_total_memory > PMM_RESERVED_LOW_END) {
        pmm_mark_region_free(PMM_RESERVED_LOW_END, pmm_total_memory - PMM_RESERVED_LOW_END);
    }
}

void pmm_init_from_e820(const mig_boot_info_t* boot_info) {
    if (!boot_info || boot_info->magic != MIG_BOOT_MAGIC || boot_info->e820_count == 0) {
        klog("PMM", "Mapa E820 indisponivel, usando fallback 64 MB");
        pmm_init(PMM_DEFAULT_RAM_SIZE);
        return;
    }

    spinlock_init(&pmm_lock);
    memset(pmm_bitmap, 0xFF, sizeof(pmm_bitmap));

    // Descobre o maior endereco utilizavel abaixo de 4 GB
    uint64_t highest_usable = 0;
    uint32_t count = boot_info->e820_count;
    if (count > MIG_MAX_E820_ENTRIES) count = MIG_MAX_E820_ENTRIES;

    for (uint32_t i = 0; i < count; i++) {
        const e820_entry_t* e = &boot_info->e820_entries[i];
        if (e->type == E820_TYPE_USABLE && e->base < 0x100000000ULL) {
            uint64_t end = e->base + e->length;
            if (end > 0xFFFFF000ULL) end = 0xFFFFF000ULL;
            if (end > highest_usable) highest_usable = end;
        }
    }

    if (highest_usable <= PMM_RESERVED_LOW_END) {
        pmm_init(PMM_DEFAULT_RAM_SIZE);
        return;
    }

    pmm_detected_memory = (size_t)highest_usable;
    pmm_total_blocks = (size_t)(highest_usable / PMM_BLOCK_SIZE);
    if (pmm_total_blocks > PMM_MAX_BLOCKS) pmm_total_blocks = PMM_MAX_BLOCKS;
    pmm_total_memory = pmm_total_blocks * PMM_BLOCK_SIZE;
    pmm_used_blocks  = pmm_total_blocks;
    pmm_search_hint  = (PMM_RESERVED_LOW_END / PMM_BLOCK_SIZE) / 32;

    // 1. Libera apenas regioes explicitamente USABLE do E820 acima de 4 MB
    for (uint32_t i = 0; i < count; i++) {
        const e820_entry_t* e = &boot_info->e820_entries[i];
        if (e->type != E820_TYPE_USABLE || e->base >= 0x100000000ULL) continue;

        uint64_t start = e->base;
        uint64_t end   = e->base + e->length;
        if (end > 0xFFFFF000ULL) end = 0xFFFFF000ULL;
        if (start < PMM_RESERVED_LOW_END) start = PMM_RESERVED_LOW_END;
        if (end <= start) continue;

        // Alinha inicio para cima e fim para baixo em 4 KB (conservador)
        uint32_t aligned_start = (uint32_t)((start + PMM_BLOCK_SIZE - 1) & ~((uint64_t)PMM_BLOCK_SIZE - 1));
        uint32_t aligned_end   = (uint32_t)(end & ~((uint64_t)PMM_BLOCK_SIZE - 1));
        if (aligned_end > aligned_start) {
            pmm_mark_region_free(aligned_start, aligned_end - aligned_start);
        }
    }

    // 2. Re-reserva explicitamente qualquer regiao NAO-USABLE (ACPI/MMIO/Bad) caso haja sobreposicao
    for (uint32_t i = 0; i < count; i++) {
        const e820_entry_t* e = &boot_info->e820_entries[i];
        if (e->type == E820_TYPE_USABLE || e->base >= 0x100000000ULL) continue;
        uint64_t end = e->base + e->length;
        if (end > 0xFFFFF000ULL) end = 0xFFFFF000ULL;
        if (end > e->base) {
            pmm_mark_region_used((uint32_t)e->base, (size_t)(end - e->base));
        }
    }

    // Garante reserva total dos primeiros 4 MB (BIOS + Kernel @ 1MB + Stack 1MB)
    pmm_mark_region_used(0, PMM_RESERVED_LOW_END);
    klog_hex("PMM", "RAM fisica detectada via E820 (bytes)=", (uint32_t)pmm_detected_memory);
    klog_hex("PMM", "RAM fisica gerenciada (bytes)=", (uint32_t)pmm_total_memory);
}

static const char* e820_type_str(uint32_t type) {
    switch (type) {
        case E820_TYPE_USABLE:       return "USABLE (RAM Livre)";
        case E820_TYPE_RESERVED:     return "RESERVED (BIOS/MMIO)";
        case E820_TYPE_ACPI_RECLAIM: return "ACPI Reclaimable";
        case E820_TYPE_ACPI_NVS:     return "ACPI NVS";
        case E820_TYPE_BAD_MEMORY:   return "BAD MEMORY";
        default:                     return "Desconhecido";
    }
}

void pmm_print_e820(const mig_boot_info_t* boot_info) {
    char buf[32];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================== MAPA DE MEMORIA FISICA (BIOS E820) ==================\n");
    if (!boot_info || boot_info->magic != MIG_BOOT_MAGIC || boot_info->e820_count == 0) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(" Mapa E820 nao disponivel.\n");
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("========================================================================\n");
        return;
    }

    vga_puts(" #   BASE FISICA       TAMANHO (KB)    TIPO\n");
    vga_puts("------------------------------------------------------------------------\n");

    for (uint32_t i = 0; i < boot_info->e820_count && i < MIG_MAX_E820_ENTRIES; i++) {
        const e820_entry_t* e = &boot_info->e820_entries[i];
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts(" ");
        itoa((int)i, buf, 10); vga_puts(buf);
        if (i < 10) vga_puts("   0x"); else vga_puts("  0x");

        itoa((int)(uint32_t)(e->base & 0xFFFFFFFF), buf, 16);
        vga_puts(buf);
        int blen = (int)strlen(buf);
        for (int s = blen; s < 14; s++) vga_putc(' ');

        uint32_t kb = (uint32_t)(e->length / 1024ULL);
        itoa((int)kb, buf, 10);
        vga_puts(buf);
        int klen = (int)strlen(buf);
        for (int s = klen; s < 16; s++) vga_putc(' ');

        vga_set_color((e->type == E820_TYPE_USABLE) ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(e820_type_str(e->type));
        vga_putc('\n');
    }
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("========================================================================\n");
}

void* pmm_alloc_block(void) {
    spinlock_acquire(&pmm_lock);
    int free_block = pmm_find_first_free_block();
    if (free_block == -1) {
        spinlock_release(&pmm_lock);
        return NULL;
    }

    pmm_set_bit((uint32_t)free_block);
    pmm_used_blocks++;
    spinlock_release(&pmm_lock);

    return (void*)((uint32_t)free_block * PMM_BLOCK_SIZE);
}

void pmm_free_block(void* ptr) {
    if (!ptr) return;

    uint32_t addr = (uint32_t)ptr;
    if (addr < PMM_RESERVED_LOW_END) return;

    uint32_t block_index = addr / PMM_BLOCK_SIZE;

    spinlock_acquire(&pmm_lock);
    if (block_index < pmm_total_blocks && pmm_test_bit(block_index)) {
        pmm_unset_bit(block_index);
        if (pmm_used_blocks > 0) pmm_used_blocks--;
        if ((block_index / 32) < pmm_search_hint) {
            pmm_search_hint = block_index / 32;
        }
    }
    spinlock_release(&pmm_lock);
}

void* pmm_alloc_blocks(size_t count) {
    if (count == 0) return NULL;
    if (count == 1) return pmm_alloc_block();

    spinlock_acquire(&pmm_lock);
    int start_block = pmm_find_first_free_blocks(count);
    if (start_block == -1) {
        spinlock_release(&pmm_lock);
        return NULL;
    }

    for (size_t i = 0; i < count; i++) {
        pmm_set_bit((uint32_t)(start_block + (int)i));
    }
    pmm_used_blocks += count;
    spinlock_release(&pmm_lock);

    return (void*)((uint32_t)start_block * PMM_BLOCK_SIZE);
}

void pmm_free_blocks(void* ptr, size_t count) {
    if (!ptr || count == 0) return;

    uint32_t addr = (uint32_t)ptr;
    if (addr < PMM_RESERVED_LOW_END) return;

    uint32_t start_block = addr / PMM_BLOCK_SIZE;

    spinlock_acquire(&pmm_lock);
    for (size_t i = 0; i < count; i++) {
        uint32_t block_index = start_block + (uint32_t)i;
        if (block_index < pmm_total_blocks && pmm_test_bit(block_index)) {
            pmm_unset_bit(block_index);
            if (pmm_used_blocks > 0) pmm_used_blocks--;
        }
    }
    if ((start_block / 32) < pmm_search_hint) {
        pmm_search_hint = start_block / 32;
    }
    spinlock_release(&pmm_lock);
}

void pmm_mark_region_used(uint32_t base_addr, size_t size) {
    uint32_t start_block = base_addr / PMM_BLOCK_SIZE;
    uint32_t block_count = (uint32_t)((size + PMM_BLOCK_SIZE - 1) / PMM_BLOCK_SIZE);

    spinlock_acquire(&pmm_lock);
    for (uint32_t i = 0; i < block_count; i++) {
        uint32_t block_index = start_block + i;
        if (block_index < pmm_total_blocks && !pmm_test_bit(block_index)) {
            pmm_set_bit(block_index);
            pmm_used_blocks++;
        }
    }
    spinlock_release(&pmm_lock);
}

void pmm_mark_region_free(uint32_t base_addr, size_t size) {
    uint32_t start_block = base_addr / PMM_BLOCK_SIZE;
    uint32_t block_count = (uint32_t)(size / PMM_BLOCK_SIZE);

    spinlock_acquire(&pmm_lock);
    for (uint32_t i = 0; i < block_count; i++) {
        uint32_t block_index = start_block + i;
        if (block_index < pmm_total_blocks && pmm_test_bit(block_index)) {
            pmm_unset_bit(block_index);
            if (pmm_used_blocks > 0) pmm_used_blocks--;
        }
    }
    spinlock_release(&pmm_lock);
}

size_t pmm_get_detected_memory(void) { return pmm_detected_memory; }
size_t pmm_get_total_memory(void) { return pmm_total_memory; }
size_t pmm_get_used_memory(void)  { return pmm_used_blocks * PMM_BLOCK_SIZE; }
size_t pmm_get_free_memory(void)  { return (pmm_total_blocks - pmm_used_blocks) * PMM_BLOCK_SIZE; }
size_t pmm_get_total_blocks(void) { return pmm_total_blocks; }
size_t pmm_get_used_blocks(void)  { return pmm_used_blocks; }
size_t pmm_get_free_blocks(void)  { return pmm_total_blocks - pmm_used_blocks; }
size_t pmm_get_block_size(void)   { return PMM_BLOCK_SIZE; }
