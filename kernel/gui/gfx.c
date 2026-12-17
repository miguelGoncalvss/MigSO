#include <gui/gfx.h>
#include <gui/gui.h>
#include <gui/font8x8.h>
#include <drivers/fb.h>
#include <kernel/kheap.h>
#include <libc/string.h>

static uint32_t* g_backbuf = NULL;
static uint32_t  g_width   = 640;
static uint32_t  g_height  = 480;

static int dirty_active = 0;
static int dirty_x1 = 0, dirty_y1 = 0, dirty_x2 = 0, dirty_y2 = 0;

int gfx_init(void) {
    g_width  = fb_get_width();
    g_height = fb_get_height();
    if (g_width == 0) g_width = 640;
    if (g_height == 0) g_height = 480;

    if (g_backbuf) {
        kfree(g_backbuf);
        g_backbuf = NULL;
    }

    g_backbuf = (uint32_t*)kmalloc((size_t)g_width * (size_t)g_height * sizeof(uint32_t));
    if (!g_backbuf) return 0;

    dirty_active = 0;
    gfx_mark_full_dirty();
    return 1;
}

void gfx_shutdown(void) {
    if (g_backbuf) {
        kfree(g_backbuf);
        g_backbuf = NULL;
    }
    dirty_active = 0;
}

uint32_t* gfx_get_backbuffer(void) { return g_backbuf; }
uint32_t  gfx_get_width(void)      { return g_width; }
uint32_t  gfx_get_height(void)     { return g_height; }

void gfx_mark_dirty(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = x + w;
    int y2 = y + h;
    if (x2 > (int)g_width)  x2 = (int)g_width;
    if (y2 > (int)g_height) y2 = (int)g_height;
    if (x1 >= x2 || y1 >= y2) return;

    if (!dirty_active) {
        dirty_x1 = x1; dirty_y1 = y1;
        dirty_x2 = x2; dirty_y2 = y2;
        dirty_active = 1;
    } else {
        if (x1 < dirty_x1) dirty_x1 = x1;
        if (y1 < dirty_y1) dirty_y1 = y1;
        if (x2 > dirty_x2) dirty_x2 = x2;
        if (y2 > dirty_y2) dirty_y2 = y2;
    }
}

void gfx_mark_full_dirty(void) {
    dirty_x1 = 0;
    dirty_y1 = 0;
    dirty_x2 = (int)g_width;
    dirty_y2 = (int)g_height;
    dirty_active = 1;
}

void gfx_present(void) {
    if (!g_backbuf || !dirty_active) return;

    int w = dirty_x2 - dirty_x1;
    int h = dirty_y2 - dirty_y1;
    if (dirty_x1 == 0 && dirty_y1 == 0 && w == (int)g_width && h == (int)g_height) {
        fb_blit_full(g_backbuf);
    } else {
        fb_blit_rect(g_backbuf, (int)g_width, dirty_x1, dirty_y1, w, h);
    }
    dirty_active = 0;
}

void gfx_present_rect(int x, int y, int w, int h) {
    if (!g_backbuf || w <= 0 || h <= 0) return;
    fb_blit_rect(g_backbuf, (int)g_width, x, y, w, h);
}

// ============================================================
// Primitivas 2D (Desenham no Backbuffer de Resolucao Dinamica)
// ============================================================

void gui_draw_pixel(int x, int y, uint32_t color) {
    if (!g_backbuf) return;
    if (x >= 0 && x < (int)g_width && y >= 0 && y < (int)g_height) {
        g_backbuf[(size_t)y * g_width + (size_t)x] = color;
    }
}

void gui_draw_line_h(int x, int y, int w, uint32_t color) {
    if (!g_backbuf || y < 0 || y >= (int)g_height || w <= 0) return;
    int x1 = x < 0 ? 0 : x;
    int x2 = x + w;
    if (x2 > (int)g_width) x2 = (int)g_width;
    uint32_t* row = &g_backbuf[(size_t)y * g_width];
    for (int px = x1; px < x2; px++) {
        row[px] = color;
    }
}

void gui_draw_line_v(int x, int y, int h, uint32_t color) {
    if (!g_backbuf || x < 0 || x >= (int)g_width || h <= 0) return;
    int y1 = y < 0 ? 0 : y;
    int y2 = y + h;
    if (y2 > (int)g_height) y2 = (int)g_height;
    for (int py = y1; py < y2; py++) {
        g_backbuf[(size_t)py * g_width + (size_t)x] = color;
    }
}

void gui_draw_rect_fill(int x, int y, int w, int h, uint32_t color) {
    if (!g_backbuf || w <= 0 || h <= 0) return;
    int x1 = x < 0 ? 0 : x;
    int y1 = y < 0 ? 0 : y;
    int x2 = x + w;
    int y2 = y + h;
    if (x2 > (int)g_width)  x2 = (int)g_width;
    if (y2 > (int)g_height) y2 = (int)g_height;
    if (x1 >= x2 || y1 >= y2) return;

    int fill_w = x2 - x1;
    for (int j = y1; j < y2; j++) {
        uint32_t* row = &g_backbuf[(size_t)j * g_width + (size_t)x1];
        int count = fill_w;
        while (count >= 4) {
            row[0] = color; row[1] = color;
            row[2] = color; row[3] = color;
            row += 4; count -= 4;
        }
        while (count--) *row++ = color;
    }
}

void gui_draw_rect(int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return;
    gui_draw_line_h(x, y, w, color);
    gui_draw_line_h(x, y + h - 1, w, color);
    gui_draw_line_v(x, y, h, color);
    gui_draw_line_v(x + w - 1, y, h, color);
}

void gui_draw_inset_frame(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    gui_draw_rect_fill(x, y, w, h, GUI_COLOR_WHITE);
    gui_draw_line_h(x, y, w, GUI_COLOR_DARK_GRAY);
    gui_draw_line_v(x, y, h, GUI_COLOR_DARK_GRAY);
    gui_draw_line_h(x, y + h - 1, w, GUI_COLOR_MID_GRAY);
    gui_draw_line_v(x + w - 1, y, h, GUI_COLOR_MID_GRAY);
}

void gui_draw_button(int x, int y, int w, int h, const char* text, int is_pressed) {
    if (w <= 0 || h <= 0) return;
    if (is_pressed) {
        gui_draw_rect_fill(x, y, w, h, GUI_COLOR_BLACK);
        int tlen = (int)strlen(text) * 8;
        gui_draw_string(x + (w - tlen) / 2, y + (h - 14) / 2, text, GUI_COLOR_WHITE);
    } else {
        gui_draw_rect_fill(x, y, w, h, GUI_COLOR_LIGHT_GRAY);
        gui_draw_rect(x, y, w, h, GUI_COLOR_BLACK);
        gui_draw_line_h(x + 1, y + 1, w - 2, GUI_COLOR_WHITE);
        gui_draw_line_v(x + 1, y + 1, h - 2, GUI_COLOR_WHITE);
        gui_draw_line_h(x + 1, y + h - 2, w - 2, GUI_COLOR_MID_GRAY);
        gui_draw_line_v(x + w - 2, y + 1, h - 2, GUI_COLOR_MID_GRAY);
        int tlen = (int)strlen(text) * 8;
        gui_draw_string(x + (w - tlen) / 2, y + (h - 14) / 2, text, GUI_COLOR_BLACK);
    }
}

void gui_draw_char(int x, int y, char c, uint32_t fg) {
    if (!g_backbuf) return;
    unsigned char uc = (unsigned char)c;
    if (uc > 127) uc = ' ';
    const uint8_t* glyph = font8x8_basic[uc];
    for (int cy = 0; cy < 8; cy++) {
        int py1 = y + (cy * 2);
        int py2 = py1 + 1;
        if (py1 < 0 || py2 >= (int)g_height) continue;
        uint8_t row = glyph[cy];
        uint32_t* row1 = &g_backbuf[(size_t)py1 * g_width + (size_t)x];
        uint32_t* row2 = &g_backbuf[(size_t)py2 * g_width + (size_t)x];
        for (int cx = 0; cx < 8; cx++) {
            int px = x + cx;
            if (px >= 0 && px < (int)g_width && (row & (1 << (7 - cx)))) {
                row1[cx] = fg;
                row2[cx] = fg;
            }
        }
    }
}

void gui_draw_char_clipped(int x, int y, char c, uint32_t fg, int min_x, int max_x, int min_y, int max_y) {
    unsigned char uc = (unsigned char)c;
    if (uc > 127) uc = ' ';
    const uint8_t* glyph = font8x8_basic[uc];
    for (int cy = 0; cy < 8; cy++) {
        int py1 = y + (cy * 2);
        int py2 = py1 + 1;
        uint8_t row = glyph[cy];
        for (int cx = 0; cx < 8; cx++) {
            int px = x + cx;
            if (px < min_x || px > max_x) continue;
            if (row & (1 << (7 - cx))) {
                if (py1 >= min_y && py1 <= max_y) gui_draw_pixel(px, py1, fg);
                if (py2 >= min_y && py2 <= max_y) gui_draw_pixel(px, py2, fg);
            }
        }
    }
}

void gui_draw_string(int x, int y, const char* str, uint32_t fg) {
    if (!str) return;
    for (int i = 0; str[i] != '\0'; i++) {
        gui_draw_char(x + (i * 8), y, str[i], fg);
    }
}

void gui_draw_string_clipped(int x, int y, const char* str, uint32_t fg, int max_x) {
    if (!str) return;
    for (int i = 0; str[i] != '\0'; i++) {
        int px = x + (i * 8);
        if (px > max_x) break;
        if (px + 7 > max_x) {
            gui_draw_char_clipped(px, y, str[i], fg, 0, max_x, 0, (int)g_height - 1);
        } else {
            gui_draw_char(px, y, str[i], fg);
        }
    }
}

void gui_draw_string_win(gui_window_t* win, int rel_x, int rel_y, const char* str, uint32_t fg) {
    if (!win || !win->is_open || !str) return;
    gui_draw_string_clipped(win->x + rel_x, win->y + rel_y, str, fg, win->x + win->w - 6);
}

void gui_draw_window(gui_window_t* win) {
    if (!win || !win->is_open) return;

    gui_draw_rect_fill(win->x + 3, win->y + 3, win->w, win->h, GUI_COLOR_BLACK);
    gui_draw_rect_fill(win->x, win->y, win->w, win->h, GUI_COLOR_WHITE);
    gui_draw_rect(win->x, win->y, win->w, win->h, GUI_COLOR_BLACK);

    gui_draw_rect_fill(win->x + 1, win->y + 1, win->w - 2, 19, GUI_COLOR_WHITE);
    for (int line_y = win->y + 3; line_y <= win->y + 17; line_y += 2) {
        gui_draw_line_h(win->x + 24, line_y, win->w - 32, GUI_COLOR_DARK_GRAY);
    }

    int box_x = win->x + 5;
    int box_y = win->y + 4;
    gui_draw_rect(box_x, box_y, 13, 13, GUI_COLOR_BLACK);
    if (win->close_pressed) {
        gui_draw_rect_fill(box_x + 1, box_y + 1, 11, 11, GUI_COLOR_LIGHT_GRAY);
        gui_draw_rect(box_x + 2, box_y + 2, 9, 9, GUI_COLOR_MID_GRAY);
        gui_draw_rect_fill(box_x + 3, box_y + 3, 7, 7, GUI_COLOR_BLACK);
    } else {
        gui_draw_rect_fill(box_x + 1, box_y + 1, 11, 11, GUI_COLOR_WHITE);
        gui_draw_rect(box_x + 2, box_y + 2, 9, 9, GUI_COLOR_LIGHT_GRAY);
    }

    int title_len = (int)strlen(win->title) * 8;
    int title_x = win->x + (win->w / 2) - (title_len / 2);
    gui_draw_rect_fill(title_x - 6, win->y + 2, title_len + 12, 16, GUI_COLOR_WHITE);
    gui_draw_string(title_x, win->y + 2, win->title, GUI_COLOR_BLACK);
    gui_draw_line_h(win->x, win->y + 20, win->w, GUI_COLOR_BLACK);
}
