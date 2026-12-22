#include <kernel/kernel.h>
#include <kernel/boot_info.h>
#include <kernel/pmm.h>
#include <kernel/kheap.h>
#include <kernel/vmm.h>
#include <kernel/task.h>
#include <kernel/syscall.h>
#include <kernel/sysconfig.h>
#include <fs/migfs.h>
#include <fs/vfs.h>
#include <installer/setup.h>
#include <gui/gui.h>
#include <drivers/serial.h>
#include <drivers/fb.h>
#include <drivers/vga.h>
#include <drivers/pci.h>
#include <drivers/gpu.h>
#include <arch/i386/cpu.h>
#include <arch/i386/gdt.h>
#include <arch/i386/idt.h>
#include <arch/i386/isr.h>
#include <arch/i386/pic.h>
#include <arch/i386/timer.h>
#include <drivers/keyboard.h>
#include <drivers/mouse.h>
#include <drivers/ata.h>
#include <drivers/ahci.h>
#include <drivers/disk.h>
#include <drivers/e1000.h>
#include <net/net.h>
#include <search/migsearch.h>
#include <drivers/rtc.h>
#include <drivers/sound.h>
#include <shell/shell.h>
#include <libc/stdlib.h>

static const mig_boot_info_t* g_boot_info = NULL;

const mig_boot_info_t* kernel_get_boot_info(void) {
    return g_boot_info;
}

void kernel_main(mig_boot_info_t* boot_info)
{
    g_boot_info = boot_info;

    // 0. Serial Debug, CPUID + SSE/SSE2 e Framebuffer Dinamico (VESA VBE ou BGA)
    serial_init();
    klog("BOOT", "migOS Kernel v0.6 inicializando...");

    cpu_init();
    fb_init(boot_info);
    vga_init();

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("========================================================================\n");
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(" migOS Kernel ");
    vga_puts(MIVOS_VERSION);
    vga_puts(" - Bare-Metal x86 Edition (Hardware Real & QEMU)\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("========================================================================\n");

    // 1. Arquitetura x86: GDT, TSS, IDT, ISRs, Syscalls, PIC, PIT, RTC, Audio, Input
    gdt_init();
    idt_init();
    isr_init();
    syscall_init();
    pic_remap();
    timer_init(100);
    rtc_init();
    sound_init();
    keyboard_init();
    mouse_init();

    // 2. Barramento PCI e Deteccao de GPU (Intel / AMD / NVIDIA / QEMU)
    pci_init();
    gpu_init();

    // 3. Gerenciamento de Memoria: PMM (ate 4 GB via E820), KHeap (4 MB+), VMM + PAT WC
    pmm_init_from_e820(boot_info);
    kheap_init(KHEAP_START_ADDRESS, KHEAP_INITIAL_SIZE);
    vmm_init();

    // 4. Armazenamento Unificado (ATA Multi-Drive + SATA AHCI DMA) & Multitarefa Preemptiva + SSE
    ata_init();
    ahci_init();
    disk_init();
    task_init();

    // 5. Sistema de Arquivos (MIGFS Persistente + VFS), Configuracao (/system.cfg) & migSearch
    migfs_init();
    vfs_init();
    sysconfig_load();
    migsearch_init();

    // Habilita interrupcoes, calibra frequencia real da CPU via RDTSC + PIT e inicializa Rede (e1000 + DHCP)
    __asm__ volatile ("sti");
    cpu_calibrate_freq();
    net_init();
    sysconfig_apply_net_sec();

    // Resumo de Hardware Detectado
    const cpu_info_t*   ci = cpu_get_info();
    const gpu_info_t*   gi = gpu_get_info();
    const fb_info_t*    fi = fb_get_info();
    const net_state_t*  ns = net_get_state();
    const e1000_info_t* ni = e1000_get_info();
    char buf[32];

    vga_set_color(VGA_COLOR_LIGHT_BROWN, VGA_COLOR_BLACK);
    vga_puts("[CPU] "); vga_puts(ci->brand);
    vga_puts(" ("); itoa((int)ci->freq_mhz, buf, 10); vga_puts(buf); vga_puts(" MHz, ");
    itoa((int)ci->logical_cores, buf, 10); vga_puts(buf); vga_puts("T");
    if (ci->sse_enabled) vga_puts(", SSE2");
    vga_puts(")\n");

    vga_puts("[MEM] "); itoa((int)(pmm_get_detected_memory() / (1024 * 1024)), buf, 10); vga_puts(buf);
    vga_puts(" MB RAM (E820), "); itoa((int)(pmm_get_total_memory() / (1024 * 1024)), buf, 10); vga_puts(buf);
    vga_puts(" MB gerenciados | VMM 2-Niveis + PAT WC | KHeap Fast Next-Fit\n");

    vga_puts("[GPU] "); vga_puts(gi->model_name);
    vga_puts(" | "); itoa((int)fi->width, buf, 10); vga_puts(buf);
    vga_putc('x'); itoa((int)fi->height, buf, 10); vga_puts(buf);
    vga_puts("x32 ["); vga_puts(fb_get_aspect_name(fi->width, fi->height));
    vga_puts("] ("); vga_puts(fi->is_vbe ? "VBE" : "BGA");
    if (fi->edid_valid) vga_puts("+EDID");
    if (gi->pat_wc_active) vga_puts("+WC");
    vga_puts(")\n");

    vga_puts("[INP] "); vga_puts(mouse_get_device_name()); vga_puts("\n");

    vga_puts("[NET] ");
    if (ni->detected) {
        vga_puts("eth0: ");
        vga_puts(ni->model_name ? ni->model_name : "NIC PCI");
        if (ns->connected) {
            net_format_ip(ns->ip, buf, sizeof(buf));
            vga_puts(" | IP "); vga_puts(buf);
            vga_puts(" ("); itoa((int)ns->speed_mbps, buf, 10); vga_puts(buf);
            vga_puts(" Mbps) | ");
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("CONECTADO\n");
            vga_set_color(VGA_COLOR_LIGHT_BROWN, VGA_COLOR_BLACK);
        } else {
            vga_puts(" | ");
            vga_puts(ns->status_text ? ns->status_text : "Desconectado");
            vga_putc('\n');
        }
    } else {
        vga_puts("Nenhuma placa de rede PCI detectada\n");
    }

    vga_puts("[STO] ");
    itoa(disk_get_count(), buf, 10); vga_puts(buf);
    vga_puts(" disco(s) IDE/SATA | ");
    if (migfs_is_install_media()) {
        vga_puts("Midia de Instalacao migOS Setup");
    } else {
        vga_puts("Sistema Instalado (");
        vga_puts(sysconfig_get()->username);
        vga_putc('@');
        vga_puts(sysconfig_get()->hostname);
        vga_putc(')');
    }
    vga_puts("\n");

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("------------------------------------------------------------------------\n\n");
    klog("BOOT", "Kernel v0.6 inicializado com sucesso.");

    sound_play_sfx(SFX_STARTUP);

    // Se bootou da Midia de Instalacao (Pendrive/ISO), abre o Assistente migOS Setup!
    if (migfs_is_install_media()) {
        klog("SETUP", "Midia de instalacao detectada - abrindo migOS Setup Wizard...");
        setup_result_t sres = setup_launch_wizard();
        if (sres == SETUP_RESULT_LIVE_GUI) {
            gui_launch_desktop();
        }
    } else if (sysconfig_get()->boot_to_gui) {
        // Sistema instalado configurado para abrir direto no Desktop Grafico!
        gui_launch_desktop();
    }

    shell_init();

    while (1) {
        net_poll();
        shell_update();
        task_set_kernel_idle(1);
        __asm__ volatile ("hlt");
        task_set_kernel_idle(0);
    }
}
