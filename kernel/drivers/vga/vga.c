#include <drivers/vga.h>
#include <drivers/fb.h>
#include <drivers/serial.h>
#include <gui/font8x8.h>

#define TERM_BUFFER_LINES 200

static int term_cols = 80;
static int term_rows = 30;
static int term_scale = 1;      // 1 = 8x16 nativo, 2 = 16x32 HiDPI (monitores 2K/4K ou preferencia)
static int term_cell_w = 8;
static int term_cell_h = 16;
static int term_off_x = 0;      // Centralizacao de pixels residuais (ex: 1080 % 16 = 8 -> 4px)
static int term_off_y = 0;
static int term_cursor_row = 0;
static int term_cursor_col = 0;
static int term_view_row = 0;
static unsigned char current_color = 0x07;

static unsigned short term_buffer[TERM_BUFFER_LINES][VGA_MAX_WIDTH];

// Ponteiro de Mouse / TouchPad sobreposto ao terminal grafico
static int term_mouse_visible = 0;
static int term_mouse_x = 320;
static int term_mouse_y = 240;

#define TERM_CURSOR_W 10
#define TERM_CURSOR_H 14
static const uint8_t term_mouse_sprite[TERM_CURSOR_H][TERM_CURSOR_W] = {
    {1,0,0,0,0,0,0,0,0,0},
    {1,1,0,0,0,0,0,0,0,0},
    {1,2,1,0,0,0,0,0,0,0},
    {1,2,2,1,0,0,0,0,0,0},
    {1,2,2,2,1,0,0,0,0,0},
    {1,2,2,2,2,1,0,0,0,0},
    {1,2,2,2,2,2,1,0,0,0},
    {1,2,2,2,2,2,2,1,0,0},
    {1,2,2,2,2,2,2,2,1,0},
    {1,2,2,2,2,1,1,1,1,1},
    {1,2,1,2,2,1,0,0,0,0},
    {1,1,0,1,2,2,1,0,0,0},
    {1,0,0,1,2,2,1,0,0,0},
    {0,0,0,0,1,1,0,0,0,0}
};

static const uint32_t vga_colors_32[16] = {
    0x00000000, // 0: Black
    0x000000AA, // 1: Blue
    0x0000AA00, // 2: Green
    0x0000AAAA, // 3: Cyan
    0x00AA0000, // 4: Red
    0x00AA00AA, // 5: Magenta
    0x00AA5500, // 6: Brown
    0x00AAAAAA, // 7: Light Gray
    0x00555555, // 8: Dark Gray
    0x005555FF, // 9: Light Blue
    0x0055FF55, // 10: Light Green
    0x0055FFFF, // 11: Light Cyan
    0x00FF5555, // 12: Light Red
    0x00FF55FF, // 13: Light Magenta
    0x00FFFF55, // 14: Yellow
    0x00FFFFFF  // 15: White
};

int vga_get_width(void)      { return term_cols; }
int vga_get_height(void)     { return term_rows; }
int vga_get_font_scale(void) { return term_scale; }

void vga_pixel_to_cell(int px, int py, int* out_col, int* out_row) {
    int col = (px - term_off_x) / term_cell_w;
    int row = (py - term_off_y) / term_cell_h;
    if (col < 0) col = 0;
    if (col >= term_cols) col = term_cols - 1;
    if (row < 0) row = 0;
    if (row >= term_rows) row = term_rows - 1;
    if (out_col) *out_col = col;
    if (out_row) *out_row = row;
}

static inline unsigned short vga_entry(unsigned char ch, unsigned char color) {
    return (unsigned short)ch | ((unsigned short)color << 8);
}

static void draw_text_cell(int col, int row, unsigned char ch, unsigned char color_attr) {
    if (col < 0 || col >= term_cols || row < 0 || row >= term_rows) return;
    uint32_t* fb = fb_get_buffer();
    if (!fb) return;

    uint32_t pitch = fb_get_pitch_pixels();
    uint32_t fb_w = fb_get_width();
    uint32_t fb_h = fb_get_height();
    uint32_t fg = vga_colors_32[color_attr & 0x0F];
    uint32_t bg = vga_colors_32[(color_attr >> 4) & 0x0F];

    unsigned char uc = ch;
    if (uc > 127) uc = ' ';
    const uint8_t* glyph = font8x8_basic[uc];
    int start_x = term_off_x + col * term_cell_w;
    int start_y = term_off_y + row * term_cell_h;

    if (term_scale == 1) {
        for (int r = 0; r < 8; r++) {
            uint8_t bits = glyph[r];
            uint32_t py1 = (uint32_t)(start_y + r * 2);
            uint32_t py2 = py1 + 1;
            if (py2 >= fb_h || (uint32_t)(start_x + 8) > fb_w) continue;
            uint32_t* row1 = &fb[py1 * pitch + (uint32_t)start_x];
            uint32_t* row2 = &fb[py2 * pitch + (uint32_t)start_x];
            for (int c = 0; c < 8; c++) {
                uint32_t color = (bits & (1 << (7 - c))) ? fg : bg;
                row1[c] = color;
                row2[c] = color;
            }
        }
    } else {
        // Modo 2x (16x32 por caractere): nitido em monitores 27" / 2K / 4K
        for (int r = 0; r < 8; r++) {
            uint8_t bits = glyph[r];
            uint32_t base_y = (uint32_t)(start_y + r * 4);
            if (base_y + 3 >= fb_h || (uint32_t)(start_x + 16) > fb_w) continue;
            uint32_t* r0 = &fb[(base_y + 0) * pitch + (uint32_t)start_x];
            uint32_t* r1 = &fb[(base_y + 1) * pitch + (uint32_t)start_x];
            uint32_t* r2 = &fb[(base_y + 2) * pitch + (uint32_t)start_x];
            uint32_t* r3 = &fb[(base_y + 3) * pitch + (uint32_t)start_x];
            for (int c = 0; c < 8; c++) {
                uint32_t color = (bits & (1 << (7 - c))) ? fg : bg;
                int x2 = c * 2;
                r0[x2] = color; r0[x2 + 1] = color;
                r1[x2] = color; r1[x2 + 1] = color;
                r2[x2] = color; r2[x2 + 1] = color;
                r3[x2] = color; r3[x2 + 1] = color;
            }
        }
    }
}

static void draw_cursor_at(int col, int row) {
    if (row < 0 || row >= term_rows || col < 0 || col >= term_cols - 1) return;
    uint32_t* fb = fb_get_buffer();
    if (!fb) return;

    uint32_t pitch = fb_get_pitch_pixels();
    uint32_t h = fb_get_height();
    uint32_t w = fb_get_width();
    uint32_t fg = vga_colors_32[current_color & 0x0F];
    int start_x = term_off_x + col * term_cell_w;
    int cur_h = 2 * term_scale;
    int start_y = term_off_y + row * term_cell_h + term_cell_h - cur_h;

    for (int y = start_y; y < start_y + cur_h && (uint32_t)y < h; y++) {
        uint32_t* row_ptr = &fb[(uint32_t)y * pitch + (uint32_t)start_x];
        for (int x = 0; x < term_cell_w && (uint32_t)(start_x + x) < w; x++) {
            row_ptr[x] = fg;
        }
    }
}

static void draw_cursor(void) {
    int screen_r = term_cursor_row - term_view_row;
    draw_cursor_at(term_cursor_col, screen_r);
}

static void vga_draw_scrollbar(int max_view) {
    int col = term_cols - 1;
    unsigned char arrow_attr = ((VGA_COLOR_DARK_GREY & 0x0F) << 4) | (VGA_COLOR_LIGHT_CYAN & 0x0F);
    draw_text_cell(col, 0, 30, arrow_attr);
    draw_text_cell(col, term_rows - 1, 31, arrow_attr);

    int track_len = term_rows - 2;
    if (track_len <= 0) return;

    unsigned char track_attr = ((VGA_COLOR_BLACK & 0x0F) << 4) | (VGA_COLOR_DARK_GREY & 0x0F);
    unsigned char thumb_attr = ((VGA_COLOR_DARK_GREY & 0x0F) << 4) | (VGA_COLOR_LIGHT_CYAN & 0x0F);

    if (max_view == 0) {
        for (int y = 1; y <= track_len; y++) {
            draw_text_cell(col, y, 127, thumb_attr);
        }
    } else {
        int total_lines = term_cursor_row + 1;
        int thumb_size = (track_len * term_rows) / total_lines;
        if (thumb_size < 2) thumb_size = 2;
        if (thumb_size > track_len - 2) thumb_size = track_len - 2;

        int max_travel = track_len - thumb_size;
        int thumb_top = 1 + (term_view_row * max_travel) / max_view;
        if (thumb_top < 1) thumb_top = 1;
        if (thumb_top + thumb_size > 1 + track_len) thumb_top = 1 + track_len - thumb_size;

        for (int y = 1; y <= track_len; y++) {
            if (y >= thumb_top && y < thumb_top + thumb_size) {
                draw_text_cell(col, y, 127, thumb_attr);
            } else {
                draw_text_cell(col, y, 124, track_attr);
            }
        }
    }
}

static void vga_draw_mouse_overlay(void) {
    if (!term_mouse_visible) return;
    uint32_t* fb = fb_get_buffer();
    if (!fb) return;

    uint32_t pitch = fb_get_pitch_pixels();
    int fb_w = (int)fb_get_width();
    int fb_h = (int)fb_get_height();

    for (int r = 0; r < TERM_CURSOR_H; r++) {
        int py = term_mouse_y + r;
        if (py < 0 || py >= fb_h) continue;
        uint32_t* row_ptr = &fb[(uint32_t)py * pitch];
        for (int c = 0; c < TERM_CURSOR_W; c++) {
            uint8_t px = term_mouse_sprite[r][c];
            if (px == 0) continue;
            int px_x = term_mouse_x + c;
            if (px_x < 0 || px_x >= fb_w) continue;
            row_ptr[px_x] = (px == 1) ? 0xFF000000 : 0xFF55FFFF;
        }
    }
}

static void vga_restore_cells_under_rect(int px, int py, int w, int h) {
    int c0 = (px - term_off_x) / term_cell_w;
    int c1 = (px + w - 1 - term_off_x) / term_cell_w;
    int r0 = (py - term_off_y) / term_cell_h;
    int r1 = (py + h - 1 - term_off_y) / term_cell_h;

    if (c0 < 0) c0 = 0;
    if (c1 >= term_cols) c1 = term_cols - 1;
    if (r0 < 0) r0 = 0;
    if (r1 >= term_rows) r1 = term_rows - 1;

    int max_view = term_cursor_row - (term_rows - 1);
    if (max_view < 0) max_view = 0;
    int cur_screen_r = term_cursor_row - term_view_row;
    int touch_scrollbar = 0;

    for (int r = r0; r <= r1; r++) {
        int buffer_y = term_view_row + r;
        for (int c = c0; c <= c1; c++) {
            if (c == term_cols - 1) {
                touch_scrollbar = 1;
                continue;
            }
            unsigned short entry = (buffer_y >= 0 && buffer_y < TERM_BUFFER_LINES)
                                   ? term_buffer[buffer_y][c]
                                   : vga_entry(' ', current_color);
            draw_text_cell(c, r, (unsigned char)(entry & 0xFF), (unsigned char)(entry >> 8));
            if (term_view_row == max_view && r == cur_screen_r && c == term_cursor_col) {
                draw_cursor_at(term_cursor_col, cur_screen_r);
            }
        }
    }

    if (touch_scrollbar) {
        vga_draw_scrollbar(max_view);
    }
}

static void vga_refresh_display(void) {
    if (term_cursor_row < 0) term_cursor_row = 0;
    if (term_cursor_row >= TERM_BUFFER_LINES) term_cursor_row = TERM_BUFFER_LINES - 1;
    if (term_cursor_col < 0) term_cursor_col = 0;
    if (term_cursor_col >= term_cols - 1) term_cursor_col = term_cols - 2;

    int max_view = term_cursor_row - (term_rows - 1);
    if (max_view < 0) max_view = 0;
    if (term_view_row < 0) term_view_row = 0;
    if (term_view_row > max_view) term_view_row = max_view;

    for (int y = 0; y < term_rows; y++) {
        int buffer_y = term_view_row + y;
        for (int x = 0; x < term_cols - 1; x++) {
            unsigned short entry = (buffer_y < TERM_BUFFER_LINES)
                                   ? term_buffer[buffer_y][x]
                                   : vga_entry(' ', current_color);
            draw_text_cell(x, y, (unsigned char)(entry & 0xFF), (unsigned char)(entry >> 8));
        }
    }

    vga_draw_scrollbar(max_view);

    if (term_view_row < max_view) {
        int diff = max_view - term_view_row;
        char tag[24];
        int pos = 0;
        tag[pos++] = ' '; tag[pos++] = '['; tag[pos++] = '^';
        tag[pos++] = ' '; tag[pos++] = '+';
        char num_buf[10];
        int n_idx = 0;
        int temp = diff;
        while (temp > 0 && n_idx < 9) {
            num_buf[n_idx++] = (char)('0' + (temp % 10));
            temp /= 10;
        }
        for (int k = n_idx - 1; k >= 0; k--) tag[pos++] = num_buf[k];
        tag[pos++] = ' '; tag[pos++] = 'l'; tag[pos++] = 'i';
        tag[pos++] = 'n'; tag[pos++] = ']'; tag[pos++] = ' ';
        tag[pos] = '\0';

        int tag_start = term_cols - 1 - pos;
        unsigned char tag_attr = ((VGA_COLOR_BLUE & 0x0F) << 4) | (VGA_COLOR_YELLOW & 0x0F);
        for (int i = 0; i < pos; i++) {
            draw_text_cell(tag_start + i, 0, (unsigned char)tag[i], tag_attr);
        }
    } else {
        draw_cursor();
    }

    if (term_mouse_visible) {
        vga_draw_mouse_overlay();
    }
}

void vga_clear(void) {
    fb_clear(0x00000000);
    for (int y = 0; y < TERM_BUFFER_LINES; y++) {
        for (int x = 0; x < term_cols; x++) {
            term_buffer[y][x] = vga_entry(' ', current_color);
        }
    }
    term_cursor_row = 0;
    term_cursor_col = 0;
    term_view_row = 0;
    vga_refresh_display();
}

static void vga_recalc_geometry(int auto_scale) {
    int fb_w = (int)fb_get_width();
    int fb_h = (int)fb_get_height();

    if (auto_scale) {
        term_scale = (fb_w >= 2200) ? 2 : 1;
    }
    if (term_scale < 1) term_scale = 1;
    if (term_scale > 2) term_scale = 2;

    // Garante no minimo 80x25 mesmo em escala 2x
    if (term_scale == 2 && (fb_w < 1280 || fb_h < 800)) {
        term_scale = 1;
    }

    term_cell_w = 8 * term_scale;
    term_cell_h = 16 * term_scale;

    term_cols = fb_w / term_cell_w;
    term_rows = fb_h / term_cell_h;
    if (term_cols < 40) term_cols = 40;
    if (term_cols > VGA_MAX_WIDTH) term_cols = VGA_MAX_WIDTH;
    if (term_rows < 20) term_rows = 20;
    if (term_rows > VGA_MAX_HEIGHT) term_rows = VGA_MAX_HEIGHT;

    term_off_x = (fb_w - term_cols * term_cell_w) / 2;
    term_off_y = (fb_h - term_rows * term_cell_h) / 2;
    if (term_off_x < 0) term_off_x = 0;
    if (term_off_y < 0) term_off_y = 0;

    term_mouse_x = fb_w / 2;
    term_mouse_y = fb_h / 2;
}

void vga_resize(void) {
    int old_cols = term_cols;
    vga_recalc_geometry(0);

    // Preenche eventuais colunas extras no buffer com espacos limpos
    if (term_cols > old_cols) {
        for (int y = 0; y < TERM_BUFFER_LINES; y++) {
            for (int x = old_cols; x < term_cols; x++) {
                term_buffer[y][x] = vga_entry(' ', current_color);
            }
        }
    }

    fb_clear(0x00000000);
    vga_refresh_display();
}

void vga_set_font_scale(int scale) {
    term_scale = (scale >= 2) ? 2 : 1;
    vga_resize();
}

void vga_init(void) {
    vga_recalc_geometry(1);

    current_color = ((VGA_COLOR_BLACK & 0x0F) << 4) | (VGA_COLOR_LIGHT_GREEN & 0x0F);
    vga_clear();
}

void vga_set_color(unsigned char fg, unsigned char bg) {
    current_color = ((bg & 0x0F) << 4) | (fg & 0x0F);
}

void vga_set_cell(int x, int y, char c, unsigned char fg, unsigned char bg) {
    if (x < 0 || x >= term_cols || y < 0 || y >= term_rows) return;
    int buffer_y = term_view_row + y;
    if (buffer_y < 0 || buffer_y >= TERM_BUFFER_LINES) return;
    unsigned char color = ((bg & 0x0F) << 4) | (fg & 0x0F);
    term_buffer[buffer_y][x] = vga_entry((unsigned char)c, color);
    draw_text_cell(x, y, (unsigned char)c, color);
}

void vga_set_cursor(int row, int col) {
    if (col >= term_cols - 1) col = term_cols - 2;
    if (col < 0) col = 0;

    int old_screen_r = term_cursor_row - term_view_row;
    int old_col = term_cursor_col;

    if (old_screen_r >= 0 && old_screen_r < term_rows && old_col >= 0 && old_col < term_cols - 1) {
        unsigned short entry = term_buffer[term_cursor_row][old_col];
        draw_text_cell(old_col, old_screen_r, (unsigned char)(entry & 0xFF), (unsigned char)(entry >> 8));
    }

    term_cursor_col = col;
    if (row >= term_rows) row = term_rows - 1;
    if (row < 0) row = 0;
    term_cursor_row = term_view_row + row;
    if (term_cursor_row >= TERM_BUFFER_LINES) term_cursor_row = TERM_BUFFER_LINES - 1;

    draw_cursor();
}

void vga_get_cursor(int* row, int* col) {
    if (row) {
        int screen_r = term_cursor_row - term_view_row;
        if (screen_r < 0) screen_r = 0;
        if (screen_r >= term_rows) screen_r = term_rows - 1;
        *row = screen_r;
    }
    if (col) *col = term_cursor_col;
}

void vga_scroll(void) {
    if (term_cursor_row < TERM_BUFFER_LINES - 1) {
        term_cursor_row++;
    } else {
        for (int y = 0; y < TERM_BUFFER_LINES - 1; y++) {
            for (int x = 0; x < term_cols; x++) {
                term_buffer[y][x] = term_buffer[y + 1][x];
            }
        }
        for (int x = 0; x < term_cols; x++) {
            term_buffer[TERM_BUFFER_LINES - 1][x] = vga_entry(' ', current_color);
        }
    }

    for (int x = 0; x < term_cols; x++) {
        term_buffer[term_cursor_row][x] = vga_entry(' ', current_color);
    }

    int max_view = term_cursor_row - (term_rows - 1);
    if (max_view < 0) max_view = 0;
    term_view_row = max_view;

    vga_refresh_display();
}

void vga_scroll_history_up(int lines) {
    if (lines <= 0) return;
    term_view_row -= lines;
    if (term_view_row < 0) term_view_row = 0;
    vga_refresh_display();
}

void vga_scroll_history_down(int lines) {
    if (lines <= 0) return;
    int max_view = term_cursor_row - (term_rows - 1);
    if (max_view < 0) max_view = 0;
    term_view_row += lines;
    if (term_view_row > max_view) term_view_row = max_view;
    vga_refresh_display();
}

void vga_scroll_history_reset(void) {
    int max_view = term_cursor_row - (term_rows - 1);
    if (max_view < 0) max_view = 0;
    if (term_view_row != max_view) {
        term_view_row = max_view;
        vga_refresh_display();
    }
}

int vga_get_scroll_offset(void) {
    int max_view = term_cursor_row - (term_rows - 1);
    if (max_view < 0) max_view = 0;
    return max_view - term_view_row;
}

int vga_get_max_view_row(void) {
    int max_view = term_cursor_row - (term_rows - 1);
    return (max_view < 0) ? 0 : max_view;
}

void vga_scroll_to_view_row(int view_row) {
    int max_view = vga_get_max_view_row();
    if (view_row < 0) view_row = 0;
    if (view_row > max_view) view_row = max_view;
    if (term_view_row != view_row) {
        term_view_row = view_row;
        vga_refresh_display();
    }
}

void vga_set_mouse_visible(int visible) {
    int new_vis = visible ? 1 : 0;
    if (new_vis == term_mouse_visible) return;

    if (!new_vis) {
        term_mouse_visible = 0;
        vga_restore_cells_under_rect(term_mouse_x, term_mouse_y, TERM_CURSOR_W, TERM_CURSOR_H);
    } else {
        term_mouse_visible = 1;
        vga_draw_mouse_overlay();
    }
}

int vga_is_mouse_visible(void) { return term_mouse_visible; }

void vga_update_mouse_cursor(int pixel_x, int pixel_y) {
    int fb_w = (int)fb_get_width();
    int fb_h = (int)fb_get_height();
    if (pixel_x < 0) pixel_x = 0;
    if (pixel_x >= fb_w) pixel_x = fb_w - 1;
    if (pixel_y < 0) pixel_y = 0;
    if (pixel_y >= fb_h) pixel_y = fb_h - 1;

    if (!term_mouse_visible) {
        term_mouse_x = pixel_x;
        term_mouse_y = pixel_y;
        return;
    }

    if (pixel_x == term_mouse_x && pixel_y == term_mouse_y) return;

    int old_x = term_mouse_x;
    int old_y = term_mouse_y;
    term_mouse_x = pixel_x;
    term_mouse_y = pixel_y;

    vga_restore_cells_under_rect(old_x, old_y, TERM_CURSOR_W, TERM_CURSOR_H);
    vga_draw_mouse_overlay();
}

char vga_get_char_at(int col, int row) {
    if (col < 0 || col >= term_cols - 1 || row < 0 || row >= term_rows) return ' ';
    int buffer_y = term_view_row + row;
    if (buffer_y < 0 || buffer_y >= TERM_BUFFER_LINES) return ' ';
    return (char)(term_buffer[buffer_y][col] & 0xFF);
}

static unsigned char utf8_to_cp437(unsigned char b1, unsigned char b2) {
    if (b1 == 0xC3) {
        switch (b2) {
            case 0xA1: return 0xA0; case 0xA0: return 0x85; case 0xA3: return 0xC6;
            case 0xA2: return 0x83; case 0xA9: return 0x82; case 0xA8: return 0x8A;
            case 0xAA: return 0x88; case 0xAD: return 0xA1; case 0xAC: return 0x8D;
            case 0xB3: return 0xA2; case 0xB2: return 0x95; case 0xB5: return 0xE4;
            case 0xB4: return 0x93; case 0xBA: return 0xA3; case 0xB9: return 0x97;
            case 0xBC: return 0x81; case 0xA7: return 0x87; case 0x81: return 0x41;
            case 0x89: return 0x90; case 0x8D: return 0x49; case 0x93: return 0x4F;
            case 0x9A: return 0x55; case 0x87: return 0x80; default:   return b2;
        }
    }
    return b2;
}

void vga_putc(char c) {
    static unsigned char utf8_lead = 0;
    unsigned char uc = (unsigned char)c;

    if (utf8_lead != 0) {
        uc = utf8_to_cp437(utf8_lead, uc);
        utf8_lead = 0;
    } else if (uc >= 0xC0 && uc <= 0xDF) {
        utf8_lead = uc;
        return;
    }

    serial_putc((char)uc);

    int max_view = term_cursor_row - (term_rows - 1);
    if (max_view < 0) max_view = 0;
    int needs_full_refresh = 0;
    if (term_view_row != max_view) {
        term_view_row = max_view;
        needs_full_refresh = 1;
    }

    int screen_r = term_cursor_row - term_view_row;

    if (uc == '\n') {
        if (screen_r >= 0 && screen_r < term_rows && term_cursor_col < term_cols - 1) {
            unsigned short entry = term_buffer[term_cursor_row][term_cursor_col];
            draw_text_cell(term_cursor_col, screen_r, (unsigned char)(entry & 0xFF), (unsigned char)(entry >> 8));
        }
        term_cursor_col = 0;
        vga_scroll();
        return;
    } else if (uc == '\r') {
        if (screen_r >= 0 && screen_r < term_rows && term_cursor_col < term_cols - 1) {
            unsigned short entry = term_buffer[term_cursor_row][term_cursor_col];
            draw_text_cell(term_cursor_col, screen_r, (unsigned char)(entry & 0xFF), (unsigned char)(entry >> 8));
        }
        term_cursor_col = 0;
        if (screen_r >= 0 && screen_r < term_rows) draw_cursor();
        return;
    } else if (uc == '\b') {
        if (term_cursor_col > 0) {
            if (screen_r >= 0 && screen_r < term_rows && term_cursor_col < term_cols - 1) {
                unsigned short old_entry = term_buffer[term_cursor_row][term_cursor_col];
                draw_text_cell(term_cursor_col, screen_r, (unsigned char)(old_entry & 0xFF), (unsigned char)(old_entry >> 8));
            }
            term_cursor_col--;
            term_buffer[term_cursor_row][term_cursor_col] = vga_entry(' ', current_color);
            if (screen_r >= 0 && screen_r < term_rows) {
                draw_text_cell(term_cursor_col, screen_r, ' ', current_color);
                draw_cursor();
            }
        }
        return;
    } else {
        if (needs_full_refresh) {
            vga_refresh_display();
            screen_r = term_cursor_row - term_view_row;
        }

        int old_col = term_cursor_col;
        term_buffer[term_cursor_row][old_col] = vga_entry(uc, current_color);

        if (screen_r >= 0 && screen_r < term_rows && old_col < term_cols - 1) {
            draw_text_cell(old_col, screen_r, uc, current_color);
        }

        term_cursor_col++;
        if (term_cursor_col >= term_cols - 1) {
            term_cursor_col = 0;
            vga_scroll();
            return;
        }

        if (screen_r >= 0 && screen_r < term_rows) {
            draw_cursor();
        }
        if (term_mouse_visible) {
            vga_draw_mouse_overlay();
        }
    }
}

void vga_puts(const char* str) {
    if (!str) return;
    for (int i = 0; str[i] != '\0'; i++) {
        vga_putc(str[i]);
    }
}
