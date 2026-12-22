#include <kernel/bench.h>
#include <kernel/task.h>
#include <kernel/kheap.h>
#include <arch/i386/timer.h>
#include <arch/i386/cpu.h>
#include <fs/migfs.h>
#include <drivers/disk.h>
#include <net/net.h>
#include <drivers/vga.h>
#include <libc/stdio.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define HOG_TICKS       1500                    // 15 s a 100 Hz
#define MEM_BLOCK_SIZE  (16U * 1024U * 1024U)   // 16 MB
#define MEM_MARK        0xB16B00C5U
#define FS_FILE         "bench.tmp"
#define FS_WRITES       30
#define FS_WRITE_SIZE   64
#define SAMPLES         30                      // repeticoes de cada medida do artigo
#define CTX_YIELDS      2000                    // yields por amostra
#define CTX_MAX_PEERS   24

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

// As medidas abaixo imprimem milhares de ciclos do TSC, uma linha por amostra. "bench tsc" da a
// frequencia para converter: 1 s de PIT, em vez dos 50 ms da calibracao do boot
static void bench_tsc(void) {
    unsigned int t = timer_get_ticks();
    while (timer_get_ticks() == t) { }
    t = timer_get_ticks();
    uint64_t start = cpu_rdtsc();
    while (timer_get_ticks() - t < 100) { }
    printf("[BENCH] tsc: %u kHz\n", (unsigned int)((cpu_rdtsc() - start) / 1000));
}

static volatile int ctx_stop = 0;
static volatile uint32_t ctx_count = 0;

static void ctx_worker(void) {
    while (!ctx_stop) {
        ctx_count++;
        task_yield();
    }
}

// O shell e "peers" threads de mesma prioridade cedem a CPU em roda. Com 0 threads, mede
// so a interrupcao e o escalonador, sem trocar de tarefa
static void bench_ctx(int peers) {
    if (peers < 0) peers = 0;
    if (peers > CTX_MAX_PEERS) peers = CTX_MAX_PEERS;
    ctx_stop = 0;
    for (int i = 0; i < peers; i++) {
        if (!task_create_kthread("bench_ctx", ctx_worker, 3)) {
            printf("[BENCH] ctx: falha ao criar as threads\n");
            ctx_stop = 1;
            return;
        }
    }
    for (int i = 0; i < 10; i++) task_yield();      // todas ja comecaram
    int rounds = CTX_YIELDS / (peers + 1);
    for (int s = 0; s < SAMPLES; s++) {
        uint32_t before = ctx_count;
        uint64_t start = cpu_rdtsc();
        for (int i = 0; i < rounds; i++) task_yield();
        uint32_t kcycles = (uint32_t)((cpu_rdtsc() - start) / 1000);
        printf("[BENCH] ctx: threads=%d yields=%u kciclos=%u\n", peers,
               (unsigned int)(rounds + ctx_count - before), (unsigned int)kcycles);
    }
    ctx_stop = 1;
}

// Escrita: migfs_write, que so retorna com o arquivo no disco. Leitura: setores direto do
// disco, porque o MIGFS le tudo no boot e depois atende da RAM
static void bench_disk(void) {
    static const uint32_t sizes[] = { 4096, 65536, 1048576 };
    char* data = (char*)kmalloc(sizes[2]);
    int errors = 0;

    if (!data) {
        printf("[BENCH] disk: sem memoria\n");
        return;
    }
    for (int k = 0; k < 3; k++) {
        for (int s = 0; s < SAMPLES; s++) {
            memset(data, 'A' + (s % 26), sizes[k]);
            uint64_t start = cpu_rdtsc();
            int ret = migfs_write(FS_FILE, data, sizes[k]);
            uint32_t wr = (uint32_t)((cpu_rdtsc() - start) / 1000);
            start = cpu_rdtsc();
            ret |= disk_read(disk_get_boot_id(), MIGFS_DATA_START_LBA, sizes[k] / 512, data);
            uint32_t rd = (uint32_t)((cpu_rdtsc() - start) / 1000);
            printf("[BENCH] disk: bytes=%u escrita=%u leitura=%u ret=%d\n", (unsigned int)sizes[k],
                   (unsigned int)wr, (unsigned int)rd, ret);
            if (ret != 0) errors++;
        }
    }
    migfs_delete(FS_FILE);
    kfree(data);
    printf("[BENCH] disk: %d erros\n", errors);
}

// Tempo de ida e volta de um ping ao gateway, que o proprio QEMU responde
static void bench_ping(void) {
    uint32_t rtt;
    uint8_t ttl;
    net_ping(net_get_state()->gateway, 0, 1000, &rtt, &ttl);    // resolve o ARP antes
    for (int s = 1; s <= SAMPLES; s++) {
        uint64_t start = cpu_rdtsc();
        int ret = net_ping(net_get_state()->gateway, (uint16_t)s, 1000, &rtt, &ttl);
        uint32_t kcycles = (uint32_t)((cpu_rdtsc() - start) / 1000);
        printf("[BENCH] ping: ret=%d kciclos=%u\n", ret, (unsigned int)kcycles);
    }
}

void cmd_bench(const char* args) {
    while (*args == ' ') args++;
    if (strcmp(args, "hog") == 0) {
        bench_hog();
    } else if (strcmp(args, "mem") == 0) {
        bench_mem();
    } else if (strcmp(args, "fs") == 0) {
        bench_fs();
    } else if (strcmp(args, "tsc") == 0) {
        bench_tsc();
    } else if (strncmp(args, "ctx", 3) == 0) {
        bench_ctx(atoi(args + 3));
    } else if (strcmp(args, "disk") == 0) {
        bench_disk();
    } else if (strcmp(args, "ping") == 0) {
        bench_ping();
    } else {
        printf("Uso: bench hog | mem | fs | tsc | ctx <threads> | disk | ping\n");
    }
}
