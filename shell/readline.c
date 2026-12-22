#include "shell_internal.h"
#include <drivers/vga.h>
#include <drivers/fb.h>
#include <drivers/keyboard.h>
#include <drivers/mouse.h>
#include <arch/i386/timer.h>
#include <fs/migfs.h>
#include <libc/string.h>
#include <libc/stdlib.h>

static char history[HISTORY_MAX][BUFFER_SIZE];
static int history_count = 0;
static int history_index = 0;

static char pending_cmd[BUFFER_SIZE];
static volatile int has_pending_cmd = 0;

// Editor de linha desacoplado da IRQ1
static char input_buffer[BUFFER_SIZE];
static int buffer_len = 0;
static int cursor_pos = 0;
static int prompt_row = 0;
static int prompt_col = 0;

// Estado do Mouse / TouchPad no Shell
static int shell_mouse_cursor_enabled = 1;
static int shell_prev_left_btn = 0;
static int shell_prev_right_btn = 0;
static int shell_dragging_scrollbar = 0;
static uint32_t shell_last_click_tick = 0;
static int shell_last_click_col = -1;
static int shell_last_click_row = -1;

int shell_is_mouse_cursor_enabled(void) { return shell_mouse_cursor_enabled; }
void shell_set_mouse_cursor_enabled(int enabled) { shell_mouse_cursor_enabled = enabled ? 1 : 0; }
void shell_set_prompt_origin(int row, int col) { prompt_row = row; prompt_col = col; }
int shell_history_get_count(void) { return history_count; }
const char* shell_history_get_entry(int idx) {
    if (idx < 0 || idx >= history_count) return NULL;
    return history[idx];
}

void shell_post_command(const char* command) {
    strncpy(pending_cmd, command, BUFFER_SIZE - 1);
    pending_cmd[BUFFER_SIZE - 1] = '\0';
    has_pending_cmd = 1;
}

int shell_has_pending_command(void) { return has_pending_cmd; }

void shell_history_add(const char* command) {
    if (command[0] == '\0') return;
    if (history_count > 0 && strcmp(history[history_count - 1], command) == 0) {
        history_index = history_count;
        return;
    }
    if (history_count < HISTORY_MAX) {
        strncpy(history[history_count], command, BUFFER_SIZE - 1);
        history[history_count][BUFFER_SIZE - 1] = '\0';
        history_count++;
    } else {
        for (int i = 0; i < HISTORY_MAX - 1; i++) {
            strncpy(history[i], history[i + 1], BUFFER_SIZE);
        }
        strncpy(history[HISTORY_MAX - 1], command, BUFFER_SIZE - 1);
        history[HISTORY_MAX - 1][BUFFER_SIZE - 1] = '\0';
    }
    history_index = history_count;
}

const char* shell_history_up(void) {
    if (history_count == 0) return NULL;
    if (history_index > 0) history_index--;
    return history[history_index];
}

const char* shell_history_down(void) {
    if (history_count == 0) return NULL;
    if (history_index < history_count - 1) {
        history_index++;
        return history[history_index];
    } else {
        history_index = history_count;
        return "";
    }
}

void shell_history_list(void) {
    if (history_count == 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts("Historico vazio.\n");
        return;
    }
    char num_buf[16];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================ HISTORICO DE COMANDOS ================\n");
    for (int i = 0; i < history_count; i++) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("  ");
        itoa(i + 1, num_buf, 10);
        vga_puts(num_buf);
        vga_puts("  ");
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts(history[i]);
        vga_putc('\n');
    }
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("=======================================================\n");
}

static void shell_cursor_move_left(void) {
    if (cursor_pos > 0) {
        cursor_pos--;
        int r, c;
        vga_get_cursor(&r, &c);
        if (c > 0) vga_set_cursor(r, c - 1);
        else if (r > 0) vga_set_cursor(r - 1, VGA_WIDTH - 2);
    }
}

static void shell_cursor_move_right(void) {
    if (cursor_pos < buffer_len) {
        cursor_pos++;
        int r, c;
        vga_get_cursor(&r, &c);
        if (c < VGA_WIDTH - 2) vga_set_cursor(r, c + 1);
        else if (r < VGA_HEIGHT - 1) vga_set_cursor(r + 1, 0);
    }
}

static void shell_cursor_move_home(void) {
    while (cursor_pos > 0) shell_cursor_move_left();
}

static void shell_cursor_move_end(void) {
    while (cursor_pos < buffer_len) shell_cursor_move_right();
}

static void shell_replace_input_line(const char* new_text) {
    if (!new_text) return;
    shell_cursor_move_home();
    int old_len = buffer_len;
    for (int i = 0; i < old_len; i++) vga_putc(' ');
    for (int i = 0; i < old_len; i++) {
        int r, c;
        vga_get_cursor(&r, &c);
        if (c > 0) vga_set_cursor(r, c - 1);
        else if (r > 0) vga_set_cursor(r - 1, VGA_WIDTH - 2);
    }
    int i = 0;
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    while (new_text[i] != '\0' && i < BUFFER_SIZE - 1) {
        input_buffer[i] = new_text[i];
        vga_putc(new_text[i]);
        i++;
    }
    buffer_len = i;
    cursor_pos = buffer_len;
    input_buffer[buffer_len] = '\0';
}

static void shell_insert_char(char ch) {
    if (buffer_len >= BUFFER_SIZE - 1) return;
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);

    if (cursor_pos == buffer_len) {
        input_buffer[cursor_pos++] = ch;
        buffer_len++;
        input_buffer[buffer_len] = '\0';
        vga_putc(ch);
    } else {
        for (int i = buffer_len; i > cursor_pos; i--) {
            input_buffer[i] = input_buffer[i - 1];
        }
        input_buffer[cursor_pos] = ch;
        buffer_len++;
        input_buffer[buffer_len] = '\0';

        int start_r, start_c;
        vga_get_cursor(&start_r, &start_c);
        for (int i = cursor_pos; i < buffer_len; i++) vga_putc(input_buffer[i]);
        cursor_pos++;

        int target_c = start_c + 1;
        int target_r = start_r;
        if (target_c >= VGA_WIDTH - 1) {
            target_c = 0;
            target_r++;
        }
        if (target_r < VGA_HEIGHT) vga_set_cursor(target_r, target_c);
    }
}

static void shell_delete_backspace(void) {
    if (cursor_pos > 0) {
        if (cursor_pos == buffer_len) {
            cursor_pos--;
            buffer_len--;
            input_buffer[buffer_len] = '\0';
            vga_putc('\b');
        } else {
            shell_cursor_move_left();
            int cur_r, cur_c;
            vga_get_cursor(&cur_r, &cur_c);
            for (int i = cursor_pos; i < buffer_len - 1; i++) {
                input_buffer[i] = input_buffer[i + 1];
            }
            buffer_len--;
            input_buffer[buffer_len] = '\0';
            for (int i = cursor_pos; i < buffer_len; i++) vga_putc(input_buffer[i]);
            vga_putc(' ');
            vga_set_cursor(cur_r, cur_c);
        }
    }
}

static void shell_delete_char(void) {
    if (cursor_pos < buffer_len) {
        int cur_r, cur_c;
        vga_get_cursor(&cur_r, &cur_c);
        for (int i = cursor_pos; i < buffer_len - 1; i++) {
            input_buffer[i] = input_buffer[i + 1];
        }
        buffer_len--;
        input_buffer[buffer_len] = '\0';
        for (int i = cursor_pos; i < buffer_len; i++) vga_putc(input_buffer[i]);
        vga_putc(' ');
        vga_set_cursor(cur_r, cur_c);
    }
}

void shell_autocomplete(char* buffer, int* cpos, int* blen) {
    if (!buffer || !cpos || !blen) return;

    int cur = *cpos;
    int token_start = cur;
    while (token_start > 0 && buffer[token_start - 1] != ' ') token_start--;
    int token_len = cur - token_start;

    int is_first_word = 1;
    for (int i = 0; i < token_start; i++) {
        if (buffer[i] != ' ') { is_first_word = 0; break; }
    }

    char prefix[MIGFS_MAX_FILENAME];
    if (token_len >= MIGFS_MAX_FILENAME) token_len = MIGFS_MAX_FILENAME - 1;
    for (int i = 0; i < token_len; i++) prefix[i] = buffer[token_start + i];
    prefix[token_len] = '\0';

    #define MAX_AUTO_MATCHES 32
    char matches[MAX_AUTO_MATCHES][MIGFS_MAX_FILENAME];
    int is_dir_match[MAX_AUTO_MATCHES];
    int match_count = 0;

    if (is_first_word) {
        static const char* known_cmds[] = {
            "help", "ls", "dir", "cd", "pwd", "mkdir", "md", "rmdir", "rd",
            "mv", "cp", "touch", "cat", "type", "write", "echo", "rm", "del",
            "edit", "nano", "run", "exec", "gameboy", "gb", "pokemon", "gbinfo",
            "calc", "sync", "meminfo", "memtest", "free", "df", "uptime", "date", "time",
            "rtc", "beep", "sfx", "mute", "ps", "tasks", "top", "kill", "nice", "spawn", "bench",
            "ring3", "faultdemo", "gpfdemo", "pages", "vmm", "hwinfo", "cpuinfo",
            "gpuinfo", "display", "res", "ifconfig", "ip", "net", "netinfo", "dhcp", "ping", "nslookup", "dns", "arp", "fw", "firewall", "privacy", "shield", "shark", "migshark", "tcpdump", "netlog", "curl", "wget", "browser", "web", "migweb", "lspci", "e820", "ahci", "lsblk", "disks", "setup", "install", "power", "mouse", "touchpad",
            "whoami", "hostname", "history", "matrix", "snake", "gui", "desktop",
            "desenho", "paint", "version", "about", "panic", "reboot", "clear", "cls"
        };
        int num_known = (int)(sizeof(known_cmds) / sizeof(known_cmds[0]));
        for (int i = 0; i < num_known && match_count < MAX_AUTO_MATCHES; i++) {
            if (strncmp(known_cmds[i], prefix, (size_t)token_len) == 0) {
                strncpy(matches[match_count], known_cmds[i], MIGFS_MAX_FILENAME - 1);
                matches[match_count][MIGFS_MAX_FILENAME - 1] = '\0';
                is_dir_match[match_count] = 0;
                match_count++;
            }
        }
    } else {
        migfs_dir_item_t items[MIGFS_MAX_FILES];
        size_t icount = 0;
        migfs_get_dir_items(shell_get_cwd(), items, MIGFS_MAX_FILES, &icount);
        for (size_t i = 0; i < icount && match_count < MAX_AUTO_MATCHES; i++) {
            if (strncmp(items[i].name, prefix, (size_t)token_len) == 0) {
                strncpy(matches[match_count], items[i].name, MIGFS_MAX_FILENAME - 1);
                matches[match_count][MIGFS_MAX_FILENAME - 1] = '\0';
                is_dir_match[match_count] = items[i].is_dir;
                match_count++;
            }
        }
    }

    if (match_count == 0) return;

    if (match_count == 1) {
        const char* full = matches[0];
        int full_len = (int)strlen(full);
        int extra = full_len - token_len;
        if (extra > 0 && (*blen + extra + 1 < BUFFER_SIZE)) {
            for (int i = token_len; i < full_len; i++) shell_insert_char(full[i]);
            shell_insert_char(is_dir_match[0] ? '/' : ' ');
        } else if (extra == 0 && (*blen + 1 < BUFFER_SIZE)) {
            shell_insert_char(is_dir_match[0] ? '/' : ' ');
        }
    } else {
        vga_putc('\n');
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        for (int i = 0; i < match_count; i++) {
            vga_puts(matches[i]);
            if (is_dir_match[i]) vga_putc('/');
            vga_puts("   ");
        }
        vga_putc('\n');
        shell_print_prompt();
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts(buffer);
    }
}

static int is_word_delimiter(char c) {
    return (c == ' ' || c == '\t' || c == '\0' || c == '|' ||
            c == '[' || c == ']' || c == '(' || c == ')' ||
            c == '<' || c == '>' || c == '\'' || c == '"' ||
            c == ':' || c == ',' || c == ';');
}

static void shell_paste_word_at(int col, int row) {
    if (col < 0 || col >= VGA_WIDTH - 1 || row < 0 || row >= VGA_HEIGHT) return;
    if (is_word_delimiter(vga_get_char_at(col, row))) return;

    int start = col;
    while (start > 0 && !is_word_delimiter(vga_get_char_at(start - 1, row))) start--;
    int end = col;
    while (end < VGA_WIDTH - 2 && !is_word_delimiter(vga_get_char_at(end + 1, row))) end++;

    int len = end - start + 1;
    if (len <= 0 || len >= 64) return;

    if (cursor_pos > 0 && input_buffer[cursor_pos - 1] != ' ') shell_insert_char(' ');
    for (int i = start; i <= end; i++) {
        char c = vga_get_char_at(i, row);
        if (c >= 32 && c <= 126) shell_insert_char(c);
    }
}

static void shell_handle_key_event(const key_event_t* ev) {
    if (!ev || !ev->pressed || matrix_running) return;
    unsigned char key = ev->key;

    if (ev->ctrl) {
        if (key == 'c' || key == 'C') {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("^C\n");
            buffer_len = 0; cursor_pos = 0; input_buffer[0] = '\0';
            shell_print_prompt();
            return;
        } else if (key == 'l' || key == 'L') {
            vga_clear();
            shell_print_prompt();
            vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
            vga_puts(input_buffer);
            int cur_temp = cursor_pos;
            cursor_pos = buffer_len;
            while (cursor_pos > cur_temp) shell_cursor_move_left();
            return;
        } else if (key == 'u' || key == 'U') {
            if (cursor_pos > 0) {
                int shift_count = cursor_pos;
                int old_len = buffer_len;
                shell_cursor_move_home();
                for (int i = 0; i < buffer_len - shift_count; i++) input_buffer[i] = input_buffer[i + shift_count];
                buffer_len -= shift_count;
                cursor_pos = 0;
                input_buffer[buffer_len] = '\0';
                for (int i = 0; i < buffer_len; i++) vga_putc(input_buffer[i]);
                for (int i = buffer_len; i < old_len; i++) vga_putc(' ');
                for (int i = 0; i < old_len; i++) {
                    int r, c; vga_get_cursor(&r, &c);
                    if (c > 0) vga_set_cursor(r, c - 1);
                    else if (r > 0) vga_set_cursor(r - 1, VGA_WIDTH - 2);
                }
            }
            return;
        } else if (key == 'k' || key == 'K') {
            if (cursor_pos < buffer_len) {
                int old_len = buffer_len;
                int cur_r, cur_c; vga_get_cursor(&cur_r, &cur_c);
                input_buffer[cursor_pos] = '\0';
                buffer_len = cursor_pos;
                for (int i = cursor_pos; i < old_len; i++) vga_putc(' ');
                vga_set_cursor(cur_r, cur_c);
            }
            return;
        } else if (key == 'w' || key == 'W') {
            while (cursor_pos > 0 && input_buffer[cursor_pos - 1] == ' ') shell_delete_backspace();
            while (cursor_pos > 0 && input_buffer[cursor_pos - 1] != ' ') shell_delete_backspace();
            return;
        } else if (key == 'a' || key == 'A') { shell_cursor_move_home(); return; }
        else if (key == 'e' || key == 'E')   { shell_cursor_move_end();  return; }
        else if (key == KEY_HOME)            { vga_scroll_history_up(9999); return; }
        else if (key == KEY_END)             { vga_scroll_history_reset();  return; }
    }

    if (key == KEY_UP_ARROW) {
        if (ev->shift) vga_scroll_history_up(1);
        else { const char* prev = shell_history_up(); if (prev) shell_replace_input_line(prev); }
    } else if (key == KEY_DOWN_ARROW) {
        if (ev->shift) vga_scroll_history_down(1);
        else { const char* next = shell_history_down(); if (next) shell_replace_input_line(next); }
    } else if (key == KEY_LEFT_ARROW)  { shell_cursor_move_left(); }
    else if (key == KEY_RIGHT_ARROW)   { shell_cursor_move_right(); }
    else if (key == KEY_HOME)          { if (ev->shift) vga_scroll_history_up(9999); else shell_cursor_move_home(); }
    else if (key == KEY_END)           { if (ev->shift) vga_scroll_history_reset(); else shell_cursor_move_end(); }
    else if (key == KEY_PAGEUP)        { vga_scroll_history_up(ev->shift ? 9999 : 10); }
    else if (key == KEY_PAGEDOWN)      { if (ev->shift) vga_scroll_history_reset(); else vga_scroll_history_down(10); }
    else if (key == KEY_DELETE)        { shell_delete_char(); }
    else if (key == KEY_BACKSPACE)     { shell_delete_backspace(); }
    else if (key == KEY_TAB)           { shell_autocomplete(input_buffer, &cursor_pos, &buffer_len); }
    else if (key == KEY_ENTER) {
        input_buffer[buffer_len] = '\0';
        vga_putc('\n');
        shell_post_command(input_buffer);
        buffer_len = 0; cursor_pos = 0; input_buffer[0] = '\0';
    } else if (key >= 32 && key <= 126) {
        shell_insert_char((char)key);
    }
}

static void shell_handle_mouse(void) {
    if (matrix_running) return;

    mouse_event_t mev;
    while (mouse_poll_event(&mev)) {
        if (shell_mouse_cursor_enabled) {
            if (!vga_is_mouse_visible()) vga_set_mouse_visible(1);
            vga_update_mouse_cursor(mev.x, mev.y);
        }

        int col = 0, row = 0;
        vga_pixel_to_cell(mev.x, mev.y, &col, &row);
        int left_pressed  = (mev.left_button && !shell_prev_left_btn);
        int right_pressed = (mev.right_button && !shell_prev_right_btn);

        if (mev.left_button && (col >= VGA_WIDTH - 1 || shell_dragging_scrollbar)) {
            if (col >= VGA_WIDTH - 1 && left_pressed) {
                if (row == 0) vga_scroll_history_up(3);
                else if (row >= VGA_HEIGHT - 1) vga_scroll_history_down(3);
                else shell_dragging_scrollbar = 1;
            }
            if (shell_dragging_scrollbar) {
                int max_view = vga_get_max_view_row();
                if (max_view > 0 && VGA_HEIGHT > 3) {
                    int track_row = row - 1;
                    if (track_row < 0) track_row = 0;
                    if (track_row > VGA_HEIGHT - 3) track_row = VGA_HEIGHT - 3;
                    vga_scroll_to_view_row((track_row * max_view) / (VGA_HEIGHT - 3));
                }
            }
        } else {
            shell_dragging_scrollbar = 0;
        }

        if (left_pressed && col < VGA_WIDTH - 1) {
            uint32_t now = timer_get_ticks();
            int is_double = (col == shell_last_click_col && row == shell_last_click_row &&
                             (now - shell_last_click_tick) <= 40);
            if (is_double) {
                shell_paste_word_at(col, row);
                shell_last_click_col = -1;
                shell_last_click_row = -1;
            } else {
                if (vga_get_scroll_offset() == 0 && row == prompt_row && col >= prompt_col) {
                    int target_pos = col - prompt_col;
                    if (target_pos > buffer_len) target_pos = buffer_len;
                    while (cursor_pos > target_pos) shell_cursor_move_left();
                    while (cursor_pos < target_pos) shell_cursor_move_right();
                }
                shell_last_click_col = col;
                shell_last_click_row = row;
                shell_last_click_tick = now;
            }
        }

        if (right_pressed && col < VGA_WIDTH - 1) {
            shell_paste_word_at(col, row);
        }

        shell_prev_left_btn  = mev.left_button;
        shell_prev_right_btn = mev.right_button;
    }

    int scroll = mouse_consume_scroll();
    if (scroll > 0) vga_scroll_history_up(scroll * 3);
    else if (scroll < 0) vga_scroll_history_down((-scroll) * 3);
}

void shell_update(void) {
    key_event_t kev;
    while (keyboard_poll_event(&kev)) {
        shell_handle_key_event(&kev);
        if (has_pending_cmd) break;
    }
    shell_handle_mouse();
    if (has_pending_cmd) {
        char cmd[BUFFER_SIZE];
        strncpy(cmd, pending_cmd, BUFFER_SIZE - 1);
        cmd[BUFFER_SIZE - 1] = '\0';
        has_pending_cmd = 0;
        shell_execute(cmd);
    }
}

void shell_init(void) {
    has_pending_cmd = 0;
    pending_cmd[0] = '\0';
    buffer_len = 0;
    cursor_pos = 0;
    input_buffer[0] = '\0';
    shell_set_cwd("/");

    int fw = (int)fb_get_width();
    int fh = (int)fb_get_height();
    mouse_set_bounds(0, 0, fw - 1, fh - 1);
    mouse_set_position(fw / 2, fh / 2);
    mouse_flush_events();
    keyboard_flush();

    shell_print_prompt();
    if (shell_mouse_cursor_enabled) {
        vga_set_mouse_visible(1);
        vga_update_mouse_cursor(fw / 2, fh / 2);
    }
}
