#include <arch/i386/cpu.h>
#include <arch/i386/timer.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define MSR_IA32_THERM_STATUS       0x19C
#define MSR_TEMPERATURE_TARGET      0x1A2

static cpu_info_t g_cpu;
static cpu_power_profile_t g_power_profile = CPU_POWER_BALANCED;

// Janela deslizante de 100 ticks (1 segundo a 100 Hz) para calculo exato de CPU %
static volatile uint32_t window_total_ticks = 0;
static volatile uint32_t window_busy_ticks  = 0;
static volatile uint32_t last_cpu_usage_pct = 0;

static inline void cpuid(uint32_t leaf, uint32_t* eax, uint32_t* ebx, uint32_t* ecx, uint32_t* edx) {
    __asm__ volatile ("cpuid"
        : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
        : "a"(leaf), "c"(0));
}

uint64_t cpu_rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

uint64_t cpu_read_msr(uint32_t msr) {
    uint32_t lo, hi;
    __asm__ volatile ("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

void cpu_write_msr(uint32_t msr, uint64_t val) {
    uint32_t lo = (uint32_t)(val & 0xFFFFFFFF);
    uint32_t hi = (uint32_t)(val >> 32);
    __asm__ volatile ("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

static void enable_fpu_and_sse(void) {
    uint32_t cr0, cr4;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1U << 2); // Limpa EM (Emulation)
    cr0 &= ~(1U << 3); // Limpa TS (Task Switched)
    cr0 |=  (1U << 1); // Seta MP (Monitor Coprocessor)
    cr0 |=  (1U << 5); // Seta NE (Native x87 Error)
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));
    __asm__ volatile ("fninit");

    if ((g_cpu.features & CPU_FEAT_SSE) && (g_cpu.features & CPU_FEAT_SSE2)) {
        __asm__ volatile ("mov %%cr4, %0" : "=r"(cr4));
        cr4 |= (1U << 9);  // OSFXSR (habilita FXSAVE/FXRSTOR e SSE)
        cr4 |= (1U << 10); // OSXMMEXCPT (excecoes SIMD)
        __asm__ volatile ("mov %0, %%cr4" : : "r"(cr4));
        g_cpu.sse_enabled = 1;
        klog("CPU", "FPU x87 + SSE/SSE2 128-bit ativados em hardware (CR0/CR4)");
    }
}

void cpu_init(void) {
    memset(&g_cpu, 0, sizeof(g_cpu));
    g_cpu.logical_cores = 1;
    g_cpu.tj_max_c = 100;

    uint32_t eax, ebx, ecx, edx;

    // Leaf 0: Vendor String
    cpuid(0, &eax, &ebx, &ecx, &edx);
    g_cpu.max_leaf = eax;
    memcpy(g_cpu.vendor + 0, &ebx, 4);
    memcpy(g_cpu.vendor + 4, &edx, 4);
    memcpy(g_cpu.vendor + 8, &ecx, 4);
    g_cpu.vendor[12] = '\0';

    // Leaf 1: Stepping, Model, Family, Cores & Features
    if (g_cpu.max_leaf >= 1) {
        cpuid(1, &eax, &ebx, &ecx, &edx);
        g_cpu.stepping = eax & 0x0F;
        g_cpu.model    = (eax >> 4) & 0x0F;
        g_cpu.family   = (eax >> 8) & 0x0F;
        if (g_cpu.family == 0x0F) {
            g_cpu.family += (eax >> 20) & 0xFF;
        }
        if (g_cpu.family == 0x06 || g_cpu.family == 0x0F) {
            g_cpu.model += ((eax >> 16) & 0x0F) << 4;
        }

        if (edx & (1U << 0))  g_cpu.features |= CPU_FEAT_FPU;
        if (edx & (1U << 4))  g_cpu.features |= CPU_FEAT_TSC;
        if (edx & (1U << 5))  g_cpu.features |= CPU_FEAT_MSR;
        if (edx & (1U << 6))  g_cpu.features |= CPU_FEAT_PAE;
        if (edx & (1U << 9))  g_cpu.features |= CPU_FEAT_APIC;
        if (edx & (1U << 16)) g_cpu.features |= CPU_FEAT_PAT;
        if (edx & (1U << 23)) g_cpu.features |= CPU_FEAT_MMX;
        if (edx & (1U << 25)) g_cpu.features |= CPU_FEAT_SSE;
        if (edx & (1U << 26)) g_cpu.features |= CPU_FEAT_SSE2;
        if (edx & (1U << 28)) {
            g_cpu.features |= CPU_FEAT_HTT;
            uint32_t lc = (ebx >> 16) & 0xFF;
            if (lc > 1) g_cpu.logical_cores = lc;
        }

        if (ecx & (1U << 0))  g_cpu.features |= CPU_FEAT_SSE3;
        if (ecx & (1U << 9))  g_cpu.features |= CPU_FEAT_SSSE3;
        if (ecx & (1U << 19)) g_cpu.features |= CPU_FEAT_SSE41;
        if (ecx & (1U << 20)) g_cpu.features |= CPU_FEAT_SSE42;
    }

    // Leaf 6: Digital Thermal Sensor (Intel Core 2 / Core i3/i5/i7)
    if (g_cpu.max_leaf >= 6 && strcmp(g_cpu.vendor, "GenuineIntel") == 0) {
        cpuid(6, &eax, &ebx, &ecx, &edx);
        if ((eax & 1U) && (g_cpu.features & CPU_FEAT_MSR)) {
            g_cpu.features |= CPU_FEAT_THERMAL;
            g_cpu.has_temp_sensor = 1;
            g_cpu.tj_max_c = 100; // Padrao seguro para Core 2 / Core i-series
        }
    }

    // Extended Leafs: Brand String (ex: "Intel(R) Core(TM) i5-3320M CPU @ 2.60GHz")
    cpuid(0x80000000, &eax, &ebx, &ecx, &edx);
    g_cpu.max_ext_leaf = eax;
    if (g_cpu.max_ext_leaf >= 0x80000004) {
        uint32_t* bptr = (uint32_t*)g_cpu.brand;
        for (uint32_t leaf = 0x80000002; leaf <= 0x80000004; leaf++) {
            cpuid(leaf, &bptr[0], &bptr[1], &bptr[2], &bptr[3]);
            bptr += 4;
        }
        g_cpu.brand[48] = '\0';
        // Remove espacos iniciais da string de marca
        char* p = g_cpu.brand;
        while (*p == ' ') p++;
        if (p != g_cpu.brand) {
            memmove(g_cpu.brand, p, strlen(p) + 1);
        }
    } else {
        strncpy(g_cpu.brand, g_cpu.vendor, sizeof(g_cpu.brand) - 1);
    }

    enable_fpu_and_sse();
    klog("CPU", g_cpu.brand);
}

void cpu_calibrate_freq(void) {
    if (!(g_cpu.features & CPU_FEAT_TSC)) return;

    // Aguarda inicio de um tick do PIT e mede 5 ticks (50 ms a 100 Hz)
    uint32_t t0 = timer_get_ticks();
    while (timer_get_ticks() == t0) {
        __asm__ volatile ("pause");
    }
    uint32_t start_tick = timer_get_ticks();
    uint64_t tsc_start = cpu_rdtsc();

    while ((timer_get_ticks() - start_tick) < 5) {
        __asm__ volatile ("pause");
    }
    uint64_t tsc_end = cpu_rdtsc();

    uint64_t delta_cycles = tsc_end - tsc_start;
    // 50 ms = 1/20 s -> cycles * 20 / 1_000_000 = cycles / 50_000
    g_cpu.freq_mhz = (uint32_t)(delta_cycles / 50000ULL);
}

const cpu_info_t* cpu_get_info(void) { return &g_cpu; }
int cpu_has_feature(uint32_t feat_bit) { return (g_cpu.features & feat_bit) != 0; }
int cpu_sse_is_enabled(void) { return g_cpu.sse_enabled; }

int cpu_read_temp_celsius(void) {
    if (!g_cpu.has_temp_sensor) return -1;

    uint64_t status = cpu_read_msr(MSR_IA32_THERM_STATUS);
    if (!(status & (1ULL << 31))) {
        return -1; // Leitura invalida
    }
    int digital_readout = (int)((status >> 16) & 0x7F);
    int temp = g_cpu.tj_max_c - digital_readout;
    if (temp < 0 || temp > 125) return -1;
    return temp;
}

void cpu_set_power_profile(cpu_power_profile_t profile) {
    g_power_profile = profile;
}

cpu_power_profile_t cpu_get_power_profile(void) {
    return g_power_profile;
}

const char* cpu_get_power_profile_name(void) {
    switch (g_power_profile) {
        case CPU_POWER_PERFORMANCE: return "PERFORMANCE (Latencia Minima)";
        case CPU_POWER_POWERSAVE:   return "POWERSAVE (HLT Agressivo p/ Notebook)";
        default:                    return "BALANCED (Equilibrado)";
    }
}

void cpu_record_tick(int is_idle) {
    window_total_ticks++;
    if (!is_idle) {
        window_busy_ticks++;
    }
    if (window_total_ticks >= 50) { // Atualiza a cada 500 ms
        last_cpu_usage_pct = (window_busy_ticks * 100) / window_total_ticks;
        window_total_ticks = 0;
        window_busy_ticks = 0;
    }
}

uint32_t cpu_get_usage_percent(void) {
    return last_cpu_usage_pct;
}

void cpu_print_info(void) {
    char buf[32];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("==================== INFORMACOES DA CPU (CPUID) ====================\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Processador:   ");
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(g_cpu.brand);
    vga_putc('\n');

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Fabricante:    "); vga_puts(g_cpu.vendor);
    vga_puts(" | Familia: "); itoa((int)g_cpu.family, buf, 10); vga_puts(buf);
    vga_puts(" Modelo: "); itoa((int)g_cpu.model, buf, 10); vga_puts(buf);
    vga_puts(" Step: "); itoa((int)g_cpu.stepping, buf, 10); vga_puts(buf);
    vga_putc('\n');

    vga_puts(" Nucleos Log.:  "); itoa((int)g_cpu.logical_cores, buf, 10); vga_puts(buf);
    vga_puts(" | Freq. Medida: ");
    if (g_cpu.freq_mhz > 0) {
        itoa((int)g_cpu.freq_mhz, buf, 10); vga_puts(buf); vga_puts(" MHz");
    } else {
        vga_puts("N/A");
    }
    vga_puts(" | Uso Atual: ");
    itoa((int)cpu_get_usage_percent(), buf, 10); vga_puts(buf); vga_puts("%\n");

    int temp = cpu_read_temp_celsius();
    vga_puts(" Temperatura:   ");
    if (temp >= 0) {
        vga_set_color(temp >= 75 ? VGA_COLOR_LIGHT_RED : VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        itoa(temp, buf, 10); vga_puts(buf); vga_puts(" C (Sensor Digital Intel MSR)\n");
    } else {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts("Sensor termico nao exposto (VM/CPU sem DTS)\n");
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Perfil Power:  ");
    vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts(cpu_get_power_profile_name());
    vga_putc('\n');

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Instrucoes:    ");
    if (g_cpu.features & CPU_FEAT_FPU)   vga_puts("FPU ");
    if (g_cpu.features & CPU_FEAT_TSC)   vga_puts("TSC ");
    if (g_cpu.features & CPU_FEAT_MSR)   vga_puts("MSR ");
    if (g_cpu.features & CPU_FEAT_PAE)   vga_puts("PAE ");
    if (g_cpu.features & CPU_FEAT_APIC)  vga_puts("APIC ");
    if (g_cpu.features & CPU_FEAT_PAT)   vga_puts("PAT ");
    if (g_cpu.features & CPU_FEAT_MMX)   vga_puts("MMX ");
    if (g_cpu.features & CPU_FEAT_SSE)   vga_puts("SSE ");
    if (g_cpu.features & CPU_FEAT_SSE2)  vga_puts("SSE2 ");
    if (g_cpu.features & CPU_FEAT_SSE3)  vga_puts("SSE3 ");
    if (g_cpu.features & CPU_FEAT_SSSE3) vga_puts("SSSE3 ");
    if (g_cpu.features & CPU_FEAT_SSE41) vga_puts("SSE4.1 ");
    if (g_cpu.features & CPU_FEAT_SSE42) vga_puts("SSE4.2 ");
    vga_puts("\n SIMD Kernel:   ");
    vga_set_color(g_cpu.sse_enabled ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts(g_cpu.sse_enabled ? "SSE/SSE2 ATIVO (Aceleracao de Video & Memoria)\n" : "Desativado\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("====================================================================\n");
}
