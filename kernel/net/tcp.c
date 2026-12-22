#include <net/tcp.h>
#include <net/net.h>
#include <kernel/kheap.h>
#include <arch/i386/timer.h>
#include <drivers/serial.h>
#include <libc/string.h>

#define IP_PROTO_TCP 6

#define TCP_FLAG_FIN 0x01
#define TCP_FLAG_SYN 0x02
#define TCP_FLAG_RST 0x04
#define TCP_FLAG_PSH 0x08
#define TCP_FLAG_ACK 0x10

typedef enum {
    TCP_CLOSED = 0,
    TCP_SYN_SENT,
    TCP_ESTABLISHED,
    TCP_FIN_WAIT_1,
    TCP_FIN_WAIT_2,
    TCP_CLOSE_WAIT,
    TCP_LAST_ACK,
    TCP_TIME_WAIT
} tcp_state_t;

typedef struct {
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t seq;
    uint32_t ack;
    uint8_t  data_off;
    uint8_t  flags;
    uint16_t window;
    uint16_t checksum;
    uint16_t urgent;
} __attribute__((packed)) tcp_hdr_t;

#define TCP_OOO_SLOTS 48     // Uma janela de 64 KB em segmentos de 1380 bytes
#define TCP_OOO_MAX   1500

typedef struct {
    int      used;
    uint32_t seq;
    uint16_t len;
    uint8_t  fin;
    uint8_t  data[TCP_OOO_MAX];
} tcp_ooo_t;

typedef struct {
    int          in_use;
    tcp_state_t  state;
    uint32_t     remote_ip;
    uint16_t     remote_port;
    uint16_t     local_port;
    uint32_t     snd_nxt;
    uint32_t     snd_una;
    uint32_t     rcv_nxt;
    uint16_t     remote_wnd;
    uint16_t     local_wnd;      // Ultima janela anunciada ao servidor
    uint16_t     mss;
    int          peer_closed;
    int          rst_received;

    uint8_t*     rx_buf;
    uint32_t     rx_head;
    uint32_t     rx_tail;
    uint32_t     rx_count;

    tcp_ooo_t*   ooo;
} tcp_conn_t;

static tcp_conn_t g_conns[TCP_MAX_CONNS];
static uint16_t   g_next_ephemeral = 49152;
static void     (*g_idle_cb)(void) = NULL;
static uint32_t   g_idle_last_tick = 0;

static inline uint16_t bswap16(uint16_t v) {
    return (uint16_t)((v >> 8) | (v << 8));
}

static inline uint32_t bswap32(uint32_t v) {
    return ((v & 0x000000FFU) << 24) |
           ((v & 0x0000FF00U) << 8)  |
           ((v & 0x00FF0000U) >> 8)  |
           ((v & 0xFF000000U) >> 24);
}

static inline int32_t seq_diff(uint32_t a, uint32_t b) {
    return (int32_t)(a - b);
}

static void tcp_maybe_idle(void) {
    if (!g_idle_cb) return;
    uint32_t now = timer_get_ticks();
    if (now != g_idle_last_tick) {
        g_idle_last_tick = now;
        g_idle_cb();
    }
}

void tcp_set_idle_callback(void (*cb)(void)) {
    g_idle_cb = cb;
}

static uint16_t tcp_checksum(uint32_t src_ip, uint32_t dst_ip, const uint8_t* seg, uint16_t len) {
    uint32_t sum = 0;

    // Pseudo-cabecalho IPv4 (src_ip e dst_ip ja em network byte order)
    const uint8_t* s = (const uint8_t*)&src_ip;
    const uint8_t* d = (const uint8_t*)&dst_ip;
    sum += ((uint32_t)s[0] << 8) | s[1];
    sum += ((uint32_t)s[2] << 8) | s[3];
    sum += ((uint32_t)d[0] << 8) | d[1];
    sum += ((uint32_t)d[2] << 8) | d[3];
    sum += (uint32_t)IP_PROTO_TCP;
    sum += (uint32_t)len;

    const uint8_t* p = seg;
    uint16_t rem = len;
    while (rem > 1) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        rem -= 2;
    }
    if (rem == 1) {
        sum += ((uint32_t)p[0] << 8);
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return bswap16((uint16_t)(~sum));
}

static uint16_t tcp_rx_window(const tcp_conn_t* c) {
    if (!c->rx_buf) return 0;
    uint32_t free_sp = TCP_RX_BUFSZ - c->rx_count;
    if (free_sp > 65535U) free_sp = 65535U;
    return (uint16_t)free_sp;
}

static int tcp_send_segment(tcp_conn_t* c, uint8_t flags, uint32_t seq, uint32_t ack,
                            const void* payload, uint16_t plen, int with_mss_opt) {
    const net_state_t* ns = net_get_state();
    if (!ns || !ns->connected) return -1;

    uint16_t opt_len = with_mss_opt ? 4 : 0;
    uint16_t hdr_len = (uint16_t)(sizeof(tcp_hdr_t) + opt_len);
    if ((uint32_t)hdr_len + plen > 1480U) return -2;

    uint8_t seg[1480];
    tcp_hdr_t* h = (tcp_hdr_t*)seg;
    h->src_port = bswap16(c->local_port);
    h->dst_port = bswap16(c->remote_port);
    h->seq      = bswap32(seq);
    h->ack      = bswap32(ack);
    h->data_off = (uint8_t)((hdr_len / 4) << 4);
    h->flags    = flags;
    c->local_wnd = tcp_rx_window(c);
    h->window   = bswap16(c->local_wnd);
    h->checksum = 0;
    h->urgent   = 0;

    if (with_mss_opt) {
        seg[20] = 2; // Kind = MSS
        seg[21] = 4; // Length = 4
        seg[22] = (uint8_t)((TCP_DEFAULT_MSS >> 8) & 0xFF);
        seg[23] = (uint8_t)(TCP_DEFAULT_MSS & 0xFF);
    }

    if (plen > 0 && payload) {
        memcpy(seg + hdr_len, payload, plen);
    }

    uint16_t total = (uint16_t)(hdr_len + plen);
    h->checksum = tcp_checksum(ns->ip, c->remote_ip, seg, total);
    return net_send_ipv4_auto(IP_PROTO_TCP, c->remote_ip, seg, total);
}

static uint32_t tcp_rx_push(tcp_conn_t* c, const uint8_t* data, uint32_t len) {
    if (!c->rx_buf || len == 0) return 0;
    uint32_t avail = TCP_RX_BUFSZ - c->rx_count;
    if (len > avail) len = avail;
    for (uint32_t i = 0; i < len; i++) {
        c->rx_buf[c->rx_head] = data[i];
        c->rx_head = (c->rx_head + 1) % TCP_RX_BUFSZ;
    }
    c->rx_count += len;
    return len;
}

static void tcp_drain_ooo(tcp_conn_t* c) {
    if (!c->ooo) return;
    int progress = 1;
    while (progress) {
        progress = 0;
        for (int i = 0; i < TCP_OOO_SLOTS; i++) {
            tcp_ooo_t* s = &c->ooo[i];
            if (!s->used) continue;
            int32_t d = seq_diff(s->seq, c->rcv_nxt);
            if (d <= 0) {
                uint32_t skip = (uint32_t)(-d);
                if (skip < s->len) {
                    uint32_t pushed = tcp_rx_push(c, s->data + skip, (uint32_t)(s->len - skip));
                    c->rcv_nxt += pushed;
                }
                if (s->fin && skip <= s->len) {
                    c->rcv_nxt += 1;
                    c->peer_closed = 1;
                    if (c->state == TCP_ESTABLISHED) c->state = TCP_CLOSE_WAIT;
                    else if (c->state == TCP_FIN_WAIT_2) c->state = TCP_TIME_WAIT;
                }
                s->used = 0;
                progress = 1;
            }
        }
    }
}

void tcp_init(void) {
    memset(g_conns, 0, sizeof(g_conns));
    g_next_ephemeral = (uint16_t)(49152 + (timer_get_ticks() % 8000));
}

void tcp_handle_rx(uint32_t src_ip, uint32_t dst_ip, const uint8_t* data, uint16_t len) {
    (void)dst_ip;
    if (!data || len < sizeof(tcp_hdr_t)) return;

    const tcp_hdr_t* h = (const tcp_hdr_t*)data;
    uint16_t sport   = bswap16(h->src_port);
    uint16_t dport   = bswap16(h->dst_port);
    uint32_t seq     = bswap32(h->seq);
    uint32_t ack     = bswap32(h->ack);
    uint16_t hdr_len = (uint16_t)((h->data_off >> 4) * 4);
    uint8_t  flags   = h->flags;
    uint16_t wnd     = bswap16(h->window);

    if (hdr_len < 20 || hdr_len > len) return;
    const uint8_t* payload = data + hdr_len;
    uint16_t plen = (uint16_t)(len - hdr_len);

    tcp_conn_t* c = NULL;
    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        if (g_conns[i].in_use &&
            g_conns[i].remote_ip == src_ip &&
            g_conns[i].remote_port == sport &&
            g_conns[i].local_port == dport) {
            c = &g_conns[i];
            break;
        }
    }
    if (!c) return;

    if (flags & TCP_FLAG_RST) {
        c->rst_received = 1;
        c->peer_closed  = 1;
        c->state        = TCP_CLOSED;
        return;
    }

    if (c->state == TCP_SYN_SENT) {
        if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == (TCP_FLAG_SYN | TCP_FLAG_ACK) &&
            ack == c->snd_nxt) {
            c->snd_una    = ack;
            c->rcv_nxt    = seq + 1;
            c->remote_wnd = wnd ? wnd : 4096;

            // Parse opcional de MSS anunciado pelo servidor
            for (uint16_t o = 20; o < hdr_len; ) {
                uint8_t kind = data[o];
                if (kind == 0) break;
                if (kind == 1) { o++; continue; }
                if (o + 1 >= hdr_len) break;
                uint8_t olen = data[o + 1];
                if (olen < 2 || o + olen > hdr_len) break;
                if (kind == 2 && olen == 4) {
                    uint16_t pmss = (uint16_t)(((uint16_t)data[o + 2] << 8) | data[o + 3]);
                    if (pmss >= 536 && pmss < c->mss) c->mss = pmss;
                }
                o += olen;
            }

            c->state = TCP_ESTABLISHED;
            tcp_send_segment(c, TCP_FLAG_ACK, c->snd_nxt, c->rcv_nxt, NULL, 0, 0);
        }
        return;
    }

    if (flags & TCP_FLAG_ACK) {
        if (seq_diff(ack, c->snd_una) > 0 && seq_diff(ack, c->snd_nxt) <= 0) {
            c->snd_una = ack;
        }
        c->remote_wnd = wnd;
        if (c->state == TCP_FIN_WAIT_1 && c->snd_una == c->snd_nxt) {
            c->state = TCP_FIN_WAIT_2;
        } else if (c->state == TCP_LAST_ACK && c->snd_una == c->snd_nxt) {
            c->state = TCP_CLOSED;
        }
    }

    int need_ack = 0;

    if (plen > 0 || (flags & TCP_FLAG_FIN)) {
        int32_t d = seq_diff(seq, c->rcv_nxt);
        if (d <= 0) {
            uint32_t skip = (uint32_t)(-d);
            if (skip < plen) {
                uint32_t pushed = tcp_rx_push(c, payload + skip, (uint32_t)(plen - skip));
                c->rcv_nxt += pushed;
            }
            if ((flags & TCP_FLAG_FIN) && skip <= plen) {
                c->rcv_nxt += 1;
                c->peer_closed = 1;
                if (c->state == TCP_ESTABLISHED) c->state = TCP_CLOSE_WAIT;
                else if (c->state == TCP_FIN_WAIT_1 || c->state == TCP_FIN_WAIT_2) c->state = TCP_TIME_WAIT;
            }
            tcp_drain_ooo(c);
            need_ack = 1;
        } else if (c->ooo && plen <= TCP_OOO_MAX) {
            // Segmento adiantado (fora de ordem): guarda para montar assim que chegar o anterior
            tcp_ooo_t* slot = NULL;
            for (int i = 0; i < TCP_OOO_SLOTS; i++) {
                tcp_ooo_t* s = &c->ooo[i];
                if (!s->used) {
                    if (!slot) slot = s;
                } else if (s->seq == seq) {
                    slot = s; // Repetido: reaproveita a mesma vaga
                    break;
                }
            }
            if (slot && !(slot->used && slot->len >= plen)) {
                slot->used = 1;
                slot->seq  = seq;
                slot->len  = plen;
                slot->fin  = (flags & TCP_FLAG_FIN) ? 1 : 0;
                if (plen > 0) memcpy(slot->data, payload, plen);
            }
            need_ack = 1; // Dup-ACK acelera fast-retransmit do servidor
        } else {
            need_ack = 1;
        }
    }

    if (need_ack) {
        tcp_send_segment(c, TCP_FLAG_ACK, c->snd_nxt, c->rcv_nxt, NULL, 0, 0);
    }
}

int tcp_connect(uint32_t dst_ip, uint16_t dst_port, uint32_t timeout_ms) {
    const net_state_t* ns = net_get_state();
    if (!ns || !ns->connected || dst_ip == 0 || dst_port == 0) return -1;

    int slot = -1;
    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        if (!g_conns[i].in_use) { slot = i; break; }
    }
    if (slot < 0) return -2;

    tcp_conn_t* c = &g_conns[slot];
    memset(c, 0, sizeof(tcp_conn_t));

    c->rx_buf = (uint8_t*)kmalloc(TCP_RX_BUFSZ);
    c->ooo    = (tcp_ooo_t*)kmalloc(sizeof(tcp_ooo_t) * TCP_OOO_SLOTS);
    if (!c->rx_buf || !c->ooo) {
        if (c->rx_buf) kfree(c->rx_buf);
        if (c->ooo)    kfree(c->ooo);
        memset(c, 0, sizeof(tcp_conn_t));
        return -3;
    }
    memset(c->ooo, 0, sizeof(tcp_ooo_t) * TCP_OOO_SLOTS);

    uint32_t ticks = timer_get_ticks();
    c->in_use      = 1;
    c->state       = TCP_SYN_SENT;
    c->remote_ip   = dst_ip;
    c->remote_port = dst_port;
    c->local_port  = g_next_ephemeral++;
    if (g_next_ephemeral > 63000) g_next_ephemeral = 49152;
    c->snd_una     = 0x13579BDFU ^ (ticks * 2654435761U) ^ ((uint32_t)c->local_port << 16);
    c->snd_nxt     = c->snd_una + 1;
    c->mss         = TCP_DEFAULT_MSS;
    c->remote_wnd  = 4096;

    unsigned int start = timer_get_ticks();
    unsigned int max_ticks = timeout_ms / 10;
    if (max_ticks < 100) max_ticks = 100;

    unsigned int last_tx = 0;
    int attempts = 0;

    while ((timer_get_ticks() - start) < max_ticks) {
        unsigned int now = timer_get_ticks();
        if (attempts == 0 || (now - last_tx) >= 120) {
            int rc = tcp_send_segment(c, TCP_FLAG_SYN, c->snd_una, 0, NULL, 0, 1);
            if (rc == -10) {
                // Bloqueado pelo firewall migFW!
                tcp_close(slot);
                return -10;
            }
            last_tx = now;
            attempts++;
        }

        net_poll();
        tcp_maybe_idle();

        if (c->state == TCP_ESTABLISHED) {
            return slot;
        }
        if (c->rst_received || c->state == TCP_CLOSED) {
            tcp_close(slot);
            return -4;
        }
        __asm__ volatile ("hlt");
    }

    tcp_close(slot);
    return -5;
}

int tcp_send(int sock, const void* data, size_t len, uint32_t timeout_ms) {
    if (sock < 0 || sock >= TCP_MAX_CONNS || !g_conns[sock].in_use) return -1;
    tcp_conn_t* c = &g_conns[sock];
    if (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT) return -2;
    if (!data || len == 0) return 0;

    const uint8_t* p = (const uint8_t*)data;
    size_t sent = 0;
    unsigned int total_start = timer_get_ticks();
    unsigned int max_ticks = timeout_ms / 10;
    if (max_ticks < 100) max_ticks = 100;

    while (sent < len) {
        size_t chunk = len - sent;
        if (chunk > c->mss) chunk = c->mss;
        if (c->remote_wnd > 0 && chunk > c->remote_wnd) chunk = c->remote_wnd;
        if (chunk == 0) chunk = 1;

        uint32_t seq_start = c->snd_nxt;
        uint32_t seq_end   = seq_start + (uint32_t)chunk;
        c->snd_nxt         = seq_end;

        uint8_t flags = TCP_FLAG_ACK | ((sent + chunk >= len) ? TCP_FLAG_PSH : 0);
        unsigned int seg_tx = 0;
        int retries = 0;

        while (seq_diff(c->snd_una, seq_end) < 0) {
            unsigned int now = timer_get_ticks();
            if ((now - total_start) >= max_ticks) return -3;
            if (c->rst_received || c->state == TCP_CLOSED) return -4;

            if (retries == 0 || (now - seg_tx) >= 80) {
                if (retries >= 5) return -5;
                int rc = tcp_send_segment(c, flags, seq_start, c->rcv_nxt, p + sent, (uint16_t)chunk, 0);
                if (rc == -10) return -10;
                seg_tx = now;
                retries++;
            }

            net_poll();
            tcp_maybe_idle();
            if (seq_diff(c->snd_una, seq_end) >= 0) break;
            __asm__ volatile ("hlt");
        }

        sent += chunk;
    }
    return (int)sent;
}

int tcp_available(int sock) {
    if (sock < 0 || sock >= TCP_MAX_CONNS || !g_conns[sock].in_use) return 0;
    return (int)g_conns[sock].rx_count;
}

int tcp_is_open(int sock) {
    if (sock < 0 || sock >= TCP_MAX_CONNS || !g_conns[sock].in_use) return 0;
    tcp_conn_t* c = &g_conns[sock];
    return (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) && !c->rst_received;
}

int tcp_recv(int sock, void* out, size_t max_len, uint32_t timeout_ms) {
    if (sock < 0 || sock >= TCP_MAX_CONNS || !g_conns[sock].in_use) return -1;
    if (!out || max_len == 0) return 0;
    tcp_conn_t* c = &g_conns[sock];

    unsigned int start = timer_get_ticks();
    unsigned int max_ticks = timeout_ms / 10;
    if (max_ticks < 10) max_ticks = 10;

    while (c->rx_count == 0) {
        net_poll();
        tcp_maybe_idle();
        if (c->rx_count > 0) break;
        if (c->peer_closed || c->rst_received || c->state == TCP_CLOSED) {
            return 0; // EOF limpo
        }
        if ((timer_get_ticks() - start) >= max_ticks) {
            return -2; // Timeout
        }
        __asm__ volatile ("hlt");
    }

    uint32_t n = c->rx_count;
    if (n > (uint32_t)max_len) n = (uint32_t)max_len;
    uint8_t* dst = (uint8_t*)out;
    for (uint32_t i = 0; i < n; i++) {
        dst[i] = c->rx_buf[c->rx_tail];
        c->rx_tail = (c->rx_tail + 1) % TCP_RX_BUFSZ;
    }
    c->rx_count -= n;

    // Avisa que o buffer esvaziou: sem isso, um servidor que viu a janela perto de zero fica parado
    if (tcp_is_open(sock) && !c->peer_closed &&
        (uint32_t)tcp_rx_window(c) >= (uint32_t)c->local_wnd + TCP_RX_BUFSZ / 2) {
        tcp_send_segment(c, TCP_FLAG_ACK, c->snd_nxt, c->rcv_nxt, NULL, 0, 0);
    }
    return (int)n;
}

int tcp_recv_exact(int sock, void* out, size_t exact_len, uint32_t timeout_ms) {
    uint8_t* dst = (uint8_t*)out;
    size_t got = 0;
    unsigned int start = timer_get_ticks();
    unsigned int max_ticks = timeout_ms / 10;
    if (max_ticks < 20) max_ticks = 20;

    while (got < exact_len) {
        unsigned int elapsed = timer_get_ticks() - start;
        if (elapsed >= max_ticks) return -2;
        uint32_t rem_ms = (max_ticks - elapsed) * 10;
        int r = tcp_recv(sock, dst + got, exact_len - got, rem_ms);
        if (r <= 0) return (got > 0 && r == 0) ? -3 : r;
        got += (size_t)r;
    }
    return (int)got;
}

void tcp_close(int sock) {
    if (sock < 0 || sock >= TCP_MAX_CONNS || !g_conns[sock].in_use) return;
    tcp_conn_t* c = &g_conns[sock];

    if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
        c->state = (c->state == TCP_ESTABLISHED) ? TCP_FIN_WAIT_1 : TCP_LAST_ACK;
        tcp_send_segment(c, TCP_FLAG_FIN | TCP_FLAG_ACK, c->snd_nxt, c->rcv_nxt, NULL, 0, 0);
        c->snd_nxt++;

        unsigned int start = timer_get_ticks();
        while ((timer_get_ticks() - start) < 25) {
            net_poll();
            if (c->state == TCP_CLOSED || c->state == TCP_TIME_WAIT || c->rst_received) break;
            __asm__ volatile ("hlt");
        }
    }

    if (c->rx_buf) kfree(c->rx_buf);
    if (c->ooo)    kfree(c->ooo);
    memset(c, 0, sizeof(tcp_conn_t));
}
