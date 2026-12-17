#ifndef KERNEL_SYNC_H
#define KERNEL_SYNC_H

#include <libc/stdint.h>

// Salva EFLAGS e desabilita interrupcoes (secao critica segura para aninhamento)
static inline uint32_t irq_save(void) {
    uint32_t flags;
    __asm__ volatile (
        "pushfl\n\t"
        "popl %0\n\t"
        "cli"
        : "=r"(flags)
        :
        : "memory"
    );
    return flags;
}

// Restaura o estado anterior de EFLAGS (incluindo bit IF)
static inline void irq_restore(uint32_t flags) {
    __asm__ volatile (
        "pushl %0\n\t"
        "popfl"
        :
        : "r"(flags)
        : "memory", "cc"
    );
}

typedef struct {
    volatile uint32_t locked;
    uint32_t saved_flags;
} spinlock_t;

#define SPINLOCK_INIT { 0, 0 }

static inline void spinlock_init(spinlock_t* lock) {
    lock->locked = 0;
    lock->saved_flags = 0;
}

static inline void spinlock_acquire(spinlock_t* lock) {
    uint32_t flags = irq_save();
    while (__sync_lock_test_and_set(&lock->locked, 1)) {
        __asm__ volatile ("pause");
    }
    lock->saved_flags = flags;
}

static inline void spinlock_release(spinlock_t* lock) {
    uint32_t flags = lock->saved_flags;
    __sync_lock_release(&lock->locked);
    irq_restore(flags);
}

#endif // KERNEL_SYNC_H
