#include <kernel/sysconfig.h>
#include <arch/i386/cpu.h>
#include <drivers/fb.h>
#include <drivers/vga.h>
#include <net/net_sec.h>
#include <fs/migfs.h>
#include <libc/string.h>
#include <libc/stdlib.h>

static sysconfig_t g_cfg;

void sysconfig_init_defaults(void) {
    memset(&g_cfg, 0, sizeof(g_cfg));
    strcpy(g_cfg.username, "miguel");
    strcpy(g_cfg.hostname, "migOS");
    g_cfg.boot_to_gui = 0;
    g_cfg.power_profile = 0;
    g_cfg.installed = 0;
    g_cfg.display_width = 0;
    g_cfg.display_height = 0;
    g_cfg.font_scale = 0;
    g_cfg.fw_mode = FW_MODE_BALANCED;
    g_cfg.privacy_stealth = 0;
    g_cfg.privacy_cloak = 0;
    g_cfg.dns_preset = DNS_PRESET_AUTO;
}

static void parse_cfg_line(const char* line) {
    if (!line || line[0] == '\0' || line[0] == '#') return;

    const char* eq = strchr(line, '=');
    if (!eq) return;

    char key[32];
    char val[64];
    size_t klen = (size_t)(eq - line);
    if (klen >= sizeof(key)) klen = sizeof(key) - 1;
    memcpy(key, line, klen);
    key[klen] = '\0';

    const char* vp = eq + 1;
    size_t vlen = strlen(vp);
    while (vlen > 0 && (vp[vlen - 1] == '\r' || vp[vlen - 1] == '\n' || vp[vlen - 1] == ' ')) {
        vlen--;
    }
    if (vlen >= sizeof(val)) vlen = sizeof(val) - 1;
    memcpy(val, vp, vlen);
    val[vlen] = '\0';

    if (strcmp(key, "USERNAME") == 0 && val[0] != '\0') {
        strncpy(g_cfg.username, val, sizeof(g_cfg.username) - 1);
        g_cfg.username[sizeof(g_cfg.username) - 1] = '\0';
    } else if (strcmp(key, "HOSTNAME") == 0 && val[0] != '\0') {
        strncpy(g_cfg.hostname, val, sizeof(g_cfg.hostname) - 1);
        g_cfg.hostname[sizeof(g_cfg.hostname) - 1] = '\0';
    } else if (strcmp(key, "BOOT_MODE") == 0) {
        g_cfg.boot_to_gui = (strcmp(val, "gui") == 0) ? 1 : 0;
    } else if (strcmp(key, "POWER_PROFILE") == 0) {
        if (strcmp(val, "performance") == 0) g_cfg.power_profile = 1;
        else if (strcmp(val, "powersave") == 0) g_cfg.power_profile = 2;
        else g_cfg.power_profile = 0;
    } else if (strcmp(key, "INSTALLED") == 0) {
        g_cfg.installed = (atoi(val) != 0) ? 1 : 0;
    } else if (strcmp(key, "DISPLAY_RES") == 0) {
        if (strcmp(val, "auto") == 0) {
            g_cfg.display_width = 0;
            g_cfg.display_height = 0;
        } else {
            const char* xptr = strchr(val, 'x');
            if (!xptr) xptr = strchr(val, 'X');
            if (xptr) {
                int w = atoi(val);
                int h = atoi(xptr + 1);
                if (w >= 640 && w <= 2560 && h >= 480 && h <= 1600) {
                    g_cfg.display_width = w;
                    g_cfg.display_height = h;
                }
            }
        }
    } else if (strcmp(key, "FONT_SCALE") == 0) {
        int sc = atoi(val);
        g_cfg.font_scale = (sc == 1 || sc == 2) ? sc : 0;
    } else if (strcmp(key, "FW_MODE") == 0) {
        if (strcmp(val, "off") == 0) g_cfg.fw_mode = FW_MODE_OFF;
        else if (strcmp(val, "strict") == 0) g_cfg.fw_mode = FW_MODE_STRICT;
        else g_cfg.fw_mode = FW_MODE_BALANCED;
    } else if (strcmp(key, "PRIVACY_STEALTH") == 0) {
        g_cfg.privacy_stealth = (atoi(val) != 0) ? 1 : 0;
    } else if (strcmp(key, "PRIVACY_CLOAK") == 0) {
        g_cfg.privacy_cloak = (atoi(val) != 0) ? 1 : 0;
    } else if (strcmp(key, "DNS_PRESET") == 0) {
        if (strcmp(val, "1.1.1.1") == 0) g_cfg.dns_preset = DNS_PRESET_CLOUDFLARE;
        else if (strcmp(val, "9.9.9.9") == 0) g_cfg.dns_preset = DNS_PRESET_QUAD9;
        else g_cfg.dns_preset = DNS_PRESET_AUTO;
    }
}

int sysconfig_load(void) {
    sysconfig_init_defaults();

    migfs_file_t* f = migfs_open("system.cfg");
    if (!f || !f->data || f->size == 0) {
        return -1;
    }

    char line[128];
    size_t lpos = 0;
    for (size_t i = 0; i < f->size; i++) {
        char c = f->data[i];
        if (c == '\n' || c == '\r') {
            if (lpos > 0) {
                line[lpos] = '\0';
                parse_cfg_line(line);
                lpos = 0;
            }
        } else if (lpos < sizeof(line) - 1) {
            line[lpos++] = c;
        }
    }
    if (lpos > 0) {
        line[lpos] = '\0';
        parse_cfg_line(line);
    }

    // Aplica perfil de energia da CPU salvo
    if (g_cfg.power_profile == 1) cpu_set_power_profile(CPU_POWER_PERFORMANCE);
    else if (g_cfg.power_profile == 2) cpu_set_power_profile(CPU_POWER_POWERSAVE);
    else cpu_set_power_profile(CPU_POWER_BALANCED);

    // Aplica resolucao de tela e escala de fonte salvas (se configuradas manualmente)
    if (g_cfg.display_width >= 640 && g_cfg.display_height >= 480) {
        const fb_info_t* fi = fb_get_info();
        if (fi->can_resize &&
            (fi->width != (uint32_t)g_cfg.display_width || fi->height != (uint32_t)g_cfg.display_height)) {
            fb_set_mode((uint32_t)g_cfg.display_width, (uint32_t)g_cfg.display_height);
        }
    }
    if (g_cfg.font_scale == 1 || g_cfg.font_scale == 2) {
        vga_set_font_scale(g_cfg.font_scale);
    }

    return 0;
}

void sysconfig_apply_net_sec(void) {
    fw_set_mode(g_cfg.fw_mode);
    privacy_set_stealth(g_cfg.privacy_stealth);
    privacy_set_cloak_hostname(g_cfg.privacy_cloak);
    privacy_set_dns_preset(g_cfg.dns_preset);
}

int sysconfig_save(void) {
    char buf[768];
    char num[16];
    strcpy(buf, "# Configuracao Persistente do migOS\n");
    strcat(buf, "OS_NAME=migOS\n");
    strcat(buf, "VERSION=0.6\n");
    strcat(buf, "USERNAME=");
    strcat(buf, g_cfg.username[0] ? g_cfg.username : "miguel");
    strcat(buf, "\nHOSTNAME=");
    strcat(buf, g_cfg.hostname[0] ? g_cfg.hostname : "migOS");
    strcat(buf, "\nBOOT_MODE=");
    strcat(buf, g_cfg.boot_to_gui ? "gui" : "shell");
    strcat(buf, "\nPOWER_PROFILE=");
    if (g_cfg.power_profile == 1) strcat(buf, "performance");
    else if (g_cfg.power_profile == 2) strcat(buf, "powersave");
    else strcat(buf, "balanced");
    strcat(buf, "\nDISPLAY_RES=");
    if (g_cfg.display_width >= 640 && g_cfg.display_height >= 480) {
        itoa(g_cfg.display_width, num, 10); strcat(buf, num);
        strcat(buf, "x");
        itoa(g_cfg.display_height, num, 10); strcat(buf, num);
    } else {
        strcat(buf, "auto");
    }
    strcat(buf, "\nFONT_SCALE=");
    if (g_cfg.font_scale == 1) strcat(buf, "1");
    else if (g_cfg.font_scale == 2) strcat(buf, "2");
    else strcat(buf, "auto");
    strcat(buf, "\nFW_MODE=");
    if (g_cfg.fw_mode == FW_MODE_OFF) strcat(buf, "off");
    else if (g_cfg.fw_mode == FW_MODE_STRICT) strcat(buf, "strict");
    else strcat(buf, "balanced");
    strcat(buf, "\nPRIVACY_STEALTH=");
    strcat(buf, g_cfg.privacy_stealth ? "1" : "0");
    strcat(buf, "\nPRIVACY_CLOAK=");
    strcat(buf, g_cfg.privacy_cloak ? "1" : "0");
    strcat(buf, "\nDNS_PRESET=");
    if (g_cfg.dns_preset == DNS_PRESET_CLOUDFLARE) strcat(buf, "1.1.1.1");
    else if (g_cfg.dns_preset == DNS_PRESET_QUAD9) strcat(buf, "9.9.9.9");
    else strcat(buf, "auto");
    strcat(buf, "\nINSTALLED=");
    strcat(buf, g_cfg.installed ? "1\n" : "0\n");

    if (migfs_exists("system.cfg")) {
        return migfs_write("system.cfg", buf, strlen(buf));
    } else {
        return migfs_create("system.cfg", buf, strlen(buf), 0);
    }
}

const sysconfig_t* sysconfig_get(void) { return &g_cfg; }
sysconfig_t*       sysconfig_get_mut(void) { return &g_cfg; }
