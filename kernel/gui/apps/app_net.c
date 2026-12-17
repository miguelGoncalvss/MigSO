#include <gui/app_net.h>
#include <net/net.h>
#include <net/net_sec.h>
#include <drivers/e1000.h>
#include <drivers/sound.h>
#include <kernel/sysconfig.h>
#include <libc/stdio.h>
#include <libc/string.h>

static int      net_active_tab   = NET_TAB_CONN;
static int      shark_filter     = SHARK_FILTER_ALL;
static int      shark_sel_id     = -1;
static char     net_diag_msg[88] = "Pronto. Use as abas acima para Conexao, Firewall, Privacidade e migShark.";
static uint32_t net_diag_col     = GUI_COLOR_DARK_GRAY;
static uint16_t net_ping_seq     = 1;

void app_net_set_tab(int tab) {
    if (tab >= NET_TAB_CONN && tab <= NET_TAB_SHARK) {
        net_active_tab = tab;
    }
}

void app_net_run_dhcp(void) {
    int r = net_dhcp_connect(0);
    if (r == 0) {
        char ipbuf[24];
        net_format_ip(net_get_state()->ip, ipbuf, sizeof(ipbuf));
        snprintf(net_diag_msg, sizeof(net_diag_msg), "[OK] DHCP conectado! IP: %s", ipbuf);
        net_diag_col = GUI_COLOR_LIGHT_GREEN;
        sound_play_sfx(SFX_SUCCESS);
    } else {
        snprintf(net_diag_msg, sizeof(net_diag_msg), "[ERRO] Falha DHCP (codigo %d).", r);
        net_diag_col = GUI_COLOR_LIGHT_RED;
        sound_play_sfx(SFX_ALERT);
    }
}

void app_net_run_ping_test(void) {
    const net_state_t* ns = net_get_state();
    if (!ns->connected || ns->gateway == 0) {
        strcpy(net_diag_msg, "[AVISO] Conecte eth0 via DHCP antes de testar Ping.");
        net_diag_col = GUI_COLOR_LIGHT_RED;
        sound_play_sfx(SFX_ALERT);
        return;
    }
    char gw_str[24];
    net_format_ip(ns->gateway, gw_str, sizeof(gw_str));
    uint32_t rtt = 0;
    uint8_t  ttl = 0;
    int r = net_ping(ns->gateway, net_ping_seq++, 1500, &rtt, &ttl);
    if (r == 0) {
        if (rtt == 0) snprintf(net_diag_msg, sizeof(net_diag_msg), "[PING OK] Resposta de %s: tempo<10ms TTL=%u", gw_str, (unsigned int)ttl);
        else          snprintf(net_diag_msg, sizeof(net_diag_msg), "[PING OK] Resposta de %s: tempo=%ums TTL=%u", gw_str, (unsigned int)rtt, (unsigned int)ttl);
        net_diag_col = GUI_COLOR_LIGHT_GREEN;
        sound_play_sfx(SFX_SUCCESS);
    } else {
        snprintf(net_diag_msg, sizeof(net_diag_msg), "[PING] Bloqueado ou timeout em %s (cod %d)", gw_str, r);
        net_diag_col = GUI_COLOR_LIGHT_RED;
        sound_play_sfx(SFX_ALERT);
    }
}

static void app_net_run_dns_test(void) {
    const net_state_t* ns = net_get_state();
    if (!ns->connected) {
        strcpy(net_diag_msg, "[AVISO] Conecte eth0 antes de testar DNS.");
        net_diag_col = GUI_COLOR_LIGHT_RED;
        sound_play_sfx(SFX_ALERT);
        return;
    }
    uint32_t res_ip = 0;
    if (net_dns_resolve("google.com", &res_ip, 2500) == 0) {
        char ipbuf[24];
        net_format_ip(res_ip, ipbuf, sizeof(ipbuf));
        snprintf(net_diag_msg, sizeof(net_diag_msg), "[DNS OK] google.com -> %s", ipbuf);
        net_diag_col = GUI_COLOR_LIGHT_GREEN;
        sound_play_sfx(SFX_SUCCESS);
    } else {
        strcpy(net_diag_msg, "[DNS] Sem resposta externa (rede local/offline).");
        net_diag_col = GUI_COLOR_LIGHT_RED;
        sound_play_sfx(SFX_ALERT);
    }
}

void app_net_run_panic(void) {
    privacy_panic_mask();
    char mbuf[24];
    net_format_mac(net_get_state()->mac, mbuf, sizeof(mbuf));
    snprintf(net_diag_msg, sizeof(net_diag_msg), "[PANICO OK] Novo MAC %s + Stealth + Strict FW!", mbuf);
    net_diag_col = GUI_COLOR_LIGHT_GREEN;
    sound_play_sfx(SFX_SUCCESS);
}

static void render_tab_conn(gui_window_t* win) {
    const net_state_t*     ns = net_get_state();
    const e1000_info_t*    ni = e1000_get_info();
    const privacy_state_t* ps = privacy_get_state();
    const fw_stats_t*      fw = fw_get_stats();
    char line[104], ip1[24], ip2[24], mac[24];

    uint32_t banner_col = ns->connected ? 0x001E7E34 : (ns->link_up ? 0x00AA7700 : 0x00AA2222);
    gui_draw_rect_fill(win->x + 12, win->y + 54, win->w - 24, 28, banner_col);
    gui_draw_rect(win->x + 12, win->y + 54, win->w - 24, 28, GUI_COLOR_BLACK);

    if (ns->connected) {
        snprintf(line, sizeof(line), "CONECTADO | eth0 (%u Mbps %s) | FW: %s%s",
                 (unsigned int)ns->speed_mbps, ns->full_duplex ? "FD" : "HD",
                 fw_get_mode_name(fw->mode), ps->stealth_mode ? " + STEALTH" : "");
    } else {
        snprintf(line, sizeof(line), "DESCONECTADO | eth0 - %s", ns->status_text ? ns->status_text : "Off");
    }
    gui_draw_string_clipped(win->x + 20, win->y + 60, line, GUI_COLOR_WHITE, win->x + win->w - 18);

    gui_draw_string_win(win, 14, 92, "Hardware & Driver (Linux e1000 Model):", GUI_COLOR_ACCENT_BLUE);
    gui_draw_string_win(win, 14, 110, ni->detected ? ni->model_name : "Nenhuma placa PCI encontrada", GUI_COLOR_BLACK);

    if (ni->detected) {
        net_format_mac(ns->mac, mac, sizeof(mac));
        snprintf(line, sizeof(line), "PCI 0x%04x:0x%04x | MAC: %s %s",
                 (unsigned int)ni->vendor_id, (unsigned int)ni->device_id, mac,
                 ni->mac_spoofed ? "[MASCARADO]" : "[Original]");
        gui_draw_string_win(win, 14, 128, line, ni->mac_spoofed ? GUI_COLOR_LIGHT_GREEN : GUI_COLOR_DARK_GRAY);
    }

    gui_draw_line_h(win->x + 12, win->y + 150, win->w - 24, GUI_COLOR_LIGHT_GRAY);
    gui_draw_string_win(win, 14, 158, "Configuracao TCP/IP (eth0):", GUI_COLOR_ACCENT_BLUE);

    net_format_ip(ns->ip, ip1, sizeof(ip1));
    net_format_ip(ns->netmask, ip2, sizeof(ip2));
    snprintf(line, sizeof(line), "IPv4:    %-15s   Mascara: %s", ip1, ip2);
    gui_draw_string_win(win, 14, 178, line, GUI_COLOR_BLACK);

    uint32_t eff_dns = ps->custom_dns_ip ? ps->custom_dns_ip : ns->dns;
    net_format_ip(ns->gateway, ip1, sizeof(ip1));
    net_format_ip(eff_dns, ip2, sizeof(ip2));
    snprintf(line, sizeof(line), "Gateway: %-15s   DNS:     %s%s",
             ip1, ip2, ps->custom_dns_ip ? " (Privado)" : "");
    gui_draw_string_win(win, 14, 196, line, GUI_COLOR_BLACK);

    snprintf(line, sizeof(line), "Trafego: RX %u pkts (%u B) | TX %u pkts (%u B) | Capturados: %d",
             (unsigned int)ni->rx_packets, (unsigned int)ni->rx_bytes,
             (unsigned int)ni->tx_packets, (unsigned int)ni->tx_bytes,
             shark_get_count());
    gui_draw_string_win(win, 14, 218, line, GUI_COLOR_DARK_GRAY);

    int by1 = win->y + 250;
    int by2 = win->y + 284;
    gui_draw_button(win->x + 14,  by1, 286, 26, "Conectar / Renovar DHCP", 0);
    gui_draw_button(win->x + 314, by1, 290, 26, "Desconectar eth0", 0);
    gui_draw_button(win->x + 14,  by2, 286, 26, "Testar Ping (Gateway)", 0);
    gui_draw_button(win->x + 314, by2, 290, 26, "Testar DNS (google.com)", 0);

    gui_draw_inset_frame(win->x + 14, win->y + 324, win->w - 28, 92);
    gui_draw_string_win(win, 22, 332, "Diagnostico de Rede & Seguranca:", GUI_COLOR_TITLE_BLUE);
    gui_draw_string_clipped(win->x + 22, win->y + 354, net_diag_msg, net_diag_col, win->x + win->w - 20);
    gui_draw_string_win(win, 22, 382, "Dica: clique em [migShark] acima para inspecionar cada pacote em tempo real!", GUI_COLOR_DARK_GRAY);
}

static void render_tab_fw(gui_window_t* win) {
    const fw_stats_t* fw = fw_get_stats();
    char line[96], ipb[20];

    gui_draw_string_win(win, 14, 56, "migFW - Firewall Bare-Metal (estilo iptables / ufw)", GUI_COLOR_ACCENT_BLUE);

    gui_draw_button(win->x + 14,  win->y + 78, 120, 24, "Modo: OFF", fw->mode == FW_MODE_OFF);
    gui_draw_button(win->x + 142, win->y + 78, 150, 24, "Modo: BALANCED", fw->mode == FW_MODE_BALANCED);
    gui_draw_button(win->x + 300, win->y + 78, 160, 24, "Modo: STRICT", fw->mode == FW_MODE_STRICT);
    gui_draw_button(win->x + 468, win->y + 78, 138, 24, fw->anti_arp_spoof ? "Anti-ARP: ON" : "Anti-ARP: OFF", fw->anti_arp_spoof);

    snprintf(line, sizeof(line), "Pacotes: PASS=%u  |  DROP=%u  |  ARP-Spoof Bloqueados=%u",
             (unsigned int)fw->total_allowed, (unsigned int)fw->total_dropped, (unsigned int)fw->arp_spoof_drops);
    gui_draw_string_win(win, 14, 112, line, fw->total_dropped ? GUI_COLOR_LIGHT_RED : GUI_COLOR_BLACK);

    gui_draw_button(win->x + 14,  win->y + 134, 190, 24, "+ Bloquear Ping IN", 0);
    gui_draw_button(win->x + 212, win->y + 134, 195, 24, "+ Bloquear ICMP OUT", 0);
    gui_draw_button(win->x + 415, win->y + 134, 191, 24, "Limpar Regras", 0);

    // Caixa de Regras Ativas
    gui_draw_string_win(win, 14, 168, "Regras Ativas:", GUI_COLOR_TITLE_BLUE);
    gui_draw_inset_frame(win->x + 14, win->y + 186, win->w - 28, 92);
    int rcnt = fw_get_rule_count();
    if (rcnt == 0) {
        gui_draw_string_win(win, 22, 196, "(Nenhuma regra manual - politica padrao do modo ativa)", GUI_COLOR_DARK_GRAY);
    } else {
        for (int i = 0; i < rcnt && i < 4; i++) {
            const fw_rule_t* r = fw_get_rule(i);
            const char* pstr = (r->proto == FW_PROTO_ICMP) ? "ICMP" : (r->proto == FW_PROTO_UDP) ? "UDP" :
                               (r->proto == FW_PROTO_ARP) ? "ARP" : (r->proto == FW_PROTO_TCP) ? "TCP" : "ANY";
            if (r->ip) net_format_ip(r->ip, ipb, sizeof(ipb));
            else strcpy(ipb, "ANY");
            snprintf(line, sizeof(line), "#%d %s  %-4s  %-4s  IP=%-15s  hits=%u",
                     i + 1, r->action == FW_ACTION_DROP ? "DROP " : "ALLOW",
                     r->dir == FW_DIR_IN ? "IN" : (r->dir == FW_DIR_OUT ? "OUT" : "BOTH"),
                     pstr, ipb, (unsigned int)r->hits);
            gui_draw_string_clipped(win->x + 22, win->y + 194 + i * 18, line,
                                    r->action == FW_ACTION_DROP ? GUI_COLOR_LIGHT_RED : GUI_COLOR_LIGHT_GREEN,
                                    win->x + win->w - 20);
        }
    }

    // Caixa de Log de Bloqueios
    gui_draw_string_win(win, 14, 286, "Log de Pacotes Bloqueados (DROP):", GUI_COLOR_TITLE_BLUE);
    gui_draw_inset_frame(win->x + 14, win->y + 304, win->w - 28, 112);
    int lcnt = fw_get_log_count();
    if (lcnt == 0) {
        gui_draw_string_win(win, 22, 314, "(Nenhum pacote bloqueado ate o momento)", GUI_COLOR_DARK_GRAY);
    } else {
        int start = (lcnt > 5) ? (lcnt - 5) : 0;
        for (int i = start; i < lcnt; i++) {
            const fw_log_entry_t* e = fw_get_log(i);
            char sip[20];
            net_format_ip(e->src_ip, sip, sizeof(sip));
            snprintf(line, sizeof(line), "[%s %s] %s | %s",
                     e->dir == FW_DIR_IN ? "IN" : "OUT", e->proto, sip, e->reason);
            gui_draw_string_clipped(win->x + 22, win->y + 312 + (i - start) * 18, line,
                                    GUI_COLOR_LIGHT_RED, win->x + win->w - 20);
        }
    }
}

static void render_tab_privacy(gui_window_t* win) {
    const e1000_info_t*    ni = e1000_get_info();
    const privacy_state_t* ps = privacy_get_state();
    char line[96], m_hw[24], m_cur[24];
    net_format_mac(ni->hw_mac, m_hw, sizeof(m_hw));
    net_format_mac(ni->mac, m_cur, sizeof(m_cur));

    gui_draw_string_win(win, 14, 56, "migShield - Privacidade & Mascaramento de Identidade na Rede", GUI_COLOR_ACCENT_BLUE);

    gui_draw_inset_frame(win->x + 14, win->y + 78, win->w - 28, 86);
    snprintf(line, sizeof(line), "MAC Fabrica (EEPROM): %s", m_hw);
    gui_draw_string_win(win, 22, 86, line, GUI_COLOR_DARK_GRAY);
    snprintf(line, sizeof(line), "MAC Ativo (Hardware): %s  %s", m_cur, ps->mac_randomized ? "[MASCARADO!]" : "[Original]");
    gui_draw_string_win(win, 22, 106, line, ps->mac_randomized ? GUI_COLOR_LIGHT_GREEN : GUI_COLOR_BLACK);

    gui_draw_button(win->x + 22,  win->y + 130, 270, 24, "Randomizar MAC + Renovar IP", 0);
    gui_draw_button(win->x + 306, win->y + 130, 286, 24, "Restaurar MAC Original", 0);

    // Toggles de Privacidade
    gui_draw_string_win(win, 14, 176, "Protecoes de Camada de Rede:", GUI_COLOR_TITLE_BLUE);
    gui_draw_button(win->x + 14,  win->y + 196, 290, 26,
                    ps->stealth_mode ? "Stealth (Anti-Ping + IP ID): ON" : "Stealth (Anti-Ping + IP ID): OFF",
                    ps->stealth_mode);
    gui_draw_button(win->x + 314, win->y + 196, 290, 26,
                    ps->cloak_hostname ? "Ocultar Hostname DHCP: ON" : "Ocultar Hostname DHCP: OFF",
                    ps->cloak_hostname);

    // DNS Privado
    gui_draw_string_win(win, 14, 234, "Servidor DNS Privado:", GUI_COLOR_TITLE_BLUE);
    gui_draw_button(win->x + 14,  win->y + 254, 188, 26, "Auto (DHCP)", ps->dns_preset == DNS_PRESET_AUTO);
    gui_draw_button(win->x + 212, win->y + 254, 192, 26, "Cloudflare 1.1.1.1", ps->dns_preset == DNS_PRESET_CLOUDFLARE);
    gui_draw_button(win->x + 414, win->y + 254, 190, 26, "Quad9 9.9.9.9", ps->dns_preset == DNS_PRESET_QUAD9);

    // Modo Panico + Salvar
    gui_draw_rect_fill(win->x + 14, win->y + 296, 360, 32, 0x00AA2222);
    gui_draw_rect(win->x + 14, win->y + 296, 360, 32, GUI_COLOR_BLACK);
    gui_draw_string(win->x + 30, win->y + 304, "MODO PANICO: Nova Identidade Completa", GUI_COLOR_WHITE);

    gui_draw_button(win->x + 386, win->y + 296, 218, 32, "Salvar em /system.cfg", 0);

    gui_draw_inset_frame(win->x + 14, win->y + 340, win->w - 28, 76);
    gui_draw_string_win(win, 22, 348, "Status migShield:", GUI_COLOR_TITLE_BLUE);
    gui_draw_string_clipped(win->x + 22, win->y + 368, net_diag_msg, net_diag_col, win->x + win->w - 20);
    gui_draw_string_win(win, 22, 390, "Protege LAN (MAC/Stealth/ARP/DNS). IP publico requer VPN/Proxy externo.", GUI_COLOR_DARK_GRAY);
}

static void render_tab_shark(gui_window_t* win) {
    // Barra de Filtros estilo Wireshark (incluindo TCP e TLS/HTTP!)
    static const char* flabels[8] = { "ALL", "ARP", "ICMP", "DHCP", "DNS", "TCP", "HTTP", "DROP" };
    static const int   fvals[8]   = { SHARK_FILTER_ALL, SHARK_FILTER_ARP, SHARK_FILTER_ICMP, SHARK_FILTER_DHCP,
                                      SHARK_FILTER_DNS, SHARK_FILTER_TCP, SHARK_FILTER_HTTP, SHARK_FILTER_DROP };
    int fx = win->x + 12;
    for (int i = 0; i < 8; i++) {
        gui_draw_button(fx, win->y + 54, 48, 20, flabels[i], shark_filter == fvals[i]);
        fx += 51;
    }
    gui_draw_button(win->x + 424, win->y + 54, 90, 20, shark_is_paused() ? "Retomar" : "Pausar", shark_is_paused());
    gui_draw_button(win->x + 518, win->y + 54, 90, 20, "Limpar", 0);

    // Painel 1: Lista de Pacotes Capturados (7 linhas)
    int list_y = win->y + 80;
    int list_h = 148;
    gui_draw_inset_frame(win->x + 12, list_y, win->w - 24, list_h);
    gui_draw_rect_fill(win->x + 13, list_y + 1, win->w - 26, 18, GUI_COLOR_LIGHT_GRAY);
    gui_draw_string(win->x + 18, list_y + 2, "#   DIR  PROTO  ORIGEM->DESTINO         INFO", GUI_COLOR_BLACK);

    // Coleta indices filtrados mais recentes
    int matched[SHARK_MAX_PACKETS];
    int mcnt = 0;
    int total = shark_get_count();
    for (int i = 0; i < total; i++) {
        const shark_packet_t* p = shark_get_packet(i);
        if (shark_matches_filter(p, shark_filter)) {
            matched[mcnt++] = i;
        }
    }

    const shark_packet_t* selected_pkt = NULL;
    int start = (mcnt > 7) ? (mcnt - 7) : 0;
    char rowbuf[96], ip1[20], ip2[20];
    for (int r = 0; r < 7 && (start + r) < mcnt; r++) {
        const shark_packet_t* p = shark_get_packet(matched[start + r]);
        if (!p) continue;
        if (shark_sel_id < 0 && (start + r) == mcnt - 1) {
            shark_sel_id = (int)p->id;
        }
        int is_sel = ((int)p->id == shark_sel_id);
        if (is_sel) selected_pkt = p;

        int ry = list_y + 20 + r * 18;
        uint32_t row_bg = is_sel ? GUI_COLOR_ACCENT_BLUE :
                          p->dropped ? 0x00FFD6D6 :
                          (p->proto_tag == SHARK_FILTER_ICMP) ? 0x00E4FFE4 :
                          (p->proto_tag == SHARK_FILTER_ARP)  ? 0x00FFF8D6 :
                          (p->proto_tag == SHARK_FILTER_DHCP) ? 0x00F3E4FF :
                          (p->proto_tag == SHARK_FILTER_DNS)  ? 0x00E4F2FF :
                          (p->proto_tag == SHARK_FILTER_HTTP) ? 0x00D8FFE8 :
                          (p->proto_tag == SHARK_FILTER_TCP)  ? 0x00EEF3FF : GUI_COLOR_WHITE;
        gui_draw_rect_fill(win->x + 14, ry, win->w - 28, 17, row_bg);

        net_format_ip(p->src_ip, ip1, sizeof(ip1));
        net_format_ip(p->dst_ip, ip2, sizeof(ip2));
        if (p->src_ip == 0) strcpy(ip1, "0.0.0.0");
        if (p->dst_ip == 0) strcpy(ip2, "bcast");

        snprintf(rowbuf, sizeof(rowbuf), "%-3u %-4s %-5s %s->%s %s",
                 (unsigned int)p->id, p->dropped ? "DROP" : (p->is_tx ? "TX" : "RX"),
                 p->proto_name, ip1, ip2, p->summary);
        gui_draw_string_clipped(win->x + 18, ry + 1, rowbuf,
                                is_sel ? GUI_COLOR_WHITE : GUI_COLOR_BLACK,
                                win->x + win->w - 18);
    }

    if (!selected_pkt && mcnt > 0) {
        selected_pkt = shark_get_packet(matched[mcnt - 1]);
        if (selected_pkt) shark_sel_id = (int)selected_pkt->id;
    }

    // Painel 2: Arvore Dissector em Camadas (Ethernet II -> IPv4 -> L4/L7)
    int tree_y = win->y + 234;
    gui_draw_inset_frame(win->x + 12, tree_y, win->w - 24, 92);
    gui_draw_rect_fill(win->x + 13, tree_y + 1, win->w - 26, 16, GUI_COLOR_TITLE_BLUE);
    gui_draw_string(win->x + 18, tree_y + 1, "Dissector em Camadas (Wireshark Model)", GUI_COLOR_WHITE);

    if (selected_pkt) {
        char tlines[4][76];
        int tcnt = 0;
        shark_format_tree(selected_pkt, tlines, 4, &tcnt);
        for (int i = 0; i < tcnt; i++) {
            gui_draw_string_clipped(win->x + 18, tree_y + 19 + i * 17, tlines[i],
                                    (i == 0) ? GUI_COLOR_ACCENT_BLUE : GUI_COLOR_BLACK,
                                    win->x + win->w - 18);
        }
    } else {
        gui_draw_string_win(win, 18, 256, "(Nenhum pacote selecionado)", GUI_COLOR_DARK_GRAY);
    }

    // Painel 3: Hex + ASCII Dump dos bytes reais do pacote
    int hex_y = win->y + 332;
    gui_draw_inset_frame(win->x + 12, hex_y, win->w - 24, 88);
    gui_draw_rect_fill(win->x + 13, hex_y + 1, win->w - 26, 16, GUI_COLOR_DARK_GRAY);
    gui_draw_string(win->x + 18, hex_y + 1, "Hex + ASCII Payload Inspector (Bytes Brutos)", GUI_COLOR_WHITE);

    if (selected_pkt) {
        char hline[80];
        for (int row = 0; row < 4; row++) {
            int off = row * 16;
            if (off >= (int)selected_pkt->cap_len) break;
            shark_format_hex_line(selected_pkt, off, hline, sizeof(hline));
            gui_draw_string_clipped(win->x + 18, hex_y + 19 + row * 16, hline,
                                    GUI_COLOR_BLACK, win->x + win->w - 18);
        }
    }
}

void app_net_render(gui_window_t* win) {
    if (!win || !win->is_open) return;

    // Abas Superiores (4 modulos completos!)
    gui_draw_button(win->x + 12,  win->y + 24, 138, 22, "Conexao",     net_active_tab == NET_TAB_CONN);
    gui_draw_button(win->x + 156, win->y + 24, 146, 22, "Firewall",    net_active_tab == NET_TAB_FW);
    gui_draw_button(win->x + 308, win->y + 24, 146, 22, "Privacidade", net_active_tab == NET_TAB_PRIV);
    gui_draw_button(win->x + 460, win->y + 24, 148, 22, "migShark",    net_active_tab == NET_TAB_SHARK);
    gui_draw_line_h(win->x + 10, win->y + 49, win->w - 20, GUI_COLOR_MID_GRAY);

    if (net_active_tab == NET_TAB_CONN)       render_tab_conn(win);
    else if (net_active_tab == NET_TAB_FW)    render_tab_fw(win);
    else if (net_active_tab == NET_TAB_PRIV)  render_tab_privacy(win);
    else if (net_active_tab == NET_TAB_SHARK) render_tab_shark(win);
}

void app_net_handle_click(gui_window_t* win, int mx, int my) {
    if (!win || !win->is_open) return;

    // Cliques na Barra de Abas (Y: 24..46)
    if (my >= win->y + 24 && my <= win->y + 46) {
        if (mx >= win->x + 12 && mx <= win->x + 150)       net_active_tab = NET_TAB_CONN;
        else if (mx >= win->x + 156 && mx <= win->x + 302) net_active_tab = NET_TAB_FW;
        else if (mx >= win->x + 308 && mx <= win->x + 454) net_active_tab = NET_TAB_PRIV;
        else if (mx >= win->x + 460 && mx <= win->x + 608) net_active_tab = NET_TAB_SHARK;
        sound_play_sfx(SFX_CLICK);
        return;
    }

    if (net_active_tab == NET_TAB_CONN) {
        int by1 = win->y + 250;
        int by2 = win->y + 284;
        if (my >= by1 && my <= by1 + 26) {
            if (mx >= win->x + 14 && mx <= win->x + 300) app_net_run_dhcp();
            else if (mx >= win->x + 314 && mx <= win->x + 604) {
                net_disconnect();
                strcpy(net_diag_msg, "[INFO] Interface eth0 desconectada.");
                net_diag_col = GUI_COLOR_DARK_GRAY;
                sound_play_sfx(SFX_CLICK);
            }
        } else if (my >= by2 && my <= by2 + 26) {
            if (mx >= win->x + 14 && mx <= win->x + 300) app_net_run_ping_test();
            else if (mx >= win->x + 314 && mx <= win->x + 604) app_net_run_dns_test();
        }
    } else if (net_active_tab == NET_TAB_FW) {
        if (my >= win->y + 78 && my <= win->y + 102) {
            if (mx >= win->x + 14 && mx <= win->x + 134)       fw_set_mode(FW_MODE_OFF);
            else if (mx >= win->x + 142 && mx <= win->x + 292) fw_set_mode(FW_MODE_BALANCED);
            else if (mx >= win->x + 300 && mx <= win->x + 460) fw_set_mode(FW_MODE_STRICT);
            else if (mx >= win->x + 468 && mx <= win->x + 606) fw_set_anti_arp(!fw_get_stats()->anti_arp_spoof);
            sound_play_sfx(SFX_CLICK);
        } else if (my >= win->y + 134 && my <= win->y + 158) {
            if (mx >= win->x + 14 && mx <= win->x + 204)       fw_add_rule(FW_ACTION_DROP, FW_DIR_IN, FW_PROTO_ICMP, 0, 0);
            else if (mx >= win->x + 212 && mx <= win->x + 407) fw_add_rule(FW_ACTION_DROP, FW_DIR_OUT, FW_PROTO_ICMP, 0, 0);
            else if (mx >= win->x + 415 && mx <= win->x + 606) fw_clear_rules();
            sound_play_sfx(SFX_CLICK);
        }
    } else if (net_active_tab == NET_TAB_PRIV) {
        if (my >= win->y + 130 && my <= win->y + 154) {
            if (mx >= win->x + 22 && mx <= win->x + 292) {
                if (privacy_randomize_mac(1) == 0) {
                    char mb[24]; net_format_mac(net_get_state()->mac, mb, sizeof(mb));
                    snprintf(net_diag_msg, sizeof(net_diag_msg), "[OK] MAC mascarado na e1000: %s", mb);
                    net_diag_col = GUI_COLOR_LIGHT_GREEN;
                    sound_play_sfx(SFX_SUCCESS);
                }
            } else if (mx >= win->x + 306 && mx <= win->x + 592) {
                if (privacy_restore_mac(1) == 0) {
                    strcpy(net_diag_msg, "[OK] MAC de fabrica restaurado.");
                    net_diag_col = GUI_COLOR_DARK_GRAY;
                    sound_play_sfx(SFX_CLICK);
                }
            }
        } else if (my >= win->y + 196 && my <= win->y + 222) {
            const privacy_state_t* ps = privacy_get_state();
            if (mx >= win->x + 14 && mx <= win->x + 304)       privacy_set_stealth(!ps->stealth_mode);
            else if (mx >= win->x + 314 && mx <= win->x + 604) privacy_set_cloak_hostname(!ps->cloak_hostname);
            sound_play_sfx(SFX_CLICK);
        } else if (my >= win->y + 254 && my <= win->y + 280) {
            if (mx >= win->x + 14 && mx <= win->x + 202)       privacy_set_dns_preset(DNS_PRESET_AUTO);
            else if (mx >= win->x + 212 && mx <= win->x + 404) privacy_set_dns_preset(DNS_PRESET_CLOUDFLARE);
            else if (mx >= win->x + 414 && mx <= win->x + 604) privacy_set_dns_preset(DNS_PRESET_QUAD9);
            sound_play_sfx(SFX_CLICK);
        } else if (my >= win->y + 296 && my <= win->y + 328) {
            if (mx >= win->x + 14 && mx <= win->x + 374) {
                app_net_run_panic();
            } else if (mx >= win->x + 386 && mx <= win->x + 604) {
                const privacy_state_t* ps = privacy_get_state();
                sysconfig_t* cfg = sysconfig_get_mut();
                cfg->fw_mode = fw_get_mode();
                cfg->privacy_stealth = ps->stealth_mode;
                cfg->privacy_cloak = ps->cloak_hostname;
                cfg->dns_preset = ps->dns_preset;
                if (sysconfig_save() == 0) {
                    strcpy(net_diag_msg, "[OK] Seguranca & Privacidade salvas em /system.cfg!");
                    net_diag_col = GUI_COLOR_LIGHT_GREEN;
                    sound_play_sfx(SFX_SUCCESS);
                }
            }
        }
    } else if (net_active_tab == NET_TAB_SHARK) {
        // Botoes de filtro / Pausar / Limpar
        if (my >= win->y + 54 && my <= win->y + 74) {
            static const int fvals[8] = { SHARK_FILTER_ALL, SHARK_FILTER_ARP, SHARK_FILTER_ICMP, SHARK_FILTER_DHCP,
                                          SHARK_FILTER_DNS, SHARK_FILTER_TCP, SHARK_FILTER_HTTP, SHARK_FILTER_DROP };
            int fx = win->x + 12;
            for (int i = 0; i < 8; i++) {
                if (mx >= fx && mx <= fx + 48) {
                    shark_filter = fvals[i];
                    shark_sel_id = -1;
                    sound_play_sfx(SFX_CLICK);
                    return;
                }
                fx += 51;
            }
            if (mx >= win->x + 424 && mx <= win->x + 514) {
                shark_set_paused(!shark_is_paused());
                sound_play_sfx(SFX_CLICK);
            } else if (mx >= win->x + 518 && mx <= win->x + 608) {
                shark_clear();
                shark_sel_id = -1;
                sound_play_sfx(SFX_CLICK);
            }
            return;
        }

        // Seleciona pacote clicado na lista do migShark
        int list_y = win->y + 80;
        if (mx >= win->x + 14 && mx <= win->x + win->w - 14 && my >= list_y + 20 && my <= list_y + 146) {
            int row = (my - (list_y + 20)) / 18;
            int matched[SHARK_MAX_PACKETS];
            int mcnt = 0;
            int total = shark_get_count();
            for (int i = 0; i < total; i++) {
                const shark_packet_t* p = shark_get_packet(i);
                if (shark_matches_filter(p, shark_filter)) matched[mcnt++] = i;
            }
            int start = (mcnt > 7) ? (mcnt - 7) : 0;
            if (row >= 0 && (start + row) < mcnt) {
                const shark_packet_t* p = shark_get_packet(matched[start + row]);
                if (p) {
                    shark_sel_id = (int)p->id;
                    sound_play_sfx(SFX_CLICK);
                }
            }
        }
    }
}
