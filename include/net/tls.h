#ifndef NET_TLS_H
#define NET_TLS_H

#include <libc/stdint.h>
#include <libc/stddef.h>

typedef struct {
    int      active;
    int      sock;
    uint16_t cipher_suite;
    int      is_chacha;
    int      use_ems;

    uint8_t  client_write_key[32];
    uint8_t  server_write_key[32];
    uint8_t  client_write_iv[12];
    uint8_t  server_write_iv[12];
    uint64_t client_seq;
    uint64_t server_seq;

    // Buffer de dados de aplicacao ja decifrados
    uint8_t* app_buf;
    size_t   app_len;
    size_t   app_pos;
    int      eof;

    // Metadados reais extraidos do certificado X.509 do servidor
    char     cipher_name[48];
    char     cert_cn[64];
    char     cert_issuer[64];
    uint32_t cert_count;
    char     last_error[64];
} tls_conn_t;

// Conecta via TLS 1.2 bare-metal sobre um socket TCP ja conectado (ou cria conexao interna)
int  tls_connect(tls_conn_t* tls, uint32_t dst_ip, uint16_t dst_port, const char* hostname, uint32_t timeout_ms);
int  tls_send(tls_conn_t* tls, const void* data, size_t len, uint32_t timeout_ms);
int  tls_recv(tls_conn_t* tls, void* out, size_t max_len, uint32_t timeout_ms);
void tls_close(tls_conn_t* tls);

#endif // NET_TLS_H
