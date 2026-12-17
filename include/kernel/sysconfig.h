#ifndef KERNEL_SYSCONFIG_H
#define KERNEL_SYSCONFIG_H

typedef struct {
    char username[32];
    char hostname[32];
    int  boot_to_gui;    // 0 = Terminal Shell, 1 = Desktop GUI
    int  power_profile;  // 0 = Balanced, 1 = Performance, 2 = Powersave
    int  installed;      // 1 se instalado em disco
    int  display_width;  // 0 = Auto (EDID nativo do monitor)
    int  display_height; // 0 = Auto (EDID nativo do monitor)
    int  font_scale;     // 0 = Auto, 1 = 8x16, 2 = 16x32 (HiDPI)
    int  fw_mode;        // 0 = OFF, 1 = BALANCED, 2 = STRICT
    int  privacy_stealth;// 1 = Modo Stealth (anti-ping + IP ID aleatorio)
    int  privacy_cloak;  // 1 = Ocultar hostname no DHCP
    int  dns_preset;     // 0 = Auto DHCP, 1 = 1.1.1.1, 2 = 9.9.9.9
} sysconfig_t;

void               sysconfig_init_defaults(void);
int                sysconfig_load(void);
void               sysconfig_apply_net_sec(void);
int                sysconfig_save(void);
const sysconfig_t* sysconfig_get(void);
sysconfig_t*       sysconfig_get_mut(void);

#endif // KERNEL_SYSCONFIG_H
