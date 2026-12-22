#include <emulator/gameboy.h>
#define PEANUT_GB_12_COLOUR 0
#include <emulator/peanut_gb.h>
#include <gui/gui.h>
#include <gui/font8x8.h>
#include <drivers/fb.h>
#include <drivers/vga.h>
#include <drivers/keyboard.h>
#include <arch/i386/timer.h>
#include <kernel/kheap.h>
#include <fs/migfs.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>
#include <libc/string.h>

// Contexto estatico do Peanut-GB e buffers
#define GB_SRAM_SIZE 32768
static struct gb_s* gb_inst_ptr = NULL;
#define gb_inst (*gb_inst_ptr)
static uint8_t* gb_rom_ptr = NULL;
static size_t   gb_rom_sz = 0;
static uint8_t* gb_sram_buf = NULL;
static char     gb_current_rom[MIGFS_MAX_FILENAME] = {0};
static char     gb_save_name[MIGFS_MAX_FILENAME] = {0};
static int      gb_sram_is_dirty = 0;
static uint32_t* gb_fb = NULL;
static int      gb_fb_w = 640;
static int      gb_fb_h = 480;
static int      gb_scale = 2;

// Paletas de Cores do Game Boy (4 tonalidades)
// 0: DMG Classic Olive Green
static const uint32_t palette_dmg[4] = {
    0xFF9BBC0F, // 0: White / Light Olive
    0xFF8BAC0F, // 1: Light Green
    0xFF306230, // 2: Dark Green
    0xFF0F380F  // 3: Black / Dark Olive
};

// 1: Game Boy Pocket (Preto e Branco)
static const uint32_t palette_pocket[4] = {
    0xFFFFFFFF,
    0xFFAAAAAA,
    0xFF555555,
    0xFF000000
};

// 2: Super Game Boy Fire Red
static const uint32_t palette_fire_red[4] = {
    0xFFFFF8D0,
    0xFFF88850,
    0xFFC83838,
    0xFF481818
};

// 3: Cyber Cyan / Blue
static const uint32_t palette_cyan[4] = {
    0xFFE0FFFF,
    0xFF00D8FF,
    0xFF0058A8,
    0xFF001838
};

static int active_palette_idx = 0;

// Callbacks do Peanut-GB
static uint8_t gb_rom_read_cb(struct gb_s *gb, const uint_fast32_t addr) {
    (void)gb;
    if (addr < gb_rom_sz && gb_rom_ptr != NULL) {
        return gb_rom_ptr[addr];
    }
    return 0xFF;
}

static uint8_t gb_cart_ram_read_cb(struct gb_s *gb, const uint_fast32_t addr) {
    (void)gb;
    if (addr < GB_SRAM_SIZE && gb_sram_buf != NULL) {
        return gb_sram_buf[addr];
    }
    return 0xFF;
}

static void gb_cart_ram_write_cb(struct gb_s *gb, const uint_fast32_t addr, const uint8_t val) {
    (void)gb;
    if (addr < GB_SRAM_SIZE && gb_sram_buf != NULL) {
        gb_sram_buf[addr] = val;
        gb_sram_is_dirty = 1;
    }
}

static void gb_error_cb(struct gb_s *gb, const enum gb_error_e err, const uint_fast16_t val) {
    (void)gb;
    (void)err;
    (void)val;
}

static void gb_draw_str(int x, int y, const char* str, uint32_t color) {
    if (!gb_fb || !str) return;
    int cx = x;
    while (*str) {
        unsigned char uc = (unsigned char)*str++;
        if (uc > 127) uc = ' ';
        const uint8_t* glyph = font8x8_basic[uc];
        for (int r = 0; r < 8; r++) {
            int py1 = y + r * 2;
            if (py1 < 0 || py1 + 1 >= gb_fb_h) continue;
            uint8_t bits = glyph[r];
            for (int c = 0; c < 8; c++) {
                if (bits & (1 << (7 - c))) {
                    int px = cx + c;
                    if (px >= 0 && px < gb_fb_w) {
                        gb_fb[py1 * gb_fb_w + px] = color;
                        gb_fb[(py1 + 1) * gb_fb_w + px] = color;
                    }
                }
            }
        }
        cx += 8;
    }
}

// Callback de Renderizacao de Scanline (160x144 pixels) escalada dinamicamente (2x ou 3x)
static void gb_lcd_draw_line_cb(struct gb_s *gb, const uint8_t *pixels, const uint_fast8_t line) {
    (void)gb;
    if (!gb_fb || line >= LCD_HEIGHT) return;

    const uint32_t* pal = palette_dmg;
    if (active_palette_idx == 1) pal = palette_pocket;
    else if (active_palette_idx == 2) pal = palette_fire_red;
    else if (active_palette_idx == 3) pal = palette_cyan;

    int sc = gb_scale;
    int base_x = (gb_fb_w - (LCD_WIDTH * sc)) / 2;
    int base_y = (gb_fb_h - (LCD_HEIGHT * sc)) / 2;

    for (int x = 0; x < LCD_WIDTH; x++) {
        uint32_t px_color = pal[pixels[x] & 0x03];
        int px0 = base_x + x * sc;
        for (int sy = 0; sy < sc; sy++) {
            uint32_t* dst = &gb_fb[(base_y + line * sc + sy) * gb_fb_w + px0];
            for (int sx = 0; sx < sc; sx++) {
                dst[sx] = px_color;
            }
        }
    }
}

int gameboy_sync_save(void) {
    if (gb_sram_is_dirty && gb_save_name[0] != '\0' && gb_sram_buf) {
        int ret = migfs_write(gb_save_name, (const char*)gb_sram_buf, GB_SRAM_SIZE);
        if (ret != 0) return ret; // Continua pendente para a proxima tentativa
        gb_sram_is_dirty = 0;
    }
    return 0;
}

static void draw_retro_bezel(const char* game_title) {
    for (int y = 0; y < gb_fb_h; y++) {
        uint32_t col = (y < 28) ? 0xFF181818 : 0xFF2B2B2B;
        uint32_t* row = &gb_fb[y * gb_fb_w];
        for (int x = 0; x < gb_fb_w; x++) {
            row[x] = col;
        }
    }

    int bx = (gb_fb_w - (LCD_WIDTH * gb_scale)) / 2 - 10;
    int by = (gb_fb_h - (LCD_HEIGHT * gb_scale)) / 2 - 10;
    int bw = (LCD_WIDTH * gb_scale) + 20;
    int bh = (LCD_HEIGHT * gb_scale) + 20;

    for (int y = by; y < by + bh; y++) {
        if (y < 0 || y >= gb_fb_h) continue;
        for (int x = bx; x < bx + bw; x++) {
            if (x < 0 || x >= gb_fb_w) continue;
            gb_fb[y * gb_fb_w + x] = 0xFF101010;
        }
    }

    gb_draw_str(16, 6, "migBoy Emulator (Peanut-GB)", 0xFF00D8FF);
    if (game_title) gb_draw_str(gb_fb_w / 2, 6, game_title, 0xFFFFFF00);

    gb_draw_str(24, gb_fb_h - 40, "[Setas / WASD] D-Pad   [Z/J] A   [X/K] B   [Enter] Start   [Espaco/C] Select", 0xFFFFFFFF);
    gb_draw_str(24, gb_fb_h - 20, "[1-4] Paleta   [P] Salvar no Disco ATA   [ESC / Q] Sair", 0xFFAAAAAA);
}

void gameboy_print_cart_info(const char* rom_filename) {
    migfs_file_t* f = migfs_open(rom_filename);
    if (!f || !f->data || f->size < 0x150) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("Erro: arquivo de ROM '");
        vga_puts(rom_filename);
        vga_puts("' nao encontrado ou invalido no disco MIGFS.\n");
        return;
    }

    char title[17] = {0};
    for (int i = 0; i < 16; i++) {
        char c = (char)f->data[0x134 + i];
        if (c >= ' ' && c <= '_') title[i] = c;
        else break;
    }

    char sz_buf[32];
    itoa((int)f->size, sz_buf, 10);

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("\nInformacoes do Cartucho Game Boy:\n");
    vga_puts("  Arquivo:     "); vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK); vga_puts(f->name); vga_putc('\n');
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("  Titulo:      "); vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK); vga_puts(title[0] ? title : "DESCONHECIDO"); vga_putc('\n');
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("  Tamanho:     "); vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK); vga_puts(sz_buf); vga_puts(" Bytes\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("  Tipo MBC:    "); vga_set_color(VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
    uint8_t cart_type = f->data[0x147];
    if (cart_type == 0x00) vga_puts("ROM Only (Sem MBC)\n");
    else if (cart_type >= 0x01 && cart_type <= 0x03) vga_puts("MBC1 (Pokemon Red/Blue/Yellow)\n");
    else if (cart_type >= 0x05 && cart_type <= 0x06) vga_puts("MBC2\n");
    else if (cart_type >= 0x0F && cart_type <= 0x13) vga_puts("MBC3 com RTC / SRAM (Pokemon Gold/Silver)\n");
    else if (cart_type >= 0x19 && cart_type <= 0x1E) vga_puts("MBC5\n");
    else vga_puts("Mapeador Especial\n");
}

int gameboy_launch(const char* rom_filename) {
    migfs_file_t* f = migfs_open(rom_filename);
    if (!f || !f->data || f->size < 0x150) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("Erro: ROM '");
        vga_puts(rom_filename);
        vga_puts("' nao encontrada no disco persistente MIGFS!\n");
        vga_puts("Dica: grave o arquivo .gb no disco para iniciar o emulador.\n");
        return -1;
    }

    // Carrega ROM na memoria
    if (gb_rom_ptr) {
        kfree(gb_rom_ptr);
        gb_rom_ptr = NULL;
    }

    if (!gb_inst_ptr) {
        gb_inst_ptr = (struct gb_s*)kmalloc(sizeof(struct gb_s));
    }
    if (!gb_sram_buf) {
        gb_sram_buf = (uint8_t*)kmalloc(GB_SRAM_SIZE);
    }
    if (!gb_inst_ptr || !gb_sram_buf) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("Erro: memoria insuficiente para o emulador Game Boy.\n");
        if (gb_inst_ptr) { kfree(gb_inst_ptr); gb_inst_ptr = NULL; }
        if (gb_sram_buf) { kfree(gb_sram_buf); gb_sram_buf = NULL; }
        return -2;
    }

    gb_rom_ptr = (uint8_t*)kmalloc(f->size);
    if (!gb_rom_ptr) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("Erro: memoria insuficiente no Heap para alocar a ROM.\n");
        if (gb_inst_ptr) { kfree(gb_inst_ptr); gb_inst_ptr = NULL; }
        if (gb_sram_buf) { kfree(gb_sram_buf); gb_sram_buf = NULL; }
        return -2;
    }

    memcpy(gb_rom_ptr, f->data, f->size);
    gb_rom_sz = f->size;
    strncpy(gb_current_rom, rom_filename, MIGFS_MAX_FILENAME - 1);

    // Prepara nome do save (ex: pokemon.gb -> pokemon.sav)
    strncpy(gb_save_name, rom_filename, MIGFS_MAX_FILENAME - 5);
    char* dot = strrchr(gb_save_name, '.');
    if (dot) strcpy(dot, ".sav");
    else strcat(gb_save_name, ".sav");

    // Limpa e restaura SRAM do save anterior se existir no disco ATA
    memset(gb_sram_buf, 0, GB_SRAM_SIZE);
    gb_sram_is_dirty = 0;
    migfs_file_t* sav = migfs_open(gb_save_name);
    if (sav && sav->data && sav->size > 0) {
        size_t to_copy = (sav->size < GB_SRAM_SIZE) ? sav->size : GB_SRAM_SIZE;
        memcpy(gb_sram_buf, sav->data, to_copy);
    }

    // Inicializa o nucleo do Peanut-GB
    enum gb_init_error_e err = gb_init(&gb_inst, gb_rom_read_cb, gb_cart_ram_read_cb, gb_cart_ram_write_cb, gb_error_cb, NULL);
    if (err != GB_INIT_NO_ERROR) {
        kfree(gb_rom_ptr);
        gb_rom_ptr = NULL;
        if (gb_inst_ptr) { kfree(gb_inst_ptr); gb_inst_ptr = NULL; }
        if (gb_sram_buf) { kfree(gb_sram_buf); gb_sram_buf = NULL; }
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("Erro ao inicializar Peanut-GB (codigo: ");
        char ebuf[16];
        itoa(err, ebuf, 10);
        vga_puts(ebuf);
        vga_puts(").\n");
        return -3;
    }

    gb_init_lcd(&gb_inst, gb_lcd_draw_line_cb);

    char game_title[32] = {0};
    gb_get_rom_name(&gb_inst, game_title);

    // Aloca backbuffer na resolucao ativa do framebuffer (auto-escala para 1080p/2K/768p/480p!)
    gb_fb_w = (int)fb_get_width();
    gb_fb_h = (int)fb_get_height();
    if (gb_fb_w >= 1800 && gb_fb_h >= 1000) gb_scale = 5;
    else if (gb_fb_w >= 1200 && gb_fb_h >= 700) gb_scale = 4;
    else if (gb_fb_w >= 640 && gb_fb_h >= 540) gb_scale = 3;
    else gb_scale = 2;

    gb_fb = (uint32_t*)kmalloc((size_t)gb_fb_w * (size_t)gb_fb_h * 4);
    if (!gb_fb) {
        kfree(gb_rom_ptr);
        gb_rom_ptr = NULL;
        return -4;
    }

    vga_set_mouse_visible(0);
    keyboard_flush();

    draw_retro_bezel(game_title[0] ? game_title : rom_filename);

    int running = 1;
    uint32_t last_sync_tick = timer_get_ticks();

    // Inicializa joypad com todos os botoes liberados (1 = solto)
    gb_inst.direct.joypad = 0xFF;

    while (running) {
        // Processa Teclado
        key_event_t kev;
        while (keyboard_poll_event(&kev)) {
            int pressed = kev.pressed;
            unsigned char key = kev.key;
            if (pressed) {
                if (key == KEY_ESCAPE || key == 'q' || key == 'Q') {
                    running = 0;
                } else if (key == KEY_UP_ARROW || key == 'w' || key == 'W') {
                    gb_inst.direct.joypad_bits.up = 0;
                } else if (key == KEY_DOWN_ARROW || key == 's' || key == 'S') {
                    gb_inst.direct.joypad_bits.down = 0;
                } else if (key == KEY_LEFT_ARROW || key == 'a' || key == 'A') {
                    gb_inst.direct.joypad_bits.left = 0;
                } else if (key == KEY_RIGHT_ARROW || key == 'd' || key == 'D') {
                    gb_inst.direct.joypad_bits.right = 0;
                } else if (key == 'z' || key == 'Z' || key == 'j' || key == 'J') {
                    gb_inst.direct.joypad_bits.a = 0;
                } else if (key == 'x' || key == 'X' || key == 'k' || key == 'K') {
                    gb_inst.direct.joypad_bits.b = 0;
                } else if (key == KEY_ENTER) {
                    gb_inst.direct.joypad_bits.start = 0;
                } else if (key == ' ' || key == KEY_BACKSPACE || key == 'c' || key == 'C') {
                    gb_inst.direct.joypad_bits.select = 0;
                } else if (key == '1') {
                    active_palette_idx = 0;
                } else if (key == '2') {
                    active_palette_idx = 1;
                } else if (key == '3') {
                    active_palette_idx = 2;
                } else if (key == '4') {
                    active_palette_idx = 3;
                } else if (key == 'p' || key == 'P') {
                    gameboy_sync_save();
                }
            } else {
                if (key == KEY_UP_ARROW || key == 'w' || key == 'W') {
                    gb_inst.direct.joypad_bits.up = 1;
                } else if (key == KEY_DOWN_ARROW || key == 's' || key == 'S') {
                    gb_inst.direct.joypad_bits.down = 1;
                } else if (key == KEY_LEFT_ARROW || key == 'a' || key == 'A') {
                    gb_inst.direct.joypad_bits.left = 1;
                } else if (key == KEY_RIGHT_ARROW || key == 'd' || key == 'D') {
                    gb_inst.direct.joypad_bits.right = 1;
                } else if (key == 'z' || key == 'Z' || key == 'j' || key == 'J') {
                    gb_inst.direct.joypad_bits.a = 1;
                } else if (key == 'x' || key == 'X' || key == 'k' || key == 'K') {
                    gb_inst.direct.joypad_bits.b = 1;
                } else if (key == KEY_ENTER) {
                    gb_inst.direct.joypad_bits.start = 1;
                } else if (key == ' ' || key == KEY_BACKSPACE || key == 'c' || key == 'C') {
                    gb_inst.direct.joypad_bits.select = 1;
                }
            }
        }

        // Executa 1 frame da CPU e PPU do Game Boy (70.224 ciclos)
        gb_run_frame(&gb_inst);

        // Renderiza frame no Linear Framebuffer (VBE / BGA com SSE2 + PAT WC)
        fb_blit_full(gb_fb);

        // Auto-sync do Save Game para o disco ATA a cada 5 segundos se modificado
        uint32_t now = timer_get_ticks();
        if (now - last_sync_tick >= 500) {
            gameboy_sync_save();
            last_sync_tick = now;
        }

        sleep(10);
    }

    // Salva progresso final no disco ATA antes de fechar
    gameboy_sync_save();

    keyboard_flush();
    kfree(gb_fb);
    gb_fb = NULL;
    kfree(gb_rom_ptr);
    gb_rom_ptr = NULL;
    if (gb_inst_ptr) {
        kfree(gb_inst_ptr);
        gb_inst_ptr = NULL;
    }
    if (gb_sram_buf) {
        kfree(gb_sram_buf);
        gb_sram_buf = NULL;
    }

    vga_clear();
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts("Emulador de Game Boy encerrado. Save persistido com sucesso!\n\n");

    return 0;
}

// ============================================================
// Suporte a Execucao em Janela no Desktop / Ambiente Grafico
// ============================================================
#define GB_GUI_SCREEN_W 320
#define GB_GUI_SCREEN_H 288

static uint32_t* gb_gui_screen = NULL;
static char gb_gui_rom_title[32] = {0};
static int gb_gui_is_initialized = 0;

static void gb_lcd_draw_line_gui_cb(struct gb_s *gb, const uint8_t *pixels, const uint_fast8_t line) {
    (void)gb;
    if (!gb_gui_screen || line >= LCD_HEIGHT) return;

    const uint32_t* pal = palette_dmg;
    if (active_palette_idx == 1) pal = palette_pocket;
    else if (active_palette_idx == 2) pal = palette_fire_red;
    else if (active_palette_idx == 3) pal = palette_cyan;

    int y1 = line * 2;
    int y2 = y1 + 1;

    for (int x = 0; x < LCD_WIDTH; x++) {
        uint8_t color_idx = pixels[x] & 0x03;
        uint32_t px_color = pal[color_idx];

        int px1 = x * 2;
        int px2 = px1 + 1;

        gb_gui_screen[y1 * GB_GUI_SCREEN_W + px1] = px_color;
        gb_gui_screen[y1 * GB_GUI_SCREEN_W + px2] = px_color;
        gb_gui_screen[y2 * GB_GUI_SCREEN_W + px1] = px_color;
        gb_gui_screen[y2 * GB_GUI_SCREEN_W + px2] = px_color;
    }
}

int gameboy_gui_load_rom(const char* rom_filename) {
    if (!rom_filename || rom_filename[0] == '\0') return -1;

    // Se a mesma ROM ja esta carregada e o emulador rodando, nao reinicia o jogo
    if (gb_gui_is_initialized && strcmp(gb_current_rom, rom_filename) == 0) {
        return 0;
    }

    // Se havia outra ROM rodando, persiste o save anterior
    if (gb_gui_is_initialized) {
        gameboy_sync_save();
    }

    migfs_file_t* f = migfs_open(rom_filename);
    if (!f || !f->data || f->size < 0x150) {
        return -1;
    }

    if (!gb_inst_ptr) {
        gb_inst_ptr = (struct gb_s*)kmalloc(sizeof(struct gb_s));
    }
    if (!gb_sram_buf) {
        gb_sram_buf = (uint8_t*)kmalloc(GB_SRAM_SIZE);
    }
    if (!gb_gui_screen) {
        gb_gui_screen = (uint32_t*)kmalloc(GB_GUI_SCREEN_W * GB_GUI_SCREEN_H * sizeof(uint32_t));
    }

    if (!gb_inst_ptr || !gb_sram_buf || !gb_gui_screen) {
        return -2;
    }

    // Usa os dados da ROM diretamente do arquivo ja mapeado na RAM pelo MIGFS (economiza 1MB no Heap)
    gb_rom_ptr = (uint8_t*)f->data;
    gb_rom_sz = f->size;
    strncpy(gb_current_rom, rom_filename, MIGFS_MAX_FILENAME - 1);
    gb_current_rom[MIGFS_MAX_FILENAME - 1] = '\0';

    // Prepara nome do save persistente (ex: PokemonRed.gb -> PokemonRed.sav)
    strncpy(gb_save_name, rom_filename, MIGFS_MAX_FILENAME - 5);
    char* dot = strrchr(gb_save_name, '.');
    if (dot) strcpy(dot, ".sav");
    else strcat(gb_save_name, ".sav");

    // Limpa e restaura SRAM do save anterior se existir no disco ATA
    memset(gb_sram_buf, 0, GB_SRAM_SIZE);
    gb_sram_is_dirty = 0;
    migfs_file_t* sav = migfs_open(gb_save_name);
    if (sav && sav->data && sav->size > 0) {
        size_t to_copy = (sav->size < GB_SRAM_SIZE) ? sav->size : GB_SRAM_SIZE;
        memcpy(gb_sram_buf, sav->data, to_copy);
    }

    // Inicializa Peanut-GB
    enum gb_init_error_e err = gb_init(&gb_inst, gb_rom_read_cb, gb_cart_ram_read_cb, gb_cart_ram_write_cb, gb_error_cb, NULL);
    if (err != GB_INIT_NO_ERROR) {
        kfree(gb_rom_ptr);
        gb_rom_ptr = NULL;
        gb_gui_is_initialized = 0;
        return -3;
    }

    gb_init_lcd(&gb_inst, gb_lcd_draw_line_gui_cb);

    // Obtem nome interno do cartucho
    gb_gui_rom_title[0] = '\0';
    gb_get_rom_name(&gb_inst, gb_gui_rom_title);
    if (gb_gui_rom_title[0] == '\0') {
        strncpy(gb_gui_rom_title, rom_filename, sizeof(gb_gui_rom_title) - 1);
    }

    // Inicializa tela da GUI com cor de fundo da paleta
    for (int i = 0; i < GB_GUI_SCREEN_W * GB_GUI_SCREEN_H; i++) {
        gb_gui_screen[i] = palette_dmg[0];
    }

    // Inicializa joypad (1 = liberado)
    gb_inst.direct.joypad = 0xFF;

    gb_gui_is_initialized = 1;
    return 0;
}

void gameboy_gui_step_frame(void) {
    if (!gb_gui_is_initialized || !gb_inst_ptr) return;
    gb_run_frame(&gb_inst);
}

void gameboy_gui_handle_key(int pressed, unsigned char key) {
    if (!gb_gui_is_initialized || !gb_inst_ptr) return;

    if (pressed) {
        if (key == KEY_UP_ARROW || key == 'w' || key == 'W') {
            gb_inst.direct.joypad_bits.up = 0;
        } else if (key == KEY_DOWN_ARROW || key == 's' || key == 'S') {
            gb_inst.direct.joypad_bits.down = 0;
        } else if (key == KEY_LEFT_ARROW || key == 'a' || key == 'A') {
            gb_inst.direct.joypad_bits.left = 0;
        } else if (key == KEY_RIGHT_ARROW || key == 'd' || key == 'D') {
            gb_inst.direct.joypad_bits.right = 0;
        } else if (key == 'z' || key == 'Z' || key == 'j' || key == 'J') {
            gb_inst.direct.joypad_bits.a = 0;
        } else if (key == 'x' || key == 'X' || key == 'k' || key == 'K') {
            gb_inst.direct.joypad_bits.b = 0;
        } else if (key == KEY_ENTER) {
            gb_inst.direct.joypad_bits.start = 0;
        } else if (key == ' ' || key == KEY_BACKSPACE || key == 'c' || key == 'C') {
            gb_inst.direct.joypad_bits.select = 0;
        } else if (key == '1') {
            active_palette_idx = 0;
        } else if (key == '2') {
            active_palette_idx = 1;
        } else if (key == '3') {
            active_palette_idx = 2;
        } else if (key == '4') {
            active_palette_idx = 3;
        } else if (key == 'p' || key == 'P') {
            gameboy_sync_save();
        }
    } else {
        if (key == KEY_UP_ARROW || key == 'w' || key == 'W') {
            gb_inst.direct.joypad_bits.up = 1;
        } else if (key == KEY_DOWN_ARROW || key == 's' || key == 'S') {
            gb_inst.direct.joypad_bits.down = 1;
        } else if (key == KEY_LEFT_ARROW || key == 'a' || key == 'A') {
            gb_inst.direct.joypad_bits.left = 1;
        } else if (key == KEY_RIGHT_ARROW || key == 'd' || key == 'D') {
            gb_inst.direct.joypad_bits.right = 1;
        } else if (key == 'z' || key == 'Z' || key == 'j' || key == 'J') {
            gb_inst.direct.joypad_bits.a = 1;
        } else if (key == 'x' || key == 'X' || key == 'k' || key == 'K') {
            gb_inst.direct.joypad_bits.b = 1;
        } else if (key == KEY_ENTER) {
            gb_inst.direct.joypad_bits.start = 1;
        } else if (key == ' ' || key == KEY_BACKSPACE || key == 'c' || key == 'C') {
            gb_inst.direct.joypad_bits.select = 1;
        }
    }
}

const uint32_t* gameboy_gui_get_screen(void) {
    return gb_gui_screen;
}

int gameboy_gui_is_loaded(void) {
    return gb_gui_is_initialized;
}

const char* gameboy_gui_get_rom_title(void) {
    return gb_gui_rom_title[0] ? gb_gui_rom_title : gb_current_rom;
}

void gameboy_gui_cycle_palette(void) {
    active_palette_idx = (active_palette_idx + 1) % 4;
}

const char* gameboy_gui_get_palette_name(void) {
    switch (active_palette_idx) {
        case 0: return "DMG";
        case 1: return "Pocket";
        case 2: return "Fire Red";
        case 3: return "Cyan";
        default: return "DMG";
    }
}

void gameboy_gui_reset(void) {
    if (!gb_gui_is_initialized || !gb_rom_ptr) return;
    gb_init(&gb_inst, gb_rom_read_cb, gb_cart_ram_read_cb, gb_cart_ram_write_cb, gb_error_cb, NULL);
    gb_init_lcd(&gb_inst, gb_lcd_draw_line_gui_cb);
    gb_inst.direct.joypad = 0xFF;
}

void gameboy_gui_cleanup(void) {
    gameboy_sync_save();
    gb_rom_ptr = NULL;
    if (gb_gui_screen) {
        kfree(gb_gui_screen);
        gb_gui_screen = NULL;
    }
    if (gb_inst_ptr) {
        kfree(gb_inst_ptr);
        gb_inst_ptr = NULL;
    }
    if (gb_sram_buf) {
        kfree(gb_sram_buf);
        gb_sram_buf = NULL;
    }
    gb_gui_is_initialized = 0;
    gb_current_rom[0] = '\0';
    gb_gui_rom_title[0] = '\0';
}

