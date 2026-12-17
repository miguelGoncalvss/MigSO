#ifndef GUI_APP_NET_H
#define GUI_APP_NET_H

#include <gui/gui.h>

#define NET_TAB_CONN    0
#define NET_TAB_FW      1
#define NET_TAB_PRIV    2
#define NET_TAB_SHARK   3

void app_net_set_tab(int tab);
void app_net_render(gui_window_t* win);
void app_net_handle_click(gui_window_t* win, int mx, int my);
void app_net_run_ping_test(void);
void app_net_run_dhcp(void);
void app_net_run_panic(void);

#endif // GUI_APP_NET_H
