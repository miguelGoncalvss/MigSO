#include <net/net.h>
#include <net/net_sec.h>
#include <net/tcp.h>
#include <drivers/e1000.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <arch/i386/timer.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>
#include <libc/string.h>

#define ETH_TYPE_ARP   0x0806
#define ETH_TYPE_IPV4  0x0800

#define IP_PROTO_ICMP  1
#define IP_PROTO_TCP   6
#define IP_PROTO_UDP   17

#define ARP_OP_REQUEST 1
#define ARP_OP_REPLY   2

#define ICMP_ECHO_REPLY   0
#define ICMP_ECHO_REQUEST 8

#define DHCP_PORT_SERVER  67
#define DHCP_PORT_CLIENT  68
#define DNS_PORT          53

#define DHCP_MAGIC_COOKIE 0x63825363U
#define DHCP_MSG_DISCOVER 1
#define DHCP_MSG_OFFER    2
#define DHCP_MSG_REQUEST  3
#define DHCP_MSG_ACK      5

typedef struct {
    uint8_t  dst[6];
    uint8_t  src[6];
    uint16_t ethertype;
} __attribute__((packed)) eth_hdr_t;

typedef struct {
    uint16_t htype;
    uint16_t ptype;
    uint8_t  hlen;
    uint8_t  plen;
    uint16_t oper;
    uint8_t  sha[6];
    uint32_t spa;
    uint8_t  tha[6];
    uint32_t tpa;
} __attribute__((packed)) arp_pkt_t;

typedef struct {
    uint8_t  ver_ihl;
    uint8_t  tos;
    uint16_t total_len;
    uint16_t id;
    uint16_t flags_frag;
    uint8_t  ttl;
    uint8_t  protocol;
    uint16_t checksum;
    uint32_t src_ip;
    uint32_t dst_ip;
} __attribute__((packed)) ipv4_hdr_t;

typedef struct {
    uint8_t  type;
    uint8_t  code;
    uint16_t checksum;
    uint16_t id;
    uint16_t seq;
} __attribute__((packed)) icmp_hdr_t;

typedef struct {
    uint16_t src_port;
    uint16_t dst_port;
    uint16_t length;
    uint16_t checksum;
} __attribute__((packed)) udp_hdr_t;

typedef struct {
    uint8_t  op;
    uint8_t  htype;
    uint8_t  hlen;
    uint8_t  hops;
    uint32_t xid;
    uint16_t secs;
    uint16_t flags;
    uint32_t ciaddr;
    uint32_t yiaddr;
    uint32_t siaddr;
    uint32_t giaddr;
    uint8_t  chaddr[16];
    uint8_t  sname[64];
    uint8_t  file[128];
    uint32_t magic;
    uint8_t  options[312];
} __attribute__((packed)) dhcp_pkt_t;

static net_state_t     g_net;
static net_arp_entry_t g_arp_cache[NET_ARP_CACHE_SIZE];
static uint16_t        g_ip_id = 1;

// Buffers estaticos de RX/TX (evita alocacao pesada na pilha do kernel)
static uint8_t g_rx_frame[2048];
static uint8_t g_tx_frame[1600];

// Estado temporario para aguardar respostas sincronas (ICMP, DHCP, DNS)
static volatile int      g_ping_waiting = 0;
static volatile int      g_ping_got_reply = 0;
static volatile uint16_t g_ping_expect_id = 0;
static volatile uint16_t g_ping_expect_seq = 0;
static volatile uint32_t g_ping_expect_ip = 0;
static volatile uint8_t  g_ping_reply_ttl = 0;

static volatile int      g_dhcp_waiting = 0;
static volatile uint32_t g_dhcp_expect_xid = 0;
static volatile uint8_t  g_dhcp_rx_type = 0;
static uint32_t          g_dhcp_rx_yiaddr = 0;
static uint32_t          g_dhcp_rx_server = 0;
static uint32_t          g_dhcp_rx_mask = 0;
static uint32_t          g_dhcp_rx_gw = 0;
static uint32_t          g_dhcp_rx_dns = 0;
static uint32_t          g_dhcp_rx_lease = 0;

static volatile int      g_dns_waiting = 0;
static volatile int      g_dns_got_reply = 0;
static volatile uint16_t g_dns_expect_id = 0;
static uint32_t          g_dns_result_ip = 0;

static inline uint16_t htons(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}
static inline uint16_t ntohs(uint16_t v) { return htons(v); }

static inline uint32_t htonl(uint32_t v) {
    return ((v & 0x000000FFU) << 24) |
           ((v & 0x0000FF00U) << 8)  |
           ((v & 0x00FF0000U) >> 8)  |
           ((v & 0xFF000000U) >> 24);
}
static inline uint32_t ntohl(uint32_t v) { return htonl(v); }

static uint16_t net_checksum(const void* data, size_t len) {
    const uint8_t* p = (const uint8_t*)data;
    uint32_t sum = 0;
    while (len > 1) {
        sum += ((uint32_t)p[0] << 8) | (uint32_t)p[1];
        p += 2;
        len -= 2;
    }
    if (len == 1) {
        sum += ((uint32_t)p[0] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return htons((uint16_t)(~sum));
}

void net_format_ip(uint32_t ip, char* out, size_t out_sz) {
    if (!out || out_sz < 16) return;
    const uint8_t* b = (const uint8_t*)&ip;
    snprintf(out, out_sz, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
}

void net_format_mac(const uint8_t mac[6], char* out, size_t out_sz) {
    if (!out || out_sz < 18) return;
    static const char hex[] = "0123456789abcdef";
    int pos = 0;
    for (int i = 0; i < 6; i++) {
        out[pos++] = hex[(mac[i] >> 4) & 0x0F];
        out[pos++] = hex[mac[i] & 0x0F];
        if (i < 5) out[pos++] = ':';
    }
    out[pos] = '\0';
}

int net_parse_ip(const char* str, uint32_t* out_ip) {
    if (!str || !out_ip) return 0;
    uint8_t parts[4] = {0};
    int idx = 0;
    while (*str == ' ') str++;

    for (idx = 0; idx < 4; idx++) {
        if (*str < '0' || *str > '9') return 0;
        int val = 0;
        while (*str >= '0' && *str <= '9') {
            val = val * 10 + (*str - '0');
            if (val > 255) return 0;
            str++;
        }
        parts[idx] = (uint8_t)val;
        if (idx < 3) {
            if (*str != '.') return 0;
            str++;
        }
    }
    if (*str != '\0' && *str != ' ') return 0;
    *out_ip = NET_IP(parts[0], parts[1], parts[2], parts[3]);
    return 1;
}

// ============================================================
// Cache ARP & Envio de Quadros Ethernet / ARP / IPv4 / UDP
// ============================================================

static void arp_cache_put(uint32_t ip, const uint8_t mac[6]) {
    if (ip == 0) return;
    for (int i = 0; i < NET_ARP_CACHE_SIZE; i++) {
        if (g_arp_cache[i].valid && g_arp_cache[i].ip == ip) {
            memcpy(g_arp_cache[i].mac, mac, 6);
            return;
        }
    }
    for (int i = 0; i < NET_ARP_CACHE_SIZE; i++) {
        if (!g_arp_cache[i].valid) {
            g_arp_cache[i].ip = ip;
            memcpy(g_arp_cache[i].mac, mac, 6);
            g_arp_cache[i].valid = 1;
            return;
        }
    }
    // Sobrescreve entrada 0 se tabela cheia
    g_arp_cache[0].ip = ip;
    memcpy(g_arp_cache[0].mac, mac, 6);
    g_arp_cache[0].valid = 1;
}

static int arp_cache_get(uint32_t ip, uint8_t out_mac[6]) {
    for (int i = 0; i < NET_ARP_CACHE_SIZE; i++) {
        if (g_arp_cache[i].valid && g_arp_cache[i].ip == ip) {
            memcpy(out_mac, g_arp_cache[i].mac, 6);
            return 1;
        }
    }
    return 0;
}

static int send_eth_frame(const uint8_t dst_mac[6], uint16_t ethertype, const void* payload, uint16_t plen) {
    if (!e1000_is_ready() || plen > 1500) return -1;
    e1000_get_mac(g_net.mac);
    eth_hdr_t* eth = (eth_hdr_t*)g_tx_frame;
    memcpy(eth->dst, dst_mac, 6);
    memcpy(eth->src, g_net.mac, 6);
    eth->ethertype = htons(ethertype);
    memcpy(g_tx_frame + sizeof(eth_hdr_t), payload, plen);
    uint16_t total = (uint16_t)(sizeof(eth_hdr_t) + plen);
    if (total < 60) {
        memset(g_tx_frame + total, 0, (size_t)(60 - total));
        total = 60;
    }
    if (!net_sec_inspect_tx(g_tx_frame, total)) {
        return -10; // Bloqueado pelo firewall migFW
    }
    return e1000_send_packet(g_tx_frame, total);
}

static int send_arp_packet(uint16_t oper, const uint8_t dst_eth[6], const uint8_t tha[6], uint32_t tpa) {
    arp_pkt_t arp;
    arp.htype = htons(1);
    arp.ptype = htons(ETH_TYPE_IPV4);
    arp.hlen  = 6;
    arp.plen  = 4;
    arp.oper  = htons(oper);
    memcpy(arp.sha, g_net.mac, 6);
    arp.spa   = g_net.ip;
    memcpy(arp.tha, tha, 6);
    arp.tpa   = tpa;
    return send_eth_frame(dst_eth, ETH_TYPE_ARP, &arp, sizeof(arp_pkt_t));
}

static int send_ipv4_packet(const uint8_t dst_mac[6], uint8_t proto, uint32_t src_ip, uint32_t dst_ip,
                            const void* payload, uint16_t plen) {
    if (plen > 1480) return -1;
    uint8_t ip_buf[1500];
    ipv4_hdr_t* ip = (ipv4_hdr_t*)ip_buf;
    ip->ver_ihl    = 0x45;
    ip->tos        = 0;
    ip->total_len  = htons((uint16_t)(sizeof(ipv4_hdr_t) + plen));
    ip->id         = htons(privacy_next_ip_id());
    ip->flags_frag = htons(0x4000); // Don't Fragment
    ip->ttl        = 64;
    ip->protocol   = proto;
    ip->checksum   = 0;
    ip->src_ip     = src_ip;
    ip->dst_ip     = dst_ip;
    ip->checksum   = net_checksum(ip, sizeof(ipv4_hdr_t));
    memcpy(ip_buf + sizeof(ipv4_hdr_t), payload, plen);
    return send_eth_frame(dst_mac, ETH_TYPE_IPV4, ip_buf, (uint16_t)(sizeof(ipv4_hdr_t) + plen));
}

static int send_udp_packet(const uint8_t dst_mac[6], uint32_t src_ip, uint32_t dst_ip,
                           uint16_t src_port, uint16_t dst_port, const void* data, uint16_t dlen) {
    if (dlen > 1472) return -1;
    uint8_t udp_buf[1480];
    udp_hdr_t* udp = (udp_hdr_t*)udp_buf;
    udp->src_port = htons(src_port);
    udp->dst_port = htons(dst_port);
    udp->length   = htons((uint16_t)(sizeof(udp_hdr_t) + dlen));
    udp->checksum = 0; // Opcional em IPv4 UDP (RFC 768)
    memcpy(udp_buf + sizeof(udp_hdr_t), data, dlen);
    return send_ipv4_packet(dst_mac, IP_PROTO_UDP, src_ip, dst_ip, udp_buf, (uint16_t)(sizeof(udp_hdr_t) + dlen));
}

static uint32_t route_next_hop(uint32_t target_ip) {
    if (g_net.netmask != 0 && ((target_ip & g_net.netmask) == (g_net.ip & g_net.netmask))) {
        return target_ip;
    }
    return g_net.gateway ? g_net.gateway : target_ip;
}

int net_send_ipv4_auto(uint8_t proto, uint32_t dst_ip, const void* payload, uint16_t plen) {
    if (!g_net.connected || dst_ip == 0) return -1;
    uint32_t nh = route_next_hop(dst_ip);
    uint8_t dst_mac[6];
    if (nh == g_net.gateway && g_net.gateway_mac_valid) {
        memcpy(dst_mac, g_net.gateway_mac, 6);
    } else if (net_arp_resolve(nh, dst_mac, 1000) != 0) {
        return -2;
    }
    return send_ipv4_packet(dst_mac, proto, g_net.ip, dst_ip, payload, plen);
}

// ============================================================
// Processamento de Pacotes Recebidos (ARP, ICMP, DHCP, DNS)
// ============================================================

static void handle_dhcp_reply(const uint8_t* data, uint16_t len) {
    if (!g_dhcp_waiting || len < 244) return;
    const dhcp_pkt_t* d = (const dhcp_pkt_t*)data;
    if (d->op != 2) return; // BOOTREPLY
    if (ntohl(d->xid) != g_dhcp_expect_xid) return;
    if (ntohl(d->magic) != DHCP_MAGIC_COOKIE) return;

    uint8_t msg_type = 0;
    uint32_t srv_id = d->siaddr;
    uint32_t mask = NET_IP(255, 255, 255, 0);
    uint32_t gw = 0;
    uint32_t dns = 0;
    uint32_t lease = 86400;

    size_t opt_max = (size_t)len - 240;
    if (opt_max > sizeof(d->options)) opt_max = sizeof(d->options);

    size_t i = 0;
    while (i < opt_max) {
        uint8_t opt = d->options[i++];
        if (opt == 0) continue;
        if (opt == 255) break;
        if (i >= opt_max) break;
        uint8_t olen = d->options[i++];
        if (i + olen > opt_max) break;

        if (opt == 53 && olen >= 1) {
            msg_type = d->options[i];
        } else if (opt == 1 && olen >= 4) {
            memcpy(&mask, &d->options[i], 4);
        } else if (opt == 3 && olen >= 4) {
            memcpy(&gw, &d->options[i], 4);
        } else if (opt == 6 && olen >= 4) {
            memcpy(&dns, &d->options[i], 4);
        } else if (opt == 54 && olen >= 4) {
            memcpy(&srv_id, &d->options[i], 4);
        } else if (opt == 51 && olen >= 4) {
            uint32_t raw_l = 0;
            memcpy(&raw_l, &d->options[i], 4);
            lease = ntohl(raw_l);
        }
        i += olen;
    }

    if (msg_type == DHCP_MSG_OFFER || msg_type == DHCP_MSG_ACK) {
        g_dhcp_rx_type   = msg_type;
        g_dhcp_rx_yiaddr = d->yiaddr;
        g_dhcp_rx_server = srv_id ? srv_id : gw;
        g_dhcp_rx_mask   = mask;
        g_dhcp_rx_gw     = gw ? gw : srv_id;
        g_dhcp_rx_dns    = dns ? dns : g_dhcp_rx_gw;
        g_dhcp_rx_lease  = lease;
    }
}

static size_t dns_skip_name(const uint8_t* pkt, size_t len, size_t off) {
    int safety = 0;
    while (off < len && safety++ < 64) {
        uint8_t c = pkt[off];
        if (c == 0) return off + 1;
        if ((c & 0xC0) == 0xC0) return off + 2; // Ponteiro de compressao DNS
        off += 1 + c;
    }
    return len;
}

static void handle_dns_reply(const uint8_t* data, uint16_t len) {
    if (!g_dns_waiting || len < 12) return;
    uint16_t id = (uint16_t)((data[0] << 8) | data[1]);
    if (id != g_dns_expect_id) return;

    uint16_t flags   = (uint16_t)((data[2] << 8) | data[3]);
    uint16_t qdcount = (uint16_t)((data[4] << 8) | data[5]);
    uint16_t ancount = (uint16_t)((data[6] << 8) | data[7]);
    if (!(flags & 0x8000) || ancount == 0) return;

    size_t off = 12;
    for (uint16_t q = 0; q < qdcount && off < len; q++) {
        off = dns_skip_name(data, len, off);
        off += 4; // QTYPE + QCLASS
    }

    for (uint16_t a = 0; a < ancount && off + 10 <= len; a++) {
        off = dns_skip_name(data, len, off);
        if (off + 10 > len) break;
        uint16_t rtype  = (uint16_t)((data[off] << 8) | data[off + 1]);
        uint16_t rclass = (uint16_t)((data[off + 2] << 8) | data[off + 3]);
        uint16_t rdlen  = (uint16_t)((data[off + 8] << 8) | data[off + 9]);
        off += 10;
        if (off + rdlen > len) break;
        if (rtype == 1 && rclass == 1 && rdlen == 4) {
            memcpy(&g_dns_result_ip, &data[off], 4);
            g_dns_got_reply = 1;
            return;
        }
        off += rdlen;
    }
}

static void handle_rx_frame(const uint8_t* frame, uint16_t len) {
    if (len < sizeof(eth_hdr_t)) return;
    if (!net_sec_inspect_rx(frame, len)) {
        return; // Bloqueado pelo migFW / Anti-ARP Spoof / Stealth
    }
    const eth_hdr_t* eth = (const eth_hdr_t*)frame;
    uint16_t etype = ntohs(eth->ethertype);
    const uint8_t* payload = frame + sizeof(eth_hdr_t);
    uint16_t plen = (uint16_t)(len - sizeof(eth_hdr_t));

    if (etype == ETH_TYPE_ARP && plen >= sizeof(arp_pkt_t)) {
        const arp_pkt_t* arp = (const arp_pkt_t*)payload;
        if (ntohs(arp->htype) != 1 || ntohs(arp->ptype) != ETH_TYPE_IPV4) return;
        arp_cache_put(arp->spa, arp->sha);

        if (ntohs(arp->oper) == ARP_OP_REQUEST && g_net.connected && arp->tpa == g_net.ip) {
            send_arp_packet(ARP_OP_REPLY, arp->sha, arp->sha, arp->spa);
        }
        return;
    }

    if (etype == ETH_TYPE_IPV4 && plen >= sizeof(ipv4_hdr_t)) {
        const ipv4_hdr_t* ip = (const ipv4_hdr_t*)payload;
        if ((ip->ver_ihl >> 4) != 4) return;
        uint16_t ihl = (uint16_t)((ip->ver_ihl & 0x0F) * 4);
        if (ihl < 20 || plen < ihl) return;

        // Aprende MAC do remetente na rede local
        if (ip->src_ip != 0 && ip->src_ip != 0xFFFFFFFFU) {
            arp_cache_put(ip->src_ip, eth->src);
        }

        const uint8_t* ip_payload = payload + ihl;
        uint16_t total_len = ntohs(ip->total_len);
        if (total_len > plen) total_len = plen;
        if (total_len < ihl) return;
        uint16_t ip_plen = (uint16_t)(total_len - ihl);

        if (ip->protocol == IP_PROTO_ICMP && ip_plen >= sizeof(icmp_hdr_t)) {
            const icmp_hdr_t* icmp = (const icmp_hdr_t*)ip_payload;
            if (icmp->type == ICMP_ECHO_REPLY && g_ping_waiting) {
                if (ntohs(icmp->id) == g_ping_expect_id &&
                    ntohs(icmp->seq) == g_ping_expect_seq &&
                    ip->src_ip == g_ping_expect_ip) {
                    g_ping_reply_ttl = ip->ttl;
                    g_ping_got_reply = 1;
                }
            } else if (icmp->type == ICMP_ECHO_REQUEST && g_net.connected && ip->dst_ip == g_net.ip) {
                // Responde pings recebidos automaticamente!
                uint8_t reply[1480];
                if (ip_plen <= sizeof(reply)) {
                    memcpy(reply, ip_payload, ip_plen);
                    icmp_hdr_t* ricmp = (icmp_hdr_t*)reply;
                    ricmp->type = ICMP_ECHO_REPLY;
                    ricmp->code = 0;
                    ricmp->checksum = 0;
                    ricmp->checksum = net_checksum(reply, ip_plen);
                    send_ipv4_packet(eth->src, IP_PROTO_ICMP, g_net.ip, ip->src_ip, reply, ip_plen);
                }
            }
        } else if (ip->protocol == IP_PROTO_UDP && ip_plen >= sizeof(udp_hdr_t)) {
            const udp_hdr_t* udp = (const udp_hdr_t*)ip_payload;
            uint16_t sport = ntohs(udp->src_port);
            uint16_t dport = ntohs(udp->dst_port);
            uint16_t ulen  = ntohs(udp->length);
            if (ulen < sizeof(udp_hdr_t) || ulen > ip_plen) return;
            const uint8_t* udata = ip_payload + sizeof(udp_hdr_t);
            uint16_t udlen = (uint16_t)(ulen - sizeof(udp_hdr_t));

            if (dport == DHCP_PORT_CLIENT) {
                handle_dhcp_reply(udata, udlen);
            } else if (sport == DNS_PORT) {
                handle_dns_reply(udata, udlen);
            }
        } else if (ip->protocol == IP_PROTO_TCP && ip_plen >= 20) {
            tcp_handle_rx(ip->src_ip, ip->dst_ip, ip_payload, ip_plen);
        }
    }
}

void net_poll(void) {
    if (!e1000_is_ready()) return;

    g_net.link_up     = e1000_link_up();
    g_net.speed_mbps  = e1000_get_speed_mbps();
    g_net.full_duplex = e1000_is_full_duplex();

    for (int i = 0; i < E1000_NUM_RX_DESC; i++) {
        int len = e1000_poll_packet(g_rx_frame, sizeof(g_rx_frame));
        if (len <= 0) break;
        handle_rx_frame(g_rx_frame, (uint16_t)len);
    }
}

// ============================================================
// API Publica: Init, ARP, DHCP, Ping, DNS
// ============================================================

int net_arp_resolve(uint32_t target_ip, uint8_t out_mac[6], uint32_t timeout_ms) {
    if (!e1000_is_ready() || target_ip == 0) return -1;
    if (arp_cache_get(target_ip, out_mac)) return 0;

    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    static const uint8_t zmac[6]  = {0, 0, 0, 0, 0, 0};

    unsigned int start = timer_get_ticks();
    unsigned int max_ticks = timeout_ms / 10;
    if (max_ticks < 20) max_ticks = 20;

    send_arp_packet(ARP_OP_REQUEST, bcast, zmac, target_ip);
    int retried = 0;

    while ((timer_get_ticks() - start) < max_ticks) {
        net_poll();
        if (arp_cache_get(target_ip, out_mac)) {
            return 0;
        }
        if (!retried && (timer_get_ticks() - start) >= (max_ticks / 2)) {
            send_arp_packet(ARP_OP_REQUEST, bcast, zmac, target_ip);
            retried = 1;
        }
        __asm__ volatile ("hlt");
    }
    return -1;
}

static int send_dhcp_message(uint8_t msg_type, uint32_t xid, uint32_t req_ip, uint32_t server_id) {
    e1000_get_mac(g_net.mac);
    dhcp_pkt_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    pkt.op    = 1; // BOOTREQUEST
    pkt.htype = 1; // Ethernet
    pkt.hlen  = 6;
    pkt.xid   = htonl(xid);
    pkt.flags = htons(0x8000); // Broadcast flag
    memcpy(pkt.chaddr, g_net.mac, 6);
    pkt.magic = htonl(DHCP_MAGIC_COOKIE);

    size_t o = 0;
    // Option 53: DHCP Message Type
    pkt.options[o++] = 53; pkt.options[o++] = 1; pkt.options[o++] = msg_type;

    if (msg_type == DHCP_MSG_REQUEST && req_ip != 0) {
        pkt.options[o++] = 50; pkt.options[o++] = 4;
        memcpy(&pkt.options[o], &req_ip, 4); o += 4;
        if (server_id != 0) {
            pkt.options[o++] = 54; pkt.options[o++] = 4;
            memcpy(&pkt.options[o], &server_id, 4); o += 4;
        }
    }

    // Option 55: Parameter Request List (Subnet Mask, Router, DNS, Domain)
    pkt.options[o++] = 55; pkt.options[o++] = 4;
    pkt.options[o++] = 1;  // Subnet Mask
    pkt.options[o++] = 3;  // Router / Gateway
    pkt.options[o++] = 6;  // DNS Server
    pkt.options[o++] = 51; // Lease Time

    // Option 12: Hostname (omitido automaticamente se migShield Hostname Cloaking estiver ativo!)
    if (!privacy_get_state()->cloak_hostname) {
        const char* hn = "migOS";
        pkt.options[o++] = 12; pkt.options[o++] = 5;
        memcpy(&pkt.options[o], hn, 5); o += 5;
    }

    pkt.options[o++] = 255; // End Option

    static const uint8_t bcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    uint16_t send_len = (uint16_t)(240 + o);
    if (send_len < 300) send_len = 300; // Minimo BOOTP/DHCP padrao (300 bytes)
    return send_udp_packet(bcast, 0, 0xFFFFFFFFU, DHCP_PORT_CLIENT, DHCP_PORT_SERVER, &pkt, send_len);
}

int net_dhcp_connect(int verbose) {
    if (!e1000_is_ready()) {
        g_net.connected = 0;
        g_net.status_text = "Sem driver de rede";
        return -1;
    }

    g_net.link_up = e1000_link_up();
    if (!g_net.link_up) {
        g_net.connected = 0;
        g_net.status_text = "Cabo desconectado (NO-CARRIER)";
        return -2;
    }

    char ipbuf[24];
    uint32_t xid = 0x4D494700U ^ (timer_get_ticks() * 2654435761U);

    // 1. DHCP DISCOVER -> espera OFFER
    g_dhcp_waiting    = 1;
    g_dhcp_expect_xid = xid;
    g_dhcp_rx_type    = 0;

    if (verbose) {
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("[DHCP] eth0: enviando DHCPDISCOVER (broadcast 255.255.255.255:67)...\n");
    }

    int got_offer = 0;
    for (int attempt = 0; attempt < 2 && !got_offer; attempt++) {
        send_dhcp_message(DHCP_MSG_DISCOVER, xid, 0, 0);
        unsigned int start = timer_get_ticks();
        while ((timer_get_ticks() - start) < 150) { // 1.5s por tentativa
            net_poll();
            if (g_dhcp_rx_type == DHCP_MSG_OFFER) {
                got_offer = 1;
                break;
            }
            __asm__ volatile ("hlt");
        }
    }

    if (!got_offer) {
        g_dhcp_waiting = 0;
        g_net.connected = 0;
        g_net.status_text = "Timeout DHCP (sem servidor)";
        if (verbose) {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[DHCP] Timeout aguardando DHCPOFFER.\n");
        }
        return -3;
    }

    uint32_t offered_ip = g_dhcp_rx_yiaddr;
    uint32_t server_id  = g_dhcp_rx_server;

    if (verbose) {
        net_format_ip(offered_ip, ipbuf, sizeof(ipbuf));
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("[DHCP] DHCPOFFER recebido: IP "); vga_puts(ipbuf);
        net_format_ip(server_id, ipbuf, sizeof(ipbuf));
        vga_puts(" (servidor "); vga_puts(ipbuf); vga_puts(")\n");
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("[DHCP] Enviando DHCPREQUEST...\n");
    }

    // 2. DHCP REQUEST -> espera ACK
    g_dhcp_rx_type = 0;
    int got_ack = 0;
    for (int attempt = 0; attempt < 2 && !got_ack; attempt++) {
        send_dhcp_message(DHCP_MSG_REQUEST, xid, offered_ip, server_id);
        unsigned int start = timer_get_ticks();
        while ((timer_get_ticks() - start) < 150) {
            net_poll();
            if (g_dhcp_rx_type == DHCP_MSG_ACK) {
                got_ack = 1;
                break;
            }
            __asm__ volatile ("hlt");
        }
    }

    g_dhcp_waiting = 0;
    if (!got_ack) {
        g_net.connected = 0;
        g_net.status_text = "Falha no DHCPACK";
        if (verbose) {
            vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
            vga_puts("[DHCP] Timeout aguardando DHCPACK.\n");
        }
        return -4;
    }

    g_net.ip            = g_dhcp_rx_yiaddr;
    g_net.netmask       = g_dhcp_rx_mask;
    g_net.gateway       = g_dhcp_rx_gw;
    g_net.dns           = g_dhcp_rx_dns;
    g_net.dhcp_server   = g_dhcp_rx_server;
    g_net.lease_seconds = g_dhcp_rx_lease;
    g_net.connected     = 1;
    g_net.dhcp_active   = 1;
    g_net.status_text   = "CONECTADO (DHCP)";

    // Resolve MAC do Gateway via ARP
    if (g_net.gateway != 0 && net_arp_resolve(g_net.gateway, g_net.gateway_mac, 800) == 0) {
        g_net.gateway_mac_valid = 1;
    }

    net_format_ip(g_net.ip, ipbuf, sizeof(ipbuf));
    klog("NET", "eth0 conectado via DHCP");
    if (verbose) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("[DHCP] DHCPACK confirmado! Interface eth0 CONECTADA: ");
        vga_puts(ipbuf);
        vga_putc('\n');
    }
    return 0;
}

void net_disconnect(void) {
    g_net.connected   = 0;
    g_net.dhcp_active = 0;
    g_net.ip          = 0;
    g_net.netmask     = 0;
    g_net.gateway     = 0;
    g_net.dns         = 0;
    g_net.gateway_mac_valid = 0;
    g_net.status_text = "DESCONECTADO";
    klog("NET", "eth0 desconectado pelo usuario");
}

int net_set_static_ip(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns) {
    if (!e1000_is_ready()) return -1;
    g_net.ip          = ip;
    g_net.netmask     = mask;
    g_net.gateway     = gw;
    g_net.dns         = dns;
    g_net.dhcp_active = 0;
    g_net.connected   = 1;
    g_net.status_text = "CONECTADO (Estatico)";
    if (gw != 0 && net_arp_resolve(gw, g_net.gateway_mac, 800) == 0) {
        g_net.gateway_mac_valid = 1;
    }
    return 0;
}

int net_ping(uint32_t target_ip, uint16_t seq, uint32_t timeout_ms, uint32_t* out_rtt_ms, uint8_t* out_ttl) {
    if (!g_net.connected || !e1000_is_ready()) return -1;

    uint32_t nh = route_next_hop(target_ip);
    uint8_t dst_mac[6];
    if (net_arp_resolve(nh, dst_mac, 1000) != 0) {
        return -2; // Falha ARP
    }

    uint8_t pkt[sizeof(icmp_hdr_t) + 32];
    icmp_hdr_t* icmp = (icmp_hdr_t*)pkt;
    icmp->type     = ICMP_ECHO_REQUEST;
    icmp->code     = 0;
    icmp->checksum = 0;
    icmp->id       = htons(0x4D47); // "MG"
    icmp->seq      = htons(seq);
    memcpy(pkt + sizeof(icmp_hdr_t), "migOS-ICMP-Echo-v0.6-Ethernet!!", 32);
    icmp->checksum = net_checksum(pkt, sizeof(pkt));

    g_ping_waiting    = 1;
    g_ping_got_reply  = 0;
    g_ping_expect_id  = 0x4D47;
    g_ping_expect_seq = seq;
    g_ping_expect_ip  = target_ip;
    g_ping_reply_ttl  = 0;

    unsigned int start = timer_get_ticks();
    if (send_ipv4_packet(dst_mac, IP_PROTO_ICMP, g_net.ip, target_ip, pkt, sizeof(pkt)) != 0) {
        g_ping_waiting = 0;
        return -3;
    }

    unsigned int max_ticks = timeout_ms / 10;
    if (max_ticks < 20) max_ticks = 20;

    while ((timer_get_ticks() - start) < max_ticks) {
        net_poll();
        if (g_ping_got_reply) {
            unsigned int dt = timer_get_ticks() - start;
            if (out_rtt_ms) *out_rtt_ms = dt * 10;
            if (out_ttl)    *out_ttl    = g_ping_reply_ttl;
            g_ping_waiting = 0;
            return 0;
        }
        __asm__ volatile ("hlt");
    }

    g_ping_waiting = 0;
    return -4; // Timeout
}

int net_dns_resolve(const char* hostname, uint32_t* out_ip, uint32_t timeout_ms) {
    uint32_t active_dns = privacy_get_state()->custom_dns_ip ? privacy_get_state()->custom_dns_ip : g_net.dns;
    if (!hostname || !out_ip || !g_net.connected || active_dns == 0) return -1;

    // Se ja for um endereco IP numerico, retorna direto
    if (net_parse_ip(hostname, out_ip)) return 0;

    uint32_t nh = route_next_hop(active_dns);
    uint8_t dst_mac[6];
    if (net_arp_resolve(nh, dst_mac, 1000) != 0) return -2;

    uint8_t qbuf[256];
    memset(qbuf, 0, sizeof(qbuf));

    uint16_t txid = (uint16_t)(0x3100U ^ (timer_get_ticks() & 0xFFFFU));
    qbuf[0] = (uint8_t)(txid >> 8);
    qbuf[1] = (uint8_t)(txid & 0xFF);
    qbuf[2] = 0x01; // Standard query + Recursion Desired (RD=1)
    qbuf[3] = 0x00;
    qbuf[4] = 0x00; qbuf[5] = 0x01; // QDCOUNT = 1

    // Codifica hostname em labels DNS (ex: "google.com" -> 6google3com0)
    size_t pos = 12;
    const char* p = hostname;
    while (*p && pos < 230) {
        size_t len_pos = pos++;
        uint8_t lcount = 0;
        while (*p && *p != '.' && pos < 235) {
            qbuf[pos++] = (uint8_t)*p++;
            lcount++;
        }
        qbuf[len_pos] = lcount;
        if (*p == '.') p++;
    }
    qbuf[pos++] = 0; // Fim do nome
    qbuf[pos++] = 0; qbuf[pos++] = 1; // QTYPE = A (IPv4)
    qbuf[pos++] = 0; qbuf[pos++] = 1; // QCLASS = IN

    g_dns_waiting   = 1;
    g_dns_got_reply = 0;
    g_dns_expect_id = txid;
    g_dns_result_ip = 0;

    uint16_t sport = (uint16_t)(53000U + (txid & 0xFFU));
    if (send_udp_packet(dst_mac, g_net.ip, active_dns, sport, DNS_PORT, qbuf, (uint16_t)pos) != 0) {
        g_dns_waiting = 0;
        return -3;
    }

    unsigned int start = timer_get_ticks();
    unsigned int max_ticks = timeout_ms / 10;
    if (max_ticks < 50) max_ticks = 50;

    while ((timer_get_ticks() - start) < max_ticks) {
        net_poll();
        if (g_dns_got_reply && g_dns_result_ip != 0) {
            *out_ip = g_dns_result_ip;
            g_dns_waiting = 0;
            return 0;
        }
        __asm__ volatile ("hlt");
    }

    g_dns_waiting = 0;
    return -4;
}

int net_init(void) {
    memset(&g_net, 0, sizeof(g_net));
    memset(g_arp_cache, 0, sizeof(g_arp_cache));
    net_sec_init();
    g_net.iface_name  = "eth0";
    g_net.status_text = "Nao detectada";

    int ok = e1000_init();
    const e1000_info_t* ni = e1000_get_info();

    g_net.nic_detected = ni->detected;
    g_net.driver_ready = ok;

    if (!ni->detected) {
        return 0;
    }

    if (!ok) {
        g_net.status_text = "NIC detectada (sem driver e1000)";
        return 0;
    }

    e1000_get_mac(g_net.mac);
    g_net.link_up     = e1000_link_up();
    g_net.speed_mbps  = e1000_get_speed_mbps();
    g_net.full_duplex = e1000_is_full_duplex();
    g_net.status_text = g_net.link_up ? "Link UP (aguardando DHCP)" : "Sem cabo (NO-CARRIER)";

    // Conecta automaticamente via DHCP no boot (igual Linux NetworkManager / dhclient)
    tcp_init();
    if (g_net.link_up) {
        net_dhcp_connect(0);
    }

    return 1;
}

const net_state_t* net_get_state(void) {
    if (e1000_is_ready()) {
        e1000_get_mac(g_net.mac);
        g_net.link_up     = e1000_link_up();
        g_net.speed_mbps  = e1000_get_speed_mbps();
        g_net.full_duplex = e1000_is_full_duplex();
    }
    return &g_net;
}

void net_print_ifconfig(void) {
    net_poll();
    const e1000_info_t* ni = e1000_get_info();
    const net_state_t*  ns = net_get_state();
    char buf[32];

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================== INTERFACE DE REDE (IFCONFIG) ==================\n");

    if (!ni->detected) {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts(" Nenhuma placa de rede PCI (Class 0x02) detectada.\n");
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("==================================================================\n");
        return;
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Interface:   ");
    vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
    vga_puts("eth0");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts("  <");
    if (ns->connected) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("UP,BROADCAST,RUNNING,MULTICAST");
    } else if (ns->link_up) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("UP,BROADCAST,NO-IP");
    } else {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("DOWN,NO-CARRIER");
    }
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(">  mtu 1500\n");

    vga_puts(" Status:      ");
    vga_set_color(ns->connected ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
    vga_puts(ns->status_text ? ns->status_text : "N/A");
    vga_putc('\n');

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Hardware:    ");
    vga_set_color(VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
    vga_puts(ni->model_name ? ni->model_name : "N/A");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" (PCI 0x");
    itoa(ni->vendor_id, buf, 16); vga_puts(buf);
    vga_puts(":0x");
    itoa(ni->device_id, buf, 16); vga_puts(buf);
    vga_puts(")\n");

    vga_puts(" Driver:      ");
    vga_puts(ni->driver_name ? ni->driver_name : "N/A");
    vga_puts(" | Link: ");
    if (ns->link_up) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        itoa((int)ns->speed_mbps, buf, 10); vga_puts(buf);
        vga_puts(" Mbps ");
        vga_puts(ns->full_duplex ? "Full-Duplex\n" : "Half-Duplex\n");
    } else {
        vga_set_color(VGA_COLOR_LIGHT_RED, VGA_COLOR_BLACK);
        vga_puts("DOWN\n");
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" ether (MAC): ");
    net_format_mac(ns->mac, buf, sizeof(buf));
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts(buf);
    vga_putc('\n');

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" inet (IPv4): ");
    net_format_ip(ns->ip, buf, sizeof(buf));
    vga_set_color(ns->connected ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
    vga_puts(buf);
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts("   netmask ");
    net_format_ip(ns->netmask, buf, sizeof(buf));
    vga_puts(buf);
    vga_putc('\n');

    vga_puts(" gateway:     ");
    net_format_ip(ns->gateway, buf, sizeof(buf));
    vga_puts(buf);
    vga_puts("   dns ");
    net_format_ip(ns->dns, buf, sizeof(buf));
    vga_puts(buf);
    vga_putc('\n');

    vga_puts(" RX packets:  ");
    itoa((int)ni->rx_packets, buf, 10); vga_puts(buf);
    vga_puts("  bytes ");
    itoa((int)ni->rx_bytes, buf, 10); vga_puts(buf);
    vga_puts(" | TX packets: ");
    itoa((int)ni->tx_packets, buf, 10); vga_puts(buf);
    vga_puts("  bytes ");
    itoa((int)ni->tx_bytes, buf, 10); vga_puts(buf);
    vga_putc('\n');

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("==================================================================\n");
}

void net_print_arp(void) {
    char ipbuf[24], macbuf[24];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================ TABELA ARP (VIZINHOS NA REDE) ================\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" ENDERECO IP        ENDERECO MAC         INTERFACE\n");
    vga_puts("---------------------------------------------------------------\n");
    int count = 0;
    for (int i = 0; i < NET_ARP_CACHE_SIZE; i++) {
        if (!g_arp_cache[i].valid) continue;
        net_format_ip(g_arp_cache[i].ip, ipbuf, sizeof(ipbuf));
        net_format_mac(g_arp_cache[i].mac, macbuf, sizeof(macbuf));
        vga_putc(' ');
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts(ipbuf);
        for (size_t k = strlen(ipbuf); k < 19; k++) vga_putc(' ');
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(macbuf);
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts("    eth0\n");
        count++;
    }
    if (count == 0) {
        vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
        vga_puts(" (nenhuma entrada ARP em cache ainda)\n");
    }
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("===============================================================\n");
}
