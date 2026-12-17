#ifndef NET_NET_SEC_H
#define NET_NET_SEC_H

#include <libc/stdint.h>
#include <libc/stddef.h>

// ============================================================
// 1. Firewall Bare-Metal (migFW - estilo iptables / ufw)
// ============================================================
#define FW_MODE_OFF       0
#define FW_MODE_BALANCED  1
#define FW_MODE_STRICT    2

#define FW_ACTION_ALLOW   0
#define FW_ACTION_DROP    1

#define FW_DIR_IN         0
#define FW_DIR_OUT        1
#define FW_DIR_BOTH       2

#define FW_PROTO_ANY      0
#define FW_PROTO_ARP      1
#define FW_PROTO_ICMP     2
#define FW_PROTO_UDP      3
#define FW_PROTO_TCP      4

#define FW_MAX_RULES      16
#define FW_MAX_LOGS       16

typedef struct {
    int      active;
    uint8_t  action;   // FW_ACTION_ALLOW / FW_ACTION_DROP
    uint8_t  dir;      // FW_DIR_IN / FW_DIR_OUT / FW_DIR_BOTH
    uint8_t  proto;    // FW_PROTO_*
    uint32_t ip;       // 0 = ANY
    uint16_t port;     // 0 = ANY
    uint32_t hits;
} fw_rule_t;

typedef struct {
    uint32_t tick;
    uint8_t  dir;
    char     proto[8];
    uint32_t src_ip;
    uint32_t dst_ip;
    char     reason[36];
} fw_log_entry_t;

typedef struct {
    int      mode;              // FW_MODE_*
    int      anti_arp_spoof;    // 1 = trava MAC do gateway contra ARP spoofing
    uint32_t total_allowed;
    uint32_t total_dropped;
    uint32_t arp_spoof_drops;
    int      rule_count;
} fw_stats_t;

// ============================================================
// 2. Privacidade & Mascaramento de Rede (migShield)
// ============================================================
#define DNS_PRESET_AUTO       0
#define DNS_PRESET_CLOUDFLARE 1  // 1.1.1.1
#define DNS_PRESET_QUAD9      2  // 9.9.9.9

typedef struct {
    int      stealth_mode;      // 1 = oculta respostas ICMP Echo + randomiza IP ID
    int      cloak_hostname;    // 1 = nao anuncia hostname (Option 12) no DHCP
    int      mac_randomized;    // 1 = MAC atual e mascarado via software
    int      dns_preset;        // DNS_PRESET_*
    uint32_t custom_dns_ip;     // IP DNS ativo quando dns_preset != AUTO
} privacy_state_t;

// ============================================================
// 3. Analisador de Pacotes estilo Wireshark (migShark)
// ============================================================
#define SHARK_MAX_PACKETS   64
#define SHARK_RAW_BYTES     96

#define SHARK_FILTER_ALL    0
#define SHARK_FILTER_ARP    1
#define SHARK_FILTER_ICMP   2
#define SHARK_FILTER_UDP    3
#define SHARK_FILTER_DHCP   4
#define SHARK_FILTER_DNS    5
#define SHARK_FILTER_DROP   6
#define SHARK_FILTER_TCP    7
#define SHARK_FILTER_HTTP   8

typedef struct {
    uint32_t id;
    uint32_t tick;
    uint16_t length;
    uint16_t cap_len;
    uint8_t  is_tx;             // 0 = RX, 1 = TX
    uint8_t  dropped;           // 1 = bloqueado pelo migFW
    uint16_t ethertype;
    uint8_t  ip_proto;
    uint8_t  ip_ttl;
    uint16_t ip_id;
    uint16_t src_port;
    uint16_t dst_port;
    uint8_t  src_mac[6];
    uint8_t  dst_mac[6];
    uint32_t src_ip;
    uint32_t dst_ip;
    uint8_t  proto_tag;         // SHARK_FILTER_ARP / ICMP / UDP / DHCP / DNS
    char     proto_name[8];     // "ARP", "ICMP", "DHCP", "DNS", "UDP", "TCP", "ETH"
    char     summary[60];
    uint8_t  raw[SHARK_RAW_BYTES];
} shark_packet_t;

// Inicializacao
void net_sec_init(void);

// Hooks chamados pelo net.c em CADA quadro RX/TX (retorna 1 = ALLOW, 0 = DROP)
int  net_sec_inspect_rx(const uint8_t* frame, uint16_t len);
int  net_sec_inspect_tx(const uint8_t* frame, uint16_t len);

// API do Firewall (migFW)
void                  fw_set_mode(int mode);
int                   fw_get_mode(void);
const char*           fw_get_mode_name(int mode);
void                  fw_set_anti_arp(int enabled);
int                   fw_add_rule(uint8_t action, uint8_t dir, uint8_t proto, uint32_t ip, uint16_t port);
void                  fw_clear_rules(void);
int                   fw_get_rule_count(void);
const fw_rule_t*      fw_get_rule(int index);
const fw_stats_t*     fw_get_stats(void);
int                   fw_get_log_count(void);
const fw_log_entry_t* fw_get_log(int index);
void                  fw_print_status(void);
void                  fw_print_logs(void);

// API de Privacidade (migShield)
const privacy_state_t* privacy_get_state(void);
void                   privacy_set_stealth(int enabled);
void                   privacy_set_cloak_hostname(int enabled);
void                   privacy_set_dns_preset(int preset);
int                    privacy_randomize_mac(int reconnect_dhcp);
int                    privacy_restore_mac(int reconnect_dhcp);
int                    privacy_panic_mask(void);
uint16_t               privacy_next_ip_id(void);
void                   privacy_print_status(void);

// API do Analisador de Pacotes (migShark / Wireshark-like)
void                  shark_set_paused(int paused);
int                   shark_is_paused(void);
void                  shark_clear(void);
int                   shark_get_count(void);
const shark_packet_t* shark_get_packet(int index);
int                   shark_matches_filter(const shark_packet_t* pkt, int filter);
void                  shark_format_tree(const shark_packet_t* pkt, char lines[][76], int max_lines, int* out_count);
void                  shark_format_hex_line(const shark_packet_t* pkt, int offset, char* out, size_t out_sz);
void                  shark_print_list(int filter);
void                  shark_print_detail(uint32_t packet_id);

#endif // NET_NET_SEC_H
