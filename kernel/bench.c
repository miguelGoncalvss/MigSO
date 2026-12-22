#include <kernel/bench.h>
#include <kernel/task.h>
#include <kernel/kheap.h>
#include <arch/i386/timer.h>
#include <arch/i386/cpu.h>
#include <fs/migfs.h>
#include <drivers/vga.h>
#include <libc/stdio.h>
#include <libc/string.h>

#define HOG_TICKS       1500                    // 15 s a 100 Hz
#define MEM_BLOCK_SIZE  (16U * 1024U * 1024U)   // 16 MB
#define MEM_MARK        0xB16B00C5U
#define FS_FILE         "bench.tmp"
#define FS_WRITES       30
#define FS_WRITE_SIZE   64

static volatile unsigned int hog_end = 0;

// Ocupa a CPU sem nunca ceder: so sai do processador por preempcao
static void hog_worker(void) {
    while ((int)(timer_get_ticks() - hog_end) < 0) { }
}

static void bench_hog(void) {
    hog_end = timer_get_ticks() + HOG_TICKS;
    task_t* low  = task_create_kthread("hog_p1", hog_worker, 1);
    task_t* high = task_create_kthread("hog_p5", hog_worker, 5);
    if (!low || !high) {
        printf("[BENCH] hog: falha ao criar as threads\n");
        return;
    }
    printf("[BENCH] hog: PID %u (prioridade 1) e PID %u (prioridade 5) por 15 s\n",
           (unsigned int)low->pid, (unsigned int)high->pid);
}

// Cada bloco guarda no inicio o ponteiro do anterior e no fim uma marca com seu numero
static void bench_mem(void) {
    const size_t last = MEM_BLOCK_SIZE / sizeof(uint32_t) - 1;
    uint32_t* prev = NULL;
    uint32_t* block;
    unsigned int count = 0;
    unsigned int errors = 0;

    while ((block = (uint32_t*)kmalloc(MEM_BLOCK_SIZE)) != NULL) {
        block[0]    = (uint32_t)prev;
        block[last] = MEM_MARK + count;
        prev = block;
        count++;
        printf("[BENCH] mem: bloco %u em 0x%x\n", count, (unsigned int)block);
    }

    // Confere as marcas (blocos sobrepostos as teriam apagado) e devolve tudo ao heap
    for (unsigned int i = count; i > 0; i--) {
        uint32_t* next = (uint32_t*)prev[0];
        if (prev[last] != MEM_MARK + i - 1) errors++;
        kfree(prev);
        prev = next;
    }
    printf("[BENCH] mem: NULL apos %u blocos de 16 MB (%u MB), %u erros\n",
           count, count * 16, errors);
}

// 30 gravacoes de 64 bytes no mesmo arquivo, cada uma persistida em disco. Mede com o TSC
static void bench_fs(void) {
    char data[FS_WRITE_SIZE];
    uint32_t mhz = cpu_get_info()->freq_mhz;
    uint32_t total_us = 0, max_us = 0;
    int errors = 0;

    if (mhz == 0) mhz = 1;
    for (int i = 0; i < FS_WRITES; i++) {
        memset(data, 'A' + (i % 26), sizeof(data));
        uint64_t start = cpu_rdtsc();
        if (migfs_write(FS_FILE, data, sizeof(data)) != 0) errors++;
        uint32_t us = (uint32_t)(cpu_rdtsc() - start) / mhz;
        total_us += us;
        if (us > max_us) max_us = us;
    }
    migfs_delete(FS_FILE);
    printf("[BENCH] fs: %d gravacoes de %d bytes: media %u us, max %u us, %d erros\n",
           FS_WRITES, FS_WRITE_SIZE, (unsigned int)(total_us / FS_WRITES), (unsigned int)max_us, errors);
}

void cmd_bench(const char* args) {
    while (*args == ' ') args++;
    if (strcmp(args, "hog") == 0) {
        bench_hog();
    } else if (strcmp(args, "mem") == 0) {
        bench_mem();
    } else if (strcmp(args, "fs") == 0) {
        bench_fs();
    } else {
        printf("Uso: bench hog | bench mem | bench fs\n");
    }
}
