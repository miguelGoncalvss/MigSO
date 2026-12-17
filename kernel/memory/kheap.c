#include <kernel/kheap.h>
#include <kernel/pmm.h>
#include <kernel/sync.h>
#include <libc/string.h>

#define ALIGN_UP(sz) (((sz) + (KHEAP_ALIGNMENT - 1)) & ~(KHEAP_ALIGNMENT - 1))

static kheap_block_t* head_block = NULL;
static kheap_block_t* rover_block = NULL; // Next-fit rover para alocacoes O(1) amortizadas
static size_t heap_total_size    = 0;
static size_t heap_used_size     = 0;
static size_t heap_alloc_count   = 0;
static spinlock_t kheap_lock     = SPINLOCK_INIT;

void kheap_init(uint32_t start_addr, size_t initial_size) {
    spinlock_init(&kheap_lock);
    if (start_addr == 0) {
        start_addr = KHEAP_START_ADDRESS;
    }
    if (initial_size == 0) {
        initial_size = KHEAP_INITIAL_SIZE;
    }

    // Alinha o tamanho aos blocos de 4 KB
    initial_size = (initial_size + PMM_BLOCK_SIZE - 1) & ~(PMM_BLOCK_SIZE - 1);

    // Marca esta regiao como em uso no PMM para nao haver sobreposicao de frames
    pmm_mark_region_used(start_addr, initial_size);

    heap_total_size  = initial_size;
    heap_used_size   = 0;
    heap_alloc_count = 0;

    // Inicializa o primeiro bloco livre englobando todo o espaco inicial
    head_block = (kheap_block_t*)start_addr;
    head_block->magic   = KHEAP_MAGIC;
    head_block->size    = initial_size - sizeof(kheap_block_t);
    head_block->is_free = 1;
    head_block->next    = NULL;
    head_block->prev    = NULL;
    rover_block         = head_block;
}

// Expande o Heap solicitando blocos contiguos ao PMM
static int kheap_expand(size_t needed_bytes) {
    size_t needed_total = needed_bytes + sizeof(kheap_block_t);
    size_t frames = (needed_total + PMM_BLOCK_SIZE - 1) / PMM_BLOCK_SIZE;
    
    // Expande pelo menos 256 KB (64 frames) de cada vez para evitar fragmentacao excessiva
    if (frames < 64) {
        frames = 64;
    }

    void* new_mem = pmm_alloc_blocks(frames);
    if (!new_mem) {
        return 0; // PMM esgotado
    }

    size_t added_size = frames * PMM_BLOCK_SIZE;
    kheap_block_t* new_block = (kheap_block_t*)new_mem;
    new_block->magic   = KHEAP_MAGIC;
    new_block->size    = added_size - sizeof(kheap_block_t);
    new_block->is_free = 1;
    new_block->next    = NULL;

    // Encontra o ultimo bloco da lista
    kheap_block_t* curr = head_block;
    while (curr && curr->next) {
        curr = curr->next;
    }

    if (curr) {
        curr->next = new_block;
        new_block->prev = curr;

        // Se a nova memoria for imediatamente adjacente, funde os blocos
        if ((uint32_t)curr + sizeof(kheap_block_t) + curr->size == (uint32_t)new_block && curr->is_free) {
            curr->size += sizeof(kheap_block_t) + new_block->size;
            curr->next = NULL;
        }
    } else {
        head_block = new_block;
        new_block->prev = NULL;
    }

    heap_total_size += added_size;
    return 1;
}

static void* kmalloc_unlocked(size_t size) {
    if (size == 0) return NULL;

    size = ALIGN_UP(size);

    for (int attempt = 0; attempt < 2; attempt++) {
        kheap_block_t* start = (rover_block && rover_block->magic == KHEAP_MAGIC) ? rover_block : head_block;
        kheap_block_t* curr = start;
        int wrapped = 0;

        while (curr) {
            if (curr->magic != KHEAP_MAGIC) {
                return NULL; // Integridade do Heap corrompida
            }

            if (curr->is_free && curr->size >= size) {
                if (curr->size >= size + sizeof(kheap_block_t) + 16) {
                    kheap_block_t* next_free = (kheap_block_t*)((uint32_t)curr + sizeof(kheap_block_t) + size);
                    next_free->magic   = KHEAP_MAGIC;
                    next_free->size    = curr->size - size - sizeof(kheap_block_t);
                    next_free->is_free = 1;
                    next_free->next    = curr->next;
                    next_free->prev    = curr;

                    if (curr->next) {
                        curr->next->prev = next_free;
                    }
                    curr->next = next_free;
                    curr->size = size;
                    rover_block = next_free;
                } else {
                    rover_block = curr->next ? curr->next : head_block;
                }

                curr->is_free = 0;
                heap_used_size += curr->size;
                heap_alloc_count++;

                return (void*)((uint32_t)curr + sizeof(kheap_block_t));
            }

            curr = curr->next;
            if (!curr && !wrapped && start != head_block) {
                curr = head_block;
                wrapped = 1;
            } else if (wrapped && curr == start) {
                break;
            }
        }

        if (attempt == 0 && !kheap_expand(size)) {
            break;
        }
        rover_block = head_block;
    }

    return NULL; // Memoria esgotada
}

static void kfree_unlocked(void* ptr) {
    if (!ptr) return;

    kheap_block_t* block = (kheap_block_t*)((uint32_t)ptr - sizeof(kheap_block_t));

    if (block->magic != KHEAP_MAGIC) {
        return; // Ponteiro invalido ou cabecalho corrompido
    }

    if (block->is_free) {
        return; // Evita Double Free
    }

    block->is_free = 1;

    if (heap_used_size >= block->size) {
        heap_used_size -= block->size;
    } else {
        heap_used_size = 0;
    }

    if (heap_alloc_count > 0) {
        heap_alloc_count--;
    }

    // Coalescencia com o proximo bloco (se livre e adjacente)
    if (block->next && block->next->magic == KHEAP_MAGIC && block->next->is_free) {
        if ((uint32_t)block + sizeof(kheap_block_t) + block->size == (uint32_t)block->next) {
            if (rover_block == block->next) rover_block = block;
            block->size += sizeof(kheap_block_t) + block->next->size;
            block->next = block->next->next;
            if (block->next) {
                block->next->prev = block;
            }
        }
    }

    // Coalescencia com o bloco anterior (se livre e adjacente)
    if (block->prev && block->prev->magic == KHEAP_MAGIC && block->prev->is_free) {
        if ((uint32_t)block->prev + sizeof(kheap_block_t) + block->prev->size == (uint32_t)block) {
            if (rover_block == block) rover_block = block->prev;
            block->prev->size += sizeof(kheap_block_t) + block->size;
            block->prev->next = block->next;
            if (block->next) {
                block->next->prev = block->prev;
            }
        }
    }
}

void* kmalloc(size_t size) {
    spinlock_acquire(&kheap_lock);
    void* ptr = kmalloc_unlocked(size);
    spinlock_release(&kheap_lock);
    return ptr;
}

void kfree(void* ptr) {
    spinlock_acquire(&kheap_lock);
    kfree_unlocked(ptr);
    spinlock_release(&kheap_lock);
}

void* kcalloc(size_t num, size_t size) {
    size_t total = num * size;
    void* ptr = kmalloc(total);
    if (ptr) {
        memset(ptr, 0, total);
    }
    return ptr;
}

void* krealloc(void* ptr, size_t new_size) {
    if (!ptr) {
        return kmalloc(new_size);
    }
    if (new_size == 0) {
        kfree(ptr);
        return NULL;
    }

    spinlock_acquire(&kheap_lock);

    kheap_block_t* block = (kheap_block_t*)((uint32_t)ptr - sizeof(kheap_block_t));
    if (block->magic != KHEAP_MAGIC) {
        spinlock_release(&kheap_lock);
        return NULL;
    }

    if (block->size >= new_size) {
        spinlock_release(&kheap_lock);
        return ptr;
    }

    void* new_ptr = kmalloc_unlocked(new_size);
    if (!new_ptr) {
        spinlock_release(&kheap_lock);
        return NULL;
    }

    size_t copy_size = (block->size < new_size) ? block->size : new_size;
    memcpy(new_ptr, ptr, copy_size);
    kfree_unlocked(ptr);

    spinlock_release(&kheap_lock);
    return new_ptr;
}

size_t kheap_get_total_bytes(void) {
    return heap_total_size;
}

size_t kheap_get_used_bytes(void) {
    return heap_used_size;
}

size_t kheap_get_free_bytes(void) {
    if (heap_total_size >= heap_used_size) {
        return heap_total_size - heap_used_size;
    }
    return 0;
}

size_t kheap_get_alloc_count(void) {
    return heap_alloc_count;
}
