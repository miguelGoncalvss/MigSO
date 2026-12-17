#include <gui/app_sysmon.h>
#include <arch/i386/cpu.h>
#include <arch/i386/timer.h>
#include <kernel/pmm.h>
#include <kernel/kheap.h>
#include <kernel/task.h>
#include <drivers/gpu.h>
#include <drivers/fb.h>
#include <drivers/pci.h>
#include <drivers/sound.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define SYSMON_HISTORY 56

static uint8_t  cpu_hist[SYSMON_HISTORY];
static int      cpu_hist_pos = 0;
static uint32_t last_sample_tick = 0;

void app_sysmon_sample(void) {
    uint32_t now = timer_get_ticks();
    if (now - last_sample_tick < 25) return; // 4 amostras/seg
    last_sample_tick = now;

    uint32_t pct = cpu_get_usage_percent();
    if (pct > 100) pct = 100;
    cpu_hist[cpu_hist_pos] = (uint8_t)pct;
    cpu_hist_pos = (cpu_hist_pos + 1) % SYSMON_HISTORY;
}

static void draw_progress_bar(int x, int y, int w, int h, int pct, uint32_t fill_col) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    gui_draw_inset_frame(x, y, w, h);
    int inner_w = ((w - 4) * pct) / 100;
    if (inner_w > 0) {
        gui_draw_rect_fill(x + 2, y + 2, inner_w, h - 4, fill_col);
    }
}

void app_sysmon_render(gui_window_t* win) {
    if (!win || !win->is_open) return;

    const cpu_info_t* ci = cpu_get_info();
    const gpu_info_t* gi = gpu_get_info();
    const fb_info_t*  fi = fb_get_info();
    char line[96];
    char num[24];

    int bx = win->x + 12;
    int by = win->y + 28;

    // 1. Cabecalho CPU + Grafico Historico em Tempo Real
    gui_draw_string_win(win, 12, 26, "CPU:", GUI_COLOR_ACCENT_BLUE);
    gui_draw_string_win(win, 50, 26, ci->brand, GUI_COLOR_BLACK);

    int chart_x = bx;
    int chart_y = by + 18;
    int chart_w = win->w - 24;
    int chart_h = 56;
    gui_draw_rect_fill(chart_x, chart_y, chart_w, chart_h, 0x00101820);
    gui_draw_rect(chart_x, chart_y, chart_w, chart_h, GUI_COLOR_BLACK);

    // Linhas de grade do grafico
    gui_draw_line_h(chart_x + 1, chart_y + chart_h / 2, chart_w - 2, 0x00243440);

    int bar_w = (chart_w - 8) / SYSMON_HISTORY;
    if (bar_w < 2) bar_w = 2;
    for (int i = 0; i < SYSMON_HISTORY; i++) {
        int idx = (cpu_hist_pos + i) % SYSMON_HISTORY;
        int val = cpu_hist[idx];
        int bh = (val * (chart_h - 6)) / 100;
        if (bh < 1) bh = 1;
        uint32_t col = (val > 80) ? 0x00EE4444 : (val > 50 ? 0x00FFAA22 : 0x0033DD66);
        gui_draw_rect_fill(chart_x + 4 + i * bar_w, chart_y + chart_h - 3 - bh,
                           bar_w - 1, bh, col);
    }

    // Telemetria CPU (Uso %, MHz, Temp, Perfil)
    strcpy(line, "Uso: ");
    itoa((int)cpu_get_usage_percent(), num, 10); strcat(line, num); strcat(line, "% | ");
    itoa((int)ci->freq_mhz, num, 10); strcat(line, num); strcat(line, " MHz | T:");
    int temp = cpu_read_temp_celsius();
    if (temp >= 0) { itoa(temp, num, 10); strcat(line, num); strcat(line, "C"); }
    else { strcat(line, "N/A"); }
    gui_draw_string_clipped(win->x + 12, win->y + 106, line, GUI_COLOR_BLACK, win->x + win->w - 130);

    // Botao de Perfil de Energia (Performance / Balanced / Powersave)
    const char* pbtn = (cpu_get_power_profile() == CPU_POWER_PERFORMANCE) ? "Perfil: PERF" :
                       (cpu_get_power_profile() == CPU_POWER_POWERSAVE)   ? "Perfil: SAVE" : "Perfil: BAL";
    gui_draw_button(win->x + win->w - 122, win->y + 104, 110, 20, pbtn, 0);

    // 2. Barras de Memoria Fisica (E820 PMM) e Heap Kernel
    size_t ram_tot_mb  = pmm_get_total_memory() / (1024 * 1024);
    size_t ram_used_mb = pmm_get_used_memory() / (1024 * 1024);
    int ram_pct = ram_tot_mb ? (int)((ram_used_mb * 100) / ram_tot_mb) : 0;

    strcpy(line, "RAM (E820): ");
    itoa((int)ram_used_mb, num, 10); strcat(line, num); strcat(line, " / ");
    itoa((int)ram_tot_mb, num, 10); strcat(line, num); strcat(line, " MB (");
    itoa(ram_pct, num, 10); strcat(line, num); strcat(line, "%)");
    gui_draw_string_win(win, 12, 130, line, GUI_COLOR_BLACK);
    draw_progress_bar(bx, win->y + 148, win->w - 24, 14, ram_pct, GUI_COLOR_TITLE_BLUE);

    size_t heap_tot_kb  = kheap_get_total_bytes() / 1024;
    size_t heap_used_kb = kheap_get_used_bytes() / 1024;
    int heap_pct = heap_tot_kb ? (int)((heap_used_kb * 100) / heap_tot_kb) : 0;

    strcpy(line, "KHeap: ");
    itoa((int)heap_used_kb, num, 10); strcat(line, num); strcat(line, " / ");
    itoa((int)heap_tot_kb, num, 10); strcat(line, num); strcat(line, " KB (");
    itoa((int)kheap_get_alloc_count(), num, 10); strcat(line, num); strcat(line, " blocos)");
    gui_draw_string_win(win, 12, 168, line, GUI_COLOR_BLACK);
    draw_progress_bar(bx, win->y + 186, win->w - 24, 14, heap_pct, GUI_COLOR_LIGHT_GREEN);

    // 3. GPU & Video
    strcpy(line, "GPU: ");
    strcat(line, gi->model_name ? gi->model_name : "Generica");
    gui_draw_string_win(win, 12, 208, line, GUI_COLOR_ACCENT_BLUE);

    strcpy(line, "Modo: ");
    itoa((int)fi->width, num, 10); strcat(line, num); strcat(line, "x");
    itoa((int)fi->height, num, 10); strcat(line, num); strcat(line, "x32 ");
    strcat(line, fi->is_vbe ? "(VBE)" : "(BGA)");
    if (gi->pat_wc_active) strcat(line, " [PAT WC]");
    strcat(line, " | PCI: ");
    itoa(pci_get_device_count(), num, 10); strcat(line, num);
    gui_draw_string_win(win, 12, 226, line, GUI_COLOR_DARK_GRAY);

    // 4. Lista de Processos Ativos (com controle Kill para PID > 0)
    gui_draw_line_h(bx, win->y + 248, win->w - 24, GUI_COLOR_MID_GRAY);
    gui_draw_string_win(win, 12, 254, "PID  PROCESSO          PRIO  CPU%  RAM(KB)", GUI_COLOR_ACCENT_BLUE);

    int row_y = 274;
    int shown = 0;
    for (int i = 0; i < MAX_TASKS && shown < 5; i++) {
        const task_t* t = task_get_slot(i);
        if (!t || t->state == TASK_UNUSED) continue;

        strcpy(line, "");
        itoa((int)t->pid, num, 10); strcat(line, num);
        while (strlen(line) < 5) strcat(line, " ");
        strcat(line, t->name);
        while (strlen(line) < 23) strcat(line, " ");
        itoa((int)t->priority, num, 10); strcat(line, num); strcat(line, "     ");
        itoa((int)t->cpu_pct, num, 10); strcat(line, num); strcat(line, "%");
        while (strlen(line) < 35) strcat(line, " ");
        itoa((int)(t->mem_pages * 4), num, 10); strcat(line, num);

        gui_draw_string_win(win, 12, row_y, line, t->is_user ? GUI_COLOR_TITLE_BLUE : GUI_COLOR_BLACK);

        if (t->pid != 0) {
            gui_draw_button(win->x + win->w - 58, win->y + row_y - 1, 46, 17, "Kill", 0);
        }

        row_y += 20;
        shown++;
    }
}

void app_sysmon_handle_click(gui_window_t* win, int mx, int my) {
    if (!win || !win->is_open) return;

    // Botao de alternar Perfil de Energia CPU
    int px = win->x + win->w - 122;
    int py = win->y + 104;
    if (mx >= px && mx <= px + 110 && my >= py && my <= py + 20) {
        cpu_power_profile_t cur = cpu_get_power_profile();
        if (cur == CPU_POWER_BALANCED) cpu_set_power_profile(CPU_POWER_PERFORMANCE);
        else if (cur == CPU_POWER_PERFORMANCE) cpu_set_power_profile(CPU_POWER_POWERSAVE);
        else cpu_set_power_profile(CPU_POWER_BALANCED);
        sound_play_sfx(SFX_CLICK);
        return;
    }

    // Botoes Kill dos processos listados
    int row_y = 274;
    int shown = 0;
    for (int i = 0; i < MAX_TASKS && shown < 5; i++) {
        const task_t* t = task_get_slot(i);
        if (!t || t->state == TASK_UNUSED) continue;

        if (t->pid != 0) {
            int kx = win->x + win->w - 58;
            int ky = win->y + row_y - 1;
            if (mx >= kx && mx <= kx + 46 && my >= ky && my <= ky + 17) {
                task_kill(t->pid);
                sound_play_sfx(SFX_TRASH);
                return;
            }
        }
        row_y += 20;
        shown++;
    }
}
