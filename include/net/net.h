#ifndef NET_NET_H
#define NET_NET_H

#include <libc/stdint.h>
#include <libc/stddef.h>

// Macro IPv4 em ordem de rede (little-endian x86: byte 0 = a, byte 1 = b, byte 2 = c, byte 3 = d)
#define NET_IP(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

#define NET_ARP_CACHE_SIZE 16

typedef struct {
    uint32_t ip;
    uint8_t  mac[6];
    int      valid;
} net_arp_entry_t;

typedef struct {
    int      nic_detected;
    int      driver_ready;
    int      link_up;
    int      connected;       // 1 se interface eth0 esta UP com IP atribuido
    int      dhcp_active;     // 1 se IP foi obtido via servidor DHCP real
    uint32_t speed_mbps;
    int      full_duplex;
    uint8_t  mac[6];
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
    uint32_t dns;
    uint32_t dhcp_server;
    uint32_t lease_seconds;
    uint8_t  gateway_mac[6];
    int      gateway_mac_valid;
    const char* iface_name;   // "eth0"
    const char* status_text;
} net_state_t;

// Inicializacao e loop de polling
int                net_init(void);
void               net_poll(void);
const net_state_t* net_get_state(void);

// Controle de conexao estilo Linux (ifup / dhclient / ifdown)
int  net_dhcp_connect(int verbose);
void net_disconnect(void);
int  net_set_static_ip(uint32_t ip, uint32_t mask, uint32_t gw, uint32_t dns);

// Protocolos ativos (ARP, ICMP Ping, DNS UDP/53, envio IPv4 generico para TCP)
int  net_arp_resolve(uint32_t target_ip, uint8_t out_mac[6], uint32_t timeout_ms);
int  net_send_ipv4_auto(uint8_t proto, uint32_t dst_ip, const void* payload, uint16_t plen);
int  net_ping(uint32_t target_ip, uint16_t seq, uint32_t timeout_ms, uint32_t* out_rtt_ms, uint8_t* out_ttl);
int  net_dns_resolve(const char* hostname, uint32_t* out_ip, uint32_t timeout_ms);

// Utilitarios de formatacao e diagnostico estilo Linux
void net_format_ip(uint32_t ip, char* out, size_t out_sz);
void net_format_mac(const uint8_t mac[6], char* out, size_t out_sz);
int  net_parse_ip(const char* str, uint32_t* out_ip);
void net_print_ifconfig(void);
void net_print_arp(void);

#endif // NET_NET_H
