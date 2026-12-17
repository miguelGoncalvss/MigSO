#ifndef ARCH_I386_CPU_H
#define ARCH_I386_CPU_H

#include <libc/stdint.h>

// Bitmask de recursos da CPU detectados via CPUID
#define CPU_FEAT_FPU        (1U << 0)
#define CPU_FEAT_TSC        (1U << 1)
#define CPU_FEAT_MSR        (1U << 2)
#define CPU_FEAT_PAE        (1U << 3)
#define CPU_FEAT_APIC       (1U << 4)
#define CPU_FEAT_PAT        (1U << 5)
#define CPU_FEAT_MMX        (1U << 6)
#define CPU_FEAT_SSE        (1U << 7)
#define CPU_FEAT_SSE2       (1U << 8)
#define CPU_FEAT_SSE3       (1U << 9)
#define CPU_FEAT_SSSE3      (1U << 10)
#define CPU_FEAT_SSE41      (1U << 11)
#define CPU_FEAT_SSE42      (1U << 12)
#define CPU_FEAT_HTT        (1U << 13)
#define CPU_FEAT_THERMAL    (1U << 14)

typedef enum {
    CPU_POWER_BALANCED = 0,
    CPU_POWER_PERFORMANCE,
    CPU_POWER_POWERSAVE
} cpu_power_profile_t;

typedef struct {
    char     vendor[16];
    char     brand[52];
    uint32_t max_leaf;
    uint32_t max_ext_leaf;
    uint32_t family;
    uint32_t model;
    uint32_t stepping;
    uint32_t logical_cores;
    uint32_t features;
    uint32_t freq_mhz;
    int      sse_enabled;
    int      has_temp_sensor;
    int      tj_max_c;
} cpu_info_t;

void              cpu_init(void);
void              cpu_calibrate_freq(void); // Chamar apos PIT + sti ativos
const cpu_info_t* cpu_get_info(void);
int               cpu_has_feature(uint32_t feat_bit);
int               cpu_sse_is_enabled(void);

uint64_t cpu_rdtsc(void);
uint64_t cpu_read_msr(uint32_t msr);
void     cpu_write_msr(uint32_t msr, uint64_t val);

// Retorna temperatura em graus Celsius (-1 se sensor nao suportado)
int      cpu_read_temp_celsius(void);

// Perfil de energia (controla comportamento de HLT / economia em notebooks antigos)
void                cpu_set_power_profile(cpu_power_profile_t profile);
cpu_power_profile_t cpu_get_power_profile(void);
const char*         cpu_get_power_profile_name(void);

// Telemetria de uso de CPU (0..100%)
uint32_t cpu_get_usage_percent(void);
void     cpu_record_tick(int is_idle);

void     cpu_print_info(void);

#endif // ARCH_I386_CPU_H
