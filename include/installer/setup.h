#ifndef INSTALLER_SETUP_H
#define INSTALLER_SETUP_H

typedef enum {
    SETUP_RESULT_LIVE_SHELL = 0,
    SETUP_RESULT_LIVE_GUI,
    SETUP_RESULT_INSTALLED
} setup_result_t;

// Assistente grafico Fullscreen estilo Windows Setup (Mouse + TouchPad + Teclado)
setup_result_t setup_launch_wizard(void);

// Instalacao programatica / CLI (tambem usada pelo Wizard e testes)
int setup_install_to_disk(int target_disk_id, const char* username, const char* hostname,
                          int boot_to_gui, int power_profile,
                          void (*progress_cb)(int pct, const char* status));

#endif // INSTALLER_SETUP_H
