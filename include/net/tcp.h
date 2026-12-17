#ifndef NET_TCP_H
#define NET_TCP_H

#include <libc/stdint.h>
#include <libc/stddef.h>

#define TCP_MAX_CONNS  4
#define TCP_RX_BUFSZ   65536
#define TCP_DEFAULT_MSS 1380

void tcp_init(void);
void tcp_handle_rx(uint32_t src_ip, uint32_t dst_ip, const uint8_t* data, uint16_t len);
void tcp_set_idle_callback(void (*cb)(void));

// Retorna handle [0..TCP_MAX_CONNS-1] ou negativo em caso de erro
int  tcp_connect(uint32_t dst_ip, uint16_t dst_port, uint32_t timeout_ms);
int  tcp_send(int sock, const void* data, size_t len, uint32_t timeout_ms);

// Retorna >0 bytes lidos, 0 em EOF (conexao fechada pelo servidor), <0 em timeout/erro
int  tcp_recv(int sock, void* out, size_t max_len, uint32_t timeout_ms);
int  tcp_recv_exact(int sock, void* out, size_t exact_len, uint32_t timeout_ms);

int  tcp_available(int sock);
int  tcp_is_open(int sock);
void tcp_close(int sock);

#endif // NET_TCP_H
