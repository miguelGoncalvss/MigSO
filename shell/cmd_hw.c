#include "shell_internal.h"
#include <kernel/kernel.h>
#include <kernel/pmm.h>
#include <kernel/kheap.h>
#include <kernel/vmm.h>
#include <kernel/task.h>
#include <arch/i386/cpu.h>
#include <arch/i386/timer.h>
#include <drivers/vga.h>
#include <drivers/fb.h>
#include <drivers/pci.h>
#include <drivers/gpu.h>
#include <drivers/ahci.h>
#include <drivers/ata.h>
#include <drivers/disk.h>
#include <drivers/e1000.h>
#include <net/net.h>
#include <net/net_sec.h>
#include <net/http.h>
#include <search/migsearch.h>
#include <gui/gui.h>
#include <fs/migfs.h>
#include <drivers/mouse.h>
#include <drivers/keyboard.h>
#include <installer/setup.h>
#include <kernel/sysconfig.h>
#include <libc/string.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>

void cmd_cpuinfo(const char* args) {
    (void)args;
    cpu_print_info();
}

void cmd_lspci(const char* args) {
    (void)args;
    pci_print_devices();
}

void cmd_gpuinfo(const char* args) {
    (void)args;
    gpu_print_info();
}

void cmd_e820(const char* args) {
    (void)args;
    pmm_print_e820(kernel_get_boot_info());
}

void cmd_ahci(const char* args) {
    (void)args;
    ahci_print_info();
}

void cmd_lsblk(const char* args) {
    (void)args;
    disk_print_all();
}

static void cli_install_progress(int pct, const char* status) {
    char buf[16];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts(" [");
    itoa(pct, buf, 10); vga_puts(buf);
    vga_puts("%] ");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(status ? status : "");
    vga_putc('\n');
}

void cmd_setup(const char* args) {
    while (*args == ' ') args++;

    // Modo CLI rapido: `install <disk_id> [user] [host]` ou modo grafico interativo sem argumentos
    if (*args != '\0' && *args >= '0' && *args <= '9') {
        int disk_id = atoi(args);
        while (*args && *args != ' ') args++;
        while (*args == ' ') args++;

        char user[24] = "miguel";
        char host[24] = "migOS-PC";
        if (*args != '\0') {
            int i = 0;
            while (*args && *args != ' ' && i < 23) user[i++] = *args++;
            user[i] = '\0';
        }
        while (*args == ' ') args++;
        if (*args != '\0') {
            int i = 0;
            while (*args && *args != ' ' && i < 23) host[i++] = *args++;
            host[i] = '\0';
        }

        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Iniciando instalacao do migOS v0.6 no disco selecionado...\n");
        int err = setup_install_to_disk(disk_id, user, host, 0, 0, cli_install_progress);
        if (err == 0) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[OK] migOS instalado com sucesso! Reinicie pelo disco instalado.\n");
        } else {
            char ebuf[16];
            itoa(err, ebuf, 10);
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[ERRO] Falha na instalacao (codigo ");
            vga_puts(ebuf);
            vga_puts(").\n");
        }
        return;
    }

    setup_launch_wizard();
}

void cmd_hwinfo(const char* args) {
    (void)args;
    const cpu_info_t* ci = cpu_get_info();
    const gpu_info_t* gi = gpu_get_info();
    const fb_info_t*  fi = fb_get_info();
    char buf[32];

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("==================== RESUMO DE HARDWARE (HWINFO) ====================\n");

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" CPU:      ");
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(ci->brand);
    vga_puts(" (");
    itoa((int)ci->freq_mhz, buf, 10); vga_puts(buf);
    vga_puts(" MHz, ");
    itoa((int)ci->logical_cores, buf, 10); vga_puts(buf);
    vga_puts(" threads)\n");

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" CPU Uso:  ");
    itoa((int)cpu_get_usage_percent(), buf, 10); vga_puts(buf); vga_puts("% | Temp: ");
    int temp = cpu_read_temp_celsius();
    if (temp >= 0) {
        itoa(temp, buf, 10); vga_puts(buf); vga_puts(" C");
    } else {
        vga_puts("N/A");
    }
    vga_puts(" | Perfil: "); vga_puts(cpu_get_power_profile_name()); vga_putc('\n');

    vga_puts(" RAM:      ");
    itoa((int)(pmm_get_used_memory() / (1024 * 1024)), buf, 10); vga_puts(buf);
    vga_puts(" MB usados / ");
    itoa((int)(pmm_get_total_memory() / (1024 * 1024)), buf, 10); vga_puts(buf);
    vga_puts(" MB totais | Heap: ");
    itoa((int)(kheap_get_used_bytes() / 1024), buf, 10); vga_puts(buf);
    vga_puts(" KB / ");
    itoa((int)(kheap_get_total_bytes() / 1024), buf, 10); vga_puts(buf);
    vga_puts(" KB\n");

    vga_puts(" GPU:      ");
    vga_set_color(VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
    vga_puts(gi->model_name ? gi->model_name : "N/A");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" | ");
    itoa((int)fi->width, buf, 10); vga_puts(buf); vga_putc('x');
    itoa((int)fi->height, buf, 10); vga_puts(buf);
    vga_puts("x32 (");
    vga_puts(fi->is_vbe ? "VBE" : "BGA");
    if (gi->pat_wc_active) vga_puts(" + PAT WC");
    if (ci->sse_enabled)   vga_puts(" + SSE2");
    vga_puts(")\n");

    vga_puts(" PCI Bus:  ");
    itoa(pci_get_device_count(), buf, 10); vga_puts(buf);
    vga_puts(" dispositivos | Storage: ");
    vga_puts(ata_is_available() ? "ATA Multi-Setor " : "");
    if (ahci_is_available()) {
        vga_puts("+ SATA AHCI (");
        itoa(ahci_get_drive_count(), buf, 10); vga_puts(buf);
        vga_puts(" drives)");
    }
    vga_putc('\n');

    vga_puts(" Input:    ");
    vga_puts(mouse_get_device_name());
    vga_putc('\n');

    {
        const e1000_info_t* ni = e1000_get_info();
        const net_state_t*  ns = net_get_state();
        vga_puts(" Rede:     ");
        if (ni->detected) {
            vga_puts(ni->model_name ? ni->model_name : "NIC PCI");
            if (ns->connected) {
                net_format_ip(ns->ip, buf, sizeof(buf));
                vga_puts(" | IP "); vga_puts(buf);
                vga_puts(" (");
                vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
                vga_puts("CONECTADO");
                vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
                vga_puts(")\n");
            } else {
                vga_puts(" (Desconectado)\n");
            }
        } else {
            vga_puts("Nenhuma placa de rede detectada\n");
        }
    }

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("=====================================================================\n");
}

void cmd_power(const char* args) {
    while (*args == ' ') args++;

    if (strcmp(args, "performance") == 0 || strcmp(args, "perf") == 0) {
        cpu_set_power_profile(CPU_POWER_PERFORMANCE);
    } else if (strcmp(args, "powersave") == 0 || strcmp(args, "save") == 0) {
        cpu_set_power_profile(CPU_POWER_POWERSAVE);
    } else if (strcmp(args, "balanced") == 0 || strcmp(args, "bal") == 0) {
        cpu_set_power_profile(CPU_POWER_BALANCED);
    } else if (*args != '\0') {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("Uso: power <balanced|performance|powersave>\n");
        return;
    }

    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts("[CPU Power] Perfil ativo: ");
    vga_puts(cpu_get_power_profile_name());
    vga_putc('\n');
}

void cmd_nice(const char* args) {
    while (*args == ' ') args++;
    if (*args == '\0') {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("Uso: nice <pid> <prioridade 1..5>\n");
        return;
    }

    uint32_t pid = (uint32_t)atoi(args);
    while (*args && *args != ' ') args++;
    while (*args == ' ') args++;
    uint32_t prio = (uint32_t)atoi(args);

    if (prio < 1 || prio > 5) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("Prioridade invalida. Use valor de 1 (baixa) a 5 (alta).\n");
        return;
    }

    if (task_set_priority(pid, prio) == 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("[OK] Prioridade do processo atualizada com sucesso.\n");
    } else {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("[ERRO] Processo PID nao encontrado.\n");
    }
}

static void draw_bar_text(int pct, int width) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int filled = (pct * width) / 100;
    vga_putc('[');
    for (int i = 0; i < width; i++) {
        vga_putc(i < filled ? '#' : '.');
    }
    vga_putc(']');
}

// Monitor de Sistema Interativo em Tempo Real (CLI `top`)
void cmd_top(const char* args) {
    (void)args;
    vga_set_mouse_visible(0);
    keyboard_flush();

    int running = 1;
    char buf[32];

    while (running) {
        vga_clear();

        const cpu_info_t* ci = cpu_get_info();
        const gpu_info_t* gi = gpu_get_info();
        const fb_info_t*  fi = fb_get_info();

        uint32_t cpu_pct = cpu_get_usage_percent();
        size_t ram_total_kb = pmm_get_total_memory() / 1024;
        size_t ram_used_kb  = pmm_get_used_memory() / 1024;
        int ram_pct = ram_total_kb ? (int)((ram_used_kb * 100) / ram_total_kb) : 0;

        size_t heap_total_kb = kheap_get_total_bytes() / 1024;
        size_t heap_used_kb  = kheap_get_used_bytes() / 1024;
        int heap_pct = heap_total_kb ? (int)((heap_used_kb * 100) / heap_total_kb) : 0;

        vga_set_color(VGA_COLOR_BLACK, VGA_COLOR_LIGHT_CYAN);
        vga_puts(" migOS LIVE SYSTEM MONITOR (top) | [Q / ESC] Sair | Atualiza a cada 500ms ");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts("\n\n");

        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(" CPU:   ");
        draw_bar_text((int)cpu_pct, 24);
        vga_puts(" "); itoa((int)cpu_pct, buf, 10); vga_puts(buf); vga_puts("%  | ");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts(ci->brand);
        vga_puts(" ("); itoa((int)ci->freq_mhz, buf, 10); vga_puts(buf); vga_puts(" MHz");
        int temp = cpu_read_temp_celsius();
        if (temp >= 0) {
            vga_puts(", "); itoa(temp, buf, 10); vga_puts(buf); vga_puts("C");
        }
        vga_puts(")\n");

        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(" RAM:   ");
        draw_bar_text(ram_pct, 24);
        vga_puts(" "); itoa(ram_pct, buf, 10); vga_puts(buf); vga_puts("%  | ");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        itoa((int)(ram_used_kb / 1024), buf, 10); vga_puts(buf); vga_puts(" MB / ");
        itoa((int)(ram_total_kb / 1024), buf, 10); vga_puts(buf); vga_puts(" MB (PMM 4KB)\n");

        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts(" KHEAP: ");
        draw_bar_text(heap_pct, 24);
        vga_puts(" "); itoa(heap_pct, buf, 10); vga_puts(buf); vga_puts("%  | ");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        itoa((int)heap_used_kb, buf, 10); vga_puts(buf); vga_puts(" KB / ");
        itoa((int)heap_total_kb, buf, 10); vga_puts(buf); vga_puts(" KB (");
        itoa((int)kheap_get_alloc_count(), buf, 10); vga_puts(buf); vga_puts(" allocs)\n");

        vga_set_color(VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
        vga_puts(" GPU:   ");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts(gi->model_name ? gi->model_name : "N/A");
        vga_puts(" | "); itoa((int)fi->width, buf, 10); vga_puts(buf);
        vga_putc('x'); itoa((int)fi->height, buf, 10); vga_puts(buf);
        vga_puts(gi->pat_wc_active ? " [PAT WC]" : " [UC]");
        vga_puts(ci->sse_enabled ? " [SSE2]" : "");
        vga_puts(" | Uptime: ");
        itoa((int)get_uptime(), buf, 10); vga_puts(buf); vga_puts("s\n\n");

        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts(" PID   NOME             ESTADO     PRIO  CPU%  RAM(KB)  RING   TICKS\n");
        vga_puts("------------------------------------------------------------------------\n");

        for (int i = 0; i < MAX_TASKS; i++) {
            const task_t* t = task_get_slot(i);
            if (!t || t->state == TASK_UNUSED) continue;

            vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
            vga_putc(' ');
            itoa((int)t->pid, buf, 10); vga_puts(buf);
            for (int s = (int)strlen(buf); s < 5; s++) vga_putc(' ');

            vga_puts(t->name);
            for (int s = (int)strlen(t->name); s < 17; s++) vga_putc(' ');

            const char* st_str = "RUN";
            if (t->state == TASK_READY) st_str = "READY";
            else if (t->state == TASK_SLEEPING) st_str = "SLEEP";
            else if (t->state == TASK_ZOMBIE) st_str = "ZOMBIE";
            vga_puts(st_str);
            for (int s = (int)strlen(st_str); s < 11; s++) vga_putc(' ');

            itoa((int)t->priority, buf, 10); vga_puts(buf); vga_puts("     ");
            itoa((int)t->cpu_pct, buf, 10); vga_puts(buf); vga_putc('%');
            for (int s = (int)strlen(buf) + 1; s < 6; s++) vga_putc(' ');

            itoa((int)(t->mem_pages * 4), buf, 10); vga_puts(buf);
            for (int s = (int)strlen(buf); s < 9; s++) vga_putc(' ');

            vga_puts(t->is_user ? "Ring 3 " : "Ring 0 ");
            itoa((int)t->total_ticks, buf, 10); vga_puts(buf);
            vga_putc('\n');
        }

        // Espera 500ms checando tecla Q/ESC a cada 25ms
        for (int step = 0; step < 20; step++) {
            key_event_t ev;
            while (keyboard_poll_event(&ev)) {
                if (ev.pressed && (ev.key == 'q' || ev.key == 'Q' || ev.key == KEY_ESCAPE)) {
                    running = 0;
                    break;
                }
            }
            if (!running) break;
            sleep(25);
        }
    }

    vga_clear();
}

void cmd_mouse(const char* args) {
    while (*args == ' ') args++;

    if (strncmp(args, "tap", 3) == 0) {
        const char* p = args + 3;
        while (*p == ' ') p++;
        if (strcmp(p, "on") == 0 || strcmp(p, "1") == 0) {
            mouse_set_tap_to_click(1);
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[OK] TouchPad Tap-to-Click ATIVADO.\n");
        } else if (strcmp(p, "off") == 0 || strcmp(p, "0") == 0) {
            mouse_set_tap_to_click(0);
            vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
            vga_puts("[OK] TouchPad Tap-to-Click DESATIVADO.\n");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
            vga_puts("Uso: mouse tap <on|off>\n");
        }
        return;
    }

    if (strncmp(args, "sens", 4) == 0) {
        const char* p = args + 4;
        while (*p == ' ') p++;
        int s = atoi(p);
        if (s >= 1 && s <= 5) {
            mouse_set_sensitivity(s);
            char buf[8];
            itoa(s, buf, 10);
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[OK] Sensibilidade do Mouse/TouchPad ajustada para ");
            vga_puts(buf);
            vga_puts("/5.\n");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
            vga_puts("Uso: mouse sens <1-5>\n");
        }
        return;
    }

    if (strncmp(args, "cursor", 6) == 0) {
        const char* p = args + 6;
        while (*p == ' ') p++;
        if (strcmp(p, "on") == 0 || strcmp(p, "1") == 0) {
            shell_set_mouse_cursor_enabled(1);
            vga_set_mouse_visible(1);
            mouse_state_t st = mouse_get_state_val();
            vga_update_mouse_cursor(st.x, st.y);
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[OK] Cursor de Mouse/TouchPad no Shell ATIVADO.\n");
        } else if (strcmp(p, "off") == 0 || strcmp(p, "0") == 0) {
            shell_set_mouse_cursor_enabled(0);
            vga_set_mouse_visible(0);
            vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
            vga_puts("[OK] Cursor de Mouse/TouchPad no Shell DESATIVADO.\n");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
            vga_puts("Uso: mouse cursor <on|off>\n");
        }
        return;
    }

    mouse_state_t st = mouse_get_state_val();
    char buf[32];

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("============ DISPOSITIVO APONTADOR (MOUSE / TOUCHPAD) ============\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Dispositivo Detectado: ");
    vga_set_color(mouse_is_touchpad() ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts(mouse_get_device_name());
    vga_putc('\n');

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Pad de Notebook:       ");
    if (mouse_is_touchpad()) {
        uint8_t maj = 0, min = 0, mod = 0;
        uint32_t caps = 0;
        mouse_get_touchpad_info(&maj, &min, &mod, &caps);
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("SIM (Firmware v");
        itoa((int)maj, buf, 10); vga_puts(buf);
        vga_putc('.');
        itoa((int)min, buf, 10); vga_puts(buf);
        vga_puts(", Caps: 0x");
        itoa((int)caps, buf, 16); vga_puts(buf);
        vga_puts(")\n");
    } else {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts("NAO (Usando protocolo PS/2 padrao)\n");
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Scroll (Wheel/Borda):  ");
    vga_puts(mouse_has_wheel() ? "Suportado\n" : "Indisponivel\n");
    vga_puts(" Tap-to-Click (Pad):    ");
    vga_puts(mouse_get_tap_to_click() ? "ATIVADO\n" : "DESATIVADO\n");
    vga_puts(" Sensibilidade:         ");
    itoa(mouse_get_sensitivity(), buf, 10); vga_puts(buf); vga_puts(" / 5\n");
    vga_puts(" Cursor no Shell:       ");
    vga_puts(shell_is_mouse_cursor_enabled() ? "VISIVEL\n" : "OCULTO\n");
    vga_puts(" Posicao Atual:         X=");
    itoa(st.x, buf, 10); vga_puts(buf);
    vga_puts(" Y=");
    itoa(st.y, buf, 10); vga_puts(buf);
    vga_puts(" (Celula Col=");
    itoa(st.x / 8, buf, 10); vga_puts(buf);
    vga_puts(", Lin=");
    itoa(st.y / 16, buf, 10); vga_puts(buf);
    vga_puts(")\n");
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(" Comandos: mouse tap <on|off> | mouse sens <1-5> | mouse cursor <on|off>\n");
    vga_puts(" Dica Shell: Clique na linha p/ mover cursor | Dir/Duplo clique cola palavra\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("==================================================================\n");
}

void cmd_display(const char* args) {
    while (*args == ' ') args++;
    char buf[32];

    if (strncmp(args, "auto", 4) == 0) {
        if (fb_auto_fit_monitor() == 0) {
            const fb_info_t* fi = fb_get_info();
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[DISPLAY] Adaptado automaticamente ao monitor (EDID): ");
            itoa((int)fi->width, buf, 10); vga_puts(buf); vga_putc('x');
            itoa((int)fi->height, buf, 10); vga_puts(buf);
            vga_puts(" ["); vga_puts(fb_get_aspect_name(fi->width, fi->height)); vga_puts("]\n");
        } else {
            vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
            vga_puts("[DISPLAY] Ajuste automatico requer EDID + adaptador BGA dinamico.\n");
        }
        return;
    }

    if (strncmp(args, "scale", 5) == 0) {
        const char* p = args + 5;
        while (*p == ' ') p++;
        int sc = atoi(p);
        if (sc == 1 || sc == 2) {
            vga_set_font_scale(sc);
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[DISPLAY] Escala da fonte do terminal ajustada para ");
            itoa(vga_get_font_scale(), buf, 10); vga_puts(buf);
            vga_puts("x (");
            itoa(vga_get_width(), buf, 10); vga_puts(buf); vga_putc('x');
            itoa(vga_get_height(), buf, 10); vga_puts(buf);
            vga_puts(" caracteres).\n");
        } else {
            vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
            vga_puts("Uso: display scale <1|2>  (1=8x16 nativo, 2=16x32 grande para 27\"/2K)\n");
        }
        return;
    }

    if (strcmp(args, "save") == 0) {
        const fb_info_t* fi = fb_get_info();
        sysconfig_t* cfg = sysconfig_get_mut();
        if (fi->edid_valid && fi->width == fi->edid_width && fi->height == fi->edid_height) {
            cfg->display_width = 0;
            cfg->display_height = 0;
        } else {
            cfg->display_width = (int)fi->width;
            cfg->display_height = (int)fi->height;
        }
        cfg->font_scale = vga_get_font_scale();
        if (sysconfig_save() == 0) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[OK] Preferencia de display salva em /system.cfg!\n");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[ERRO] Nao foi possivel salvar /system.cfg.\n");
        }
        return;
    }

    if (*args != '\0') {
        const char* xptr = strchr(args, 'x');
        if (!xptr) xptr = strchr(args, 'X');
        if (xptr) {
            int w = atoi(args);
            int h = atoi(xptr + 1);
            if (w >= 640 && w <= 2560 && h >= 480 && h <= 1600) {
                int r = fb_set_mode((uint32_t)w, (uint32_t)h);
                if (r == 0) {
                    const fb_info_t* fi = fb_get_info();
                    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
                    vga_puts("[DISPLAY] Resolucao alterada para ");
                    itoa((int)fi->width, buf, 10); vga_puts(buf); vga_putc('x');
                    itoa((int)fi->height, buf, 10); vga_puts(buf);
                    vga_puts("x32 ["); vga_puts(fb_get_aspect_name(fi->width, fi->height));
                    vga_puts("] | Terminal: ");
                    itoa(vga_get_width(), buf, 10); vga_puts(buf); vga_putc('x');
                    itoa(vga_get_height(), buf, 10); vga_puts(buf);
                    vga_puts(" chars.\n");
                } else {
                    vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
                    vga_puts("[ERRO] Troca dinamica disponivel apenas em modo BGA/QEMU (hardware real usa EDID no boot).\n");
                }
                return;
            }
        }
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Uso: display [auto | <LxA> | scale <1|2> | save]\n");
        vga_puts("Ex.: display 1920x1080 | display 1600x900 | display 1280x720 | display scale 2\n");
        return;
    }

    const fb_info_t* fi = fb_get_info();
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("=============== ADAPTADOR DE MONITOR & RESOLUCAO ===============\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Resolucao Ativa:    ");
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    itoa((int)fi->width, buf, 10); vga_puts(buf); vga_putc('x');
    itoa((int)fi->height, buf, 10); vga_puts(buf);
    vga_puts(" @ 32-bit ["); vga_puts(fb_get_aspect_name(fi->width, fi->height)); vga_puts("]\n");

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Monitor EDID:       ");
    if (fi->edid_valid) {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        itoa((int)fi->edid_width, buf, 10); vga_puts(buf); vga_putc('x');
        itoa((int)fi->edid_height, buf, 10); vga_puts(buf);
        vga_puts(" nativo ["); vga_puts(fb_get_aspect_name(fi->edid_width, fi->edid_height)); vga_puts("]\n");
    } else {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Nao detectado\n");
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Grade do Terminal:  ");
    itoa(vga_get_width(), buf, 10); vga_puts(buf); vga_puts(" colunas x ");
    itoa(vga_get_height(), buf, 10); vga_puts(buf); vga_puts(" linhas (Fonte ");
    itoa(vga_get_font_scale(), buf, 10); vga_puts(buf); vga_puts("x)\n");

    vga_puts(" Backend de Video:   ");
    vga_puts(fi->backend ? fi->backend : "N/A");
    vga_puts(fi->can_resize ? " (Troca Dinamica OK)\n" : " (Fixo no Boot VBE)\n");

    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(" Comandos:\n");
    vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_puts("   display auto           - Ajusta 1:1 para resolucao nativa EDID\n");
    vga_puts("   display 1920x1080      - Muda resolucao (ex: 1920x1080, 1600x900, 1280x720)\n");
    vga_puts("   display scale <1|2>    - Fonte 1x (8x16) ou 2x (16x32 grande p/ 27\")\n");
    vga_puts("   display save           - Salva configuracao em /system.cfg\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================================================================\n");
}

void cmd_ifconfig(const char* args) {
    (void)args;
    net_print_ifconfig();
}

void cmd_arp(const char* args) {
    (void)args;
    net_print_arp();
}

void cmd_dhcp(const char* args) {
    (void)args;
    net_dhcp_connect(1);
}

void cmd_net(const char* args) {
    while (*args == ' ') args++;

    if (*args == '\0' || strcmp(args, "status") == 0 || strcmp(args, "info") == 0) {
        net_print_ifconfig();
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(" Comandos: net connect | net down | dhcp | ping <ip|host> | nslookup <dom> | arp\n");
        return;
    }

    if (strcmp(args, "connect") == 0 || strcmp(args, "up") == 0 || strcmp(args, "dhcp") == 0) {
        net_dhcp_connect(1);
        return;
    }

    if (strcmp(args, "down") == 0 || strcmp(args, "disconnect") == 0 || strcmp(args, "off") == 0) {
        net_disconnect();
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("[NET] Interface eth0 desconectada (DOWN).\n");
        return;
    }

    if (strcmp(args, "arp") == 0) {
        net_print_arp();
        return;
    }

    vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts("Uso: net [status | connect | up | down | dhcp | arp]\n");
}

void cmd_ping(const char* args) {
    while (*args == ' ') args++;
    const net_state_t* ns = net_get_state();

    if (!ns->connected) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("[PING] Interface eth0 desconectada! Rode 'dhcp' ou 'net connect' primeiro.\n");
        return;
    }

    char host[64];
    int count = 4;

    if (*args == '\0') {
        // Sem argumentos: faz ping no Gateway padrao (ex: 10.0.2.2)
        net_format_ip(ns->gateway, host, sizeof(host));
    } else {
        int i = 0;
        while (*args && *args != ' ' && i < 63) host[i++] = *args++;
        host[i] = '\0';
        while (*args == ' ') args++;
        if (*args >= '1' && *args <= '9') {
            count = atoi(args);
            if (count < 1) count = 1;
            if (count > 10) count = 10;
        }
    }

    uint32_t target_ip = 0;
    if (!net_parse_ip(host, &target_ip)) {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("Resolvendo DNS para '"); vga_puts(host); vga_puts("'...\n");
        if (net_dns_resolve(host, &target_ip, 2500) != 0) {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[PING] Falha ao resolver hostname via DNS.\n");
            return;
        }
    }

    char ipbuf[24], num[16];
    net_format_ip(target_ip, ipbuf, sizeof(ipbuf));

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts("PING "); vga_puts(host);
    vga_puts(" ("); vga_puts(ipbuf); vga_puts("): 32 bytes de dados ICMP\n");

    int received = 0;
    for (int seq = 1; seq <= count; seq++) {
        uint32_t rtt = 0;
        uint8_t ttl = 0;
        int r = net_ping(target_ip, (uint16_t)seq, 1500, &rtt, &ttl);
        if (r == 0) {
            received++;
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("64 bytes de "); vga_puts(ipbuf);
            vga_puts(": icmp_seq="); itoa(seq, num, 10); vga_puts(num);
            vga_puts(" ttl="); itoa((int)ttl, num, 10); vga_puts(num);
            vga_puts(" tempo=");
            if (rtt == 0) {
                vga_puts("<10 ms\n");
            } else {
                itoa((int)rtt, num, 10); vga_puts(num); vga_puts(" ms\n");
            }
        } else {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("Tempo esgotado para icmp_seq=");
            itoa(seq, num, 10); vga_puts(num);
            vga_puts(r == -2 ? " (Falha ARP)\n" : " (Timeout)\n");
        }

        // Pequena pausa real via PIT (300ms) entre pacotes
        if (seq < count) {
            unsigned int wait_until = timer_get_ticks() + 30;
            while ((int)(timer_get_ticks() - wait_until) < 0) {
                net_poll();
                __asm__ volatile ("hlt");
            }
        }
    }

    int loss = ((count - received) * 100) / count;
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("--- "); vga_puts(host); vga_puts(" estatisticas de ping ---\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    itoa(count, num, 10); vga_puts(num); vga_puts(" pacotes transmitidos, ");
    itoa(received, num, 10); vga_puts(num); vga_puts(" recebidos, ");
    itoa(loss, num, 10); vga_puts(num); vga_puts("% de perda\n");
}

void cmd_nslookup(const char* args) {
    while (*args == ' ') args++;
    if (*args == '\0') {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Uso: nslookup <dominio>   (ex: nslookup google.com)\n");
        return;
    }

    const net_state_t* ns = net_get_state();
    if (!ns->connected) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("[DNS] Interface eth0 desconectada!\n");
        return;
    }

    char dns_ip[24], res_ip[24];
    net_format_ip(ns->dns, dns_ip, sizeof(dns_ip));
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("Servidor DNS:  "); vga_puts(dns_ip); vga_putc('\n');

    uint32_t resolved = 0;
    if (net_dns_resolve(args, &resolved, 3000) == 0) {
        net_format_ip(resolved, res_ip, sizeof(res_ip));
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts("Nome:          "); vga_puts(args); vga_putc('\n');
        vga_puts("Endereco IPv4: ");
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(res_ip); vga_putc('\n');
    } else {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("[DNS] Nao foi possivel resolver '"); vga_puts(args); vga_puts("' (sem resposta/internet).\n");
    }
}

void cmd_fw(const char* args) {
    while (*args == ' ') args++;
    if (*args == '\0' || strcmp(args, "status") == 0 || strcmp(args, "list") == 0) {
        fw_print_status();
        return;
    }
    if (strcmp(args, "log") == 0 || strcmp(args, "logs") == 0) {
        fw_print_logs();
        return;
    }
    if (strcmp(args, "clear") == 0) {
        fw_clear_rules();
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("[migFW] Todas as regras customizadas foram limpas.\n");
        return;
    }
    if (strcmp(args, "save") == 0) {
        sysconfig_t* cfg = sysconfig_get_mut();
        cfg->fw_mode = fw_get_mode();
        if (sysconfig_save() == 0) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[migFW] Modo do firewall salvo em /system.cfg!\n");
        }
        return;
    }
    if (strncmp(args, "mode ", 5) == 0) {
        const char* m = args + 5;
        while (*m == ' ') m++;
        if (strcmp(m, "off") == 0) fw_set_mode(FW_MODE_OFF);
        else if (strcmp(m, "strict") == 0 || strcmp(m, "stealth") == 0) fw_set_mode(FW_MODE_STRICT);
        else if (strcmp(m, "balanced") == 0 || strcmp(m, "on") == 0) fw_set_mode(FW_MODE_BALANCED);
        else {
            vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
            vga_puts("Uso: fw mode <off|balanced|strict>\n");
            return;
        }
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("[migFW] Modo do firewall alterado para: ");
        vga_puts(fw_get_mode_name(fw_get_mode())); vga_putc('\n');
        return;
    }
    if (strncmp(args, "add ", 4) == 0) {
        // fw add <drop|allow> <in|out|both> <icmp|udp|arp|tcp|any> [ip]
        char t_act[12] = {0}, t_dir[12] = {0}, t_pro[12] = {0}, t_ip[24] = {0};
        const char* p = args + 4;
        int idx = 0;
        while (*p == ' ') p++;
        while (*p && *p != ' ' && idx < 11) t_act[idx++] = *p++;
        idx = 0; while (*p == ' ') p++;
        while (*p && *p != ' ' && idx < 11) t_dir[idx++] = *p++;
        idx = 0; while (*p == ' ') p++;
        while (*p && *p != ' ' && idx < 11) t_pro[idx++] = *p++;
        idx = 0; while (*p == ' ') p++;
        while (*p && *p != ' ' && idx < 23) t_ip[idx++] = *p++;

        uint8_t act = (strcmp(t_act, "allow") == 0) ? FW_ACTION_ALLOW : FW_ACTION_DROP;
        uint8_t dir = (strcmp(t_dir, "out") == 0) ? FW_DIR_OUT : ((strcmp(t_dir, "both") == 0) ? FW_DIR_BOTH : FW_DIR_IN);
        uint8_t pro = FW_PROTO_ANY;
        if (strcmp(t_pro, "icmp") == 0) pro = FW_PROTO_ICMP;
        else if (strcmp(t_pro, "udp") == 0) pro = FW_PROTO_UDP;
        else if (strcmp(t_pro, "arp") == 0) pro = FW_PROTO_ARP;
        else if (strcmp(t_pro, "tcp") == 0) pro = FW_PROTO_TCP;

        uint32_t ip = 0;
        if (t_ip[0] != '\0') net_parse_ip(t_ip, &ip);

        if (fw_add_rule(act, dir, pro, ip, 0) >= 0) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[migFW] Regra adicionada com sucesso! Use 'fw' para listar.\n");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[migFW] Tabela de regras cheia (max 16).\n");
        }
        return;
    }

    vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts("Uso: fw [status | mode off|balanced|strict | add drop|allow in|out icmp|udp|arp|any [ip] | log | clear | save]\n");
}

void cmd_privacy(const char* args) {
    while (*args == ' ') args++;
    if (*args == '\0' || strcmp(args, "status") == 0) {
        privacy_print_status();
        return;
    }
    if (strcmp(args, "mac random") == 0 || strcmp(args, "mac spoof") == 0 || strcmp(args, "spoof") == 0) {
        if (privacy_randomize_mac(1) == 0) {
            char mbuf[24], ipbuf[24];
            net_format_mac(net_get_state()->mac, mbuf, sizeof(mbuf));
            net_format_ip(net_get_state()->ip, ipbuf, sizeof(ipbuf));
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[migShield] Novo MAC mascarado em hardware: "); vga_puts(mbuf);
            vga_puts(" | IP: "); vga_puts(ipbuf); vga_putc('\n');
        } else {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[migShield] Falha ao randomizar MAC (driver e1000 inativo).\n");
        }
        return;
    }
    if (strcmp(args, "mac restore") == 0) {
        if (privacy_restore_mac(1) == 0) {
            char mbuf[24];
            net_format_mac(net_get_state()->mac, mbuf, sizeof(mbuf));
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[migShield] MAC de fabrica restaurado: "); vga_puts(mbuf); vga_putc('\n');
        }
        return;
    }
    if (strncmp(args, "stealth ", 8) == 0) {
        int en = (strcmp(args + 8, "on") == 0 || strcmp(args + 8, "1") == 0);
        privacy_set_stealth(en);
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(en ? "[migShield] Modo Stealth ATIVADO (Anti-Ping + IP ID aleatorio).\n"
                    : "[migShield] Modo Stealth DESATIVADO.\n");
        return;
    }
    if (strncmp(args, "cloak ", 6) == 0) {
        int en = (strcmp(args + 6, "on") == 0 || strcmp(args + 6, "1") == 0);
        privacy_set_cloak_hostname(en);
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(en ? "[migShield] Hostname Cloaking ATIVADO (DHCP anonimo sem Option 12).\n"
                    : "[migShield] Hostname Cloaking DESATIVADO.\n");
        return;
    }
    if (strncmp(args, "dns ", 4) == 0) {
        const char* d = args + 4;
        if (strcmp(d, "1.1.1.1") == 0 || strcmp(d, "cloudflare") == 0) privacy_set_dns_preset(DNS_PRESET_CLOUDFLARE);
        else if (strcmp(d, "9.9.9.9") == 0 || strcmp(d, "quad9") == 0) privacy_set_dns_preset(DNS_PRESET_QUAD9);
        else privacy_set_dns_preset(DNS_PRESET_AUTO);
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("[migShield] Preset DNS atualizado! Use 'privacy' para conferir.\n");
        return;
    }
    if (strcmp(args, "panic") == 0) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("[migShield] Ativando MODO PANICO: limpando rastros, mascarando MAC, Stealth + Strict FW...\n");
        privacy_panic_mask();
        privacy_print_status();
        return;
    }
    if (strcmp(args, "save") == 0) {
        const privacy_state_t* ps = privacy_get_state();
        sysconfig_t* cfg = sysconfig_get_mut();
        cfg->fw_mode         = fw_get_mode();
        cfg->privacy_stealth = ps->stealth_mode;
        cfg->privacy_cloak   = ps->cloak_hostname;
        cfg->dns_preset      = ps->dns_preset;
        if (sysconfig_save() == 0) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[migShield] Configuracoes de seguranca e privacidade salvas em /system.cfg!\n");
        }
        return;
    }
    privacy_print_status();
}

void cmd_shark(const char* args) {
    while (*args == ' ') args++;
    net_poll();

    if (*args == '\0' || strcmp(args, "all") == 0) { shark_print_list(SHARK_FILTER_ALL); return; }
    if (strcmp(args, "arp") == 0)  { shark_print_list(SHARK_FILTER_ARP);  return; }
    if (strcmp(args, "icmp") == 0) { shark_print_list(SHARK_FILTER_ICMP); return; }
    if (strcmp(args, "udp") == 0)  { shark_print_list(SHARK_FILTER_UDP);  return; }
    if (strcmp(args, "dhcp") == 0) { shark_print_list(SHARK_FILTER_DHCP); return; }
    if (strcmp(args, "dns") == 0)  { shark_print_list(SHARK_FILTER_DNS);  return; }
    if (strcmp(args, "tcp") == 0)  { shark_print_list(SHARK_FILTER_TCP);  return; }
    if (strcmp(args, "http") == 0 || strcmp(args, "tls") == 0 || strcmp(args, "https") == 0) {
        shark_print_list(SHARK_FILTER_HTTP); return;
    }
    if (strcmp(args, "drop") == 0) { shark_print_list(SHARK_FILTER_DROP); return; }
    if (strcmp(args, "clear") == 0) {
        shark_clear();
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("[migShark] Buffer de captura limpo.\n");
        return;
    }
    if (strncmp(args, "inspect ", 8) == 0) {
        int id = atoi(args + 8);
        shark_print_detail((uint32_t)id);
        return;
    }
    if (args[0] >= '0' && args[0] <= '9') {
        shark_print_detail((uint32_t)atoi(args));
        return;
    }
    shark_print_list(SHARK_FILTER_ALL);
}

void cmd_curl(const char* args) {
    while (*args == ' ') args++;
    if (*args == '\0') {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Uso: curl <url> [arquivo_destino]  |  wget <url> [arquivo]\n");
        vga_puts("Ex.: curl http://info.cern.ch\n");
        vga_puts("     curl https://example.com\n");
        vga_puts("     wget https://example.com pagina.html\n");
        return;
    }

    char url[HTTP_MAX_URL];
    char outfile[64] = "";
    size_t ulen = 0;
    while (*args && *args != ' ' && ulen + 1 < sizeof(url)) url[ulen++] = *args++;
    url[ulen] = '\0';
    while (*args == ' ') args++;
    if (*args) {
        strncpy(outfile, args, sizeof(outfile) - 1);
        outfile[sizeof(outfile) - 1] = '\0';
    }

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("[HTTP/TLS] Conectando a "); vga_puts(url); vga_puts("...\n");

    http_response_t resp;
    int rc = http_get(url, &resp, NULL);
    if (rc != 0 || !resp.ok) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("[ERRO] "); vga_puts(resp.error_msg[0] ? resp.error_msg : "Falha na requisicao");
        vga_putc('\n');
        http_response_free(&resp);
        return;
    }

    char num[16];
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts("[OK] HTTP "); itoa(resp.status_code, num, 10); vga_puts(num);
    vga_puts(" | "); itoa((int)resp.body_len, num, 10); vga_puts(num); vga_puts(" bytes | ");
    itoa((int)resp.elapsed_ms, num, 10); vga_puts(num); vga_puts(" ms\n");

    if (resp.is_https) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(" [TLS 1.2 BARE-METAL] Cifra: "); vga_puts(resp.tls_cipher);
        if (resp.cert_cn[0]) { vga_puts(" | Cert CN: "); vga_puts(resp.cert_cn); }
        if (resp.cert_issuer[0]) { vga_puts(" | Emissor: "); vga_puts(resp.cert_issuer); }
        vga_putc('\n');
    }

    if (outfile[0]) {
        char full[64];
        shell_resolve_path(outfile, full, sizeof(full));
        int ret = migfs_create(full, (const char*)resp.body, resp.body_len, 0);
        if (ret == 0) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[SAVED] Gravado em "); vga_puts(full); vga_putc('\n');
        } else {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts((ret == MIGFS_ERR_NOSPACE) ? "[ERRO] Disco cheio: arquivo nao gravado.\n"
                                                : "[ERRO] Falha ao gravar arquivo no MIGFS.\n");
        }
    } else {
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        size_t show = (resp.body_len > 1400) ? 1400 : resp.body_len;
        for (size_t i = 0; i < show; i++) {
            unsigned char ch = resp.body[i];
            if (ch == '\r') continue;
            if (ch == '\n' || ch == '\t' || (ch >= 32 && ch <= 126)) vga_putc((char)ch);
        }
        if (resp.body_len > show) {
            vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
            vga_puts("\n... (truncado; use 'wget <url> arquivo.html' para salvar completo)\n");
        } else {
            vga_putc('\n');
        }
    }

    http_response_free(&resp);
}

void cmd_browser(const char* args) {
    while (*args == ' ') args++;
    gui_launch_browser(*args ? args : "about:home");
}

static void cli_fmt_q10(uint32_t v_q10, char* out, size_t out_sz) {
    uint32_t ip = v_q10 / 1024U;
    uint32_t fp = ((v_q10 % 1024U) * 100U) / 1024U;
    snprintf(out, out_sz, "%u.%u%u", (unsigned int)ip, (unsigned int)(fp / 10U), (unsigned int)(fp % 10U));
}

static void cli_crawl_progress_cb(int done, int max_pages, const char* url,
                                  int status, int tokens, const char* note) {
    char line[256];
    if (status > 0 && tokens > 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        snprintf(line, sizeof(line), "  [%d/%d] HTTP %d (%d tokens) %s [%s]\n",
                 done, max_pages, status, tokens, url ? url : "", note ? note : "");
    } else {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        snprintf(line, sizeof(line), "  [%d/%d] IGNORADO (%s): %s\n",
                 done, max_pages, note ? note : "skip", url ? url : "");
    }
    vga_puts(line);
}

void cmd_search(const char* args) {
    while (*args == ' ') args++;
    if (*args == '\0') {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Uso: search <consulta>  |  Exemplos:\n");
        vga_puts("  search migos                  - Busca BM25 no indice local + Web\n");
        vga_puts("  search type:local sistema     - Filtra apenas arquivos do MIGFS\n");
        vga_puts("  search site:cern.ch web       - Filtra por dominio/URL\n");
        vga_puts("  search =(1024*480)/512        - Instant Answer (calculadora)\n");
        vga_puts("  search 0xFF                   - Conversor Dec/Hex/Bin\n");
        vga_puts("  search cmd crawl              - Referencia rapida de comandos\n");
        return;
    }

    msearch_query_out_t* qout = (msearch_query_out_t*)kmalloc(sizeof(msearch_query_out_t));
    if (!qout) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("[migSearch] Erro: sem memoria no KHeap.\n");
        return;
    }

    migsearch_query(args, qout);

    char line[256];
    if (qout->instant.has_answer) {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        snprintf(line, sizeof(line), "[%s] %s\n", qout->instant.kind, qout->instant.title);
        vga_puts(line);
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        snprintf(line, sizeof(line), "  => %s\n\n", qout->instant.answer);
        vga_puts(line);
    }

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    snprintf(line, sizeof(line), "[migSearch] %d resultado(s) em %u ms (BM25 Q10 + PageRank)\n",
             qout->total_matches, (unsigned int)qout->elapsed_ms);
    vga_puts(line);

    if (qout->result_count == 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts("  Nenhum documento encontrado. Use 'index local' ou 'crawl <url>' para alimentar o indice.\n");
    } else {
        int show = qout->result_count;
        if (show > 10) show = 10;
        for (int i = 0; i < show; i++) {
            const msearch_result_t* r = &qout->results[i];
            const char* badge = (r->src_type == MSEARCH_SRC_MIGFS) ? "[LOCAL]" :
                                (r->src_type == MSEARCH_SRC_CRAWL) ? "[CRAWL]" : "[WEB]";
            vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
            snprintf(line, sizeof(line), " %d. %s %s\n", i + 1, badge, r->title);
            vga_puts(line);

            char sc_s[16], bm_s[16], pr_s[16];
            cli_fmt_q10(r->score_q10, sc_s, sizeof(sc_s));
            cli_fmt_q10(r->bm25_q10, bm_s, sizeof(bm_s));
            cli_fmt_q10(r->pagerank_q10, pr_s, sizeof(pr_s));
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            snprintf(line, sizeof(line), "    %s | Score %s (BM25 %s, PR %s)\n",
                     r->url, sc_s, bm_s, pr_s);
            vga_puts(line);

            if (r->snippet[0]) {
                vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
                char snip[128];
                strncpy(snip, r->snippet, sizeof(snip) - 1);
                snip[sizeof(snip) - 1] = '\0';
                vga_puts("    "); vga_puts(snip); vga_putc('\n');
            }
        }
    }

    kfree(qout);
}

void cmd_crawl(const char* args) {
    while (*args == ' ') args++;
    if (*args == '\0') {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Uso: crawl <url> [profundidade=1] [max_paginas=8] [-ext]\n");
        vga_puts("Ex.: crawl http://info.cern.ch 1 6\n");
        vga_puts("     crawl https://example.com 0 1\n");
        vga_puts("Dica: pressione ESC durante o crawl para interromper com seguranca.\n");
        return;
    }

    char url[MIGSEARCH_URL_LEN] = "";
    int depth = 1;
    int max_pages = 8;
    int allow_ext = 0;

    const char* p = args;
    int arg_i = 0;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        char tok[MIGSEARCH_URL_LEN];
        size_t tl = 0;
        while (*p && *p != ' ' && tl + 1 < sizeof(tok)) tok[tl++] = *p++;
        tok[tl] = '\0';

        if (strcmp(tok, "-ext") == 0 || strcmp(tok, "--ext") == 0) {
            allow_ext = 1;
        } else if (arg_i == 0) {
            strncpy(url, tok, sizeof(url) - 1);
            arg_i++;
        } else if (arg_i == 1) {
            depth = atoi(tok);
            arg_i++;
        } else if (arg_i == 2) {
            max_pages = atoi(tok);
            arg_i++;
        }
    }

    char line[256];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    snprintf(line, sizeof(line), "[migCrawler] Rastejando %s (prof=%d, max=%d%s)... [ESC cancela]\n",
             url, depth, max_pages, allow_ext ? ", links externos ON" : ", mesmo dominio");
    vga_puts(line);

    msearch_crawl_stats_t cst;
    migsearch_crawl(url, depth, max_pages, allow_ext, &cst, cli_crawl_progress_cb);

    vga_set_color(cst.pages_indexed > 0 ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
    snprintf(line, sizeof(line),
             "[migCrawler] Concluido em %u ms | Baixadas: %d | Indexadas: %d | Links: %d | robots.txt: %d%s\n",
             (unsigned int)cst.elapsed_ms, cst.pages_fetched, cst.pages_indexed,
             cst.links_discovered, cst.robots_blocked, cst.aborted ? " [ABORTADO]" : "");
    vga_puts(line);
    if (cst.pages_indexed > 0) {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("[migSearch] PageRank recalculado e indice salvo em /migsearch.idx!\n");
    } else if (cst.last_error[0]) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("  Motivo: "); vga_puts(cst.last_error); vga_putc('\n');
    }
}

void cmd_index(const char* args) {
    while (*args == ' ') args++;
    char line[256];

    if (strcmp(args, "local") == 0 || strcmp(args, "reindex") == 0) {
        int n = migsearch_index_migfs();
        int s = migsearch_save();
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        snprintf(line, sizeof(line), "[migSearch] %d arquivo(s) do MIGFS indexado(s) (%s).\n",
                 n > 0 ? n : 0, s == 0 ? "salvo em /migsearch.idx" : "erro ao salvar");
        vga_puts(line);
        return;
    }
    if (strcmp(args, "save") == 0) {
        if (migsearch_save() == 0) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[migSearch] Indice persistido em /migsearch.idx com sucesso!\n");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[migSearch] Falha ao salvar /migsearch.idx.\n");
        }
        return;
    }
    if (strcmp(args, "clear") == 0) {
        migsearch_clear();
        migsearch_save();
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("[migSearch] Indice limpo e zerado em disco.\n");
        return;
    }
    if (strncmp(args, "auto ", 5) == 0) {
        int en = (strcmp(args + 5, "on") == 0 || strcmp(args + 5, "1") == 0);
        migsearch_set_auto_index(en);
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(en ? "[migSearch] Auto-indexacao do migBrowser ATIVADA.\n"
                    : "[migSearch] Auto-indexacao do migBrowser DESATIVADA.\n");
        return;
    }
    if (strcmp(args, "list") == 0) {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("ID  ORIGEM   TOKENS  PR    URL\n");
        vga_puts("----------------------------------------------------------------\n");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        int cnt = 0;
        for (int i = 0; i < MIGSEARCH_MAX_DOCS && cnt < 24; i++) {
            const msearch_doc_t* d = migsearch_get_doc(i);
            if (!d) continue;
            const char* b = (d->src_type == MSEARCH_SRC_MIGFS) ? "LOCAL" :
                            (d->src_type == MSEARCH_SRC_CRAWL) ? "CRAWL" : "WEB  ";
            char pr_s[16];
            cli_fmt_q10(d->pagerank_q10, pr_s, sizeof(pr_s));
            snprintf(line, sizeof(line), " %d  [%s]  %u tok  PR %s  %s\n",
                     i, b, (unsigned int)d->token_count, pr_s, d->url);
            vga_puts(line);
            cnt++;
        }
        if (cnt == 0) vga_puts("(nenhum documento indexado)\n");
        return;
    }

    msearch_stats_t st;
    migsearch_get_stats(&st);
    const privacy_state_t* ps = privacy_get_state();

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================= migSearch v1.0 (Bare-Metal) =================\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    snprintf(line, sizeof(line), "  Documentos:   %u / %d (Local: %u | Web: %u | Crawl: %u)\n",
             (unsigned int)st.doc_count, MIGSEARCH_MAX_DOCS,
             (unsigned int)st.local_docs, (unsigned int)st.web_docs, (unsigned int)st.crawl_docs);
    vga_puts(line);
    snprintf(line, sizeof(line), "  Vocabulario:  %u / %d termos | Postings: %u / %d\n",
             (unsigned int)st.term_count, MIGSEARCH_MAX_TERMS,
             (unsigned int)st.posting_count, MIGSEARCH_MAX_POSTINGS);
    vga_puts(line);
    snprintf(line, sizeof(line), "  Tokens:       %u (media %u/doc) | RAM: %u KB\n",
             (unsigned int)st.total_tokens, (unsigned int)st.avg_doc_len,
             (unsigned int)(st.ram_bytes / 1024U));
    vga_puts(line);
    snprintf(line, sizeof(line), "  Persistencia: /migsearch.idx (%u bytes) [%s]\n",
             (unsigned int)st.disk_bytes, st.persisted ? "OK" : "PENDENTE");
    vga_puts(line);
    snprintf(line, sizeof(line), "  Auto-index:   %s%s\n",
             st.auto_index ? "ON" : "OFF",
             (ps && ps->stealth_mode) ? " (pausado por migShield Stealth)" : "");
    vga_puts(line);
    vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_puts("  Subcomandos: index [status | local | list | save | clear | auto on|off]\n");
}
