#include <net/net_sec.h>
#include <net/net.h>
#include <drivers/e1000.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <arch/i386/timer.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>
#include <libc/string.h>

static fw_stats_t      g_fw;
static fw_rule_t       g_fw_rules[FW_MAX_RULES];
static fw_log_entry_t  g_fw_logs[FW_MAX_LOGS];
static int             g_fw_log_head = 0;
static int             g_fw_log_count = 0;

static privacy_state_t g_priv;
static uint32_t        g_prng = 0x5A17C0DE;

static shark_packet_t  g_shark_ring[SHARK_MAX_PACKETS];
static int             g_shark_head = 0;
static int             g_shark_count = 0;
static uint32_t        g_shark_next_id = 1;
static int             g_shark_paused = 0;

static uint32_t sec_rand(void) {
    g_prng ^= timer_get_ticks() * 1664525U + 1013904223U;
    g_prng = g_prng * 1103515245U + 12345U;
    return g_prng;
}

static inline uint16_t rd_be16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static void fw_log_push(uint8_t dir, const char* proto, uint32_t sip, uint32_t dip, const char* reason) {
    fw_log_entry_t* e = &g_fw_logs[g_fw_log_head];
    e->tick   = timer_get_ticks();
    e->dir    = dir;
    e->src_ip = sip;
    e->dst_ip = dip;
    strncpy(e->proto, proto ? proto : "ETH", sizeof(e->proto) - 1);
    e->proto[sizeof(e->proto) - 1] = '\0';
    strncpy(e->reason, reason ? reason : "Regra Firewall", sizeof(e->reason) - 1);
    e->reason[sizeof(e->reason) - 1] = '\0';

    g_fw_log_head = (g_fw_log_head + 1) % FW_MAX_LOGS;
    if (g_fw_log_count < FW_MAX_LOGS) g_fw_log_count++;
}

// ============================================================
// Dissector de Pacotes em Camadas (estilo Wireshark EPAN)
// Camada 2: Ethernet II -> Camada 3: ARP / IPv4 -> Camada 4/7: ICMP / UDP / TCP / DHCP / DNS
// ============================================================

static void decode_dns_qname(const uint8_t* dns, uint16_t dlen, char* out, size_t out_sz) {
    size_t pos = 12;
    size_t opos = 0;
    int first = 1;
    while (pos < dlen && opos + 2 < out_sz) {
        uint8_t llen = dns[pos++];
        if (llen == 0 || (llen & 0xC0)) break;
        if (!first && opos + 1 < out_sz) out[opos++] = '.';
        first = 0;
        for (uint8_t k = 0; k < llen && pos < dlen && opos + 1 < out_sz; k++) {
            char c = (char)dns[pos++];
            out[opos++] = (c >= 32 && c <= 126) ? c : '.';
        }
    }
    out[opos] = '\0';
}

static void dissect_frame(const uint8_t* frame, uint16_t len, uint8_t is_tx, uint8_t dropped, shark_packet_t* pkt) {
    memset(pkt, 0, sizeof(shark_packet_t));
    pkt->id      = g_shark_next_id++;
    pkt->tick    = timer_get_ticks();
    pkt->length  = len;
    pkt->cap_len = (len > SHARK_RAW_BYTES) ? SHARK_RAW_BYTES : len;
    pkt->is_tx   = is_tx;
    pkt->dropped = dropped;
    if (pkt->cap_len > 0) {
        memcpy(pkt->raw, frame, pkt->cap_len);
    }

    if (len < 14) {
        strcpy(pkt->proto_name, "ETH");
        strcpy(pkt->summary, "Quadro Ethernet truncado");
        return;
    }

    memcpy(pkt->dst_mac, frame, 6);
    memcpy(pkt->src_mac, frame + 6, 6);
    pkt->ethertype = rd_be16(frame + 12);

    const uint8_t* pay = frame + 14;
    uint16_t plen = (uint16_t)(len - 14);
    char ip1[20], ip2[20], mac1[20];

    // --- ARP (0x0806) ---
    if (pkt->ethertype == 0x0806 && plen >= 28) {
        pkt->proto_tag = SHARK_FILTER_ARP;
        strcpy(pkt->proto_name, "ARP");
        uint16_t op = rd_be16(pay + 6);
        memcpy(&pkt->src_ip, pay + 14, 4);
        memcpy(&pkt->dst_ip, pay + 24, 4);
        net_format_ip(pkt->src_ip, ip1, sizeof(ip1));
        net_format_ip(pkt->dst_ip, ip2, sizeof(ip2));
        if (op == 1) {
            snprintf(pkt->summary, sizeof(pkt->summary), "Who has %s? Tell %s", ip2, ip1);
        } else if (op == 2) {
            net_format_mac(pay + 8, mac1, sizeof(mac1));
            snprintf(pkt->summary, sizeof(pkt->summary), "%s is at %s", ip1, mac1);
        } else {
            snprintf(pkt->summary, sizeof(pkt->summary), "ARP op=%u", (unsigned int)op);
        }
        return;
    }

    // --- IPv4 (0x0800) ---
    if (pkt->ethertype == 0x0800 && plen >= 20) {
        uint16_t ihl = (uint16_t)((pay[0] & 0x0F) * 4);
        if (ihl < 20 || plen < ihl) ihl = 20;
        pkt->ip_id    = rd_be16(pay + 4);
        pkt->ip_ttl   = pay[8];
        pkt->ip_proto = pay[9];
        memcpy(&pkt->src_ip, pay + 12, 4);
        memcpy(&pkt->dst_ip, pay + 16, 4);

        const uint8_t* l4 = pay + ihl;
        uint16_t l4len = (plen > ihl) ? (uint16_t)(plen - ihl) : 0;

        if (pkt->ip_proto == 1 && l4len >= 8) {
            // ICMP
            pkt->proto_tag = SHARK_FILTER_ICMP;
            strcpy(pkt->proto_name, "ICMP");
            uint8_t  itype = l4[0];
            uint16_t iid   = rd_be16(l4 + 4);
            uint16_t iseq  = rd_be16(l4 + 6);
            if (itype == 8) {
                snprintf(pkt->summary, sizeof(pkt->summary), "Echo (ping) request id=0x%04x seq=%u ttl=%u", iid, iseq, pkt->ip_ttl);
            } else if (itype == 0) {
                snprintf(pkt->summary, sizeof(pkt->summary), "Echo (ping) reply id=0x%04x seq=%u ttl=%u", iid, iseq, pkt->ip_ttl);
            } else {
                snprintf(pkt->summary, sizeof(pkt->summary), "ICMP type=%u code=%u", itype, l4[1]);
            }
            return;
        }

        if (pkt->ip_proto == 17 && l4len >= 8) {
            // UDP (+ dissector L7 DHCP / DNS)
            pkt->src_port = rd_be16(l4);
            pkt->dst_port = rd_be16(l4 + 2);
            const uint8_t* udata = l4 + 8;
            uint16_t udlen = (l4len > 8) ? (uint16_t)(l4len - 8) : 0;

            if ((pkt->src_port == 67 || pkt->src_port == 68 || pkt->dst_port == 67 || pkt->dst_port == 68) && udlen >= 244) {
                pkt->proto_tag = SHARK_FILTER_DHCP;
                strcpy(pkt->proto_name, "DHCP");
                uint8_t mtype = 0;
                for (uint16_t o = 240; o + 2 < udlen; ) {
                    uint8_t opt = udata[o++];
                    if (opt == 0) continue;
                    if (opt == 255) break;
                    uint8_t ol = udata[o++];
                    if (o + ol > udlen) break;
                    if (opt == 53 && ol >= 1) { mtype = udata[o]; break; }
                    o += ol;
                }
                uint32_t yi = 0;
                memcpy(&yi, udata + 16, 4);
                net_format_ip(yi, ip1, sizeof(ip1));
                const char* mname = (mtype == 1) ? "Discover" : (mtype == 2) ? "Offer" :
                                    (mtype == 3) ? "Request"  : (mtype == 5) ? "ACK"   : "Msg";
                if (yi != 0) snprintf(pkt->summary, sizeof(pkt->summary), "DHCP %s (IP %s)", mname, ip1);
                else         snprintf(pkt->summary, sizeof(pkt->summary), "DHCP %s - Transaction", mname);
                return;
            }

            if ((pkt->src_port == 53 || pkt->dst_port == 53) && udlen >= 12) {
                pkt->proto_tag = SHARK_FILTER_DNS;
                strcpy(pkt->proto_name, "DNS");
                uint16_t dflags = rd_be16(udata + 2);
                char qname[36];
                decode_dns_qname(udata, udlen, qname, sizeof(qname));
                if (dflags & 0x8000) {
                    snprintf(pkt->summary, sizeof(pkt->summary), "Standard query response A %s", qname[0] ? qname : "?");
                } else {
                    snprintf(pkt->summary, sizeof(pkt->summary), "Standard query A %s", qname[0] ? qname : "?");
                }
                return;
            }

            pkt->proto_tag = SHARK_FILTER_UDP;
            strcpy(pkt->proto_name, "UDP");
            snprintf(pkt->summary, sizeof(pkt->summary), "Port %u -> %u Len=%u", pkt->src_port, pkt->dst_port, udlen);
            return;
        }

        if (pkt->ip_proto == 6 && l4len >= 20) {
            pkt->src_port = rd_be16(l4);
            pkt->dst_port = rd_be16(l4 + 2);
            uint16_t thdr = (uint16_t)((l4[12] >> 4) * 4);
            if (thdr < 20 || thdr > l4len) thdr = 20;
            uint8_t fl = l4[13];
            const uint8_t* tdata = l4 + thdr;
            uint16_t tdlen = (uint16_t)(l4len - thdr);

            // Dissector L7: HTTP / TLS 1.2 (HTTPS)
            if (tdlen >= 5 &&
                (strncmp((const char*)tdata, "GET ", 4) == 0 ||
                 strncmp((const char*)tdata, "POST ", 5) == 0 ||
                 strncmp((const char*)tdata, "HEAD ", 5) == 0 ||
                 strncmp((const char*)tdata, "HTTP/", 5) == 0)) {
                pkt->proto_tag = SHARK_FILTER_HTTP;
                strcpy(pkt->proto_name, "HTTP");
                size_t pos = 0;
                while (pos < tdlen && pos + 1 < sizeof(pkt->summary) &&
                       tdata[pos] != '\r' && tdata[pos] != '\n') {
                    char c = (char)tdata[pos];
                    pkt->summary[pos] = (c >= 32 && c <= 126) ? c : ' ';
                    pos++;
                }
                pkt->summary[pos] = '\0';
                return;
            }

            if (tdlen >= 5 && (pkt->src_port == 443 || pkt->dst_port == 443) &&
                tdata[1] == 0x03 && tdata[2] <= 0x04 &&
                (tdata[0] >= 0x14 && tdata[0] <= 0x17)) {
                pkt->proto_tag = SHARK_FILTER_HTTP;
                strcpy(pkt->proto_name, "TLS");
                const char* rec = "Record";
                if (tdata[0] == 0x14) rec = "ChangeCipherSpec";
                else if (tdata[0] == 0x15) rec = "Alert";
                else if (tdata[0] == 0x17) rec = "Application Data (Cifrado)";
                else if (tdata[0] == 0x16 && tdlen >= 6) {
                    uint8_t ht = tdata[5];
                    if (ht == 1) rec = "ClientHello";
                    else if (ht == 2) rec = "ServerHello";
                    else if (ht == 11) rec = "Certificate";
                    else if (ht == 12) rec = "ServerKeyExchange";
                    else if (ht == 14) rec = "ServerHelloDone";
                    else if (ht == 16) rec = "ClientKeyExchange";
                    else rec = "Handshake (Cifrado/Finished)";
                }
                snprintf(pkt->summary, sizeof(pkt->summary), "TLSv1.2 %s (%u B)", rec, (unsigned int)tdlen);
                return;
            }

            pkt->proto_tag = SHARK_FILTER_TCP;
            strcpy(pkt->proto_name, "TCP");
            snprintf(pkt->summary, sizeof(pkt->summary), "%u -> %u [%s%s%s%s%s] Len=%u",
                     pkt->src_port, pkt->dst_port,
                     (fl & 0x02) ? "SYN " : "", (fl & 0x10) ? "ACK " : "",
                     (fl & 0x08) ? "PSH " : "", (fl & 0x01) ? "FIN " : "",
                     (fl & 0x04) ? "RST" : "", (unsigned int)tdlen);
            return;
        }

        pkt->proto_tag = SHARK_FILTER_ALL;
        strcpy(pkt->proto_name, "IPv4");
        snprintf(pkt->summary, sizeof(pkt->summary), "IPv4 proto=%u len=%u", pkt->ip_proto, plen);
        return;
    }

    pkt->proto_tag = SHARK_FILTER_ALL;
    strcpy(pkt->proto_name, "ETH");
    snprintf(pkt->summary, sizeof(pkt->summary), "EtherType 0x%04x (%u B)", pkt->ethertype, len);
}

static void shark_record(const uint8_t* frame, uint16_t len, uint8_t is_tx, uint8_t dropped) {
    if (g_shark_paused) return;
    shark_packet_t* slot = &g_shark_ring[g_shark_head];
    dissect_frame(frame, len, is_tx, dropped, slot);
    g_shark_head = (g_shark_head + 1) % SHARK_MAX_PACKETS;
    if (g_shark_count < SHARK_MAX_PACKETS) g_shark_count++;
}

// ============================================================
// Avaliacao de Pacotes pelo Firewall (migFW) + Anti-ARP Spoof
// ============================================================

static int evaluate_firewall(const uint8_t* frame, uint16_t len, uint8_t dir) {
    if (g_fw.mode == FW_MODE_OFF) {
        g_fw.total_allowed++;
        return 1;
    }

    if (len < 14) return 1;
    uint16_t etype = rd_be16(frame + 12);
    const uint8_t* pay = frame + 14;
    uint16_t plen = (uint16_t)(len - 14);

    uint8_t  fw_proto = FW_PROTO_ANY;
    uint32_t sip = 0, dip = 0;
    uint16_t sport = 0, dport = 0;
    uint8_t  icmp_type = 255;
    const char* pname = "ETH";

    if (etype == 0x0806 && plen >= 28) {
        fw_proto = FW_PROTO_ARP;
        pname = "ARP";
        memcpy(&sip, pay + 14, 4);
        memcpy(&dip, pay + 24, 4);

        // Protecao Anti-ARP Spoofing: trava MAC do Gateway apos DHCP!
        if (dir == FW_DIR_IN && g_fw.anti_arp_spoof) {
            const net_state_t* ns = net_get_state();
            if (ns->connected && ns->gateway_mac_valid && sip == ns->gateway) {
                if (memcmp(pay + 8, ns->gateway_mac, 6) != 0) {
                    g_fw.total_dropped++;
                    g_fw.arp_spoof_drops++;
                    fw_log_push(dir, "ARP", sip, dip, "ALERTA: ARP Spoofing no Gateway!");
                    klog("FW", "ALERTA: Tentativa de ARP Spoofing bloqueada!");
                    return 0;
                }
            }
        }
    } else if (etype == 0x0800 && plen >= 20) {
        uint16_t ihl = (uint16_t)((pay[0] & 0x0F) * 4);
        if (ihl < 20 || plen < ihl) ihl = 20;
        uint8_t ip_p = pay[9];
        memcpy(&sip, pay + 12, 4);
        memcpy(&dip, pay + 16, 4);
        const uint8_t* l4 = pay + ihl;
        uint16_t l4len = (plen > ihl) ? (uint16_t)(plen - ihl) : 0;

        if (ip_p == 1) {
            fw_proto = FW_PROTO_ICMP;
            pname = "ICMP";
            if (l4len >= 1) icmp_type = l4[0];
        } else if (ip_p == 17) {
            fw_proto = FW_PROTO_UDP;
            pname = "UDP";
            if (l4len >= 4) { sport = rd_be16(l4); dport = rd_be16(l4 + 2); }
        } else if (ip_p == 6) {
            fw_proto = FW_PROTO_TCP;
            pname = "TCP";
            if (l4len >= 4) { sport = rd_be16(l4); dport = rd_be16(l4 + 2); }
        }
    }

    // 1. Regras explicitas do usuario (estilo iptables - primeira regra que casa vence)
    for (int i = 0; i < g_fw.rule_count; i++) {
        fw_rule_t* r = &g_fw_rules[i];
        if (!r->active) continue;
        if (r->dir != FW_DIR_BOTH && r->dir != dir) continue;
        if (r->proto != FW_PROTO_ANY && r->proto != fw_proto) continue;
        if (r->ip != 0 && r->ip != sip && r->ip != dip) continue;
        if (r->port != 0 && r->port != sport && r->port != dport) continue;

        r->hits++;
        if (r->action == FW_ACTION_DROP) {
            g_fw.total_dropped++;
            fw_log_push(dir, pname, sip, dip, "Bloqueado por regra migFW");
            return 0;
        } else {
            g_fw.total_allowed++;
            return 1;
        }
    }

    // 2. Politica Stealth / Strict: silencia pings de entrada (invisivel na rede!)
    if (dir == FW_DIR_IN && fw_proto == FW_PROTO_ICMP && icmp_type == 8) {
        if (g_priv.stealth_mode || g_fw.mode == FW_MODE_STRICT) {
            g_fw.total_dropped++;
            fw_log_push(dir, "ICMP", sip, dip, "Modo Stealth: Echo Request oculto");
            return 0;
        }
    }

    // 3. Politica Strict: descarta trafego TCP de entrada nao solicitado
    if (dir == FW_DIR_IN && g_fw.mode == FW_MODE_STRICT && fw_proto == FW_PROTO_TCP) {
        g_fw.total_dropped++;
        fw_log_push(dir, "TCP", sip, dip, "Modo Strict: TCP entrada bloqueado");
        return 0;
    }

    g_fw.total_allowed++;
    return 1;
}

int net_sec_inspect_rx(const uint8_t* frame, uint16_t len) {
    int allow = evaluate_firewall(frame, len, FW_DIR_IN);
    shark_record(frame, len, 0, allow ? 0 : 1);
    return allow;
}

int net_sec_inspect_tx(const uint8_t* frame, uint16_t len) {
    int allow = evaluate_firewall(frame, len, FW_DIR_OUT);
    shark_record(frame, len, 1, allow ? 0 : 1);
    return allow;
}

// ============================================================
// API Publica: Init, Firewall, Privacidade e migShark
// ============================================================

void net_sec_init(void) {
    memset(&g_fw, 0, sizeof(g_fw));
    memset(g_fw_rules, 0, sizeof(g_fw_rules));
    memset(g_fw_logs, 0, sizeof(g_fw_logs));
    memset(&g_priv, 0, sizeof(g_priv));
    memset(g_shark_ring, 0, sizeof(g_shark_ring));

    g_fw.mode           = FW_MODE_BALANCED;
    g_fw.anti_arp_spoof = 1;
    g_priv.stealth_mode   = 0;
    g_priv.cloak_hostname = 0;
    g_priv.dns_preset     = DNS_PRESET_AUTO;
    g_shark_head = 0;
    g_shark_count = 0;
    g_shark_next_id = 1;
    g_shark_paused = 0;
}

void fw_set_mode(int mode) {
    if (mode < FW_MODE_OFF || mode > FW_MODE_STRICT) return;
    g_fw.mode = mode;
    if (mode == FW_MODE_STRICT) g_priv.stealth_mode = 1;
}

int fw_get_mode(void) { return g_fw.mode; }

const char* fw_get_mode_name(int mode) {
    if (mode == FW_MODE_OFF)    return "OFF";
    if (mode == FW_MODE_STRICT) return "STRICT";
    return "BALANCED";
}

void fw_set_anti_arp(int enabled) { g_fw.anti_arp_spoof = enabled ? 1 : 0; }

int fw_add_rule(uint8_t action, uint8_t dir, uint8_t proto, uint32_t ip, uint16_t port) {
    if (g_fw.rule_count >= FW_MAX_RULES) return -1;
    fw_rule_t* r = &g_fw_rules[g_fw.rule_count++];
    r->active = 1;
    r->action = action;
    r->dir    = dir;
    r->proto  = proto;
    r->ip     = ip;
    r->port   = port;
    r->hits   = 0;
    return g_fw.rule_count - 1;
}

void fw_clear_rules(void) {
    memset(g_fw_rules, 0, sizeof(g_fw_rules));
    g_fw.rule_count = 0;
}

int fw_get_rule_count(void) { return g_fw.rule_count; }
const fw_rule_t* fw_get_rule(int index) {
    if (index < 0 || index >= g_fw.rule_count) return NULL;
    return &g_fw_rules[index];
}
const fw_stats_t* fw_get_stats(void) { return &g_fw; }
int fw_get_log_count(void) { return g_fw_log_count; }
const fw_log_entry_t* fw_get_log(int index) {
    if (index < 0 || index >= g_fw_log_count) return NULL;
    int start = (g_fw_log_count == FW_MAX_LOGS) ? g_fw_log_head : 0;
    return &g_fw_logs[(start + index) % FW_MAX_LOGS];
}

// --- Privacidade (migShield) ---

const privacy_state_t* privacy_get_state(void) {
    g_priv.mac_randomized = e1000_get_info()->mac_spoofed;
    return &g_priv;
}

void privacy_set_stealth(int enabled)        { g_priv.stealth_mode = enabled ? 1 : 0; }
void privacy_set_cloak_hostname(int enabled) { g_priv.cloak_hostname = enabled ? 1 : 0; }

void privacy_set_dns_preset(int preset) {
    g_priv.dns_preset = preset;
    if (preset == DNS_PRESET_CLOUDFLARE)      g_priv.custom_dns_ip = NET_IP(1, 1, 1, 1);
    else if (preset == DNS_PRESET_QUAD9)      g_priv.custom_dns_ip = NET_IP(9, 9, 9, 9);
    else                                      g_priv.custom_dns_ip = 0;
}

int privacy_randomize_mac(int reconnect_dhcp) {
    if (!e1000_is_ready()) return -1;
    uint8_t new_mac[6];
    uint32_t r1 = sec_rand();
    uint32_t r2 = sec_rand();
    // Locally Administered (bit 1 = 1) + Unicast (bit 0 = 0) -> padrao RFC/Linux macchanger!
    new_mac[0] = (uint8_t)(((r1 & 0xFCU) | 0x02U));
    new_mac[1] = (uint8_t)((r1 >> 8) & 0xFFU);
    new_mac[2] = (uint8_t)((r1 >> 16) & 0xFFU);
    new_mac[3] = (uint8_t)(r2 & 0xFFU);
    new_mac[4] = (uint8_t)((r2 >> 8) & 0xFFU);
    new_mac[5] = (uint8_t)((r2 >> 16) & 0xFFU);

    if (e1000_set_mac(new_mac) != 0) return -2;
    g_priv.mac_randomized = 1;
    if (reconnect_dhcp) {
        net_dhcp_connect(0);
    }
    return 0;
}

int privacy_restore_mac(int reconnect_dhcp) {
    if (!e1000_is_ready()) return -1;
    if (e1000_restore_hw_mac() != 0) return -2;
    g_priv.mac_randomized = 0;
    if (reconnect_dhcp) {
        net_dhcp_connect(0);
    }
    return 0;
}

int privacy_panic_mask(void) {
    shark_clear();
    g_priv.stealth_mode   = 1;
    g_priv.cloak_hostname = 1;
    fw_set_mode(FW_MODE_STRICT);
    fw_set_anti_arp(1);
    return privacy_randomize_mac(1);
}

uint16_t privacy_next_ip_id(void) {
    static uint16_t seq = 1;
    if (g_priv.stealth_mode) {
        return (uint16_t)(sec_rand() & 0xFFFFU);
    }
    return seq++;
}

// --- migShark ---

void shark_set_paused(int paused) { g_shark_paused = paused ? 1 : 0; }
int  shark_is_paused(void)        { return g_shark_paused; }

void shark_clear(void) {
    memset(g_shark_ring, 0, sizeof(g_shark_ring));
    g_shark_head = 0;
    g_shark_count = 0;
}

int shark_get_count(void) { return g_shark_count; }

const shark_packet_t* shark_get_packet(int index) {
    if (index < 0 || index >= g_shark_count) return NULL;
    int start = (g_shark_count == SHARK_MAX_PACKETS) ? g_shark_head : 0;
    return &g_shark_ring[(start + index) % SHARK_MAX_PACKETS];
}

int shark_matches_filter(const shark_packet_t* pkt, int filter) {
    if (!pkt) return 0;
    if (filter == SHARK_FILTER_ALL)  return 1;
    if (filter == SHARK_FILTER_DROP) return pkt->dropped ? 1 : 0;
    if (filter == SHARK_FILTER_UDP)  return (pkt->proto_tag == SHARK_FILTER_UDP || pkt->proto_tag == SHARK_FILTER_DHCP || pkt->proto_tag == SHARK_FILTER_DNS);
    if (filter == SHARK_FILTER_TCP)  return (pkt->proto_tag == SHARK_FILTER_TCP || pkt->proto_tag == SHARK_FILTER_HTTP);
    return (pkt->proto_tag == (uint8_t)filter);
}

void shark_format_tree(const shark_packet_t* pkt, char lines[][76], int max_lines, int* out_count) {
    int n = 0;
    if (!pkt || !out_count) return;
    char m1[20], m2[20], ip1[20], ip2[20];
    net_format_mac(pkt->src_mac, m1, sizeof(m1));
    net_format_mac(pkt->dst_mac, m2, sizeof(m2));
    net_format_ip(pkt->src_ip, ip1, sizeof(ip1));
    net_format_ip(pkt->dst_ip, ip2, sizeof(ip2));

    if (n < max_lines) {
        snprintf(lines[n++], 76, "> Frame #%u: %u bytes (%s) | Firewall: %s | T=%u.%02us",
                 (unsigned int)pkt->id, (unsigned int)pkt->length,
                 pkt->is_tx ? "TX" : "RX", pkt->dropped ? "DROP" : "PASS",
                 (unsigned int)(pkt->tick / 100), (unsigned int)(pkt->tick % 100));
    }
    if (n < max_lines) {
        snprintf(lines[n++], 76, "> Ethernet II: %s -> %s (0x%04x)", m1, m2, (unsigned int)pkt->ethertype);
    }
    if (pkt->ethertype == 0x0800 && n < max_lines) {
        snprintf(lines[n++], 76, "> IPv4: %s -> %s | TTL=%u ID=0x%04x Proto=%u",
                 ip1, ip2, (unsigned int)pkt->ip_ttl, (unsigned int)pkt->ip_id, (unsigned int)pkt->ip_proto);
    }
    if (n < max_lines) {
        snprintf(lines[n++], 76, "> %s: %s", pkt->proto_name, pkt->summary);
    }
    *out_count = n;
}

void shark_format_hex_line(const shark_packet_t* pkt, int offset, char* out, size_t out_sz) {
    if (!pkt || !out || out_sz < 64) return;
    static const char hx[] = "0123456789abcdef";
    int pos = 0;
    out[pos++] = hx[(offset >> 12) & 0xF];
    out[pos++] = hx[(offset >> 8) & 0xF];
    out[pos++] = hx[(offset >> 4) & 0xF];
    out[pos++] = hx[offset & 0xF];
    out[pos++] = ':';
    out[pos++] = ' ';

    for (int i = 0; i < 16; i++) {
        if (offset + i < (int)pkt->cap_len) {
            uint8_t b = pkt->raw[offset + i];
            out[pos++] = hx[(b >> 4) & 0xF];
            out[pos++] = hx[b & 0xF];
            out[pos++] = ' ';
        } else {
            out[pos++] = ' '; out[pos++] = ' '; out[pos++] = ' ';
        }
    }
    out[pos++] = ' ';
    for (int i = 0; i < 16 && pos + 1 < (int)out_sz; i++) {
        if (offset + i < (int)pkt->cap_len) {
            uint8_t b = pkt->raw[offset + i];
            out[pos++] = (b >= 32 && b <= 126) ? (char)b : '.';
        }
    }
    out[pos] = '\0';
}

// ============================================================
// Impressao CLI (fw, privacy, shark / tcpdump)
// ============================================================

static const char* fw_proto_str(uint8_t p) {
    if (p == FW_PROTO_ARP)  return "ARP";
    if (p == FW_PROTO_ICMP) return "ICMP";
    if (p == FW_PROTO_UDP)  return "UDP";
    if (p == FW_PROTO_TCP)  return "TCP";
    return "ANY";
}

void fw_print_status(void) {
    char buf[32], ipb[24];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================== migFW - FIREWALL BARE-METAL ==================\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Modo Ativo:      ");
    vga_set_color(g_fw.mode == FW_MODE_OFF ? VGA_COLOR_LIGHT_RED : VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(fw_get_mode_name(g_fw.mode));
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" | Anti-ARP Spoof: ");
    vga_puts(g_fw.anti_arp_spoof ? "ATIVADO\n" : "DESATIVADO\n");

    vga_puts(" Estatisticas:    PASS=");
    itoa((int)g_fw.total_allowed, buf, 10); vga_puts(buf);
    vga_puts("  DROP=");
    vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
    itoa((int)g_fw.total_dropped, buf, 10); vga_puts(buf);
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts("  ARP-Spoof=");
    itoa((int)g_fw.arp_spoof_drops, buf, 10); vga_puts(buf);
    vga_putc('\n');

    vga_puts(" Regras Ativas ("); itoa(g_fw.rule_count, buf, 10); vga_puts(buf); vga_puts("):\n");
    if (g_fw.rule_count == 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts("   (nenhuma regra customizada - usando politica padrao do modo)\n");
    } else {
        for (int i = 0; i < g_fw.rule_count; i++) {
            const fw_rule_t* r = &g_fw_rules[i];
            vga_set_color(r->action == FW_ACTION_DROP ? VGA_COLOR_LIGHT_RED : VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("   #"); itoa(i + 1, buf, 10); vga_puts(buf);
            vga_puts(r->action == FW_ACTION_DROP ? " DROP  " : " ALLOW ");
            vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
            vga_puts(r->dir == FW_DIR_IN ? "IN   " : (r->dir == FW_DIR_OUT ? "OUT  " : "BOTH "));
            vga_puts(fw_proto_str(r->proto));
            vga_puts("  IP=");
            if (r->ip) { net_format_ip(r->ip, ipb, sizeof(ipb)); vga_puts(ipb); }
            else       { vga_puts("ANY"); }
            vga_puts("  hits="); itoa((int)r->hits, buf, 10); vga_puts(buf);
            vga_putc('\n');
        }
    }
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(" Uso: fw mode <off|balanced|strict> | fw add <drop|allow> <in|out> <icmp|udp|arp|any> [ip]\n");
    vga_puts("      fw log | fw clear | fw save\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("=================================================================\n");
}

void fw_print_logs(void) {
    char ip1[20], ip2[20];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================== LOG DE BLOQUEIOS (migFW) ==================\n");
    if (g_fw_log_count == 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts(" (nenhum pacote bloqueado registrado)\n");
    } else {
        for (int i = 0; i < g_fw_log_count; i++) {
            const fw_log_entry_t* e = fw_get_log(i);
            net_format_ip(e->src_ip, ip1, sizeof(ip1));
            net_format_ip(e->dst_ip, ip2, sizeof(ip2));
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts(" [DROP "); vga_puts(e->dir == FW_DIR_IN ? "IN " : "OUT"); vga_puts("] ");
            vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
            vga_puts(e->proto); vga_putc(' ');
            vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
            vga_puts(ip1); vga_puts(" -> "); vga_puts(ip2);
            vga_puts(" | "); vga_puts(e->reason); vga_putc('\n');
        }
    }
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("==============================================================\n");
}

void privacy_print_status(void) {
    const e1000_info_t* ni = e1000_get_info();
    const privacy_state_t* ps = privacy_get_state();
    char m_hw[24], m_cur[24];
    net_format_mac(ni->hw_mac, m_hw, sizeof(m_hw));
    net_format_mac(ni->mac, m_cur, sizeof(m_cur));

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("============== migShield - PRIVACIDADE & MASCARAMENTO ==============\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" MAC Fabrica:      "); vga_puts(m_hw); vga_putc('\n');
    vga_puts(" MAC Ativo (eth0): ");
    vga_set_color(ps->mac_randomized ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts(m_cur);
    vga_puts(ps->mac_randomized ? "  [MASCARADO / SPOOFED]\n" : "  [Original]\n");

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Modo Stealth:     ");
    vga_set_color(ps->stealth_mode ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_puts(ps->stealth_mode ? "ATIVADO (Anti-Ping + IP ID aleatorio)\n" : "DESATIVADO\n");

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Ocultar Hostname: ");
    vga_set_color(ps->cloak_hostname ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_puts(ps->cloak_hostname ? "ATIVADO (DHCP sem Option 12)\n" : "DESATIVADO\n");

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" DNS Privado:      ");
    if (ps->dns_preset == DNS_PRESET_CLOUDFLARE) vga_puts("Cloudflare (1.1.1.1)\n");
    else if (ps->dns_preset == DNS_PRESET_QUAD9) vga_puts("Quad9 (9.9.9.9)\n");
    else vga_puts("Automatico (DHCP)\n");

    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(" Comandos:\n");
    vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_puts("   privacy mac random|restore   - Mascara ou restaura o MAC na placa e1000\n");
    vga_puts("   privacy stealth on|off       - Oculta resposta a pings e randomiza IP ID\n");
    vga_puts("   privacy cloak on|off         - Oculta hostname do SO nas requisicoes DHCP\n");
    vga_puts("   privacy dns auto|1.1.1.1|9.9.9.9 - Seleciona servidor DNS privado\n");
    vga_puts("   privacy panic                - Nova identidade (MAC + Stealth + Strict FW)\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("====================================================================\n");
}

void shark_print_list(int filter) {
    char ip1[20], ip2[20], num[16];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("============ migShark - ANALISADOR DE PACOTES (WIRESHARK-LIKE) ============\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" #   DIR  PROTO  ORIGEM          -> DESTINO         LEN  INFO\n");
    vga_puts("---------------------------------------------------------------------------\n");

    int shown = 0;
    int total = shark_get_count();
    int start = (total > 18) ? (total - 18) : 0;
    for (int i = start; i < total; i++) {
        const shark_packet_t* p = shark_get_packet(i);
        if (!shark_matches_filter(p, filter)) continue;

        net_format_ip(p->src_ip, ip1, sizeof(ip1));
        net_format_ip(p->dst_ip, ip2, sizeof(ip2));
        if (p->src_ip == 0) strcpy(ip1, "0.0.0.0");
        if (p->dst_ip == 0) strcpy(ip2, "broadcast");

        unsigned char col = VGA_COLOR_WHITE;
        if (p->dropped) col = VGA_COLOR_LIGHT_RED;
        else if (p->proto_tag == SHARK_FILTER_ICMP) col = VGA_COLOR_LIGHT_GREEN;
        else if (p->proto_tag == SHARK_FILTER_ARP)  col = VGA_COLOR_YELLOW;
        else if (p->proto_tag == SHARK_FILTER_DHCP) col = VGA_COLOR_LIGHT_MAGENTA;
        else if (p->proto_tag == SHARK_FILTER_DNS)  col = VGA_COLOR_LIGHT_CYAN;
        else if (p->proto_tag == SHARK_FILTER_HTTP) col = VGA_COLOR_LIGHT_GREEN;
        else if (p->proto_tag == SHARK_FILTER_TCP)  col = VGA_COLOR_WHITE;

        vga_set_color(col, VGA_COLOR_BLACK);
        vga_putc(' ');
        itoa((int)p->id, num, 10); vga_puts(num);
        for (size_t k = strlen(num); k < 4; k++) vga_putc(' ');
        vga_puts(p->dropped ? "DROP " : (p->is_tx ? "TX   " : "RX   "));
        vga_puts(p->proto_name);
        for (size_t k = strlen(p->proto_name); k < 7; k++) vga_putc(' ');
        vga_puts(ip1);
        for (size_t k = strlen(ip1); k < 16; k++) vga_putc(' ');
        vga_puts("-> ");
        vga_puts(ip2);
        for (size_t k = strlen(ip2); k < 16; k++) vga_putc(' ');
        itoa((int)p->length, num, 10); vga_puts(num);
        for (size_t k = strlen(num); k < 5; k++) vga_putc(' ');
        vga_puts(p->summary);
        vga_putc('\n');
        shown++;
    }
    if (shown == 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts(" (nenhum pacote capturado para o filtro selecionado)\n");
    }
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(" Uso: shark [all|arp|icmp|dhcp|dns|tcp|http|drop] | shark inspect <id> | shark clear\n");
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("===========================================================================\n");
}

void shark_print_detail(uint32_t packet_id) {
    const shark_packet_t* found = NULL;
    int total = shark_get_count();
    for (int i = 0; i < total; i++) {
        const shark_packet_t* p = shark_get_packet(i);
        if (p && p->id == packet_id) { found = p; break; }
    }
    if (!found) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("[migShark] Pacote nao encontrado no buffer.\n");
        return;
    }

    char lines[6][76];
    int lcount = 0;
    shark_format_tree(found, lines, 6, &lcount);

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("============= migShark - DISSECTOR DE CAMADAS & HEX DUMP =============\n");
    for (int i = 0; i < lcount; i++) {
        vga_set_color(i == 0 ? VGA_COLOR_YELLOW : VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_putc(' '); vga_puts(lines[i]); vga_putc('\n');
    }
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Hex + ASCII Dump:\n");
    char hline[80];
    for (int off = 0; off < (int)found->cap_len && off < 64; off += 16) {
        shark_format_hex_line(found, off, hline, sizeof(hline));
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts("  "); vga_puts(hline); vga_putc('\n');
    }
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("======================================================================\n");
}
