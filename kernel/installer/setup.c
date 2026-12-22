#include <installer/setup.h>
#include <gui/gui.h>
#include <gui/gfx.h>
#include <drivers/fb.h>
#include <drivers/vga.h>
#include <drivers/keyboard.h>
#include <drivers/mouse.h>
#include <drivers/disk.h>
#include <drivers/gpu.h>
#include <drivers/sound.h>
#include <drivers/serial.h>
#include <arch/i386/cpu.h>
#include <arch/i386/timer.h>
#include <arch/i386/reboot.h>
#include <kernel/pmm.h>
#include <kernel/kheap.h>
#include <kernel/sysconfig.h>
#include <fs/migfs.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define SETUP_KERNEL_START_LBA  9
#define SETUP_KERNEL_SECTORS    960
#define SETUP_CHUNK_SECTORS     32

// Cores do tema Windows Setup Moderno / Classic Blue
#define COL_BG_TOP      0x000A2447
#define COL_BG_BOT      0x00174B87
#define COL_SIDEBAR     0x00123359
#define COL_SIDEBAR_ACT 0x001E5EA8
#define COL_HEADER      0x000F2D52
#define COL_ACCENT      0x001E6FD9
#define COL_SUCCESS     0x0016803C
#define COL_WARN_BG     0x00FFF6CC
#define COL_WARN_FG     0x00885500
#define COL_ERR_FG      0x00BB2222
#define COL_SEL_BG      0x00DCEBFF

static const uint8_t setup_cursor[18][12] = {
    {1,0,0,0,0,0,0,0,0,0,0,0},
    {1,1,0,0,0,0,0,0,0,0,0,0},
    {1,2,1,0,0,0,0,0,0,0,0,0},
    {1,2,2,1,0,0,0,0,0,0,0,0},
    {1,2,2,2,1,0,0,0,0,0,0,0},
    {1,2,2,2,2,1,0,0,0,0,0,0},
    {1,2,2,2,2,2,1,0,0,0,0,0},
    {1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,1,0,0,0},
    {1,2,2,2,2,2,2,2,2,1,0,0},
    {1,2,2,2,2,2,1,1,1,1,1,0},
    {1,2,2,1,2,2,1,0,0,0,0,0},
    {1,2,1,0,1,2,2,1,0,0,0,0},
    {1,1,0,0,1,2,2,1,0,0,0,0},
    {1,0,0,0,0,1,2,2,1,0,0,0},
    {0,0,0,0,0,1,2,2,1,0,0,0},
    {0,0,0,0,0,0,1,1,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0}
};

// ============================================================
// Motor Real de Instalacao Disco-para-Disco (IDE ou SATA AHCI)
// ============================================================
int setup_install_to_disk(int target_disk_id, const char* username, const char* hostname,
                          int boot_to_gui, int power_profile,
                          void (*progress_cb)(int pct, const char* status)) {
    int boot_id = disk_get_boot_id();
    if (boot_id < 0) return -1;

    const disk_device_t* dst = disk_get(target_disk_id);
    if (!dst) return -2;

    if (progress_cb) progress_cb(5, "Alocando buffer de transferencia de disco...");

    uint8_t* xfer = (uint8_t*)kmalloc(SETUP_CHUNK_SECTORS * 512);
    if (!xfer) return -3;

    // 1. Copia Bootloader Stage 1 (MBR LBA 0) + Stage 2 (LBA 1..8)
    if (progress_cb) progress_cb(12, "Gravando Bootloader Stage 1 (MBR) e Stage 2 (E820+VBE)...");
    if (target_disk_id != boot_id) {
        if (disk_read(boot_id, 0, 9, xfer) != 0) {
            kfree(xfer);
            return -4;
        }
        if (disk_write(target_disk_id, 0, 9, xfer) != 0) {
            kfree(xfer);
            return -5;
        }
    }

    // 2. Copia o Nucleo do migOS (LBA 9..968 = 960 setores = 480 KB) em chunks de 16 KB
    if (target_disk_id != boot_id) {
        uint32_t copied = 0;
        while (copied < SETUP_KERNEL_SECTORS) {
            uint32_t batch = SETUP_KERNEL_SECTORS - copied;
            if (batch > SETUP_CHUNK_SECTORS) batch = SETUP_CHUNK_SECTORS;

            if (disk_read(boot_id, SETUP_KERNEL_START_LBA + copied, batch, xfer) != 0) {
                kfree(xfer);
                return -6;
            }
            if (disk_write(target_disk_id, SETUP_KERNEL_START_LBA + copied, batch, xfer) != 0) {
                kfree(xfer);
                return -7;
            }
            copied += batch;

            if (progress_cb) {
                int pct = 15 + (int)((copied * 45) / SETUP_KERNEL_SECTORS); // 15% -> 60%
                progress_cb(pct, "Copiando Nucleo migOS Kernel v0.6 para o disco destino...");
            }
        }
    } else {
        if (progress_cb) progress_cb(60, "Bootloader e Kernel ja presentes na midia selecionada.");
    }

    kfree(xfer);

    // 3. Salva configuracoes personalizadas em /system.cfg
    if (progress_cb) progress_cb(68, "Gravando configuracoes do usuario e perfil (/system.cfg)...");
    sysconfig_t* cfg = sysconfig_get_mut();
    strncpy(cfg->username, (username && username[0]) ? username : "miguel", sizeof(cfg->username) - 1);
    cfg->username[sizeof(cfg->username) - 1] = '\0';
    strncpy(cfg->hostname, (hostname && hostname[0]) ? hostname : "migOS", sizeof(cfg->hostname) - 1);
    cfg->hostname[sizeof(cfg->hostname) - 1] = '\0';
    cfg->boot_to_gui = boot_to_gui ? 1 : 0;
    cfg->power_profile = power_profile;
    cfg->installed = 1;
    if (sysconfig_save() != 0) return -11; // Sem isso o disco destino receberia a configuracao antiga

    // 4. Formata e grava o sistema de arquivos MIGFS completo com flag INSTALLED!
    if (progress_cb) progress_cb(80, "Formatando MIGFS e gravando arquivos do sistema no disco...");
    if (migfs_sync_to_disk_device(target_disk_id, MIGFS_SB_FLAG_INSTALLED) != 0) {
        return -8;
    }

    // 5. Verifica integridade do MBR e Superbloco no disco destino
    if (progress_cb) progress_cb(95, "Verificando assinatura de boot (MBR) e Superbloco MIGFS...");
    uint8_t verify_mbr[512];
    migfs_superblock_t verify_sb;
    if (disk_read(target_disk_id, 0, 1, verify_mbr) != 0 ||
        verify_mbr[510] != 0x55 || verify_mbr[511] != 0xAA) {
        return -9;
    }
    if (disk_read(target_disk_id, MIGFS_SUPER_LBA, 1, &verify_sb) != 0 ||
        verify_sb.magic != MIGFS_MAGIC || !(verify_sb.flags & MIGFS_SB_FLAG_INSTALLED)) {
        return -10;
    }

    disk_flush(target_disk_id);
    klog("SETUP", "Instalacao concluida e verificada com sucesso no disco destino!");
    if (progress_cb) progress_cb(100, "Instalacao concluida com sucesso! Pronto para reiniciar.");
    return 0;
}

// ============================================================
// Interface Grafica do Assistente (migOS Setup Wizard)
// ============================================================

static int wiz_x, wiz_y, wiz_w, wiz_h;
static int wiz_step = 0; // 0: Boas-vindas, 1: Hardware, 2: Disco, 3: Config, 4: Instalando, 5: Concluido
static int wiz_progress_pct = 0;
static char wiz_progress_msg[96] = "";
static char wiz_log_lines[6][80];
static int  wiz_log_count = 0;
static int  wiz_install_err = 0;

static int  sel_disk_id = 0;
static int  confirm_wipe = 0;
static char cfg_user[24] = "miguel";
static char cfg_host[24] = "migOS-PC";
static int  cfg_boot_gui = 0;
static int  cfg_power = 0; // 0=Balanced, 1=Performance, 2=Powersave
static int  active_input = 0; // 0=user, 1=host

static void draw_setup_cursor(int mx, int my) {
    for (int y = 0; y < 18; y++) {
        for (int x = 0; x < 12; x++) {
            uint8_t px = setup_cursor[y][x];
            if (px == 1) gui_draw_pixel(mx + x, my + y, GUI_COLOR_BLACK);
            else if (px == 2) gui_draw_pixel(mx + x, my + y, GUI_COLOR_WHITE);
        }
    }
}

static void draw_primary_btn(int x, int y, int w, int h, const char* text, int enabled) {
    uint32_t bg = enabled ? COL_ACCENT : GUI_COLOR_MID_GRAY;
    uint32_t fg = enabled ? GUI_COLOR_WHITE : GUI_COLOR_DARK_GRAY;
    gui_draw_rect_fill(x, y, w, h, bg);
    gui_draw_rect(x, y, w, h, enabled ? COL_HEADER : GUI_COLOR_DARK_GRAY);
    int tlen = (int)strlen(text) * 8;
    gui_draw_string(x + (w - tlen) / 2, y + (h - 14) / 2, text, fg);
}

static void draw_setup_backdrop_and_frame(void) {
    int gw = GUI_WIDTH;
    int gh = GUI_HEIGHT;

    // Gradiente azul classico de instalacao (estilo Windows Setup)
    for (int y = 0; y < gh; y++) {
        int r = 10 + (y * 13) / gh;
        int g = 36 + (y * 39) / gh;
        int b = 71 + (y * 64) / gh;
        uint32_t col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        gui_draw_line_h(0, y, gw, col);
    }

    // Sombra + Moldura principal do Assistente
    gui_draw_rect_fill(wiz_x + 6, wiz_y + 6, wiz_w, wiz_h, 0x00051326);
    gui_draw_rect_fill(wiz_x, wiz_y, wiz_w, wiz_h, GUI_COLOR_WHITE);
    gui_draw_rect(wiz_x, wiz_y, wiz_w, wiz_h, COL_HEADER);

    // Barra superior
    gui_draw_rect_fill(wiz_x + 1, wiz_y + 1, wiz_w - 2, 34, COL_HEADER);
    gui_draw_string(wiz_x + 16, wiz_y + 10, "migOS v0.6 Setup - Instalador do Sistema Operacional", GUI_COLOR_WHITE);

    // Sidebar esquerda com etapas
    int sb_w = 185;
    gui_draw_rect_fill(wiz_x + 1, wiz_y + 35, sb_w, wiz_h - 36, COL_SIDEBAR);

    static const char* step_names[5] = {
        "1. Boas-vindas",
        "2. Hardware",
        "3. Disco Destino",
        "4. Personalizar",
        "5. Instalacao"
    };

    for (int i = 0; i < 5; i++) {
        int sy = wiz_y + 56 + i * 38;
        int cur_idx = (wiz_step >= 5) ? 4 : wiz_step;
        if (i == cur_idx) {
            gui_draw_rect_fill(wiz_x + 8, sy - 4, sb_w - 14, 28, COL_SIDEBAR_ACT);
            gui_draw_string(wiz_x + 18, sy + 2, step_names[i], GUI_COLOR_WHITE);
        } else if (i < wiz_step) {
            gui_draw_string(wiz_x + 18, sy + 2, step_names[i], 0x0077FF99);
        } else {
            gui_draw_string(wiz_x + 18, sy + 2, step_names[i], 0x0099B5D6);
        }
    }

    // Rodape informativo na sidebar
    gui_draw_string(wiz_x + 14, wiz_y + wiz_h - 46, "Suporte: Mouse,", 0x007A9CC2);
    gui_draw_string(wiz_x + 14, wiz_y + wiz_h - 28, "TouchPad & Teclado", 0x007A9CC2);

    // Linha divisoria do rodape de botoes
    gui_draw_line_h(wiz_x + sb_w + 1, wiz_y + wiz_h - 52, wiz_w - sb_w - 2, GUI_COLOR_LIGHT_GRAY);
}

static void render_setup_content(void) {
    int cx = wiz_x + 185 + 24;
    int cy = wiz_y + 54;
    int cw = wiz_w - 185 - 48;
    int btn_y = wiz_y + wiz_h - 40;
    char buf[96];
    char num[24];

    if (wiz_step == 0) {
        // === TELA 1: BOAS-VINDAS ===
        gui_draw_string(cx, cy, "Bem-vindo ao Instalador do migOS v0.6", COL_HEADER);
        gui_draw_line_h(cx, cy + 20, cw, COL_ACCENT);

        gui_draw_string(cx, cy + 36, "Sistema Operacional x86 Bare-Metal otimizado para", GUI_COLOR_BLACK);
        gui_draw_string(cx, cy + 56, "computadores e notebooks antigos (2015 ou anterior).", GUI_COLOR_BLACK);

        // Card de resumo do sistema
        gui_draw_rect_fill(cx, cy + 90, cw, 118, 0x00F2F6FB);
        gui_draw_rect(cx, cy + 90, cw, 118, GUI_COLOR_MID_GRAY);
        gui_draw_string(cx + 12, cy + 100, "Recursos prontos nesta midia:", COL_HEADER);
        gui_draw_string(cx + 12, cy + 122, "* Bootloader Stage 2 (E820 + VESA VBE Fullscreen)", GUI_COLOR_DARK_GRAY);
        gui_draw_string(cx + 12, cy + 142, "* Aceleracao CPU SSE2 + VRAM PAT Write-Combining", GUI_COLOR_DARK_GRAY);
        gui_draw_string(cx + 12, cy + 162, "* Driver TouchPad Notebook (Synaptics/ALPS) + Mouse", GUI_COLOR_DARK_GRAY);
        gui_draw_string(cx + 12, cy + 182, "* Suporte a HDs/SSDs IDE (ATA) e SATA (AHCI DMA)", GUI_COLOR_DARK_GRAY);

        // Botoes principais de escolha
        draw_primary_btn(cx, cy + 236, cw, 40, "Instalar migOS no Disco Rigido  >", 1);
        gui_draw_button(cx, cy + 292, (cw - 12) / 2, 34, "Testar Live (Desktop)", 0);
        gui_draw_button(cx + (cw + 12) / 2, cy + 292, (cw - 12) / 2, 34, "Testar Live (Shell)", 0);

        gui_draw_string(cx, btn_y + 6, "Dica: Pressione [ENTER] para instalar ou [ESC] para Shell Live.", GUI_COLOR_DARK_GRAY);
    } else if (wiz_step == 1) {
        // === TELA 2: VERIFICACAO DE HARDWARE ===
        const cpu_info_t* ci = cpu_get_info();
        const gpu_info_t* gi = gpu_get_info();
        const fb_info_t*  fi = fb_get_info();

        gui_draw_string(cx, cy, "Verificacao de Compatibilidade de Hardware", COL_HEADER);
        gui_draw_line_h(cx, cy + 20, cw, COL_ACCENT);

        int ry = cy + 40;
        gui_draw_string(cx, ry, "[OK] Processador (CPU):", COL_SUCCESS);
        gui_draw_string_clipped(cx + 16, ry + 18, ci->brand, GUI_COLOR_BLACK, cx + cw);
        strcpy(buf, "Frequencia: ");
        itoa((int)ci->freq_mhz, num, 10); strcat(buf, num); strcat(buf, " MHz | Threads: ");
        itoa((int)ci->logical_cores, num, 10); strcat(buf, num);
        strcat(buf, ci->sse_enabled ? " | SSE2 Ativo" : " | Sem SSE2");
        gui_draw_string(cx + 16, ry + 36, buf, GUI_COLOR_DARK_GRAY);

        ry += 66;
        gui_draw_string(cx, ry, "[OK] Memoria Fisica (BIOS E820):", COL_SUCCESS);
        strcpy(buf, "Detectado: ");
        itoa((int)(pmm_get_total_memory() / (1024 * 1024)), num, 10); strcat(buf, num);
        strcat(buf, " MB RAM | Livre: ");
        itoa((int)(pmm_get_free_memory() / (1024 * 1024)), num, 10); strcat(buf, num);
        strcat(buf, " MB");
        gui_draw_string(cx + 16, ry + 18, buf, GUI_COLOR_BLACK);

        ry += 48;
        gui_draw_string(cx, ry, "[OK] Video / GPU:", COL_SUCCESS);
        gui_draw_string_clipped(cx + 16, ry + 18, gi->model_name ? gi->model_name : "Generica", GUI_COLOR_BLACK, cx + cw);
        strcpy(buf, "Resolucao: ");
        itoa((int)fi->width, num, 10); strcat(buf, num); strcat(buf, "x");
        itoa((int)fi->height, num, 10); strcat(buf, num); strcat(buf, "x32 [");
        strcat(buf, fb_get_aspect_name(fi->width, fi->height));
        strcat(buf, "]");
        if (gi->pat_wc_active) strcat(buf, " + WC");
        gui_draw_string_clipped(cx + 16, ry + 36, buf, GUI_COLOR_DARK_GRAY, cx + cw);

        ry += 66;
        gui_draw_string(cx, ry, "[OK] Apontador & Armazenamento:", COL_SUCCESS);
        gui_draw_string_clipped(cx + 16, ry + 18, mouse_get_device_name(), GUI_COLOR_BLACK, cx + cw);
        strcpy(buf, "Discos fisicos encontrados: ");
        itoa(disk_get_count(), num, 10); strcat(buf, num);
        strcat(buf, " unidade(s) (IDE/SATA)");
        gui_draw_string(cx + 16, ry + 36, buf, GUI_COLOR_DARK_GRAY);

        gui_draw_button(cx, btn_y, 110, 28, "< Voltar", 0);
        draw_primary_btn(cx + cw - 130, btn_y, 130, 28, "Avancar >", 1);
    } else if (wiz_step == 2) {
        // === TELA 3: SELECAO DE DISCO DE DESTINO ===
        gui_draw_string(cx, cy, "Onde voce deseja instalar o migOS?", COL_HEADER);
        gui_draw_line_h(cx, cy + 20, cw, COL_ACCENT);
        gui_draw_string(cx, cy + 30, "Selecione o disco rigido ou SSD de destino:", GUI_COLOR_DARK_GRAY);

        int list_y = cy + 54;
        int list_h = 190;
        gui_draw_inset_frame(cx, list_y, cw, list_h);

        int dcount = disk_get_count();
        if (dcount == 0) {
            gui_draw_string(cx + 14, list_y + 20, "Nenhum disco IDE ou SATA AHCI encontrado!", COL_ERR_FG);
        } else {
            for (int i = 0; i < dcount && i < 6; i++) {
                const disk_device_t* d = disk_get(i);
                int ry = list_y + 6 + i * 30;
                if (i == sel_disk_id) {
                    gui_draw_rect_fill(cx + 3, ry, cw - 6, 26, COL_SEL_BG);
                    gui_draw_rect(cx + 3, ry, cw - 6, 26, COL_ACCENT);
                }
                strcpy(buf, "Disco ");
                itoa(d->id, num, 10); strcat(buf, num);
                strcat(buf, " ["); strcat(buf, d->bus_label); strcat(buf, "] ");
                strcat(buf, d->model);
                gui_draw_string_clipped(cx + 10, ry + 4, buf, GUI_COLOR_BLACK, cx + cw - 125);

                if (d->size_mb >= 1024) {
                    itoa((int)(d->size_mb / 1024), num, 10); strcpy(buf, num); strcat(buf, " GB");
                } else {
                    itoa((int)d->size_mb, num, 10); strcpy(buf, num); strcat(buf, " MB");
                }
                if (d->is_boot_media) strcat(buf, " (BOOT)");
                gui_draw_string_clipped(cx + cw - 118, ry + 4, buf,
                                        d->is_boot_media ? COL_WARN_FG : COL_SUCCESS, cx + cw - 6);
            }
        }

        // Caixa de aviso
        int wy = list_y + list_h + 12;
        gui_draw_rect_fill(cx, wy, cw, 44, COL_WARN_BG);
        gui_draw_rect(cx, wy, cw, 44, COL_WARN_FG);
        const disk_device_t* sd = disk_get(sel_disk_id);
        if (sd && sd->is_boot_media && dcount > 1) {
            gui_draw_string(cx + 10, wy + 6, "ATENCAO: Este e o disco de boot atual!", COL_ERR_FG);
            gui_draw_string(cx + 10, wy + 24, "Recomendado selecionar outro disco disponivel acima.", COL_WARN_FG);
        } else {
            gui_draw_string(cx + 10, wy + 6, "AVISO: O disco selecionado sera formatado com MIGFS", COL_WARN_FG);
            gui_draw_string(cx + 10, wy + 24, "e recebera o Bootloader MBR + Stage 2 + Kernel migOS.", COL_WARN_FG);
        }

        // Checkbox de confirmacao
        int cby = wy + 56;
        gui_draw_inset_frame(cx, cby, 18, 18);
        if (confirm_wipe) {
            gui_draw_string(cx + 5, cby + 1, "X", COL_ACCENT);
        }
        gui_draw_string(cx + 26, cby + 1, "Confirmo apagar e instalar o migOS neste disco", GUI_COLOR_BLACK);

        gui_draw_button(cx, btn_y, 110, 28, "< Voltar", 0);
        draw_primary_btn(cx + cw - 130, btn_y, 130, 28, "Avancar >", (dcount > 0 && confirm_wipe));
    } else if (wiz_step == 3) {
        // === TELA 4: PERSONALIZACAO DO SISTEMA ===
        gui_draw_string(cx, cy, "Personalize sua Instalacao do migOS", COL_HEADER);
        gui_draw_line_h(cx, cy + 20, cw, COL_ACCENT);

        // Campo Usuario
        gui_draw_string(cx, cy + 38, "Nome do Usuario (whoami):", GUI_COLOR_BLACK);
        gui_draw_inset_frame(cx, cy + 58, cw, 26);
        if (active_input == 0) gui_draw_rect(cx, cy + 58, cw, 26, COL_ACCENT);
        gui_draw_string(cx + 8, cy + 63, cfg_user, GUI_COLOR_BLACK);
        if (active_input == 0) {
            int cur_x = cx + 8 + (int)strlen(cfg_user) * 8;
            gui_draw_rect_fill(cur_x, cy + 62, 2, 16, COL_ACCENT);
        }

        // Campo Hostname
        gui_draw_string(cx, cy + 98, "Nome do Computador (hostname):", GUI_COLOR_BLACK);
        gui_draw_inset_frame(cx, cy + 118, cw, 26);
        if (active_input == 1) gui_draw_rect(cx, cy + 118, cw, 26, COL_ACCENT);
        gui_draw_string(cx + 8, cy + 123, cfg_host, GUI_COLOR_BLACK);
        if (active_input == 1) {
            int cur_x = cx + 8 + (int)strlen(cfg_host) * 8;
            gui_draw_rect_fill(cur_x, cy + 122, 2, 16, COL_ACCENT);
        }

        // Modo de Boot
        gui_draw_string(cx, cy + 162, "Ambiente padrao ao iniciar o computador:", GUI_COLOR_BLACK);
        gui_draw_button(cx, cy + 184, (cw - 12) / 2, 28,
                        cfg_boot_gui ? "( ) Terminal Shell" : "(*) Terminal Shell", !cfg_boot_gui);
        gui_draw_button(cx + (cw + 12) / 2, cy + 184, (cw - 12) / 2, 28,
                        cfg_boot_gui ? "(*) Desktop Grafico" : "( ) Desktop Grafico", cfg_boot_gui);

        // Perfil de Energia CPU
        gui_draw_string(cx, cy + 230, "Perfil de Energia / Desempenho da CPU:", GUI_COLOR_BLACK);
        int pw = (cw - 16) / 3;
        gui_draw_button(cx, cy + 252, pw, 28, "Balanced", cfg_power == 0);
        gui_draw_button(cx + pw + 8, cy + 252, pw, 28, "Performance", cfg_power == 1);
        gui_draw_button(cx + (pw + 8) * 2, cy + 252, pw, 28, "Powersave", cfg_power == 2);

        gui_draw_string(cx, cy + 296, "Use [TAB] ou clique nos campos para digitar.", GUI_COLOR_DARK_GRAY);

        gui_draw_button(cx, btn_y, 110, 28, "< Voltar", 0);
        draw_primary_btn(cx + cw - 165, btn_y, 165, 28, "Instalar Agora >", 1);
    } else if (wiz_step == 4) {
        // === TELA 5: INSTALANDO (BARRA DE PROGRESSO AO VIVO) ===
        gui_draw_string(cx, cy, "Instalando o migOS no Disco Rigido...", COL_HEADER);
        gui_draw_line_h(cx, cy + 20, cw, COL_ACCENT);
        gui_draw_string(cx, cy + 36, "Por favor, aguarde. Nao desligue o computador.", GUI_COLOR_DARK_GRAY);

        // Barra de progresso
        int py = cy + 70;
        gui_draw_inset_frame(cx, py, cw, 28);
        int fill_w = ((cw - 4) * wiz_progress_pct) / 100;
        if (fill_w > 0) gui_draw_rect_fill(cx + 2, py + 2, fill_w, 24, COL_SUCCESS);

        itoa(wiz_progress_pct, num, 10);
        strcpy(buf, num); strcat(buf, "%");
        gui_draw_string(cx + cw / 2 - 12, py + 6, buf, wiz_progress_pct > 50 ? GUI_COLOR_WHITE : GUI_COLOR_BLACK);

        gui_draw_string_clipped(cx, py + 40, wiz_progress_msg, COL_HEADER, cx + cw);

        // Log de etapas executadas
        gui_draw_inset_frame(cx, py + 70, cw, 170);
        for (int i = 0; i < wiz_log_count; i++) {
            gui_draw_string_clipped(cx + 10, py + 80 + i * 24, wiz_log_lines[i], GUI_COLOR_BLACK, cx + cw - 8);
        }
    } else if (wiz_step == 5) {
        // === TELA 6: CONCLUIDO ===
        if (wiz_install_err == 0) {
            gui_draw_string(cx, cy, "Instalacao Concluida com Sucesso!", COL_SUCCESS);
            gui_draw_line_h(cx, cy + 20, cw, COL_SUCCESS);

            gui_draw_string(cx, cy + 40, "O migOS v0.6 foi instalado e verificado no disco destino.", GUI_COLOR_BLACK);

            gui_draw_rect_fill(cx, cy + 74, cw, 130, 0x00EEF9F0);
            gui_draw_rect(cx, cy + 74, cw, 130, COL_SUCCESS);

            const disk_device_t* sd = disk_get(sel_disk_id);
            strcpy(buf, "Disco:    "); strcat(buf, sd ? sd->model : "HD");
            gui_draw_string_clipped(cx + 12, cy + 88, buf, GUI_COLOR_BLACK, cx + cw - 8);
            strcpy(buf, "Usuario:  "); strcat(buf, cfg_user);
            gui_draw_string(cx + 12, cy + 112, buf, GUI_COLOR_BLACK);
            strcpy(buf, "Comput.:  "); strcat(buf, cfg_host);
            gui_draw_string(cx + 12, cy + 136, buf, GUI_COLOR_BLACK);
            strcpy(buf, "Inicio:   "); strcat(buf, cfg_boot_gui ? "Desktop Grafico (GUI)" : "Terminal Shell");
            gui_draw_string(cx + 12, cy + 160, buf, GUI_COLOR_BLACK);

            gui_draw_string(cx, cy + 224, "Remova o pendrive de instalacao antes de reiniciar.", COL_WARN_FG);
        } else {
            gui_draw_string(cx, cy, "Falha durante a Instalacao!", COL_ERR_FG);
            gui_draw_line_h(cx, cy + 20, cw, COL_ERR_FG);
            strcpy(buf, "Codigo de erro de disco: ");
            itoa(wiz_install_err, num, 10); strcat(buf, num);
            gui_draw_string(cx, cy + 50, buf, COL_ERR_FG);
            gui_draw_string(cx, cy + 76, "Verifique se o disco destino esta conectado e desbloqueado.", GUI_COLOR_BLACK);
        }

        gui_draw_button(cx, btn_y, 180, 28, "Continuar no Shell", 0);
        draw_primary_btn(cx + cw - 165, btn_y, 165, 28, "Reiniciar Agora", 1);
    }
}

static void setup_progress_visual_cb(int pct, const char* status) {
    wiz_progress_pct = pct;
    if (status) {
        strncpy(wiz_progress_msg, status, sizeof(wiz_progress_msg) - 1);
        wiz_progress_msg[sizeof(wiz_progress_msg) - 1] = '\0';

        // Adiciona linha ao log se diferente da ultima
        if (wiz_log_count == 0 || strcmp(wiz_log_lines[wiz_log_count - 1], status) != 0) {
            if (wiz_log_count < 6) {
                strncpy(wiz_log_lines[wiz_log_count], status, 79);
                wiz_log_lines[wiz_log_count][79] = '\0';
                wiz_log_count++;
            } else {
                for (int i = 0; i < 5; i++) strcpy(wiz_log_lines[i], wiz_log_lines[i + 1]);
                strncpy(wiz_log_lines[5], status, 79);
                wiz_log_lines[5][79] = '\0';
            }
        }
    }

    draw_setup_backdrop_and_frame();
    render_setup_content();
    gfx_mark_full_dirty();
    gfx_present();
}

setup_result_t setup_launch_wizard(void) {
    if (!gfx_init()) return SETUP_RESULT_LIVE_SHELL;

    vga_set_mouse_visible(0);
    keyboard_flush();
    mouse_flush_events();

    int gw = GUI_WIDTH;
    int gh = GUI_HEIGHT;
    mouse_set_bounds(0, 0, gw - 1, gh - 1);
    mouse_set_position(gw / 2, gh / 2);

    wiz_w = (gw >= 820) ? 760 : (gw - 24);
    wiz_h = (gh >= 580) ? 520 : (gh - 24);
    wiz_x = (gw - wiz_w) / 2;
    wiz_y = (gh - wiz_h) / 2;

    wiz_step = 0;
    confirm_wipe = 0;
    wiz_log_count = 0;
    wiz_install_err = 0;

    // Pre-seleciona automaticamente um disco diferente da midia de boot, se existir!
    sel_disk_id = 0;
    for (int i = 0; i < disk_get_count(); i++) {
        const disk_device_t* d = disk_get(i);
        if (d && !d->is_boot_media) {
            sel_disk_id = i;
            break;
        }
    }

    setup_result_t result = SETUP_RESULT_LIVE_SHELL;
    int running = 1;
    int prev_left = 0;

    while (running) {
        int cx = wiz_x + 185 + 24;
        int cy = wiz_y + 54;
        int cw = wiz_w - 185 - 48;
        int btn_y = wiz_y + wiz_h - 40;

        // 1. Teclado
        key_event_t kev;
        while (keyboard_poll_event(&kev)) {
            if (!kev.pressed) continue;
            unsigned char k = kev.key;

            if (wiz_step == 0) {
                if (k == KEY_ESCAPE) { result = SETUP_RESULT_LIVE_SHELL; running = 0; }
                else if (k == KEY_ENTER) { wiz_step = 1; sound_play_sfx(SFX_CLICK); }
            } else if (wiz_step == 1) {
                if (k == KEY_ESCAPE) { wiz_step = 0; }
                else if (k == KEY_ENTER) { wiz_step = 2; sound_play_sfx(SFX_CLICK); }
            } else if (wiz_step == 2) {
                if (k == KEY_UP_ARROW && sel_disk_id > 0) { sel_disk_id--; confirm_wipe = 0; }
                else if (k == KEY_DOWN_ARROW && sel_disk_id < disk_get_count() - 1) { sel_disk_id++; confirm_wipe = 0; }
                else if (k == ' ') { confirm_wipe = !confirm_wipe; sound_play_sfx(SFX_CLICK); }
                else if (k == KEY_ENTER && confirm_wipe && disk_get_count() > 0) { wiz_step = 3; sound_play_sfx(SFX_CLICK); }
                else if (k == KEY_ESCAPE) { wiz_step = 1; }
            } else if (wiz_step == 3) {
                char* target = (active_input == 0) ? cfg_user : cfg_host;
                size_t len = strlen(target);
                if (k == KEY_TAB) {
                    active_input = !active_input;
                } else if (k == KEY_BACKSPACE) {
                    if (len > 0) target[len - 1] = '\0';
                } else if (k == KEY_ENTER) {
                    wiz_step = 4;
                } else if (k == KEY_ESCAPE) {
                    wiz_step = 2;
                } else if (k >= 33 && k <= 126 && k != '=' && len < 22) {
                    target[len] = (char)k;
                    target[len + 1] = '\0';
                }
            } else if (wiz_step == 5) {
                if (k == KEY_ESCAPE) { result = SETUP_RESULT_INSTALLED; running = 0; }
                else if (k == KEY_ENTER) { reboot_system(); }
            }
        }

        // 2. Mouse / TouchPad
        mouse_state_t mst;
        mouse_get_state(&mst);
        int mx = mst.x, my = mst.y;
        int clicked = (mst.left_button && !prev_left);
        prev_left = mst.left_button;

        if (clicked) {
            if (wiz_step == 0) {
                if (mx >= cx && mx <= cx + cw && my >= cy + 236 && my <= cy + 276) {
                    wiz_step = 1;
                    sound_play_sfx(SFX_CLICK);
                } else if (mx >= cx && mx <= cx + (cw - 12) / 2 && my >= cy + 292 && my <= cy + 326) {
                    result = SETUP_RESULT_LIVE_GUI;
                    running = 0;
                    sound_play_sfx(SFX_CLICK);
                } else if (mx >= cx + (cw + 12) / 2 && mx <= cx + cw && my >= cy + 292 && my <= cy + 326) {
                    result = SETUP_RESULT_LIVE_SHELL;
                    running = 0;
                    sound_play_sfx(SFX_CLICK);
                }
            } else if (wiz_step == 1) {
                if (mx >= cx && mx <= cx + 110 && my >= btn_y && my <= btn_y + 28) {
                    wiz_step = 0; sound_play_sfx(SFX_CLICK);
                } else if (mx >= cx + cw - 130 && mx <= cx + cw && my >= btn_y && my <= btn_y + 28) {
                    wiz_step = 2; sound_play_sfx(SFX_CLICK);
                }
            } else if (wiz_step == 2) {
                int list_y = cy + 54;
                int dcount = disk_get_count();
                for (int i = 0; i < dcount && i < 6; i++) {
                    int ry = list_y + 6 + i * 30;
                    if (mx >= cx + 3 && mx <= cx + cw - 3 && my >= ry && my <= ry + 26) {
                        sel_disk_id = i;
                        sound_play_sfx(SFX_CLICK);
                    }
                }
                int cby = list_y + 190 + 12 + 56;
                if (mx >= cx && mx <= cx + cw && my >= cby - 2 && my <= cby + 20) {
                    confirm_wipe = !confirm_wipe;
                    sound_play_sfx(SFX_CLICK);
                }
                if (mx >= cx && mx <= cx + 110 && my >= btn_y && my <= btn_y + 28) {
                    wiz_step = 1; sound_play_sfx(SFX_CLICK);
                } else if (dcount > 0 && confirm_wipe &&
                           mx >= cx + cw - 130 && mx <= cx + cw && my >= btn_y && my <= btn_y + 28) {
                    wiz_step = 3; sound_play_sfx(SFX_CLICK);
                }
            } else if (wiz_step == 3) {
                if (mx >= cx && mx <= cx + cw && my >= cy + 58 && my <= cy + 84) active_input = 0;
                else if (mx >= cx && mx <= cx + cw && my >= cy + 118 && my <= cy + 144) active_input = 1;
                else if (mx >= cx && mx <= cx + (cw - 12) / 2 && my >= cy + 184 && my <= cy + 212) {
                    cfg_boot_gui = 0; sound_play_sfx(SFX_CLICK);
                } else if (mx >= cx + (cw + 12) / 2 && mx <= cx + cw && my >= cy + 184 && my <= cy + 212) {
                    cfg_boot_gui = 1; sound_play_sfx(SFX_CLICK);
                } else if (my >= cy + 252 && my <= cy + 280) {
                    int pw = (cw - 16) / 3;
                    if (mx >= cx && mx <= cx + pw) cfg_power = 0;
                    else if (mx >= cx + pw + 8 && mx <= cx + pw * 2 + 8) cfg_power = 1;
                    else if (mx >= cx + (pw + 8) * 2 && mx <= cx + cw) cfg_power = 2;
                    sound_play_sfx(SFX_CLICK);
                } else if (mx >= cx && mx <= cx + 110 && my >= btn_y && my <= btn_y + 28) {
                    wiz_step = 2; sound_play_sfx(SFX_CLICK);
                } else if (mx >= cx + cw - 165 && mx <= cx + cw && my >= btn_y && my <= btn_y + 28) {
                    wiz_step = 4; sound_play_sfx(SFX_CLICK);
                }
            } else if (wiz_step == 5) {
                if (mx >= cx && mx <= cx + 180 && my >= btn_y && my <= btn_y + 28) {
                    result = SETUP_RESULT_INSTALLED;
                    running = 0;
                } else if (mx >= cx + cw - 165 && mx <= cx + cw && my >= btn_y && my <= btn_y + 28) {
                    reboot_system();
                }
            }
        }

        // 3. Se entrou no Passo 4, executa a instalacao real com progresso visual ao vivo!
        if (wiz_step == 4) {
            wiz_log_count = 0;
            wiz_progress_pct = 0;
            wiz_install_err = setup_install_to_disk(sel_disk_id, cfg_user, cfg_host,
                                                    cfg_boot_gui, cfg_power,
                                                    setup_progress_visual_cb);
            if (wiz_install_err == 0) {
                sound_play_sfx(SFX_SUCCESS);
            } else {
                sound_play_sfx(SFX_ALERT);
            }
            sleep(300);
            wiz_step = 5;
        }

        // 4. Renderiza frame + cursor
        draw_setup_backdrop_and_frame();
        render_setup_content();
        draw_setup_cursor(mx, my);
        gfx_mark_full_dirty();
        gfx_present();

        sleep(15);
    }

    gfx_shutdown();
    keyboard_flush();
    mouse_flush_events();
    vga_clear();
    return result;
}
