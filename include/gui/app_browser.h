#ifndef GUI_APP_BROWSER_H
#define GUI_APP_BROWSER_H

#include <gui/gui.h>

void app_browser_init(void);
void app_browser_open_url(const char* url);
void app_browser_render(gui_window_t* win, int mx, int my);
void app_browser_handle_click(gui_window_t* win, int mx, int my);
void app_browser_handle_key(unsigned char key);
void app_browser_handle_scroll(int delta);
void app_browser_tick(gui_window_t* win);

#endif // GUI_APP_BROWSER_H
