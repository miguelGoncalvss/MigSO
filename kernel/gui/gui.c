#include <gui/gui.h>
#include <gui/gfx.h>
#include <gui/app_sysmon.h>
#include <gui/app_net.h>
#include <gui/app_browser.h>
#include <net/net.h>
#include <net/net_sec.h>
#include <drivers/e1000.h>
#include <drivers/fb.h>
#include <drivers/gpu.h>
#include <drivers/vga.h>
#include <drivers/mouse.h>
#include <drivers/keyboard.h>
#include <drivers/rtc.h>
#include <drivers/sound.h>
#include <arch/i386/cpu.h>
#include <arch/i386/timer.h>
#include <arch/i386/reboot.h>
#include <kernel/kheap.h>
#include <kernel/pmm.h>
#include <fs/migfs.h>
#include <interpreter/txt_interp.h>
#include <games/snake.h>
#include <emulator/gameboy.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>
#include <gui/font8x8.h>

// Backbuffer dinamico gerenciado pelo modulo kernel/gui/gfx.c
#define backbuffer (gfx_get_backbuffer())

// Sprite 12x18 do cursor classico System 7
static const uint8_t cursor_sprite[18][12] = {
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

// Icone Hard Drive 24x18
static const uint8_t icon_hd_24x18[18][24] = {
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,1,1,2,1},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,1,1,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
    {0,1,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,1,0},
    {0,1,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,1,0},
    {0,0,1,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,0,0},
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

// Icone Pasta / Folder 24x18 (Estilo Mac OS System 7 Classic)
static const uint8_t icon_folder_24x18[18][24] = {
    {0,0,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,1,2,2,2,2,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {0,1,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,1,0},
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

// Icone TextEdit / Documento 24x18
static const uint8_t icon_edit_24x18[18][24] = {
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0},
    {0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,1,0,0,0,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,1,0,0,0,0},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0,0},
    {0,1,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,1,0,0,0,0},
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

// Icone Snake 24x18
static const uint8_t icon_snake_24x18[18][24] = {
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0},
    {1,2,2,1,1,1,1,2,2,2,2,2,2,1,1,1,1,2,2,2,2,2,2,1},
    {1,2,1,2,2,2,2,1,2,2,2,2,1,2,2,2,2,1,2,2,2,2,2,1},
    {1,2,1,2,2,2,2,1,2,2,2,2,1,2,2,2,2,1,2,2,2,2,2,1},
    {1,2,2,1,1,2,2,2,1,1,1,1,2,2,2,2,2,1,2,2,2,2,2,1},
    {1,2,2,2,2,1,1,2,2,2,2,2,2,2,2,2,2,1,2,2,2,2,2,1},
    {1,2,1,1,1,2,2,1,1,1,1,1,1,2,2,2,2,1,2,2,2,2,2,1},
    {1,2,1,2,2,1,2,2,2,2,2,2,2,1,2,2,2,1,2,2,2,2,2,1},
    {1,2,1,2,2,2,1,1,1,1,1,1,2,1,2,2,2,1,2,2,2,2,2,1},
    {1,2,1,1,1,1,2,2,2,2,2,2,1,1,2,2,2,1,2,2,2,2,2,1},
    {1,2,2,2,2,2,1,1,1,1,1,1,2,2,2,2,1,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,1,2,2,2,2,2,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {0,1,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,1,0},
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

// Icone Pokemon / Pokeball 24x18 (Estilo Mac OS System 7 Classic)
static const uint8_t icon_pokemon_24x18[18][24] = {
    {0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0},
    {0,0,0,0,0,1,1,4,4,4,4,4,4,4,4,4,4,1,1,0,0,0,0,0},
    {0,0,0,0,1,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,0,0,0,0},
    {0,0,0,1,4,4,2,2,4,4,4,4,4,4,4,4,4,4,4,4,1,0,0,0},
    {0,0,1,4,4,2,2,2,4,4,4,4,4,4,4,4,4,4,4,4,4,1,0,0},
    {0,1,4,4,4,4,2,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,0},
    {0,1,4,4,4,4,4,4,4,4,1,1,1,1,4,4,4,4,4,4,4,4,1,0},
    {1,1,1,1,1,1,1,1,1,1,1,2,2,1,1,1,1,1,1,1,1,1,1,1},
    {1,4,4,4,4,4,4,4,1,2,2,1,1,2,2,1,4,4,4,4,4,4,4,1},
    {1,2,2,2,2,2,2,2,1,2,2,1,1,2,2,1,2,2,2,2,2,2,2,1},
    {1,1,1,1,1,1,1,1,1,1,1,2,2,1,1,1,1,1,1,1,1,1,1,1},
    {0,1,2,2,2,2,2,2,2,2,1,1,1,1,2,2,2,2,2,2,2,2,1,0},
    {0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0},
    {0,0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0},
    {0,0,0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0},
    {0,0,0,0,1,3,3,3,3,3,3,3,3,3,3,3,3,3,3,1,0,0,0,0},
    {0,0,0,0,0,1,1,3,3,3,3,3,3,3,3,3,3,1,1,0,0,0,0,0},
    {0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0}
};

// Icone Desenho / MacPaint 24x18 (Estilo Mac OS System 7 Classic)
static const uint8_t icon_desenho_24x18[18][24] = {
    {0,0,0,0,0,1,1,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,1,1},
    {0,0,0,1,1,2,2,2,2,2,2,2,1,1,0,0,0,0,0,0,0,1,8,1},
    {0,0,1,2,2,2,4,4,2,2,2,2,2,2,1,0,0,0,0,0,1,8,8,1},
    {0,1,2,2,2,4,4,4,2,2,5,5,2,2,2,1,0,0,0,1,9,9,1,0},
    {0,1,2,2,2,2,4,2,2,5,5,5,2,2,2,1,0,0,1,9,9,1,0,0},
    {1,2,2,2,2,2,2,2,2,2,5,2,2,2,2,2,1,0,1,9,1,0,0,0},
    {1,2,2,6,6,2,2,2,2,2,2,2,2,2,2,2,1,1,9,1,0,0,0,0},
    {1,2,6,6,6,2,2,2,2,2,2,2,2,2,2,1,9,9,1,0,0,0,0,0},
    {1,2,2,6,2,2,2,2,2,2,2,2,2,2,1,9,9,1,0,0,0,0,0,0},
    {1,2,2,2,2,2,2,7,7,2,2,1,1,1,9,9,1,0,0,0,0,0,0,0},
    {1,2,2,2,2,2,7,7,7,2,1,3,3,1,9,1,0,0,0,0,0,0,0,0},
    {0,1,2,2,2,2,2,7,2,1,3,3,3,1,1,0,0,0,0,0,0,0,0,0},
    {0,1,2,2,2,2,2,2,2,1,3,3,3,1,0,0,0,0,0,0,0,0,0,0},
    {0,0,1,2,2,2,2,2,2,2,1,1,1,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,1,1,2,2,2,2,2,1,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,1,1,1,1,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

// Icone Terminal / CLI 24x18
static const uint8_t icon_term_24x18[18][24] = {
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1,0},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,1},
    {1,2,1,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,2,1},
    {1,2,1,4,2,2,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,2,1},
    {1,2,1,4,4,2,2,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,2,1},
    {1,2,1,4,4,4,2,2,4,4,4,4,4,4,4,4,4,4,4,4,4,1,2,1},
    {1,2,1,4,4,2,2,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,2,1},
    {1,2,1,4,2,2,4,4,4,4,2,2,2,2,2,4,4,4,4,4,4,1,2,1},
    {1,2,1,4,4,4,4,4,4,4,2,2,2,2,2,4,4,4,4,4,4,1,2,1},
    {1,2,1,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,2,1},
    {1,2,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,2,1},
    {1,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,2,1},
    {0,1,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,1,0},
    {0,0,1,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,4,1,0,0},
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

// Icone Lixeira 20x22
static const uint8_t icon_trash_20x22[22][20] = {
    {0,0,0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0,0,0},
    {0,0,0,1,1,1,2,2,2,2,2,2,2,2,1,1,1,0,0,0},
    {0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0},
    {0,0,0,1,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,1,2,1,2,1,2,1,2,1,2,2,1,0,0,0},
    {0,0,0,1,2,2,2,2,2,2,2,2,2,2,2,2,1,0,0,0},
    {0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,1,0,0,0,0},
    {0,0,0,0,0,1,4,4,4,4,4,4,4,4,1,0,0,0,0,0},
    {0,0,0,0,0,0,1,1,1,1,1,1,1,1,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

static void draw_desktop_background(void) {
    // Padrao 50% Gray Stipple classico do Mac OS System 7 adaptado a resolucao dinamica
    static uint32_t pattern_even[GUI_MAX_WIDTH];
    static uint32_t pattern_odd[GUI_MAX_WIDTH];
    static int last_w = 0;

    int stride = GUI_WIDTH;
    int gw = (stride > GUI_MAX_WIDTH) ? GUI_MAX_WIDTH : stride;
    int gh = GUI_HEIGHT;

    if (last_w != gw) {
        for (int x = 0; x < gw; x++) {
            pattern_even[x] = (x % 2 == 0) ? GUI_COLOR_LIGHT_GRAY : GUI_COLOR_WHITE;
            pattern_odd[x]  = (x % 2 == 0) ? GUI_COLOR_WHITE : GUI_COLOR_LIGHT_GRAY;
        }
        last_w = gw;
    }

    uint32_t* bb = backbuffer;
    for (int y = 0; y < gh; y++) {
        uint32_t* dst = &bb[(size_t)y * (size_t)stride];
        const uint32_t* src = (y % 2 == 0) ? pattern_even : pattern_odd;
        memcpy(dst, src, (size_t)gw * sizeof(uint32_t));
    }
}

static void draw_icon_24x18(int x, int y, const uint8_t icon[18][24]) {
    uint32_t pal[5] = {0, GUI_COLOR_BLACK, GUI_COLOR_WHITE, GUI_COLOR_MID_GRAY, GUI_COLOR_DARK_GRAY};
    for (int j = 0; j < 18; j++) {
        for (int i = 0; i < 24; i++) {
            uint8_t px = icon[j][i];
            if (px > 0 && px < 5) {
                gui_draw_pixel(x + i, y + j, pal[px]);
            }
        }
    }
}

static void draw_icon_folder_24x18(int x, int y, const uint8_t icon[18][24]) {
    uint32_t pal[5] = {0, GUI_COLOR_BLACK, 0x00FFCC00, 0x00CC9900, GUI_COLOR_DARK_GRAY};
    for (int j = 0; j < 18; j++) {
        for (int i = 0; i < 24; i++) {
            uint8_t px = icon[j][i];
            if (px > 0 && px < 5) {
                gui_draw_pixel(x + i, y + j, pal[px]);
            }
        }
    }
}

static void draw_icon_trash_20x22(int x, int y, const uint8_t icon[22][20]) {
    uint32_t pal[5] = {0, GUI_COLOR_BLACK, GUI_COLOR_WHITE, GUI_COLOR_MID_GRAY, GUI_COLOR_DARK_GRAY};
    for (int j = 0; j < 22; j++) {
        for (int i = 0; i < 20; i++) {
            uint8_t px = icon[j][i];
            if (px > 0 && px < 5) {
                gui_draw_pixel(x + i, y + j, pal[px]);
            }
        }
    }
}

static void draw_icon_desenho_24x18(int x, int y, const uint8_t icon[18][24]) {
    // 0: trans, 1: preto, 2: madeira clara paleta, 3: furo branco, 4: vermelho, 5: azul, 6: amarelo, 7: verde, 8: ponta pincel, 9: cabo pincel
    uint32_t pal[10] = {
        0,
        GUI_COLOR_BLACK,
        0x00FFE0A0,
        GUI_COLOR_WHITE,
        0x00DD2222,
        0x002266DD,
        0x00FFCC00,
        0x0022AA22,
        0x00333333,
        0x00885522
    };
    for (int j = 0; j < 18; j++) {
        for (int i = 0; i < 24; i++) {
            uint8_t px = icon[j][i];
            if (px > 0 && px < 10) {
                gui_draw_pixel(x + i, y + j, pal[px]);
            }
        }
    }
}

// Icone Globo Web (migBrowser 24x18)
static const uint8_t icon_browser_24x18[18][24] = {
    {0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0},
    {0,0,0,0,0,1,1,5,5,5,1,5,5,1,5,5,5,1,1,0,0,0,0,0},
    {0,0,0,0,1,5,5,7,7,1,5,5,5,5,1,7,5,5,5,1,0,0,0,0},
    {0,0,0,1,5,7,7,7,1,5,5,7,7,5,5,1,7,7,5,5,1,0,0,0},
    {0,0,0,1,5,7,7,1,5,5,7,7,7,5,5,5,1,7,5,5,1,0,0,0},
    {0,0,1,5,5,5,1,5,5,7,7,7,5,5,5,5,5,1,5,5,5,1,0,0},
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,0,1,5,5,5,1,5,5,5,7,7,7,7,5,5,5,1,5,5,5,1,0,0},
    {0,0,1,5,5,5,1,5,5,5,5,7,7,7,5,5,5,1,5,7,5,1,0,0},
    {0,0,1,5,5,5,1,5,5,5,5,7,7,5,5,5,5,1,7,7,5,1,0,0},
    {0,0,1,5,5,5,1,5,5,5,5,5,5,5,5,5,5,1,7,5,5,1,0,0},
    {0,0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,0},
    {0,0,1,5,5,5,1,5,5,5,5,5,5,5,5,5,5,1,5,5,5,1,0,0},
    {0,0,0,1,5,5,5,1,5,5,5,7,7,5,5,5,1,5,5,5,1,0,0,0},
    {0,0,0,1,5,5,5,5,1,5,5,7,5,5,5,1,5,5,5,5,1,0,0,0},
    {0,0,0,0,1,5,5,5,5,1,5,5,5,5,1,5,5,5,5,1,0,0,0,0},
    {0,0,0,0,0,1,1,5,5,5,1,5,5,1,5,5,5,1,1,0,0,0,0,0},
    {0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,0,0,0,0,0,0,0}
};

static void draw_menu_bar(int active_menu) {
    gui_draw_rect_fill(0, 0, GUI_WIDTH, 20, GUI_COLOR_WHITE);
    gui_draw_line_h(0, 20, GUI_WIDTH, GUI_COLOR_BLACK);

    // Apple / migOS Logo + Botoes do Cabecalho Superior (todos funcionais)
    gui_draw_char(8, 2, 1, GUI_COLOR_BLACK);
    gui_draw_string(24, 2, "migOS", GUI_COLOR_BLACK);
    gui_draw_string(84, 2, "File", GUI_COLOR_BLACK);
    gui_draw_string(136, 2, "Edit", GUI_COLOR_BLACK);
    gui_draw_string(188, 2, "View", GUI_COLOR_BLACK);
    gui_draw_string(240, 2, "Special", GUI_COLOR_BLACK);
    gui_draw_string(316, 2, "Help", GUI_COLOR_BLACK);
    gui_draw_line_v(358, 3, 14, GUI_COLOR_MID_GRAY);
    gui_draw_string(368, 2, "System Monitor", GUI_COLOR_ACCENT_BLUE);

    // Indicador de Rede ao vivo no Cabecalho Superior (ao lado do Relogio RTC)
    const net_state_t* ns = net_get_state();
    int net_btn_x = GUI_WIDTH - 178;
    int net_btn_w = 90;
    const char* net_lbl = ns->connected ? "NET: ON" : "NET: OFF";
    uint32_t dot_col = ns->connected ? 0x0000BB00 : 0x00CC0000;
    if (active_menu == 9) {
        gui_draw_rect_fill(net_btn_x, 0, net_btn_w, 20, GUI_COLOR_BLACK);
        gui_draw_rect_fill(net_btn_x + 6, 6, 8, 8, dot_col);
        gui_draw_string(net_btn_x + 18, 2, net_lbl, GUI_COLOR_WHITE);
    } else {
        gui_draw_line_v(net_btn_x - 2, 3, 14, GUI_COLOR_MID_GRAY);
        gui_draw_rect_fill(net_btn_x + 6, 6, 8, 8, dot_col);
        gui_draw_string(net_btn_x + 18, 2, net_lbl, ns->connected ? 0x00007700 : 0x00AA0000);
    }
    gui_draw_line_v(GUI_WIDTH - 86, 3, 14, GUI_COLOR_MID_GRAY);

    // Relogio Real CMOS / RTC no canto superior direito
    char rtc_time_str[16];
    rtc_format_time_full(rtc_time_str, sizeof(rtc_time_str));
    gui_draw_string(GUI_WIDTH - 76, 2, rtc_time_str, GUI_COLOR_BLACK);

    // Destaque do menu ativo selecionado
    if (active_menu == 1) { // Menu migOS
        gui_draw_rect_fill(4, 0, 68, 20, GUI_COLOR_BLACK);
        gui_draw_char(8, 2, 1, GUI_COLOR_WHITE);
        gui_draw_string(24, 2, "migOS", GUI_COLOR_WHITE);
    } else if (active_menu == 3) { // Menu File
        gui_draw_rect_fill(76, 0, 48, 20, GUI_COLOR_BLACK);
        gui_draw_string(84, 2, "File", GUI_COLOR_WHITE);
    } else if (active_menu == 5) { // Menu Edit
        gui_draw_rect_fill(128, 0, 48, 20, GUI_COLOR_BLACK);
        gui_draw_string(136, 2, "Edit", GUI_COLOR_WHITE);
    } else if (active_menu == 6) { // Menu View
        gui_draw_rect_fill(180, 0, 48, 20, GUI_COLOR_BLACK);
        gui_draw_string(188, 2, "View", GUI_COLOR_WHITE);
    } else if (active_menu == 2) { // Menu Special
        gui_draw_rect_fill(232, 0, 72, 20, GUI_COLOR_BLACK);
        gui_draw_string(240, 2, "Special", GUI_COLOR_WHITE);
    } else if (active_menu == 7) { // Menu Help
        gui_draw_rect_fill(308, 0, 48, 20, GUI_COLOR_BLACK);
        gui_draw_string(316, 2, "Help", GUI_COLOR_WHITE);
    } else if (active_menu == 8) { // Menu System Monitor (Header)
        gui_draw_rect_fill(360, 0, 128, 20, GUI_COLOR_BLACK);
        gui_draw_string(368, 2, "System Monitor", GUI_COLOR_WHITE);
    } else if (active_menu == 4) { // Menu Relogio / RTC
        gui_draw_rect_fill(GUI_WIDTH - 82, 0, 80, 20, GUI_COLOR_BLACK);
        gui_draw_string(GUI_WIDTH - 76, 2, rtc_time_str, GUI_COLOR_WHITE);
    }
}

static void draw_dropdown_list(int mx, int my, int mw, const char** items, int count, int hover_item) {
    int mh = 8 + (count * 18);
    gui_draw_rect_fill(mx + 3, my + 3, mw, mh, GUI_COLOR_BLACK);
    gui_draw_rect_fill(mx, my, mw, mh, GUI_COLOR_WHITE);
    gui_draw_rect(mx, my, mw, mh, GUI_COLOR_BLACK);

    for (int i = 0; i < count; i++) {
        int iy = my + 4 + (i * 18);
        if (hover_item == i) {
            gui_draw_rect_fill(mx + 2, iy - 2, mw - 4, 18, GUI_COLOR_BLACK);
            gui_draw_string(mx + 8, iy, items[i], GUI_COLOR_WHITE);
        } else {
            gui_draw_string(mx + 8, iy, items[i], GUI_COLOR_BLACK);
        }
    }
}

static void draw_dropdown_menu(int menu_id, int hover_item) {
    if (menu_id == 1) {
        static const char* items[] = {
            "About migOS...",
            "System Monitor",
            "Network Manager",
            "migOS HD (Arquivos)",
            "Text Editor (GUI)",
            "Paint (Desenho)",
            "Exit to Terminal"
        };
        draw_dropdown_list(4, 21, 175, items, 7, hover_item);
    } else if (menu_id == 3) {
        static const char* items[] = {
            "New Document",
            "Open migOS HD",
            "Open TextEdit",
            "Open Desenho",
            "Save Active File",
            "Close Window"
        };
        draw_dropdown_list(76, 21, 175, items, 6, hover_item);
    } else if (menu_id == 5) {
        static const char* items[] = {
            "Insert Date/Time",
            "Clear Text Buffer",
            "Clear Paint Canvas",
            "Pen Tool (Desenho)",
            "Eraser Tool (Desenho)"
        };
        draw_dropdown_list(128, 21, 185, items, 5, hover_item);
    } else if (menu_id == 6) {
        static const char* items[] = {
            "Arrange Windows",
            "Show All Apps",
            "Close All Windows",
            "Refresh Desktop",
            "Toggle System Monitor"
        };
        draw_dropdown_list(180, 21, 185, items, 5, hover_item);
    } else if (menu_id == 2) {
        static const char* items[] = {
            "migBrowser (Web HTTPS)",
            "Text Editor",
            "Desenho (Paint)",
            "Game Boy (migBoy)",
            "Snake Game",
            "Sync Disk (MIGFS)",
            "Restart migOS",
            "Shut Down (CLI)"
        };
        draw_dropdown_list(232, 21, 196, items, 8, hover_item);
    } else if (menu_id == 7) {
        static const char* items[] = {
            "migOS User Guide",
            "Keyboard Shortcuts",
            "Hardware & Display",
            "Open System Monitor"
        };
        draw_dropdown_list(308, 21, 195, items, 4, hover_item);
    } else if (menu_id == 8) {
        // Painel Dropdown "System Monitor" integrado ao Cabecalho Superior
        int mx = 360, my = 21, mw = 232, mh = 144;
        gui_draw_rect_fill(mx + 3, my + 3, mw, mh, GUI_COLOR_BLACK);
        gui_draw_rect_fill(mx, my, mw, mh, GUI_COLOR_WHITE);
        gui_draw_rect(mx, my, mw, mh, GUI_COLOR_BLACK);

        // Telemetria ao vivo no topo do dropdown
        char stat1[64], stat2[64];
        size_t ram_used_mb = pmm_get_used_memory() / (1024 * 1024);
        size_t ram_tot_mb  = pmm_get_total_memory() / (1024 * 1024);
        const char* pmode  = (cpu_get_power_profile() == CPU_POWER_PERFORMANCE) ? "PERF" :
                             (cpu_get_power_profile() == CPU_POWER_POWERSAVE)   ? "SAVE" : "BAL";
        snprintf(stat1, sizeof(stat1), "CPU: %u%% | Perfil: %s",
                 (unsigned int)cpu_get_usage_percent(), pmode);
        snprintf(stat2, sizeof(stat2), "RAM: %u/%u MB %s",
                 (unsigned int)ram_used_mb, (unsigned int)ram_tot_mb,
                 gpu_get_info()->pat_wc_active ? "[PAT WC]" : "");

        gui_draw_rect_fill(mx + 2, my + 2, mw - 4, 40, GUI_COLOR_TITLE_BLUE);
        gui_draw_string(mx + 8, my + 4, stat1, GUI_COLOR_WHITE);
        gui_draw_string(mx + 8, my + 22, stat2, GUI_COLOR_LIGHT_GRAY);
        gui_draw_line_h(mx + 2, my + 43, mw - 4, GUI_COLOR_BLACK);

        static const char* items[] = {
            "Open Monitor Window",
            "Power: Balanced",
            "Power: Performance",
            "Power: Powersave",
            "Hide Monitor Window"
        };
        for (int i = 0; i < 5; i++) {
            int iy = my + 48 + (i * 18);
            if (hover_item == i) {
                gui_draw_rect_fill(mx + 2, iy - 2, mw - 4, 18, GUI_COLOR_BLACK);
                gui_draw_string(mx + 8, iy, items[i], GUI_COLOR_WHITE);
            } else {
                gui_draw_string(mx + 8, iy, items[i], GUI_COLOR_BLACK);
            }
        }
    } else if (menu_id == 4) {
        // Widget Dropdown "Relogio RTC & Calendario"
        int mx = GUI_WIDTH - 225, my = 21, mw = 220, mh = 96;
        gui_draw_rect_fill(mx + 3, my + 3, mw, mh, GUI_COLOR_BLACK);
        gui_draw_rect_fill(mx, my, mw, mh, GUI_COLOR_WHITE);
        gui_draw_rect(mx, my, mw, mh, GUI_COLOR_BLACK);

        char d_str[32], t_str[32], up_str[48];
        rtc_format_date(d_str, sizeof(d_str));
        rtc_format_time_full(t_str, sizeof(t_str));
        unsigned int u = get_uptime();
        snprintf(up_str, sizeof(up_str), "Uptime: %u min %02u s", u / 60, u % 60);

        gui_draw_rect_fill(mx + 2, my + 2, mw - 4, 18, GUI_COLOR_TITLE_BLUE);
        gui_draw_string(mx + 8, my + 3, "CMOS Real-Time Clock", GUI_COLOR_WHITE);

        gui_draw_string(mx + 12, my + 26, "Data Real: ", GUI_COLOR_DARK_GRAY);
        gui_draw_string(mx + 95, my + 26, d_str, GUI_COLOR_BLACK);

        gui_draw_string(mx + 12, my + 46, "Hora Real: ", GUI_COLOR_DARK_GRAY);
        gui_draw_string(mx + 95, my + 46, t_str, GUI_COLOR_BLACK);

        gui_draw_line_h(mx + 8, my + 68, mw - 16, GUI_COLOR_LIGHT_GRAY);
        gui_draw_string(mx + 12, my + 74, up_str, GUI_COLOR_DARK_GRAY);
    } else if (menu_id == 9) {
        // Painel Dropdown "Rede / eth0" no canto superior direito
        int mx = GUI_WIDTH - 265, my = 21, mw = 260, mh = 182;
        gui_draw_rect_fill(mx + 3, my + 3, mw, mh, GUI_COLOR_BLACK);
        gui_draw_rect_fill(mx, my, mw, mh, GUI_COLOR_WHITE);
        gui_draw_rect(mx, my, mw, mh, GUI_COLOR_BLACK);

        const net_state_t* ns = net_get_state();
        char s1[48], s2[48], ipb[20], gwb[20];
        uint32_t hdr_col = ns->connected ? 0x001E7E34 : 0x00AA2222;
        if (ns->connected) {
            snprintf(s1, sizeof(s1), "eth0: CONECTADO | FW:%s", fw_get_mode_name(fw_get_mode()));
            net_format_ip(ns->ip, ipb, sizeof(ipb));
            net_format_ip(ns->gateway, gwb, sizeof(gwb));
            snprintf(s2, sizeof(s2), "IP:%s GW:%s", ipb, gwb);
        } else {
            strcpy(s1, "eth0: DESCONECTADO");
            snprintf(s2, sizeof(s2), "%s", ns->status_text ? ns->status_text : "Sem conexao");
        }

        gui_draw_rect_fill(mx + 2, my + 2, mw - 4, 40, hdr_col);
        gui_draw_string_clipped(mx + 8, my + 4, s1, GUI_COLOR_WHITE, mx + mw - 6);
        gui_draw_string_clipped(mx + 8, my + 22, s2, GUI_COLOR_LIGHT_GRAY, mx + mw - 6);
        gui_draw_line_h(mx + 2, my + 43, mw - 4, GUI_COLOR_BLACK);

        static const char* items[] = {
            "Abrir migBrowser (Web)",
            "Network Manager (eth0)",
            "Firewall (migFW)",
            "Privacidade (migShield)",
            "migShark (Pacotes)",
            "Test Ping (Gateway)",
            "Disconnect eth0"
        };
        for (int i = 0; i < 7; i++) {
            int iy = my + 48 + (i * 18);
            if (hover_item == i) {
                gui_draw_rect_fill(mx + 2, iy - 2, mw - 4, 18, GUI_COLOR_BLACK);
                gui_draw_string(mx + 8, iy, items[i], GUI_COLOR_WHITE);
            } else {
                gui_draw_string(mx + 8, iy, items[i], GUI_COLOR_BLACK);
            }
        }
    }
}

static void draw_mouse_cursor(int mx, int my) {
    for (int y = 0; y < 18; y++) {
        for (int x = 0; x < 12; x++) {
            uint8_t px = cursor_sprite[y][x];
            if (px == 1) gui_draw_pixel(mx + x, my + y, GUI_COLOR_BLACK);
            else if (px == 2) gui_draw_pixel(mx + x, my + y, GUI_COLOR_WHITE);
        }
    }
}

// ============================================================
// Buffer e Estado do Editor de Texto GUI (TextEdit)
// ============================================================
#define GUI_EDIT_MAX_CHARS 8192
static char gui_edit_buf[GUI_EDIT_MAX_CHARS];
static int gui_edit_len = 0;
static int gui_cursor_pos = 0;
static char gui_edit_filename[MIGFS_MAX_FILENAME] = "readme.txt";
static int gui_edit_dirty = 0;
static int gui_edit_save_failed = 0;
static char gui_script_output[2048];

static void gui_load_file_to_editor(const char* filename) {
    strncpy(gui_edit_filename, filename, MIGFS_MAX_FILENAME - 1);
    gui_edit_filename[MIGFS_MAX_FILENAME - 1] = '\0';

    migfs_file_t* f = migfs_open(filename);
    if (f && f->data) {
        size_t to_copy = f->size;
        if (to_copy >= GUI_EDIT_MAX_CHARS - 1) to_copy = GUI_EDIT_MAX_CHARS - 2;
        memcpy(gui_edit_buf, f->data, to_copy);
        gui_edit_buf[to_copy] = '\0';
        gui_edit_len = (int)to_copy;
    } else {
        gui_edit_buf[0] = '\0';
        gui_edit_len = 0;
    }
    gui_cursor_pos = 0;
    gui_edit_dirty = 0;
    gui_edit_save_failed = 0;
}

static void gui_save_editor_file(void) {
    int ret = migfs_write(gui_edit_filename, gui_edit_buf, (size_t)gui_edit_len);
    gui_edit_save_failed = (ret != 0);
    if (ret == 0) gui_edit_dirty = 0;
    sound_play_sfx(ret == 0 ? SFX_SUCCESS : SFX_ALERT);
}

// ============================================================
// Gerenciador de Janelas (Z-Order & Renderizacao)
// ============================================================
#define WIN_ID_ABOUT      1
#define WIN_ID_FILES      2
#define WIN_ID_EDITOR     3
#define WIN_ID_SCRIPT_OUT 4
#define WIN_ID_DESENHO    5
#define WIN_ID_GAMEBOY    6
#define WIN_ID_SYSMON     7
#define WIN_ID_HELP       8
#define WIN_ID_NET        9
#define WIN_ID_BROWSER    10

#define NUM_GUI_WINDOWS   10

static int z_order[NUM_GUI_WINDOWS] = { WIN_ID_ABOUT, WIN_ID_FILES, WIN_ID_EDITOR, WIN_ID_SCRIPT_OUT, WIN_ID_DESENHO, WIN_ID_GAMEBOY, WIN_ID_SYSMON, WIN_ID_HELP, WIN_ID_NET, WIN_ID_BROWSER };
static int gui_help_page = 0; // 0 = Guia de Uso, 1 = Atalhos de Teclado

static void bring_window_to_front(int win_id) {
    int idx = -1;
    for (int i = 0; i < NUM_GUI_WINDOWS; i++) {
        if (z_order[i] == win_id) {
            idx = i;
            break;
        }
    }
    if (idx != -1 && idx < NUM_GUI_WINDOWS - 1) {
        for (int i = idx; i < NUM_GUI_WINDOWS - 1; i++) {
            z_order[i] = z_order[i + 1];
        }
        z_order[NUM_GUI_WINDOWS - 1] = win_id;
    }
}

static void render_win_about(gui_window_t* win) {
    if (!win->is_open) return;
    gui_draw_window(win);

    draw_icon_24x18(win->x + 14, win->y + 28, icon_hd_24x18);
    gui_draw_string_win(win, 44, 30, "migOS System 7 Classic Desktop", GUI_COLOR_BLACK);
    gui_draw_line_h(win->x + 12, win->y + 52, win->w - 24, GUI_COLOR_LIGHT_GRAY);

    gui_draw_string_win(win, 14, 58, "Sistema Operacional: migOS Kernel v0.6", GUI_COLOR_DARK_GRAY);
    gui_draw_string_win(win, 14, 76, "Arquitetura: x86 IA-32 / Modo Protegido (Ring 0)", GUI_COLOR_DARK_GRAY);

    char dt_str[64];
    rtc_format_datetime(dt_str, sizeof(dt_str));
    char rtc_disp[80];
    snprintf(rtc_disp, sizeof(rtc_disp), "Relogio Real (CMOS RTC): %s", dt_str);
    gui_draw_string_win(win, 14, 94, rtc_disp, GUI_COLOR_DARK_GRAY);

    unsigned int up_sec = get_uptime();
    snprintf(rtc_disp, sizeof(rtc_disp), "Tempo Ativo: %u min %02u s (%u ticks PIT @ 100Hz)",
             up_sec / 60, up_sec % 60, timer_get_ticks());
    gui_draw_string_win(win, 14, 112, rtc_disp, GUI_COLOR_DARK_GRAY);

    char mem_str[64];
    sprintf(mem_str, "Memoria Fisica (PMM): %u MB (16,384 Frames 4KB)", (unsigned int)(pmm_get_total_memory() / (1024 * 1024)));
    gui_draw_string_win(win, 14, 130, mem_str, GUI_COLOR_DARK_GRAY);

    sprintf(mem_str, "Heap Dinamico: %u KB Livres de 8 MB", (unsigned int)(kheap_get_free_bytes() / 1024));
    gui_draw_string_win(win, 14, 148, mem_str, GUI_COLOR_DARK_GRAY);

    char disp_str[80];
    const fb_info_t* fi = fb_get_info();
    snprintf(disp_str, sizeof(disp_str), "Display: %ux%u @ %u-bit [%s] (%s)",
             (unsigned int)fi->width, (unsigned int)fi->height, (unsigned int)fi->bpp,
             fb_get_aspect_name(fi->width, fi->height), fi->is_vbe ? "VBE" : "BGA");
    gui_draw_string_win(win, 14, 166, disp_str, GUI_COLOR_DARK_GRAY);
    gui_draw_string_win(win, 14, 184, "Disco: MIGFS Persistente em Disco ATA Primario", GUI_COLOR_DARK_GRAY);
    gui_draw_string_win(win, 14, 202, "Mouse: PS/2 IntelliMouse com Roda de Rolagem", GUI_COLOR_DARK_GRAY);

    gui_draw_line_h(win->x + 12, win->y + 224, win->w - 24, GUI_COLOR_LIGHT_GRAY);
    gui_draw_string_win(win, 14, 236, "Arraste a janela ou feche no botao [X]", GUI_COLOR_ACCENT_BLUE);
    gui_draw_string_win(win, 14, 256, "Pressione [ESC] para retornar ao Terminal CLI", GUI_COLOR_DARK_GRAY);
}

static void render_win_help(gui_window_t* win) {
    if (!win->is_open) return;
    gui_draw_window(win);

    // Abas de navegacao da Ajuda
    gui_draw_button(win->x + 12, win->y + 26, 130, 22, "Guia de Uso", gui_help_page == 0);
    gui_draw_button(win->x + 150, win->y + 26, 160, 22, "Atalhos & Shell", gui_help_page == 1);
    gui_draw_line_h(win->x + 12, win->y + 54, win->w - 24, GUI_COLOR_MID_GRAY);

    if (gui_help_page == 0) {
        gui_draw_string_win(win, 14, 62, "Guia Rapido - migOS v0.6 Classic Desktop", GUI_COLOR_ACCENT_BLUE);
        gui_draw_string_win(win, 14, 84, "- Barra Superior: migOS, File, Edit, View, Special,", GUI_COLOR_BLACK);
        gui_draw_string_win(win, 14, 102, "  Help, System Monitor e Relogio CMOS RTC.", GUI_COLOR_BLACK);
        gui_draw_string_win(win, 14, 124, "- System Monitor: acesse pelo topo para ver CPU,", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 142, "  RAM E820, GPU/PAT WC e perfil de energia.", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 164, "- migOS HD: duplo clique para navegar pastas,", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 182, "  criar arquivos/pastas, mover, copiar e excluir.", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 204, "- TextEdit & Desenho: edite textos/scripts e pinte", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 222, "  com persistencia real no disco MIGFS.", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 244, "- Pokemon (migBoy): emulador Game Boy em janela.", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 268, "Dica: use View -> Arrange Windows para organizar!", GUI_COLOR_TITLE_BLUE);
    } else {
        gui_draw_string_win(win, 14, 62, "Atalhos de Teclado & Comandos Uteis", GUI_COLOR_ACCENT_BLUE);
        gui_draw_string_win(win, 14, 84, "[ESC] ou [Q]   : Retornar ao Terminal Shell", GUI_COLOR_BLACK);
        gui_draw_string_win(win, 14, 102, "[P] / [B]      : Caneta / Borracha no Desenho", GUI_COLOR_BLACK);
        gui_draw_string_win(win, 14, 120, "[1] [2] [4] [8]: Espessura do traco no Desenho", GUI_COLOR_BLACK);
        gui_draw_string_win(win, 14, 138, "[WASD/Z/X/Ent] : Controles do Game Boy (migBoy)", GUI_COLOR_BLACK);
        gui_draw_line_h(win->x + 12, win->y + 162, win->w - 24, GUI_COLOR_LIGHT_GRAY);
        gui_draw_string_win(win, 14, 170, "Comandos no Shell CLI:", GUI_COLOR_TITLE_BLUE);
        gui_draw_string_win(win, 14, 190, "  display / res    : Ajusta resolucao e fonte 1x/2x", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 208, "  hwinfo / gpuinfo : CPU, RAM E820, GPU PAT WC", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 226, "  lsblk / setup    : Discos IDE/SATA e Instalador", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 244, "  top / power      : Monitor CLI e perfil de CPU", GUI_COLOR_DARK_GRAY);
        gui_draw_string_win(win, 14, 262, "  gui / pokemon    : Desktop Grafico / Game Boy", GUI_COLOR_DARK_GRAY);
    }
}

// ============================================================
// Estado do Gerenciador de Arquivos GUI (migOS HD / Finder)
// ============================================================
#define DIALOG_NONE      0
#define DIALOG_MKDIR     1
#define DIALOG_MOVE      2
#define DIALOG_COPY      3
#define DIALOG_DELETE    4
#define DIALOG_NEW_FILE  5

static int dialog_open = 0;
static int dialog_type = DIALOG_NONE;
static char dialog_title[48] = "";
static char dialog_prompt[64] = "";
static char dialog_input[MIGFS_MAX_FILENAME] = "";
static int dialog_input_pos = 0;
static char dialog_target_item[MIGFS_MAX_FILENAME] = "";

static char gui_files_cwd[MIGFS_MAX_FILENAME] = "/";
static int gui_files_selected = -1;
static char gui_files_title[64] = "migOS HD - /";

static void execute_dialog_action(void) {
    if (!dialog_open) return;
    int ret = 0;

    if (dialog_type == DIALOG_MKDIR) {
        if (dialog_input[0] != '\0') {
            char full_p[MIGFS_MAX_FILENAME];
            migfs_path_combine(gui_files_cwd, dialog_input, full_p, sizeof(full_p));
            ret = migfs_mkdir(full_p);
            if (ret == 0) sound_play_sfx(SFX_SUCCESS);
        }
    } else if (dialog_type == DIALOG_NEW_FILE) {
        if (dialog_input[0] != '\0') {
            char full_p[MIGFS_MAX_FILENAME];
            migfs_path_combine(gui_files_cwd, dialog_input, full_p, sizeof(full_p));
            ret = migfs_create(full_p, "", 0, 0);
            if (ret == 0) {
                gui_load_file_to_editor(full_p);
                sound_play_sfx(SFX_SUCCESS);
            }
        }
    } else if (dialog_type == DIALOG_MOVE) {
        if (dialog_input[0] != '\0' && dialog_target_item[0] != '\0') {
            char full_p[MIGFS_MAX_FILENAME];
            migfs_path_combine(gui_files_cwd, dialog_input, full_p, sizeof(full_p));
            ret = migfs_move(dialog_target_item, full_p);
            if (ret == 0) sound_play_sfx(SFX_SUCCESS);
        }
    } else if (dialog_type == DIALOG_COPY) {
        if (dialog_input[0] != '\0' && dialog_target_item[0] != '\0') {
            char full_p[MIGFS_MAX_FILENAME];
            migfs_path_combine(gui_files_cwd, dialog_input, full_p, sizeof(full_p));
            ret = migfs_copy(dialog_target_item, full_p);
            if (ret == 0) sound_play_sfx(SFX_SUCCESS);
        }
    } else if (dialog_type == DIALOG_DELETE) {
        if (dialog_target_item[0] != '\0') {
            if (migfs_is_dir(dialog_target_item)) {
                ret = migfs_rmdir(dialog_target_item);
            } else {
                ret = migfs_delete(dialog_target_item);
            }
            if (ret == 0) sound_play_sfx(SFX_TRASH);
        }
    }

    if (ret != 0) { // Mantem o dialogo aberto com o motivo
        strcpy(dialog_prompt, (ret == MIGFS_ERR_NOSPACE) ? "ERRO: disco cheio." :
                              (ret == MIGFS_ERR_IO) ? "ERRO: falha no disco." : "ERRO: operacao recusada.");
        sound_play_sfx(SFX_ALERT);
        return;
    }

    dialog_open = 0;
    dialog_type = DIALOG_NONE;
    gui_files_selected = -1;
}

static void render_dialog_modal(void) {
    if (!dialog_open) return;

    int dx = 150, dy = 140, dw = 340, dh = 155;

    // Sombra do modal (4px)
    gui_draw_rect_fill(dx + 4, dy + 4, dw, dh, GUI_COLOR_BLACK);

    // Corpo
    gui_draw_rect_fill(dx, dy, dw, dh, GUI_COLOR_WHITE);
    gui_draw_rect(dx, dy, dw, dh, GUI_COLOR_BLACK);
    gui_draw_rect(dx + 2, dy + 2, dw - 4, dh - 4, GUI_COLOR_BLACK);

    // Barra de Titulo
    gui_draw_rect_fill(dx + 3, dy + 3, dw - 6, 20, GUI_COLOR_TITLE_BLUE);
    gui_draw_string(dx + 12, dy + 5, dialog_title, GUI_COLOR_WHITE);

    // Prompt
    gui_draw_string(dx + 16, dy + 35, dialog_prompt, GUI_COLOR_BLACK);

    if (dialog_type == DIALOG_DELETE) {
        gui_draw_string(dx + 16, dy + 60, "Esta acao removera o item permanentemente.", GUI_COLOR_LIGHT_RED);
        gui_draw_button(dx + dw - 185, dy + dh - 34, 80, 22, "Excluir", 0);
        gui_draw_button(dx + dw - 95, dy + dh - 34, 75, 22, "Cancelar", 0);
    } else {
        gui_draw_inset_frame(dx + 16, dy + 60, dw - 32, 26);
        gui_draw_string_clipped(dx + 22, dy + 66, dialog_input, GUI_COLOR_BLACK, dx + dw - 24);

        int cur_x = dx + 22 + (dialog_input_pos * 8);
        if (cur_x < dx + dw - 24) {
            gui_draw_line_v(cur_x, dy + 64, 16, GUI_COLOR_BLACK);
            gui_draw_line_v(cur_x + 1, dy + 64, 16, GUI_COLOR_BLACK);
        }

        gui_draw_button(dx + dw - 185, dy + dh - 34, 80, 22, "Confirmar", 0);
        gui_draw_button(dx + dw - 95, dy + dh - 34, 75, 22, "Cancelar", 0);
    }
}

static void render_win_files(gui_window_t* win) {
    if (!win->is_open) return;

    snprintf(gui_files_title, sizeof(gui_files_title), "migOS HD - %s", gui_files_cwd);
    win->title = gui_files_title;
    gui_draw_window(win);

    // Toolbar de botoes do Gerenciador de Arquivos
    gui_draw_button(win->x + 10, win->y + 24, 60, 18, "< Voltar", 0);
    gui_draw_button(win->x + 74, win->y + 24, 62, 18, "+ Pasta", 0);
    gui_draw_button(win->x + 140, win->y + 24, 52, 18, "+ Arq", 0);
    gui_draw_button(win->x + 196, win->y + 24, 50, 18, "Mover", 0);
    gui_draw_button(win->x + 250, win->y + 24, 54, 18, "Copiar", 0);
    gui_draw_button(win->x + 308, win->y + 24, 58, 18, "Excluir", 0);

    // Exibe Pasta Atual
    char cur_path_str[64];
    snprintf(cur_path_str, sizeof(cur_path_str), "Pasta: %s", gui_files_cwd);
    gui_draw_string_win(win, 12, 46, cur_path_str, GUI_COLOR_DARK_GRAY);

    // Frame da lista de arquivos e pastas
    int list_x = win->x + 10;
    int list_y = win->y + 60;
    int list_w = win->w - 20;
    int list_h = win->h - 88;
    gui_draw_inset_frame(list_x, list_y, list_w, list_h);

    static migfs_dir_item_t items[32];
    size_t count = 0;
    migfs_get_dir_items(gui_files_cwd, items, 32, &count);

    int max_vis = list_h / 24;
    for (size_t i = 0; i < count && i < (size_t)max_vis; i++) {
        int item_y = list_y + 4 + ((int)i * 24);

        if (gui_files_selected == (int)i) {
            gui_draw_rect_fill(list_x + 2, item_y - 2, list_w - 4, 22, GUI_COLOR_TITLE_BLUE);
        }

        uint32_t text_color = (gui_files_selected == (int)i) ? GUI_COLOR_WHITE : GUI_COLOR_BLACK;
        uint32_t meta_color = (gui_files_selected == (int)i) ? GUI_COLOR_WHITE : GUI_COLOR_DARK_GRAY;

        if (items[i].is_dir) {
            draw_icon_folder_24x18(list_x + 6, item_y, icon_folder_24x18);
            gui_draw_string_clipped(list_x + 36, item_y + 2, items[i].name, text_color, list_x + 190);
            gui_draw_string_clipped(list_x + 195, item_y + 2, "<PASTA>", meta_color, list_x + 270);
        } else if (strstr(items[i].name, ".gb")) {
            draw_icon_24x18(list_x + 6, item_y, icon_pokemon_24x18);
            gui_draw_string_clipped(list_x + 36, item_y + 2, items[i].name, text_color, list_x + 190);
            char sz_str[32];
            sprintf(sz_str, "%u B", (unsigned int)items[i].size);
            gui_draw_string_clipped(list_x + 195, item_y + 2, sz_str, meta_color, list_x + 270);
        } else {
            draw_icon_24x18(list_x + 6, item_y, icon_edit_24x18);
            gui_draw_string_clipped(list_x + 36, item_y + 2, items[i].name, text_color, list_x + 190);
            char sz_str[32];
            sprintf(sz_str, "%u B", (unsigned int)items[i].size);
            gui_draw_string_clipped(list_x + 195, item_y + 2, sz_str, meta_color, list_x + 270);
        }

        // Timestamp Real do Arquivo (Data/Hora de Modificacao)
        char time_buf[24];
        if (items[i].modified_time > 0) {
            rtc_format_epoch_short(items[i].modified_time, time_buf, sizeof(time_buf));
        } else {
            strcpy(time_buf, "--/-- --:--");
        }
        gui_draw_string_clipped(list_x + 275, item_y + 2, time_buf, meta_color, list_x + 380);

        const char* attr = (items[i].flags & MIGFS_FILE_READONLY) ? "[RO]" : "[RW]";
        gui_draw_string_clipped(list_x + 390, item_y + 2, attr, meta_color, list_x + list_w - 6);
    }

    char footer_str[80];
    sprintf(footer_str, "%d item(ns) na pasta | Duplo clique para abrir", (int)count);
    gui_draw_string_win(win, 12, win->h - 20, footer_str, GUI_COLOR_DARK_GRAY);
}

static void render_win_editor(gui_window_t* win) {
    if (!win->is_open) return;

    char ed_title[64];
    sprintf(ed_title, "TextEdit - %s%s", gui_edit_filename, gui_edit_dirty ? " *" : "");
    win->title = ed_title;
    gui_draw_window(win);

    // Botoes da Barra de Ferramentas
    gui_draw_button(win->x + 12, win->y + 25, 48, 18, "Novo", 0);
    gui_draw_button(win->x + 64, win->y + 25, 48, 18, "Abrir", 0);
    gui_draw_button(win->x + 116, win->y + 25, 54, 18, "Salvar", 0);
    gui_draw_button(win->x + 174, win->y + 25, 70, 18, "Executar", 0);
    gui_draw_button(win->x + 248, win->y + 25, 54, 18, "Limpar", 0);

    // Caixinha de nome do arquivo
    gui_draw_rect(win->x + 308, win->y + 25, 145, 18, GUI_COLOR_BLACK);
    gui_draw_rect_fill(win->x + 309, win->y + 26, 143, 16, GUI_COLOR_LIGHT_GRAY);
    gui_draw_string_clipped(win->x + 314, win->y + 27, gui_edit_filename, GUI_COLOR_BLACK, win->x + 448);

    // Inset Frame do Texto
    int can_x = win->x + 12;
    int can_y = win->y + 48;
    int can_w = win->w - 24;
    int can_h = win->h - 78;
    gui_draw_inset_frame(can_x, can_y, can_w, can_h);

    // Renderizacao do Texto no Frame
    int render_l = 0, render_c = 0;
    int cursor_drawn_x = -1, cursor_drawn_y = -1;

    int max_visible_lines = can_h / 16;
    int max_visible_cols = can_w / 8;

    for (int p = 0; p <= gui_edit_len; p++) {
        if (p == gui_cursor_pos) {
            cursor_drawn_x = can_x + 6 + (render_c * 8);
            cursor_drawn_y = can_y + 4 + (render_l * 16);
        }

        if (p == gui_edit_len) break;

        char c = gui_edit_buf[p];
        if (c == '\n') {
            render_l++;
            render_c = 0;
        } else if (c == '\r') {
            // ignora
        } else {
            if (render_l < max_visible_lines && render_c < max_visible_cols) {
                int cx = can_x + 6 + (render_c * 8);
                int cy = can_y + 4 + (render_l * 16);
                gui_draw_char_clipped(cx, cy, c, GUI_COLOR_BLACK, can_x + 2, can_x + can_w - 4, can_y + 2, can_y + can_h - 4);
            }
            render_c++;
        }
    }

    // Desenha cursor vertical |
    if (cursor_drawn_x >= can_x + 4 && cursor_drawn_x <= can_x + can_w - 4 &&
        cursor_drawn_y >= can_y + 2 && cursor_drawn_y <= can_y + can_h - 14) {
        gui_draw_line_v(cursor_drawn_x, cursor_drawn_y, 14, GUI_COLOR_BLACK);
        gui_draw_line_v(cursor_drawn_x + 1, cursor_drawn_y, 14, GUI_COLOR_BLACK);
    }

    // Linha de Status inferior do Editor
    char ed_status[80];
    sprintf(ed_status, "%d B | %s", gui_edit_len, gui_edit_save_failed ? "[ERRO: nao foi salvo no disco]" :
            gui_edit_dirty ? "[Modificado]" : "[Salvo no Disco ATA]");
    gui_draw_string_win(win, 14, win->h - 22, ed_status, GUI_COLOR_DARK_GRAY);
}

static void render_win_script_out(gui_window_t* win) {
    if (!win->is_open) return;
    gui_draw_window(win);

    gui_draw_string_win(win, 14, 28, "Log de Execucao do Interpretador .txt:", GUI_COLOR_DARK_GRAY);
    gui_draw_inset_frame(win->x + 12, win->y + 48, win->w - 24, win->h - 80);

    // Renderiza linhas de saida do script
    int out_l = 0, out_c = 0;
    for (int p = 0; gui_script_output[p] != '\0' && out_l < 11; p++) {
        char oc = gui_script_output[p];
        if (oc == '\n') {
            out_l++;
            out_c = 0;
        } else {
            if (out_c < 48) {
                int ox = win->x + 16 + (out_c * 8);
                int oy = win->y + 54 + (out_l * 16);
                gui_draw_char_clipped(ox, oy, oc, GUI_COLOR_BLACK, win->x + 14, win->x + win->w - 14, win->y + 50, win->y + win->h - 36);
            }
            out_c++;
        }
    }

    gui_draw_button(win->x + win->w - 85, win->y + win->h - 26, 70, 20, "Fechar", 0);
}

// ============================================================
// Buffer e Estado do Software de Desenho (MacPaint / Desenho)
// ============================================================
#define DESENHO_TOOL_PEN    0
#define DESENHO_TOOL_ERASER 1

#define DESENHO_CANVAS_W 346
#define DESENHO_CANVAS_H 296

static uint32_t* desenho_canvas = NULL;
static int desenho_active_tool = DESENHO_TOOL_PEN;
static int desenho_pen_thickness = 2; // 1, 2, 4, 8
static uint32_t desenho_pen_color = GUI_COLOR_BLACK;
static int desenho_is_drawing = 0;
static int desenho_last_x = -1;
static int desenho_last_y = -1;
static int start_with_desenho = 0;
static int start_with_browser = 0;
static char start_browser_url[256] = "";

void gui_launch_desenho(void) {
    start_with_desenho = 1;
    gui_launch_desktop();
}

void gui_launch_browser(const char* url) {
    start_with_browser = 1;
    if (url && url[0]) {
        strncpy(start_browser_url, url, sizeof(start_browser_url) - 1);
        start_browser_url[sizeof(start_browser_url) - 1] = '\0';
    } else {
        start_browser_url[0] = '\0';
    }
    gui_launch_desktop();
}

static const uint32_t desenho_palette[16] = {
    0x00000000, // 0: Preto
    0x00555555, // 1: Cinza Escuro
    0x00AAAAAA, // 2: Cinza Claro
    0x00FFFFFF, // 3: Branco
    0x00CC0000, // 4: Vermelho
    0x00FF5555, // 5: Coral
    0x00FF8800, // 6: Laranja
    0x00FFFF00, // 7: Amarelo
    0x00008800, // 8: Verde Escuro
    0x0000CC00, // 9: Verde Claro
    0x0000CCCC, // 10: Ciano
    0x005599FF, // 11: Azul Claro
    0x000000AA, // 12: Azul Escuro
    0x00880088, // 13: Roxo
    0x00FF66CC, // 14: Rosa
    0x00884400  // 15: Marrom
};

static void desenho_init_canvas(void) {
    if (!desenho_canvas) {
        desenho_canvas = (uint32_t*)kmalloc(DESENHO_CANVAS_W * DESENHO_CANVAS_H * sizeof(uint32_t));
    }
    if (desenho_canvas) {
        for (int i = 0; i < DESENHO_CANVAS_W * DESENHO_CANVAS_H; i++) {
            desenho_canvas[i] = GUI_COLOR_WHITE;
        }
    }
    desenho_is_drawing = 0;
    desenho_last_x = -1;
    desenho_last_y = -1;
}

static void desenho_clear_canvas(void) {
    if (desenho_canvas) {
        for (int i = 0; i < DESENHO_CANVAS_W * DESENHO_CANVAS_H; i++) {
            desenho_canvas[i] = GUI_COLOR_WHITE;
        }
    }
}

static void desenho_put_pixel(int x, int y, uint32_t color) {
    if (x >= 0 && x < DESENHO_CANVAS_W && y >= 0 && y < DESENHO_CANVAS_H && desenho_canvas) {
        desenho_canvas[y * DESENHO_CANVAS_W + x] = color;
    }
}

static void desenho_draw_brush(int x, int y, int size, int is_square, uint32_t color) {
    if (size <= 1) {
        desenho_put_pixel(x, y, color);
        return;
    }
    int half = size / 2;
    if (is_square) {
        for (int dy = -half; dy <= half; dy++) {
            for (int dx = -half; dx <= half; dx++) {
                desenho_put_pixel(x + dx, y + dy, color);
            }
        }
    } else {
        int r2 = half * half;
        for (int dy = -half; dy <= half; dy++) {
            for (int dx = -half; dx <= half; dx++) {
                if (dx * dx + dy * dy <= r2 + half) {
                    desenho_put_pixel(x + dx, y + dy, color);
                }
            }
        }
    }
}

static void desenho_draw_line(int x0, int y0, int x1, int y1, int size, int is_square, uint32_t color) {
    int dx = abs(x1 - x0);
    int dy = -abs(y1 - y0);
    int sx = x0 < x1 ? 1 : -1;
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    while (1) {
        desenho_draw_brush(x0, y0, size, is_square, color);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

static void render_win_desenho(gui_window_t* win) {
    if (!win->is_open) return;
    gui_draw_window(win);

    // Painel lateral de ferramentas (esquerda)
    int panel_x = win->x + 8;
    int panel_y = win->y + 26;
    int panel_w = 98;
    int panel_h = 296;

    gui_draw_rect(panel_x, panel_y, panel_w, panel_h, GUI_COLOR_MID_GRAY);
    gui_draw_rect_fill(panel_x + 1, panel_y + 1, panel_w - 2, panel_h - 2, GUI_COLOR_LIGHT_GRAY);

    // 1. Ferramenta
    gui_draw_string(panel_x + 6, panel_y + 6, "Ferramenta:", GUI_COLOR_BLACK);
    gui_draw_button(panel_x + 6, panel_y + 20, 86, 20, "Caneta", desenho_active_tool == DESENHO_TOOL_PEN);
    gui_draw_button(panel_x + 6, panel_y + 44, 86, 20, "Borracha", desenho_active_tool == DESENHO_TOOL_ERASER);

    // Divisor
    gui_draw_line_h(panel_x + 4, panel_y + 70, panel_w - 8, GUI_COLOR_MID_GRAY);

    // 2. Espessura
    gui_draw_string(panel_x + 6, panel_y + 76, "Espessura:", GUI_COLOR_BLACK);
    gui_draw_button(panel_x + 6, panel_y + 92, 40, 20, "1px", desenho_pen_thickness == 1);
    gui_draw_button(panel_x + 50, panel_y + 92, 42, 20, "2px", desenho_pen_thickness == 2);
    gui_draw_button(panel_x + 6, panel_y + 116, 40, 20, "4px", desenho_pen_thickness == 4);
    gui_draw_button(panel_x + 50, panel_y + 116, 42, 20, "8px", desenho_pen_thickness == 8);

    // Amostra visual do traco
    gui_draw_string(panel_x + 6, panel_y + 142, "Traco:", GUI_COLOR_DARK_GRAY);
    gui_draw_rect_fill(panel_x + 52, panel_y + 142, 40, 14, GUI_COLOR_WHITE);
    gui_draw_rect(panel_x + 52, panel_y + 142, 40, 14, GUI_COLOR_BLACK);
    int sample_y = panel_y + 148;
    int half_t = desenho_pen_thickness / 2;
    uint32_t stroke_preview_color = (desenho_active_tool == DESENHO_TOOL_ERASER) ? GUI_COLOR_DARK_GRAY : desenho_pen_color;
    for (int dy = -half_t; dy < desenho_pen_thickness - half_t; dy++) {
        gui_draw_line_h(panel_x + 56, sample_y + dy, 32, stroke_preview_color);
    }

    // Divisor
    gui_draw_line_h(panel_x + 4, panel_y + 162, panel_w - 8, GUI_COLOR_MID_GRAY);

    // 3. Paleta de Cores
    gui_draw_string(panel_x + 6, panel_y + 168, "Cores:", GUI_COLOR_BLACK);
    int pal_start_x = panel_x + 6;
    int pal_start_y = panel_y + 184;
    for (int i = 0; i < 16; i++) {
        int c = i % 4;
        int r = i / 4;
        int sx = pal_start_x + (c * 22);
        int sy = pal_start_y + (r * 15);
        gui_draw_rect_fill(sx, sy, 18, 12, desenho_palette[i]);
        gui_draw_rect(sx, sy, 18, 12, GUI_COLOR_BLACK);
        if (desenho_pen_color == desenho_palette[i]) {
            gui_draw_rect(sx - 1, sy - 1, 20, 14, GUI_COLOR_BLACK);
            gui_draw_rect(sx + 2, sy + 2, 14, 8, GUI_COLOR_WHITE);
        }
    }

    // Indicador da Cor Ativa
    gui_draw_string(panel_x + 6, panel_y + 248, "Ativa:", GUI_COLOR_DARK_GRAY);
    gui_draw_rect_fill(panel_x + 52, panel_y + 246, 40, 16, desenho_pen_color);
    gui_draw_rect(panel_x + 52, panel_y + 246, 40, 16, GUI_COLOR_BLACK);

    // Divisor
    gui_draw_line_h(panel_x + 4, panel_y + 268, panel_w - 8, GUI_COLOR_MID_GRAY);

    // 4. Botao Limpar Canvas
    gui_draw_button(panel_x + 6, panel_y + 272, 86, 20, "Limpar", 0);

    // Inset Frame do Canvas
    int canvas_x = win->x + 112;
    int canvas_y = win->y + 26;
    gui_draw_inset_frame(canvas_x - 2, canvas_y - 2, DESENHO_CANVAS_W + 4, DESENHO_CANVAS_H + 4);

    // Copia os pixels do canvas para o backbuffer
    if (desenho_canvas) {
        for (int cy = 0; cy < DESENHO_CANVAS_H; cy++) {
            int sy = canvas_y + cy;
            if (sy >= 0 && sy < GUI_HEIGHT) {
                int sx = canvas_x;
                if (sx >= 0 && sx + DESENHO_CANVAS_W <= GUI_WIDTH) {
                    memcpy(&backbuffer[sy * GUI_WIDTH + sx],
                           &desenho_canvas[cy * DESENHO_CANVAS_W],
                           DESENHO_CANVAS_W * sizeof(uint32_t));
                }
            }
        }
    }

    // Barra de status inferior
    char status_str[80];
    snprintf(status_str, sizeof(status_str), "%s | %dpx | [P] Pen [B] Borracha [1,2,4,8] Tam",
             (desenho_active_tool == DESENHO_TOOL_PEN) ? "Caneta" : "Borracha",
             desenho_pen_thickness);
    gui_draw_string(win->x + 12, win->y + win->h - 18, status_str, GUI_COLOR_DARK_GRAY);
}

// ============================================================
// Renderizacao da Janela do Emulador Game Boy (Pokemon / migBoy)
// ============================================================
static int gb_saved_feedback_timer = 0;

static void render_win_gameboy(gui_window_t* win) {
    if (!win->is_open) return;

    static char gb_win_title[48];
    if (gameboy_gui_is_loaded()) {
        snprintf(gb_win_title, sizeof(gb_win_title), "%s - migBoy", gameboy_gui_get_rom_title());
    } else {
        snprintf(gb_win_title, sizeof(gb_win_title), "Pokemon - migBoy");
    }
    win->title = gb_win_title;

    gui_draw_window(win);

    // Barra de Ferramentas / Botoes Superiores
    gui_draw_button(win->x + 10, win->y + 24, 56, 18, "Salvar", 0);

    char pal_btn_text[32];
    snprintf(pal_btn_text, sizeof(pal_btn_text), "Pal: %s", gameboy_gui_get_palette_name());
    gui_draw_button(win->x + 72, win->y + 24, 108, 18, pal_btn_text, 0);

    gui_draw_button(win->x + 186, win->y + 24, 52, 18, "Reset", 0);

    // Feedback visual do Save
    if (gb_saved_feedback_timer > 0) {
        gui_draw_string(win->x + 248, win->y + 26, "Salvo!", GUI_COLOR_LIGHT_GREEN);
    } else {
        gui_draw_string(win->x + 248, win->y + 26, "Auto-Save", GUI_COLOR_DARK_GRAY);
    }

    // Inset Frame ao redor do display LCD (320x288)
    int screen_x = win->x + 12;
    int screen_y = win->y + 46;
    gui_draw_inset_frame(screen_x - 2, screen_y - 2, 320 + 4, 288 + 4);

    // Renderiza pixels do LCD do Game Boy com clipping completo e blit rapido
    const uint32_t* gb_screen = gameboy_gui_get_screen();
    if (gb_screen && gameboy_gui_is_loaded()) {
        for (int cy = 0; cy < 288; cy++) {
            int sy = screen_y + cy;
            if (sy >= 20 && sy < GUI_HEIGHT) {
                if (screen_x >= 0 && screen_x + 320 <= GUI_WIDTH) {
                    memcpy(&backbuffer[sy * GUI_WIDTH + screen_x], &gb_screen[cy * 320], 320 * sizeof(uint32_t));
                } else {
                    for (int cx = 0; cx < 320; cx++) {
                        int sx = screen_x + cx;
                        if (sx >= 0 && sx < GUI_WIDTH) {
                            backbuffer[sy * GUI_WIDTH + sx] = gb_screen[cy * 320 + cx];
                        }
                    }
                }
            }
        }
    } else {
        gui_draw_rect_fill(screen_x, screen_y, 320, 288, 0xFF202020);
        gui_draw_string(screen_x + 90, screen_y + 130, "Carregando ROM...", GUI_COLOR_WHITE);
    }

    // Barra de Controles Inferior
    gui_draw_string(win->x + 10, win->y + win->h - 18, "[WASD/Setas] D-Pad [Z] A [X] B [Enter] Start", GUI_COLOR_DARK_GRAY);
}

// Ponto de entrada do Ambiente Grafico (Mac OS System 7 Classic Desktop Fullscreen)
void gui_launch_desktop(void) {
    if (!gfx_init()) return;

    vga_set_mouse_visible(0);
    keyboard_flush();
    mouse_flush_events();

    // Configura limites do mouse para a resolucao dinamica do Framebuffer (ex: 1024x768)
    mouse_set_bounds(0, 0, GUI_WIDTH - 1, GUI_HEIGHT - 1);
    mouse_set_position(GUI_WIDTH / 2, GUI_HEIGHT / 2);

    // Janela 1: Perfil do Sistema (About)
    gui_window_t win_about = {
        .x = 40, .y = 45, .w = 460, .h = 340,
        .title = "System Profile - About migOS",
        .is_open = 1, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 2: migOS HD (Gerenciador de Arquivos e Diretorios)
    gui_window_t win_files = {
        .x = 60, .y = 65, .w = 460, .h = 330,
        .title = "migOS HD - /",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 3: TextEdit (Editor de Texto com Persistencia em Disco e Script Runner)
    gui_window_t win_editor = {
        .x = 75, .y = 48, .w = 465, .h = 355,
        .title = "TextEdit - readme.txt",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 4: Script Output Window
    gui_window_t win_script_out = {
        .x = 100, .y = 80, .w = 430, .h = 280,
        .title = "Script Runner - Resultado",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 5: Desenho (Software de Desenho / MacPaint)
    gui_window_t win_desenho = {
        .x = 70, .y = 45, .w = 470, .h = 350,
        .title = "Desenho",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 6: Pokemon / migBoy (Emulador Game Boy em Janela)
    gui_window_t win_gameboy = {
        .x = 75, .y = 38, .w = 344, .h = 368,
        .title = "Pokemon - migBoy",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 7: System Monitor (acessivel pelo Cabecalho Superior -> System Monitor)
    gui_window_t win_sysmon = {
        .x = (GUI_WIDTH >= 900) ? 515 : 90,
        .y = 45, .w = 430, .h = 388,
        .title = "System Monitor - CPU / RAM / GPU",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 8: Help / Guia do migOS
    gui_window_t win_help = {
        .x = (GUI_WIDTH >= 900) ? 520 : 80,
        .y = 55, .w = 460, .h = 305,
        .title = "Help - Guia do migOS v0.6",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 9: Network Manager + Firewall + Privacidade + migShark
    gui_window_t win_net = {
        .x = (GUI_WIDTH >= 1150) ? 520 : 12,
        .y = 40, .w = 620, .h = 435,
        .title = "Network Security & migShark - eth0",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    // Janela 10: migBrowser (Navegador Web Bare-Metal HTTP/HTTPS TLS 1.2)
    int br_w = (GUI_WIDTH >= 1200) ? 900 : (GUI_WIDTH - 100);
    int br_h = (GUI_HEIGHT >= 720) ? 580 : (GUI_HEIGHT - 80);
    if (br_w < 540) br_w = 540;
    if (br_h < 380) br_h = 380;
    gui_window_t win_browser = {
        .x = 30, .y = 32, .w = br_w, .h = br_h,
        .title = "migBrowser v0.6 - Bare-Metal HTTPS Web Browser",
        .is_open = 0, .is_dragging = 0,
        .drag_off_x = 0, .drag_off_y = 0,
        .close_pressed = 0
    };

    desenho_init_canvas();
    app_browser_init();

    if (start_with_desenho) {
        win_about.is_open = 0;
        win_desenho.is_open = 1;
        bring_window_to_front(WIN_ID_DESENHO);
        start_with_desenho = 0;
    }
    if (start_with_browser) {
        win_about.is_open = 0;
        win_browser.is_open = 1;
        bring_window_to_front(WIN_ID_BROWSER);
        if (start_browser_url[0]) {
            app_browser_open_url(start_browser_url);
        }
        start_with_browser = 0;
        start_browser_url[0] = '\0';
    }

    gui_load_file_to_editor("readme.txt");

    int running = 1;
    int active_menu = 0; // 0 = Nenhum, 1 = migOS, 2 = Special, 3 = File
    int hover_menu_item = -1;
    int selected_icon = 0; // 0 = Nenhum, 1 = HD, 2 = TextEdit, 3 = Desenho, 4 = Pokemon, 5 = Snake, 6 = Term, 7 = Trash
    uint32_t last_click_time = 0;
    int last_click_icon = 0;
    uint32_t last_file_click_time = 0;
    int last_file_click_idx = -1;
    int prev_left_button = 0;
    int close_box_tracking = 0;
    uint32_t last_gb_sync_tick = timer_get_ticks();

    while (running) {
        // 1. Processa Teclado
        key_event_t kev;
        while (keyboard_poll_event(&kev)) {
            int pressed = kev.pressed;
            unsigned char key = kev.key;
            // Se a janela do Game Boy estiver ativa em primeiro plano, direciona inputs para o emulador
            if (z_order[NUM_GUI_WINDOWS - 1] == WIN_ID_GAMEBOY && win_gameboy.is_open) {
                if (pressed) {
                    if (key == KEY_ESCAPE) {
                        win_gameboy.is_open = 0;
                        gameboy_sync_save();
                        continue;
                    }
                    gameboy_gui_handle_key(pressed, key);
                } else {
                    gameboy_gui_handle_key(pressed, key);
                }
                continue;
            }

            if (!pressed) continue;

            if (dialog_open) {
                if (key == KEY_ESCAPE) {
                    dialog_open = 0;
                    dialog_type = DIALOG_NONE;
                } else if (key == KEY_ENTER) {
                    execute_dialog_action();
                } else if (key == KEY_BACKSPACE) {
                    if (dialog_input_pos > 0) {
                        dialog_input[--dialog_input_pos] = '\0';
                    }
                } else if (key >= 32 && key <= 126) {
                    if (dialog_input_pos < MIGFS_MAX_FILENAME - 2) {
                        dialog_input[dialog_input_pos++] = (char)key;
                        dialog_input[dialog_input_pos] = '\0';
                    }
                }
                continue;
            }

            if (key == KEY_ESCAPE) {
                if (win_script_out.is_open) {
                    win_script_out.is_open = 0;
                } else if (win_gameboy.is_open) {
                    win_gameboy.is_open = 0;
                    gameboy_sync_save();
                } else if (win_desenho.is_open) {
                    win_desenho.is_open = 0;
                } else if (win_editor.is_open) {
                    win_editor.is_open = 0;
                } else if (win_files.is_open) {
                    win_files.is_open = 0;
                } else if (win_browser.is_open) {
                    win_browser.is_open = 0;
                } else if (win_net.is_open) {
                    win_net.is_open = 0;
                } else if (win_about.is_open) {
                    win_about.is_open = 0;
                } else {
                    running = 0;
                }
            } else if (z_order[NUM_GUI_WINDOWS - 1] == WIN_ID_BROWSER && win_browser.is_open) {
                app_browser_handle_key(key);
            } else if (z_order[NUM_GUI_WINDOWS - 1] == WIN_ID_DESENHO && win_desenho.is_open) {
                if (key == 'p' || key == 'P' || key == 'c' || key == 'C') {
                    desenho_active_tool = DESENHO_TOOL_PEN;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == 'b' || key == 'B' || key == 'e' || key == 'E') {
                    desenho_active_tool = DESENHO_TOOL_ERASER;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == '1') {
                    desenho_pen_thickness = 1;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == '2') {
                    desenho_pen_thickness = 2;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == '4') {
                    desenho_pen_thickness = 4;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == '8') {
                    desenho_pen_thickness = 8;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == '+' || key == '=') {
                    if (desenho_pen_thickness == 1) desenho_pen_thickness = 2;
                    else if (desenho_pen_thickness == 2) desenho_pen_thickness = 4;
                    else if (desenho_pen_thickness == 4) desenho_pen_thickness = 8;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == '-' || key == '_') {
                    if (desenho_pen_thickness == 8) desenho_pen_thickness = 4;
                    else if (desenho_pen_thickness == 4) desenho_pen_thickness = 2;
                    else if (desenho_pen_thickness == 2) desenho_pen_thickness = 1;
                    sound_play_sfx(SFX_CLICK);
                } else if (key == 'l' || key == 'L') {
                    desenho_clear_canvas();
                    sound_play_sfx(SFX_TRASH);
                }
            } else if (win_editor.is_open) {
                // Entrada no Editor de Texto
                if (key == KEY_BACKSPACE) {
                    if (gui_cursor_pos > 0) {
                        for (int i = gui_cursor_pos - 1; i < gui_edit_len; i++) {
                            gui_edit_buf[i] = gui_edit_buf[i + 1];
                        }
                        gui_edit_len--;
                        gui_cursor_pos--;
                        gui_edit_dirty = 1;
                    }
                } else if (key == KEY_DELETE) {
                    if (gui_cursor_pos < gui_edit_len) {
                        for (int i = gui_cursor_pos; i < gui_edit_len; i++) {
                            gui_edit_buf[i] = gui_edit_buf[i + 1];
                        }
                        gui_edit_len--;
                        gui_edit_dirty = 1;
                    }
                } else if (key == KEY_ENTER) {
                    if (gui_edit_len < GUI_EDIT_MAX_CHARS - 2) {
                        for (int i = gui_edit_len; i > gui_cursor_pos; i--) {
                            gui_edit_buf[i] = gui_edit_buf[i - 1];
                        }
                        gui_edit_buf[gui_cursor_pos++] = '\n';
                        gui_edit_len++;
                        gui_edit_buf[gui_edit_len] = '\0';
                        gui_edit_dirty = 1;
                    }
                } else if (key == KEY_LEFT_ARROW) {
                    if (gui_cursor_pos > 0) gui_cursor_pos--;
                } else if (key == KEY_RIGHT_ARROW) {
                    if (gui_cursor_pos < gui_edit_len) gui_cursor_pos++;
                } else if (key == KEY_HOME) {
                    while (gui_cursor_pos > 0 && gui_edit_buf[gui_cursor_pos - 1] != '\n') {
                        gui_cursor_pos--;
                    }
                } else if (key == KEY_END) {
                    while (gui_cursor_pos < gui_edit_len && gui_edit_buf[gui_cursor_pos] != '\n') {
                        gui_cursor_pos++;
                    }
                } else if (key == KEY_TAB) {
                    for (int t = 0; t < 4 && gui_edit_len < GUI_EDIT_MAX_CHARS - 2; t++) {
                        for (int i = gui_edit_len; i > gui_cursor_pos; i--) {
                            gui_edit_buf[i] = gui_edit_buf[i - 1];
                        }
                        gui_edit_buf[gui_cursor_pos++] = ' ';
                        gui_edit_len++;
                        gui_edit_buf[gui_edit_len] = '\0';
                        gui_edit_dirty = 1;
                    }
                } else if (key >= 32 && key <= 126) {
                    if (gui_edit_len < GUI_EDIT_MAX_CHARS - 2) {
                        for (int i = gui_edit_len; i > gui_cursor_pos; i--) {
                            gui_edit_buf[i] = gui_edit_buf[i - 1];
                        }
                        gui_edit_buf[gui_cursor_pos++] = (char)key;
                        gui_edit_len++;
                        gui_edit_buf[gui_edit_len] = '\0';
                        gui_edit_dirty = 1;
                    }
                }
            } else if (key == 'q' || key == 'Q') {
                running = 0;
            }
        }

        // 2. Le Estado do Mouse e Scroll Wheel
        mouse_state_t mouse;
        mouse_get_state(&mouse);
        int scroll_d = mouse_consume_scroll();
        if (scroll_d != 0 && win_browser.is_open && z_order[NUM_GUI_WINDOWS - 1] == WIN_ID_BROWSER) {
            app_browser_handle_scroll(scroll_d);
        }

        int mx = mouse.x;
        int my = mouse.y;
        if (mx < 0) mx = 0;
        else if (mx >= GUI_WIDTH) mx = GUI_WIDTH - 1;

        if (my < 0) my = 0;
        else if (my >= GUI_HEIGHT) my = GUI_HEIGHT - 1;

        int click_just_pressed = (mouse.left_button && !prev_left_button);
        uint32_t now = timer_get_ticks();

        // 3. Processamento de Menus Suspensos (Todos os 9 botoes do Cabecalho Superior)
        hover_menu_item = -1;
        if (active_menu == 1) { // Menu migOS
            if (mx >= 4 && mx <= 179 && my >= 21 && my <= 155) {
                hover_menu_item = (my - 23) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 6) hover_menu_item = 6;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) {
                    win_about.is_open = 1;
                    win_about.x = 40; win_about.y = 45;
                    bring_window_to_front(WIN_ID_ABOUT);
                } else if (hover_menu_item == 1) {
                    win_sysmon.is_open = 1;
                    bring_window_to_front(WIN_ID_SYSMON);
                } else if (hover_menu_item == 2) {
                    win_net.is_open = 1;
                    bring_window_to_front(WIN_ID_NET);
                } else if (hover_menu_item == 3) {
                    win_files.is_open = 1;
                    bring_window_to_front(WIN_ID_FILES);
                } else if (hover_menu_item == 4) {
                    win_editor.is_open = 1;
                    bring_window_to_front(WIN_ID_EDITOR);
                } else if (hover_menu_item == 5) {
                    win_desenho.is_open = 1;
                    win_desenho.x = 70; win_desenho.y = 45;
                    bring_window_to_front(WIN_ID_DESENHO);
                } else if (hover_menu_item == 6) {
                    running = 0;
                }
                if (hover_menu_item >= 0) sound_play_sfx(SFX_CLICK);
                active_menu = 0;
            }
        } else if (active_menu == 3) { // Menu File
            if (mx >= 76 && mx <= 251 && my >= 21 && my <= 137) {
                hover_menu_item = (my - 23) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 5) hover_menu_item = 5;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) { // New Document
                    gui_edit_buf[0] = '\0';
                    gui_edit_len = 0;
                    gui_cursor_pos = 0;
                    strcpy(gui_edit_filename, "novo.txt");
                    gui_edit_dirty = 1;
                    win_editor.is_open = 1;
                    bring_window_to_front(WIN_ID_EDITOR);
                } else if (hover_menu_item == 1) { // Open migOS HD
                    win_files.is_open = 1;
                    bring_window_to_front(WIN_ID_FILES);
                } else if (hover_menu_item == 2) { // Open TextEdit
                    win_editor.is_open = 1;
                    bring_window_to_front(WIN_ID_EDITOR);
                } else if (hover_menu_item == 3) { // Open Desenho
                    win_desenho.is_open = 1;
                    win_desenho.x = 70; win_desenho.y = 45;
                    bring_window_to_front(WIN_ID_DESENHO);
                } else if (hover_menu_item == 4) { // Save Active File
                    if (win_editor.is_open) gui_save_editor_file();
                    else if (win_gameboy.is_open) sound_play_sfx(gameboy_sync_save() == 0 ? SFX_SUCCESS : SFX_ALERT);
                    else sound_play_sfx(migfs_sync_to_disk() == 0 ? SFX_SUCCESS : SFX_ALERT);
                } else if (hover_menu_item == 5) { // Close Active Window (Z-Order)
                    for (int zi = NUM_GUI_WINDOWS - 1; zi >= 0; zi--) {
                        int wid = z_order[zi];
                        if (wid == WIN_ID_BROWSER && win_browser.is_open) { win_browser.is_open = 0; break; }
                        if (wid == WIN_ID_NET && win_net.is_open) { win_net.is_open = 0; break; }
                        if (wid == WIN_ID_HELP && win_help.is_open) { win_help.is_open = 0; break; }
                        if (wid == WIN_ID_SYSMON && win_sysmon.is_open) { win_sysmon.is_open = 0; break; }
                        if (wid == WIN_ID_GAMEBOY && win_gameboy.is_open) { win_gameboy.is_open = 0; gameboy_sync_save(); break; }
                        if (wid == WIN_ID_SCRIPT_OUT && win_script_out.is_open) { win_script_out.is_open = 0; break; }
                        if (wid == WIN_ID_DESENHO && win_desenho.is_open) { win_desenho.is_open = 0; break; }
                        if (wid == WIN_ID_EDITOR && win_editor.is_open) { win_editor.is_open = 0; break; }
                        if (wid == WIN_ID_FILES && win_files.is_open) { win_files.is_open = 0; break; }
                        if (wid == WIN_ID_ABOUT && win_about.is_open) { win_about.is_open = 0; break; }
                    }
                }
                if (hover_menu_item >= 0) sound_play_sfx(SFX_CLICK);
                active_menu = 0;
            }
        } else if (active_menu == 5) { // Menu Edit
            if (mx >= 128 && mx <= 313 && my >= 21 && my <= 119) {
                hover_menu_item = (my - 23) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 4) hover_menu_item = 4;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) { // Insert Date/Time no TextEdit
                    char dt_ins[48];
                    rtc_format_datetime(dt_ins, sizeof(dt_ins));
                    size_t dlen = strlen(dt_ins);
                    if (gui_edit_len + (int)dlen + 2 < GUI_EDIT_MAX_CHARS) {
                        for (size_t k = 0; k < dlen; k++) {
                            for (int i = gui_edit_len; i > gui_cursor_pos; i--) {
                                gui_edit_buf[i] = gui_edit_buf[i - 1];
                            }
                            gui_edit_buf[gui_cursor_pos++] = dt_ins[k];
                            gui_edit_len++;
                        }
                        gui_edit_buf[gui_edit_len] = '\0';
                        gui_edit_dirty = 1;
                    }
                    win_editor.is_open = 1;
                    bring_window_to_front(WIN_ID_EDITOR);
                } else if (hover_menu_item == 1) { // Clear Text Buffer
                    gui_edit_buf[0] = '\0';
                    gui_edit_len = 0;
                    gui_cursor_pos = 0;
                    gui_edit_dirty = 1;
                    win_editor.is_open = 1;
                    bring_window_to_front(WIN_ID_EDITOR);
                } else if (hover_menu_item == 2) { // Clear Paint Canvas
                    desenho_init_canvas();
                    win_desenho.is_open = 1;
                    bring_window_to_front(WIN_ID_DESENHO);
                } else if (hover_menu_item == 3) { // Pen Tool (Desenho)
                    desenho_active_tool = DESENHO_TOOL_PEN;
                    win_desenho.is_open = 1;
                    bring_window_to_front(WIN_ID_DESENHO);
                } else if (hover_menu_item == 4) { // Eraser Tool (Desenho)
                    desenho_active_tool = DESENHO_TOOL_ERASER;
                    win_desenho.is_open = 1;
                    bring_window_to_front(WIN_ID_DESENHO);
                }
                if (hover_menu_item >= 0) sound_play_sfx(SFX_CLICK);
                active_menu = 0;
            }
        } else if (active_menu == 6) { // Menu View
            if (mx >= 180 && mx <= 365 && my >= 21 && my <= 119) {
                hover_menu_item = (my - 23) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 4) hover_menu_item = 4;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) { // Arrange Windows (organiza em grade limpa)
                    win_about.x = 32;  win_about.y = 38;
                    win_sysmon.x = (GUI_WIDTH >= 1000) ? 510 : 70; win_sysmon.y = 38;
                    win_files.x = (GUI_WIDTH >= 1450) ? 960 : 60;  win_files.y = 38;
                    win_editor.x = 32; win_editor.y = (GUI_HEIGHT >= 760) ? 400 : 80;
                    win_desenho.x = (GUI_WIDTH >= 1050) ? 515 : 85; win_desenho.y = (GUI_HEIGHT >= 780) ? 445 : 70;
                    win_gameboy.x = (GUI_WIDTH >= 1400) ? 1005 : 120; win_gameboy.y = (GUI_HEIGHT >= 780) ? 430 : 60;
                    win_help.x = (GUI_WIDTH >= 1450) ? 1005 : 95;  win_help.y = 38;
                } else if (hover_menu_item == 1) { // Show All Apps
                    win_about.is_open = 1;  win_about.x = 32;  win_about.y = 38;
                    win_sysmon.is_open = 1; win_sysmon.x = (GUI_WIDTH >= 1000) ? 510 : 70; win_sysmon.y = 38;
                    win_files.is_open = 1;  win_files.x = (GUI_WIDTH >= 1450) ? 960 : 60;  win_files.y = 38;
                    win_editor.is_open = 1; win_editor.x = 32; win_editor.y = (GUI_HEIGHT >= 760) ? 400 : 80;
                    win_desenho.is_open = 1; win_desenho.x = (GUI_WIDTH >= 1050) ? 515 : 85; win_desenho.y = (GUI_HEIGHT >= 780) ? 445 : 70;
                } else if (hover_menu_item == 2) { // Close All Windows
                    if (win_gameboy.is_open) gameboy_sync_save();
                    win_about.is_open = 0;
                    win_files.is_open = 0;
                    win_editor.is_open = 0;
                    win_script_out.is_open = 0;
                    win_desenho.is_open = 0;
                    win_gameboy.is_open = 0;
                    win_sysmon.is_open = 0;
                    win_help.is_open = 0;
                    win_net.is_open = 0;
                    win_browser.is_open = 0;
                } else if (hover_menu_item == 3) { // Refresh Desktop
                    gfx_mark_full_dirty();
                } else if (hover_menu_item == 4) { // Toggle System Monitor
                    win_sysmon.is_open = !win_sysmon.is_open;
                    if (win_sysmon.is_open) bring_window_to_front(WIN_ID_SYSMON);
                }
                if (hover_menu_item >= 0) sound_play_sfx(SFX_CLICK);
                active_menu = 0;
            }
        } else if (active_menu == 2) { // Menu Special
            if (mx >= 232 && mx <= 428 && my >= 21 && my <= 173) {
                hover_menu_item = (my - 23) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 7) hover_menu_item = 7;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) { // migBrowser (Web HTTPS)
                    win_browser.is_open = 1;
                    bring_window_to_front(WIN_ID_BROWSER);
                    sound_play_sfx(SFX_CLICK);
                } else if (hover_menu_item == 1) { // Text Editor
                    win_editor.is_open = 1;
                    bring_window_to_front(WIN_ID_EDITOR);
                } else if (hover_menu_item == 2) { // Desenho (Paint)
                    win_desenho.is_open = 1;
                    win_desenho.x = 70; win_desenho.y = 45;
                    bring_window_to_front(WIN_ID_DESENHO);
                } else if (hover_menu_item == 3) { // Game Boy (migBoy)
                    const char* gb_rom = migfs_exists("PokemonRed.gb") ? "PokemonRed.gb" : (migfs_exists("pokemon.gb") ? "pokemon.gb" : (migfs_exists("game.gb") ? "game.gb" : "PokemonRed.gb"));
                    int res = gameboy_gui_load_rom(gb_rom);
                    if (res == 0) {
                        win_gameboy.is_open = 1;
                        bring_window_to_front(WIN_ID_GAMEBOY);
                        sound_play_sfx(SFX_CLICK);
                    } else {
                        sound_play_sfx(SFX_ALERT);
                    }
                } else if (hover_menu_item == 4) { // Snake Game
                    vga_clear();
                    snake_game_main();
                    keyboard_flush();
                    mouse_set_bounds(0, 0, GUI_WIDTH - 1, GUI_HEIGHT - 1);
                    gfx_mark_full_dirty();
                    mouse_set_position(GUI_WIDTH / 2, GUI_HEIGHT / 2);
                    active_menu = 0;
                    selected_icon = 0;
                    prev_left_button = 0;
                } else if (hover_menu_item == 5) { // Sync Disk (MIGFS)
                    sound_play_sfx(migfs_sync_to_disk() == 0 ? SFX_SUCCESS : SFX_ALERT);
                } else if (hover_menu_item == 6) { // Restart
                    reboot_system();
                } else if (hover_menu_item == 7) { // Shut Down
                    running = 0;
                }
                active_menu = 0;
            }
        } else if (active_menu == 7) { // Menu Help
            if (mx >= 308 && mx <= 503 && my >= 21 && my <= 101) {
                hover_menu_item = (my - 23) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 3) hover_menu_item = 3;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) { // migOS User Guide
                    gui_help_page = 0;
                    win_help.is_open = 1;
                    bring_window_to_front(WIN_ID_HELP);
                } else if (hover_menu_item == 1) { // Keyboard Shortcuts
                    gui_help_page = 1;
                    win_help.is_open = 1;
                    bring_window_to_front(WIN_ID_HELP);
                } else if (hover_menu_item == 2) { // Hardware & Display
                    win_about.is_open = 1;
                    bring_window_to_front(WIN_ID_ABOUT);
                } else if (hover_menu_item == 3) { // Open System Monitor
                    win_sysmon.is_open = 1;
                    bring_window_to_front(WIN_ID_SYSMON);
                }
                if (hover_menu_item >= 0) sound_play_sfx(SFX_CLICK);
                active_menu = 0;
            }
        } else if (active_menu == 8) { // Menu System Monitor (Header)
            if (mx >= 360 && mx <= 592 && my >= 67 && my <= 165) {
                hover_menu_item = (my - 67) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 4) hover_menu_item = 4;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) { // Open Monitor Window
                    win_sysmon.is_open = 1;
                    bring_window_to_front(WIN_ID_SYSMON);
                } else if (hover_menu_item == 1) { // Power: Balanced
                    cpu_set_power_profile(CPU_POWER_BALANCED);
                } else if (hover_menu_item == 2) { // Power: Performance
                    cpu_set_power_profile(CPU_POWER_PERFORMANCE);
                } else if (hover_menu_item == 3) { // Power: Powersave
                    cpu_set_power_profile(CPU_POWER_POWERSAVE);
                } else if (hover_menu_item == 4) { // Hide Monitor Window
                    win_sysmon.is_open = 0;
                }
                if (hover_menu_item >= 0) sound_play_sfx(SFX_CLICK);
                active_menu = 0;
            }
        } else if (active_menu == 9) { // Menu Rede / Seguranca / migShark (Header direito)
            int nmx = GUI_WIDTH - 265;
            if (mx >= nmx && mx <= nmx + 260 && my >= 67 && my <= 201) {
                hover_menu_item = (my - 67) / 18;
                if (hover_menu_item < 0) hover_menu_item = 0;
                if (hover_menu_item > 6) hover_menu_item = 6;
            }
            if (click_just_pressed && my > 20) {
                if (hover_menu_item == 0) { // Abrir migBrowser (Web)
                    win_browser.is_open = 1;
                    bring_window_to_front(WIN_ID_BROWSER);
                    sound_play_sfx(SFX_CLICK);
                } else if (hover_menu_item == 1) { // Network Manager (Conexao)
                    app_net_set_tab(NET_TAB_CONN);
                    win_net.is_open = 1;
                    bring_window_to_front(WIN_ID_NET);
                    sound_play_sfx(SFX_CLICK);
                } else if (hover_menu_item == 2) { // Firewall (migFW)
                    app_net_set_tab(NET_TAB_FW);
                    win_net.is_open = 1;
                    bring_window_to_front(WIN_ID_NET);
                    sound_play_sfx(SFX_CLICK);
                } else if (hover_menu_item == 3) { // Privacidade (migShield)
                    app_net_set_tab(NET_TAB_PRIV);
                    win_net.is_open = 1;
                    bring_window_to_front(WIN_ID_NET);
                    sound_play_sfx(SFX_CLICK);
                } else if (hover_menu_item == 4) { // migShark (Pacotes)
                    app_net_set_tab(NET_TAB_SHARK);
                    win_net.is_open = 1;
                    bring_window_to_front(WIN_ID_NET);
                    sound_play_sfx(SFX_CLICK);
                } else if (hover_menu_item == 5) { // Test Ping (Gateway)
                    app_net_set_tab(NET_TAB_CONN);
                    app_net_run_ping_test();
                    win_net.is_open = 1;
                    bring_window_to_front(WIN_ID_NET);
                } else if (hover_menu_item == 6) { // Disconnect eth0
                    net_disconnect();
                    sound_play_sfx(SFX_CLICK);
                }
                active_menu = 0;
            }
        }

        // Clique na Barra de Menus Superior (Y: 0..20)
        if (click_just_pressed && my <= 20) {
            if (mx >= 0 && mx <= 74) {
                active_menu = (active_menu == 1) ? 0 : 1;
            } else if (mx >= 75 && mx <= 126) {
                active_menu = (active_menu == 3) ? 0 : 3;
            } else if (mx >= 127 && mx <= 178) {
                active_menu = (active_menu == 5) ? 0 : 5;
            } else if (mx >= 179 && mx <= 230) {
                active_menu = (active_menu == 6) ? 0 : 6;
            } else if (mx >= 231 && mx <= 306) {
                active_menu = (active_menu == 2) ? 0 : 2;
            } else if (mx >= 307 && mx <= 358) {
                active_menu = (active_menu == 7) ? 0 : 7;
            } else if (mx >= 359 && mx <= 490) {
                active_menu = (active_menu == 8) ? 0 : 8;
            } else if (mx >= GUI_WIDTH - 180 && mx <= GUI_WIDTH - 88) {
                active_menu = (active_menu == 9) ? 0 : 9;
            } else if (mx >= GUI_WIDTH - 85 && mx <= GUI_WIDTH - 2) {
                active_menu = (active_menu == 4) ? 0 : 4;
            } else {
                active_menu = 0;
            }
            if (active_menu != 0) sound_play_sfx(SFX_CLICK);
        } else if (click_just_pressed && my > 20 && active_menu != 0 && hover_menu_item == -1) {
            active_menu = 0;
        }

        // 4. Processamento de Janelas, Dialogos e Botoes
        if (dialog_open) {
            int dx = 150, dy = 140, dw = 340, dh = 155;
            if (click_just_pressed) {
                // Botao Confirmar / Excluir
                if (mx >= dx + dw - 185 && mx <= dx + dw - 105 && my >= dy + dh - 34 && my <= dy + dh - 12) {
                    execute_dialog_action();
                }
                // Botao Cancelar
                else if (mx >= dx + dw - 95 && mx <= dx + dw - 20 && my >= dy + dh - 34 && my <= dy + dh - 12) {
                    dialog_open = 0;
                    dialog_type = DIALOG_NONE;
                }
            }
        } else if (active_menu == 0) {
            int click_handled = 0;

            if (click_just_pressed) {
                // Percorre as janelas da frente para tras (Z-Order)
                for (int zi = NUM_GUI_WINDOWS - 1; zi >= 0; zi--) {
                    int wid = z_order[zi];

                    if (wid == WIN_ID_BROWSER && win_browser.is_open) {
                        if (mx >= win_browser.x && mx <= win_browser.x + win_browser.w &&
                            my >= win_browser.y && my <= win_browser.y + win_browser.h) {
                            bring_window_to_front(WIN_ID_BROWSER);
                            click_handled = 1;
                            if (mx >= win_browser.x + 4 && mx <= win_browser.x + 19 &&
                                my >= win_browser.y + 3 && my <= win_browser.y + 18) {
                                win_browser.close_pressed = 1;
                                close_box_tracking = WIN_ID_BROWSER;
                            } else if (my <= win_browser.y + 20) {
                                win_browser.is_dragging = 1;
                                win_browser.drag_off_x = mx - win_browser.x;
                                win_browser.drag_off_y = my - win_browser.y;
                            } else {
                                app_browser_handle_click(&win_browser, mx, my);
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_NET && win_net.is_open) {
                        if (mx >= win_net.x && mx <= win_net.x + win_net.w &&
                            my >= win_net.y && my <= win_net.y + win_net.h) {
                            bring_window_to_front(WIN_ID_NET);
                            click_handled = 1;
                            if (mx >= win_net.x + 4 && mx <= win_net.x + 19 &&
                                my >= win_net.y + 3 && my <= win_net.y + 18) {
                                win_net.close_pressed = 1;
                                close_box_tracking = WIN_ID_NET;
                            } else if (my <= win_net.y + 20) {
                                win_net.is_dragging = 1;
                                win_net.drag_off_x = mx - win_net.x;
                                win_net.drag_off_y = my - win_net.y;
                            } else {
                                app_net_handle_click(&win_net, mx, my);
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_HELP && win_help.is_open) {
                        if (mx >= win_help.x && mx <= win_help.x + win_help.w &&
                            my >= win_help.y && my <= win_help.y + win_help.h) {
                            bring_window_to_front(WIN_ID_HELP);
                            click_handled = 1;
                            if (mx >= win_help.x + 4 && mx <= win_help.x + 19 &&
                                my >= win_help.y + 3 && my <= win_help.y + 18) {
                                win_help.close_pressed = 1;
                                close_box_tracking = WIN_ID_HELP;
                            } else if (my <= win_help.y + 20) {
                                win_help.is_dragging = 1;
                                win_help.drag_off_x = mx - win_help.x;
                                win_help.drag_off_y = my - win_help.y;
                            } else if (my >= win_help.y + 26 && my <= win_help.y + 48) {
                                if (mx >= win_help.x + 12 && mx <= win_help.x + 142) {
                                    gui_help_page = 0;
                                    sound_play_sfx(SFX_CLICK);
                                } else if (mx >= win_help.x + 150 && mx <= win_help.x + 310) {
                                    gui_help_page = 1;
                                    sound_play_sfx(SFX_CLICK);
                                }
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_SYSMON && win_sysmon.is_open) {
                        if (mx >= win_sysmon.x && mx <= win_sysmon.x + win_sysmon.w &&
                            my >= win_sysmon.y && my <= win_sysmon.y + win_sysmon.h) {
                            bring_window_to_front(WIN_ID_SYSMON);
                            click_handled = 1;
                            if (mx >= win_sysmon.x + 4 && mx <= win_sysmon.x + 19 &&
                                my >= win_sysmon.y + 3 && my <= win_sysmon.y + 18) {
                                close_box_tracking = WIN_ID_SYSMON;
                                win_sysmon.close_pressed = 1;
                            } else if (my <= win_sysmon.y + 20) {
                                win_sysmon.is_dragging = 1;
                                win_sysmon.drag_off_x = mx - win_sysmon.x;
                                win_sysmon.drag_off_y = my - win_sysmon.y;
                            } else {
                                app_sysmon_handle_click(&win_sysmon, mx, my);
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_SCRIPT_OUT && win_script_out.is_open) {
                        if (mx >= win_script_out.x && mx <= win_script_out.x + win_script_out.w &&
                            my >= win_script_out.y && my <= win_script_out.y + win_script_out.h) {
                            
                            bring_window_to_front(WIN_ID_SCRIPT_OUT);
                            click_handled = 1;

                            if (mx >= win_script_out.x + 4 && mx <= win_script_out.x + 19 &&
                                my >= win_script_out.y + 3 && my <= win_script_out.y + 18) {
                                close_box_tracking = WIN_ID_SCRIPT_OUT;
                                win_script_out.close_pressed = 1;
                            } else if (my <= win_script_out.y + 20) {
                                win_script_out.is_dragging = 1;
                                win_script_out.drag_off_x = mx - win_script_out.x;
                                win_script_out.drag_off_y = my - win_script_out.y;
                            } else if (mx >= win_script_out.x + win_script_out.w - 85 && mx <= win_script_out.x + win_script_out.w - 15 &&
                                       my >= win_script_out.y + win_script_out.h - 26 && my <= win_script_out.y + win_script_out.h - 8) {
                                win_script_out.is_open = 0;
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_GAMEBOY && win_gameboy.is_open) {
                        if (mx >= win_gameboy.x && mx <= win_gameboy.x + win_gameboy.w &&
                            my >= win_gameboy.y && my <= win_gameboy.y + win_gameboy.h) {
                            
                            bring_window_to_front(WIN_ID_GAMEBOY);
                            click_handled = 1;

                            if (mx >= win_gameboy.x + 4 && mx <= win_gameboy.x + 19 &&
                                my >= win_gameboy.y + 3 && my <= win_gameboy.y + 18) {
                                close_box_tracking = WIN_ID_GAMEBOY;
                                win_gameboy.close_pressed = 1;
                            } else if (my <= win_gameboy.y + 20) {
                                win_gameboy.is_dragging = 1;
                                win_gameboy.drag_off_x = mx - win_gameboy.x;
                                win_gameboy.drag_off_y = my - win_gameboy.y;
                            }
                            // Botao "Salvar" (x: win->x + 10..66, y: win->y + 24..42)
                            else if (mx >= win_gameboy.x + 10 && mx <= win_gameboy.x + 66 &&
                                     my >= win_gameboy.y + 24 && my <= win_gameboy.y + 42) {
                                gameboy_sync_save();
                                gb_saved_feedback_timer = 50;
                                sound_play_sfx(SFX_SUCCESS);
                            }
                            // Botao "Paleta" (x: win->x + 72..180, y: win->y + 24..42)
                            else if (mx >= win_gameboy.x + 72 && mx <= win_gameboy.x + 180 &&
                                     my >= win_gameboy.y + 24 && my <= win_gameboy.y + 42) {
                                gameboy_gui_cycle_palette();
                                sound_play_sfx(SFX_CLICK);
                            }
                            // Botao "Reset" (x: win->x + 186..238, y: win->y + 24..42)
                            else if (mx >= win_gameboy.x + 186 && mx <= win_gameboy.x + 238 &&
                                     my >= win_gameboy.y + 24 && my <= win_gameboy.y + 42) {
                                gameboy_gui_reset();
                                sound_play_sfx(SFX_CLICK);
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_DESENHO && win_desenho.is_open) {
                        if (mx >= win_desenho.x && mx <= win_desenho.x + win_desenho.w &&
                            my >= win_desenho.y && my <= win_desenho.y + win_desenho.h) {
                            
                            bring_window_to_front(WIN_ID_DESENHO);
                            click_handled = 1;

                            if (mx >= win_desenho.x + 4 && mx <= win_desenho.x + 19 &&
                                my >= win_desenho.y + 3 && my <= win_desenho.y + 18) {
                                close_box_tracking = WIN_ID_DESENHO;
                                win_desenho.close_pressed = 1;
                            } else if (my <= win_desenho.y + 20) {
                                win_desenho.is_dragging = 1;
                                win_desenho.drag_off_x = mx - win_desenho.x;
                                win_desenho.drag_off_y = my - win_desenho.y;
                            }
                            // Painel lateral de ferramentas
                            else if (mx >= win_desenho.x + 8 && mx <= win_desenho.x + 106 &&
                                     my >= win_desenho.y + 26 && my <= win_desenho.y + 322) {
                                int panel_x = win_desenho.x + 8;
                                int panel_y = win_desenho.y + 26;

                                // Botao Caneta (y: panel_y + 20 .. panel_y + 40)
                                if (my >= panel_y + 20 && my <= panel_y + 40 && mx >= panel_x + 6 && mx <= panel_x + 92) {
                                    desenho_active_tool = DESENHO_TOOL_PEN;
                                    sound_play_sfx(SFX_CLICK);
                                }
                                // Botao Borracha (y: panel_y + 44 .. panel_y + 64)
                                else if (my >= panel_y + 44 && my <= panel_y + 64 && mx >= panel_x + 6 && mx <= panel_x + 92) {
                                    desenho_active_tool = DESENHO_TOOL_ERASER;
                                    sound_play_sfx(SFX_CLICK);
                                }
                                // Espessura: 1px (x: panel_x + 6..46, y: panel_y + 92..112)
                                else if (my >= panel_y + 92 && my <= panel_y + 112 && mx >= panel_x + 6 && mx <= panel_x + 46) {
                                    desenho_pen_thickness = 1;
                                    sound_play_sfx(SFX_CLICK);
                                }
                                // Espessura: 2px (x: panel_x + 50..92, y: panel_y + 92..112)
                                else if (my >= panel_y + 92 && my <= panel_y + 112 && mx >= panel_x + 50 && mx <= panel_x + 92) {
                                    desenho_pen_thickness = 2;
                                    sound_play_sfx(SFX_CLICK);
                                }
                                // Espessura: 4px (x: panel_x + 6..46, y: panel_y + 116..136)
                                else if (my >= panel_y + 116 && my <= panel_y + 136 && mx >= panel_x + 6 && mx <= panel_x + 46) {
                                    desenho_pen_thickness = 4;
                                    sound_play_sfx(SFX_CLICK);
                                }
                                // Espessura: 8px (x: panel_x + 50..92, y: panel_y + 116..136)
                                else if (my >= panel_y + 116 && my <= panel_y + 136 && mx >= panel_x + 50 && mx <= panel_x + 92) {
                                    desenho_pen_thickness = 8;
                                    sound_play_sfx(SFX_CLICK);
                                }
                                // Paleta de Cores (y: panel_y + 184 .. panel_y + 244)
                                else if (my >= panel_y + 184 && my <= panel_y + 244) {
                                    int pal_start_x = panel_x + 6;
                                    int pal_start_y = panel_y + 184;
                                    for (int i = 0; i < 16; i++) {
                                        int c = i % 4;
                                        int r = i / 4;
                                        int sx = pal_start_x + (c * 22);
                                        int sy = pal_start_y + (r * 15);
                                        if (mx >= sx && mx <= sx + 18 && my >= sy && my <= sy + 12) {
                                            desenho_pen_color = desenho_palette[i];
                                            desenho_active_tool = DESENHO_TOOL_PEN;
                                            sound_play_sfx(SFX_CLICK);
                                            break;
                                        }
                                    }
                                }
                                // Botao Limpar (y: panel_y + 272 .. panel_y + 292)
                                else if (my >= panel_y + 272 && my <= panel_y + 292 && mx >= panel_x + 6 && mx <= panel_x + 92) {
                                    desenho_clear_canvas();
                                    sound_play_sfx(SFX_TRASH);
                                }
                            }
                            // Canvas de Desenho
                            else if (mx >= win_desenho.x + 112 && mx < win_desenho.x + 112 + DESENHO_CANVAS_W &&
                                     my >= win_desenho.y + 26 && my < win_desenho.y + 26 + DESENHO_CANVAS_H) {
                                desenho_is_drawing = 1;
                                int cx = mx - (win_desenho.x + 112);
                                int cy = my - (win_desenho.y + 26);
                                desenho_last_x = cx;
                                desenho_last_y = cy;

                                uint32_t color = (desenho_active_tool == DESENHO_TOOL_ERASER) ? GUI_COLOR_WHITE : desenho_pen_color;
                                int is_sq = (desenho_active_tool == DESENHO_TOOL_ERASER);
                                int eff_t = (desenho_active_tool == DESENHO_TOOL_ERASER) ? (desenho_pen_thickness * 2 + 2) : desenho_pen_thickness;
                                desenho_draw_brush(cx, cy, eff_t, is_sq, color);
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_EDITOR && win_editor.is_open) {
                        if (mx >= win_editor.x && mx <= win_editor.x + win_editor.w &&
                            my >= win_editor.y && my <= win_editor.y + win_editor.h) {
                            
                            bring_window_to_front(WIN_ID_EDITOR);
                            click_handled = 1;

                            if (mx >= win_editor.x + 4 && mx <= win_editor.x + 19 &&
                                my >= win_editor.y + 3 && my <= win_editor.y + 18) {
                                close_box_tracking = WIN_ID_EDITOR;
                                win_editor.close_pressed = 1;
                            } else if (my <= win_editor.y + 20) {
                                win_editor.is_dragging = 1;
                                win_editor.drag_off_x = mx - win_editor.x;
                                win_editor.drag_off_y = my - win_editor.y;
                            }
                            // Botoes da Barra de Ferramentas
                            else if (my >= win_editor.y + 25 && my <= win_editor.y + 44) {
                                if (mx >= win_editor.x + 12 && mx <= win_editor.x + 60) {
                                    gui_edit_buf[0] = '\0';
                                    gui_edit_len = 0;
                                    gui_cursor_pos = 0;
                                    strcpy(gui_edit_filename, "novo.txt");
                                    gui_edit_dirty = 1;
                                } else if (mx >= win_editor.x + 64 && mx <= win_editor.x + 112) {
                                    static int open_idx = 0;
                                    size_t total_f = migfs_get_file_count();
                                    if (total_f > 0) {
                                        open_idx = (open_idx + 1) % total_f;
                                        migfs_file_t* mf = migfs_get_file_by_index(open_idx);
                                        if (mf) gui_load_file_to_editor(mf->name);
                                    }
                                } else if (mx >= win_editor.x + 116 && mx <= win_editor.x + 170) {
                                    gui_save_editor_file();
                                } else if (mx >= win_editor.x + 174 && mx <= win_editor.x + 244) {
                                    gui_save_editor_file();
                                    script_run_buffer_capture(gui_edit_buf, gui_script_output, sizeof(gui_script_output));
                                    win_script_out.is_open = 1;
                                    win_script_out.x = win_editor.x + 20;
                                    win_script_out.y = win_editor.y + 30;
                                    bring_window_to_front(WIN_ID_SCRIPT_OUT);
                                } else if (mx >= win_editor.x + 248 && mx <= win_editor.x + 300) {
                                    gui_edit_buf[0] = '\0';
                                    gui_edit_len = 0;
                                    gui_cursor_pos = 0;
                                    gui_edit_dirty = 1;
                                }
                            }
                            // Clique no canvas de texto para posicionar o cursor
                            else if (mx >= win_editor.x + 12 && mx <= win_editor.x + win_editor.w - 12 &&
                                     my >= win_editor.y + 48 && my <= win_editor.y + win_editor.h - 30) {
                                int click_line = (my - (win_editor.y + 54)) / 16;
                                int click_col = (mx - (win_editor.x + 18)) / 8;
                                if (click_line < 0) click_line = 0;
                                if (click_col < 0) click_col = 0;

                                int cur_l = 0, p = 0;
                                while (p < gui_edit_len && cur_l < click_line) {
                                    if (gui_edit_buf[p] == '\n') cur_l++;
                                    p++;
                                }
                                int cur_c = 0;
                                while (p < gui_edit_len && gui_edit_buf[p] != '\n' && cur_c < click_col) {
                                    p++;
                                    cur_c++;
                                }
                                gui_cursor_pos = p;
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_FILES && win_files.is_open) {
                        if (mx >= win_files.x && mx <= win_files.x + win_files.w &&
                            my >= win_files.y && my <= win_files.y + win_files.h) {
                            
                            bring_window_to_front(WIN_ID_FILES);
                            click_handled = 1;

                            if (mx >= win_files.x + 4 && mx <= win_files.x + 19 &&
                                my >= win_files.y + 3 && my <= win_files.y + 18) {
                                close_box_tracking = WIN_ID_FILES;
                                win_files.close_pressed = 1;
                            } else if (my <= win_files.y + 20) {
                                win_files.is_dragging = 1;
                                win_files.drag_off_x = mx - win_files.x;
                                win_files.drag_off_y = my - win_files.y;
                            }
                            // Botoes da Barra de Ferramentas do Gerenciador de Arquivos
                            else if (my >= win_files.y + 24 && my <= win_files.y + 44) {
                                // < Voltar
                                if (mx >= win_files.x + 10 && mx <= win_files.x + 70) {
                                    migfs_get_parent_dir(gui_files_cwd, gui_files_cwd, sizeof(gui_files_cwd));
                                    gui_files_selected = -1;
                                }
                                // + Pasta
                                else if (mx >= win_files.x + 74 && mx <= win_files.x + 136) {
                                    dialog_open = 1;
                                    dialog_type = DIALOG_MKDIR;
                                    strcpy(dialog_title, "Nova Pasta");
                                    strcpy(dialog_prompt, "Digite o nome da nova pasta:");
                                    strcpy(dialog_input, "pasta");
                                    dialog_input_pos = 5;
                                    dialog_target_item[0] = '\0';
                                }
                                // + Arq
                                else if (mx >= win_files.x + 140 && mx <= win_files.x + 192) {
                                    dialog_open = 1;
                                    dialog_type = DIALOG_NEW_FILE;
                                    strcpy(dialog_title, "Novo Arquivo");
                                    strcpy(dialog_prompt, "Digite o nome do novo arquivo:");
                                    strcpy(dialog_input, "novo.txt");
                                    dialog_input_pos = 8;
                                    dialog_target_item[0] = '\0';
                                }
                                // Mover / Renomear
                                else if (mx >= win_files.x + 196 && mx <= win_files.x + 246) {
                                    migfs_dir_item_t items[32];
                                    size_t count = 0;
                                    migfs_get_dir_items(gui_files_cwd, items, 32, &count);
                                    if (gui_files_selected >= 0 && (size_t)gui_files_selected < count) {
                                        dialog_open = 1;
                                        dialog_type = DIALOG_MOVE;
                                        strcpy(dialog_title, "Mover / Renomear");
                                        strcpy(dialog_prompt, "Digite o novo nome ou caminho:");
                                        strncpy(dialog_input, items[gui_files_selected].name, sizeof(dialog_input) - 1);
                                        dialog_input_pos = strlen(dialog_input);
                                        strncpy(dialog_target_item, items[gui_files_selected].full_path, sizeof(dialog_target_item) - 1);
                                    }
                                }
                                // Copiar
                                else if (mx >= win_files.x + 250 && mx <= win_files.x + 304) {
                                    migfs_dir_item_t items[32];
                                    size_t count = 0;
                                    migfs_get_dir_items(gui_files_cwd, items, 32, &count);
                                    if (gui_files_selected >= 0 && (size_t)gui_files_selected < count) {
                                        dialog_open = 1;
                                        dialog_type = DIALOG_COPY;
                                        strcpy(dialog_title, "Copiar Arquivo");
                                        strcpy(dialog_prompt, "Digite o nome da copia / destino:");
                                        snprintf(dialog_input, sizeof(dialog_input), "copia_%s", items[gui_files_selected].name);
                                        dialog_input_pos = strlen(dialog_input);
                                        strncpy(dialog_target_item, items[gui_files_selected].full_path, sizeof(dialog_target_item) - 1);
                                    }
                                }
                                // Excluir
                                else if (mx >= win_files.x + 308 && mx <= win_files.x + 366) {
                                    static migfs_dir_item_t items[32];
                                    size_t count = 0;
                                    migfs_get_dir_items(gui_files_cwd, items, 32, &count);
                                    if (gui_files_selected >= 0 && (size_t)gui_files_selected < count) {
                                        dialog_open = 1;
                                        dialog_type = DIALOG_DELETE;
                                        strcpy(dialog_title, "Excluir Item");
                                        snprintf(dialog_prompt, sizeof(dialog_prompt), "Excluir '%s'?", items[gui_files_selected].name);
                                        dialog_input[0] = '\0';
                                        dialog_input_pos = 0;
                                        strncpy(dialog_target_item, items[gui_files_selected].full_path, sizeof(dialog_target_item) - 1);
                                    }
                                }
                            }
                            // Clique na lista de arquivos/pastas
                            else if (mx >= win_files.x + 10 && mx <= win_files.x + win_files.w - 10 &&
                                     my >= win_files.y + 60 && my <= win_files.y + win_files.h - 28) {
                                static migfs_dir_item_t items[32];
                                size_t count = 0;
                                migfs_get_dir_items(gui_files_cwd, items, 32, &count);

                                int clicked_idx = (my - (win_files.y + 64)) / 24;
                                if (clicked_idx >= 0 && (size_t)clicked_idx < count) {
                                    if (last_file_click_idx == clicked_idx && (now - last_file_click_time) < 80) {
                                        // Duplo clique bem-sucedido!
                                        if (items[clicked_idx].is_dir) {
                                            if (strcmp(items[clicked_idx].name, "..") == 0) {
                                                migfs_get_parent_dir(gui_files_cwd, gui_files_cwd, sizeof(gui_files_cwd));
                                            } else {
                                                strncpy(gui_files_cwd, items[clicked_idx].full_path, sizeof(gui_files_cwd) - 1);
                                                gui_files_cwd[sizeof(gui_files_cwd) - 1] = '\0';
                                            }
                                            gui_files_selected = -1;
                                            last_file_click_idx = -1;
                                            last_file_click_time = 0;
                                            sound_play_sfx(SFX_CLICK);
                                        } else if (strstr(items[clicked_idx].name, ".gb")) {
                                            int res = gameboy_gui_load_rom(items[clicked_idx].full_path);
                                            if (res == 0) {
                                                win_gameboy.is_open = 1;
                                                bring_window_to_front(WIN_ID_GAMEBOY);
                                                sound_play_sfx(SFX_CLICK);
                                            } else {
                                                sound_play_sfx(SFX_ALERT);
                                            }
                                            last_file_click_idx = -1;
                                            last_file_click_time = 0;
                                        } else {
                                            gui_load_file_to_editor(items[clicked_idx].full_path);
                                            win_editor.is_open = 1;
                                            bring_window_to_front(WIN_ID_EDITOR);
                                            sound_play_sfx(SFX_CLICK);
                                            last_file_click_idx = -1;
                                            last_file_click_time = 0;
                                        }
                                    } else {
                                        gui_files_selected = clicked_idx;
                                        last_file_click_idx = clicked_idx;
                                        last_file_click_time = now;
                                    }
                                }
                            }
                            break;
                        }
                    } else if (wid == WIN_ID_ABOUT && win_about.is_open) {
                        if (mx >= win_about.x && mx <= win_about.x + win_about.w &&
                            my >= win_about.y && my <= win_about.y + win_about.h) {
                            
                            bring_window_to_front(WIN_ID_ABOUT);
                            click_handled = 1;

                            if (mx >= win_about.x + 4 && mx <= win_about.x + 19 &&
                                my >= win_about.y + 3 && my <= win_about.y + 18) {
                                close_box_tracking = WIN_ID_ABOUT;
                                win_about.close_pressed = 1;
                            } else if (my <= win_about.y + 20) {
                                win_about.is_dragging = 1;
                                win_about.drag_off_x = mx - win_about.x;
                                win_about.drag_off_y = my - win_about.y;
                            }
                            break;
                        }
                    }
                }
            }

            // Rastreamento dinamico do estado pressionado do Go-Away Box durante o clique
            if (mouse.left_button && close_box_tracking != 0) {
                gui_window_t* tw = NULL;
                if (close_box_tracking == WIN_ID_ABOUT) tw = &win_about;
                else if (close_box_tracking == WIN_ID_FILES) tw = &win_files;
                else if (close_box_tracking == WIN_ID_EDITOR) tw = &win_editor;
                else if (close_box_tracking == WIN_ID_SCRIPT_OUT) tw = &win_script_out;
                else if (close_box_tracking == WIN_ID_DESENHO) tw = &win_desenho;
                else if (close_box_tracking == WIN_ID_GAMEBOY) tw = &win_gameboy;
                else if (close_box_tracking == WIN_ID_SYSMON) tw = &win_sysmon;
                else if (close_box_tracking == WIN_ID_HELP) tw = &win_help;
                else if (close_box_tracking == WIN_ID_NET) tw = &win_net;
                else if (close_box_tracking == WIN_ID_BROWSER) tw = &win_browser;

                if (tw && tw->is_open) {
                    int in_box = (mx >= tw->x + 4 && mx <= tw->x + 19 && my >= tw->y + 3 && my <= tw->y + 18);
                    tw->close_pressed = in_box;
                }
            }

            // Liberacao do mouse (Mouse Up): executa o fechamento com animacao se solto dentro do quadrado
            if (!mouse.left_button) {
                if (close_box_tracking != 0) {
                    gui_window_t* tw = NULL;
                    if (close_box_tracking == WIN_ID_ABOUT) tw = &win_about;
                    else if (close_box_tracking == WIN_ID_FILES) tw = &win_files;
                    else if (close_box_tracking == WIN_ID_EDITOR) tw = &win_editor;
                    else if (close_box_tracking == WIN_ID_SCRIPT_OUT) tw = &win_script_out;
                    else if (close_box_tracking == WIN_ID_DESENHO) tw = &win_desenho;
                    else if (close_box_tracking == WIN_ID_GAMEBOY) tw = &win_gameboy;
                    else if (close_box_tracking == WIN_ID_SYSMON) tw = &win_sysmon;
                    else if (close_box_tracking == WIN_ID_HELP) tw = &win_help;
                    else if (close_box_tracking == WIN_ID_NET) tw = &win_net;
                    else if (close_box_tracking == WIN_ID_BROWSER) tw = &win_browser;

                    if (tw && tw->is_open && tw->close_pressed) {
                        tw->is_open = 0;
                        if (close_box_tracking == WIN_ID_GAMEBOY) {
                            gameboy_sync_save();
                        }
                    }
                    if (tw) tw->close_pressed = 0;
                    close_box_tracking = 0;
                }

                win_about.is_dragging = 0;
                win_files.is_dragging = 0;
                win_editor.is_dragging = 0;
                win_script_out.is_dragging = 0;
                win_desenho.is_dragging = 0;
                win_gameboy.is_dragging = 0;
                win_sysmon.is_dragging = 0;
                win_help.is_dragging = 0;
                win_net.is_dragging = 0;
                win_browser.is_dragging = 0;
                desenho_is_drawing = 0;
                desenho_last_x = -1;
                desenho_last_y = -1;
            }

            if (win_about.is_dragging) {
                win_about.x = mx - win_about.drag_off_x;
                win_about.y = my - win_about.drag_off_y;
                if (win_about.x < 4) win_about.x = 4;
                if (win_about.y < 22) win_about.y = 22;
            }

            if (win_files.is_dragging) {
                win_files.x = mx - win_files.drag_off_x;
                win_files.y = my - win_files.drag_off_y;
                if (win_files.x < 4) win_files.x = 4;
                if (win_files.y < 22) win_files.y = 22;
            }

            if (win_editor.is_dragging) {
                win_editor.x = mx - win_editor.drag_off_x;
                win_editor.y = my - win_editor.drag_off_y;
                if (win_editor.x < 4) win_editor.x = 4;
                if (win_editor.y < 22) win_editor.y = 22;
            }

            if (win_script_out.is_dragging) {
                win_script_out.x = mx - win_script_out.drag_off_x;
                win_script_out.y = my - win_script_out.drag_off_y;
                if (win_script_out.x < 4) win_script_out.x = 4;
                if (win_script_out.y < 22) win_script_out.y = 22;
            }

            if (win_desenho.is_dragging) {
                win_desenho.x = mx - win_desenho.drag_off_x;
                win_desenho.y = my - win_desenho.drag_off_y;
                if (win_desenho.x < 4) win_desenho.x = 4;
                if (win_desenho.y < 22) win_desenho.y = 22;
            }

            if (win_gameboy.is_dragging) {
                win_gameboy.x = mx - win_gameboy.drag_off_x;
                win_gameboy.y = my - win_gameboy.drag_off_y;
                if (win_gameboy.x < 4) win_gameboy.x = 4;
                if (win_gameboy.y < 22) win_gameboy.y = 22;
            }

            if (win_sysmon.is_dragging) {
                win_sysmon.x = mx - win_sysmon.drag_off_x;
                win_sysmon.y = my - win_sysmon.drag_off_y;
                if (win_sysmon.x < 4) win_sysmon.x = 4;
                if (win_sysmon.y < 22) win_sysmon.y = 22;
            }

            if (win_help.is_dragging) {
                win_help.x = mx - win_help.drag_off_x;
                win_help.y = my - win_help.drag_off_y;
                if (win_help.x < 4) win_help.x = 4;
                if (win_help.y < 22) win_help.y = 22;
            }

            if (win_net.is_dragging) {
                win_net.x = mx - win_net.drag_off_x;
                win_net.y = my - win_net.drag_off_y;
                if (win_net.x < 4) win_net.x = 4;
                if (win_net.y < 22) win_net.y = 22;
            }
            if (win_browser.is_dragging) {
                win_browser.x = mx - win_browser.drag_off_x;
                win_browser.y = my - win_browser.drag_off_y;
                if (win_browser.x < 4) win_browser.x = 4;
                if (win_browser.y < 22) win_browser.y = 22;
            }

            // Traco continuo no Canvas de Desenho enquanto o botao do mouse estiver pressionado
            if (mouse.left_button && desenho_is_drawing && win_desenho.is_open) {
                int cx = mx - (win_desenho.x + 112);
                int cy = my - (win_desenho.y + 26);
                if (cx < 0) cx = 0;
                if (cx >= DESENHO_CANVAS_W) cx = DESENHO_CANVAS_W - 1;
                if (cy < 0) cy = 0;
                if (cy >= DESENHO_CANVAS_H) cy = DESENHO_CANVAS_H - 1;

                if (desenho_last_x >= 0 && desenho_last_y >= 0) {
                    uint32_t color = (desenho_active_tool == DESENHO_TOOL_ERASER) ? GUI_COLOR_WHITE : desenho_pen_color;
                    int is_sq = (desenho_active_tool == DESENHO_TOOL_ERASER);
                    int eff_t = (desenho_active_tool == DESENHO_TOOL_ERASER) ? (desenho_pen_thickness * 2 + 2) : desenho_pen_thickness;
                    desenho_draw_line(desenho_last_x, desenho_last_y, cx, cy, eff_t, is_sq, color);
                }
                desenho_last_x = cx;
                desenho_last_y = cy;
            }

            // 5. Processamento de Icones do Desktop (alinhados dinamicamente a borda direita)
            if (click_just_pressed && !click_handled &&
                !win_about.is_dragging && !win_files.is_dragging && !win_editor.is_dragging && !win_script_out.is_dragging &&
                !win_desenho.is_dragging && !win_gameboy.is_dragging && !win_sysmon.is_dragging && !win_help.is_dragging && !win_net.is_dragging && !win_browser.is_dragging && !desenho_is_drawing) {

                int icon_min_x = GUI_WIDTH - 80;
                int icon_max_x = GUI_WIDTH - 6;
                int trash_y    = GUI_HEIGHT - 84;
                int clicked_icon = 0;

                if (mx >= icon_min_x && mx <= icon_max_x) {
                    if (my >= 24 && my <= 72) clicked_icon = 1;
                    else if (my >= 80 && my <= 128) clicked_icon = 2;
                    else if (my >= 136 && my <= 184) clicked_icon = 3;
                    else if (my >= 192 && my <= 240) clicked_icon = 4;
                    else if (my >= 248 && my <= 296) clicked_icon = 5;
                    else if (my >= 304 && my <= 352) clicked_icon = 6;
                    else if (my >= 360 && my <= 408) clicked_icon = 8;
                    else if (my >= trash_y - 6 && my <= trash_y + 50) clicked_icon = 7;
                }

                if (clicked_icon != 0) {
                    selected_icon = clicked_icon;
                    if (last_click_icon == clicked_icon && (now - last_click_time) < 80) {
                        if (clicked_icon == 1) {
                            win_files.is_open = 1;
                            win_files.x = 60; win_files.y = 65;
                            bring_window_to_front(WIN_ID_FILES);
                            sound_play_sfx(SFX_CLICK);
                        } else if (clicked_icon == 2) {
                            win_editor.is_open = 1;
                            win_editor.x = 75; win_editor.y = 48;
                            bring_window_to_front(WIN_ID_EDITOR);
                            sound_play_sfx(SFX_CLICK);
                        } else if (clicked_icon == 3) {
                            win_desenho.is_open = 1;
                            win_desenho.x = 70; win_desenho.y = 45;
                            bring_window_to_front(WIN_ID_DESENHO);
                            sound_play_sfx(SFX_CLICK);
                        } else if (clicked_icon == 4) {
                            const char* gb_rom = migfs_exists("PokemonRed.gb") ? "PokemonRed.gb" : (migfs_exists("pokemon.gb") ? "pokemon.gb" : "PokemonRed.gb");
                            int res = gameboy_gui_load_rom(gb_rom);
                            if (res == 0) {
                                win_gameboy.is_open = 1;
                                bring_window_to_front(WIN_ID_GAMEBOY);
                                sound_play_sfx(SFX_CLICK);
                            } else {
                                sound_play_sfx(SFX_ALERT);
                            }
                        } else if (clicked_icon == 5) {
                            vga_clear();
                            snake_game_main();
                            keyboard_flush();
                            mouse_set_bounds(0, 0, GUI_WIDTH - 1, GUI_HEIGHT - 1);
                            gfx_mark_full_dirty();
                            mouse_set_position(GUI_WIDTH / 2, GUI_HEIGHT / 2);
                            active_menu = 0;
                            selected_icon = 0;
                            prev_left_button = 0;
                        } else if (clicked_icon == 6) {
                            running = 0;
                        } else if (clicked_icon == 8) {
                            win_browser.is_open = 1;
                            bring_window_to_front(WIN_ID_BROWSER);
                            sound_play_sfx(SFX_CLICK);
                        }
                        last_click_icon = 0;
                        last_click_time = 0;
                    } else {
                        last_click_icon = clicked_icon;
                        last_click_time = now;
                    }
                } else if (my > 20) {
                    selected_icon = 0;
                }
            }
        }

        prev_left_button = mouse.left_button;

        // 6. RENDERIZACAO COMPLETA NO BACKBUFFER 640x480
        draw_desktop_background();

        // Renderiza Icones no Desktop (dinamicamente ancorados a borda direita)
        int ix = GUI_WIDTH - 60;
        int trash_y = GUI_HEIGHT - 84;

        // Icone 1: migOS HD
        draw_icon_24x18(ix, 28, icon_hd_24x18);
        if (selected_icon == 1) {
            gui_draw_rect_fill(ix - 18, 50, 60, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 14, 52, "migOS HD", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 14, 52, "migOS HD", GUI_COLOR_BLACK);
        }

        // Icone 2: TextEdit.app
        draw_icon_24x18(ix, 84, icon_edit_24x18);
        if (selected_icon == 2) {
            gui_draw_rect_fill(ix - 20, 106, 64, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 16, 108, "TextEdit", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 16, 108, "TextEdit", GUI_COLOR_BLACK);
        }

        // Icone 3: Desenho.app
        draw_icon_desenho_24x18(ix, 140, icon_desenho_24x18);
        if (selected_icon == 3) {
            gui_draw_rect_fill(ix - 16, 162, 58, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 12, 164, "Desenho", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 12, 164, "Desenho", GUI_COLOR_BLACK);
        }

        // Icone 4: Pokemon.app
        draw_icon_24x18(ix, 196, icon_pokemon_24x18);
        if (selected_icon == 4) {
            gui_draw_rect_fill(ix - 20, 218, 64, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 16, 220, "Pokemon", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 16, 220, "Pokemon", GUI_COLOR_BLACK);
        }

        // Icone 5: Snake.app
        draw_icon_24x18(ix, 252, icon_snake_24x18);
        if (selected_icon == 5) {
            gui_draw_rect_fill(ix - 16, 274, 56, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 12, 276, "Snake", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 12, 276, "Snake", GUI_COLOR_BLACK);
        }

        // Icone 6: Terminal.app
        draw_icon_24x18(ix, 308, icon_term_24x18);
        if (selected_icon == 6) {
            gui_draw_rect_fill(ix - 22, 330, 68, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 18, 332, "Terminal", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 18, 332, "Terminal", GUI_COLOR_BLACK);
        }

        // Icone 8: migBrowser (Web HTTPS)
        draw_icon_desenho_24x18(ix, 364, icon_browser_24x18);
        if (selected_icon == 8) {
            gui_draw_rect_fill(ix - 20, 386, 62, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 16, 388, "migWeb", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 16, 388, "migWeb", GUI_COLOR_BLACK);
        }

        // Icone 7: Trash
        draw_icon_trash_20x22(ix + 2, trash_y, icon_trash_20x22);
        if (selected_icon == 7) {
            gui_draw_rect_fill(ix - 14, trash_y + 26, 52, 18, GUI_COLOR_BLACK);
            gui_draw_string(ix - 10, trash_y + 28, "Trash", GUI_COLOR_WHITE);
        } else {
            gui_draw_string(ix - 10, trash_y + 28, "Trash", GUI_COLOR_BLACK);
        }

        // Executa 1 frame da CPU e PPU do Game Boy se a janela estiver aberta
        if (win_gameboy.is_open && gameboy_gui_is_loaded()) {
            gameboy_gui_step_frame();
        }
        if (gb_saved_feedback_timer > 0) {
            gb_saved_feedback_timer--;
        }

        // Atualiza amostragem do System Monitor e polling da placa de rede (ARP/ICMP)
        app_sysmon_sample();
        net_poll();

        // Renderiza Janelas na ordem do Z-Order (do fundo para a frente)
        for (int zi = 0; zi < NUM_GUI_WINDOWS; zi++) {
            int wid = z_order[zi];
            if (wid == WIN_ID_ABOUT) {
                render_win_about(&win_about);
            } else if (wid == WIN_ID_FILES) {
                render_win_files(&win_files);
            } else if (wid == WIN_ID_EDITOR) {
                render_win_editor(&win_editor);
            } else if (wid == WIN_ID_SCRIPT_OUT) {
                render_win_script_out(&win_script_out);
            } else if (wid == WIN_ID_DESENHO) {
                render_win_desenho(&win_desenho);
            } else if (wid == WIN_ID_GAMEBOY) {
                render_win_gameboy(&win_gameboy);
            } else if (wid == WIN_ID_SYSMON) {
                if (win_sysmon.is_open) {
                    gui_draw_window(&win_sysmon);
                    app_sysmon_render(&win_sysmon);
                }
            } else if (wid == WIN_ID_HELP) {
                render_win_help(&win_help);
            } else if (wid == WIN_ID_NET) {
                if (win_net.is_open) {
                    gui_draw_window(&win_net);
                    app_net_render(&win_net);
                }
            } else if (wid == WIN_ID_BROWSER) {
                if (win_browser.is_open) {
                    gui_draw_window(&win_browser);
                    app_browser_render(&win_browser, mx, my);
                }
            }
        }

        // Renderiza Barra de Menus Superior
        draw_menu_bar(active_menu);

        // Renderiza Menus Suspensos Abertos
        if (active_menu != 0) {
            draw_dropdown_menu(active_menu, hover_menu_item);
        }

        // Renderiza Caixa de Dialogo Modal se aberta
        if (dialog_open) {
            render_dialog_modal();
        }

        // Renderiza Cursor do Mouse
        draw_mouse_cursor(mx, my);

        // Envia para o Framebuffer Linear via SSE2 + PAT Write-Combining (Dirty Rects)
        gfx_mark_full_dirty();
        gfx_present();

        // Executa navegacao diferida do migBrowser APOS mostrar feedback "Carregando..." na tela!
        if (win_browser.is_open) {
            app_browser_tick(&win_browser);
        }

        sleep(10);
    }

    // Limpeza e restauracao limpa do Terminal CLI
    gameboy_gui_cleanup();
    keyboard_flush();
    mouse_flush_events();
    gfx_shutdown();
    if (desenho_canvas) {
        kfree(desenho_canvas);
        desenho_canvas = NULL;
    }

    vga_clear();
}
