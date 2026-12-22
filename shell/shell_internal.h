#ifndef SHELL_INTERNAL_H
#define SHELL_INTERNAL_H

#include <shell/shell.h>
#include <libc/stddef.h>

// Estado compartilhado entre os modulos do Shell (shell.c, readline.c, cmd_hw.c)
const char* shell_get_cwd(void);
void        shell_set_cwd(const char* path);
void        shell_resolve_path(const char* rel_or_abs, char* out, size_t out_size);

int         shell_is_mouse_cursor_enabled(void);
void        shell_set_mouse_cursor_enabled(int enabled);
void        shell_set_prompt_origin(int row, int col);
const char* shell_history_get_entry(int idx);
int         shell_history_get_count(void);

// Comandos de Hardware, CPU, Memoria, GPU, PCI, AHCI, Power e Monitor Interativo (cmd_hw.c)
void cmd_cpuinfo(const char* args);
void cmd_lspci(const char* args);
void cmd_gpuinfo(const char* args);
void cmd_display(const char* args);
void cmd_e820(const char* args);
void cmd_ahci(const char* args);
void cmd_lsblk(const char* args);
void cmd_setup(const char* args);
void cmd_hwinfo(const char* args);
void cmd_power(const char* args);
void cmd_nice(const char* args);
void cmd_top(const char* args);
void cmd_mouse(const char* args);
void cmd_ifconfig(const char* args);
void cmd_net(const char* args);
void cmd_dhcp(const char* args);
void cmd_ping(const char* args);
void cmd_nslookup(const char* args);
void cmd_arp(const char* args);
void cmd_fw(const char* args);
void cmd_privacy(const char* args);
void cmd_shark(const char* args);
void cmd_curl(const char* args);
void cmd_browser(const char* args);
void cmd_search(const char* args);
void cmd_crawl(const char* args);
void cmd_index(const char* args);

#endif // SHELL_INTERNAL_H
