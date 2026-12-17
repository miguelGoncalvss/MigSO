#ifndef GUI_APP_SYSMON_H
#define GUI_APP_SYSMON_H

#include <gui/gui.h>

// Monitor de Sistema ao vivo (CPU %, Temp, RAM E820, KHeap, GPU/PAT WC, Processos)
void app_sysmon_sample(void);
void app_sysmon_render(gui_window_t* win);
void app_sysmon_handle_click(gui_window_t* win, int mx, int my);

#endif // GUI_APP_SYSMON_H
