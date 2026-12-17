#ifndef NET_HTTP_H
#define NET_HTTP_H

#include <libc/stdint.h>
#include <libc/stddef.h>

#define HTTP_MAX_URL        384
#define HTTP_MAX_BODY_SIZE  (512 * 1024)  // 512 KB max por pagina/recurso

typedef struct {
    int      is_https;
    char     host[128];
    uint16_t port;
    char     path[256];
} http_url_t;

typedef struct {
    int      ok;
    int      status_code;
    int      is_https;
    uint32_t elapsed_ms;
    char     final_url[HTTP_MAX_URL];
    char     content_type[64];
    char     tls_cipher[48];
    char     cert_cn[64];
    char     cert_issuer[64];
    char     error_msg[96];
    uint8_t* body;
    size_t   body_len;
} http_response_t;

// Callback opcional de progresso durante download (para atualizar GUI)
typedef void (*http_progress_cb_t)(const char* stage, size_t bytes_rx);

int  http_parse_url(const char* url, http_url_t* out);
void http_resolve_url(const char* base_url, const char* rel_url, char* out, size_t out_sz);

// Faz GET ou POST (se post_body != NULL) com suporte a HTTP/1.1, HTTPS (TLS 1.2 bare-metal),
// redirects 3xx, Transfer-Encoding: chunked e Content-Encoding: gzip/deflate
int  http_request(const char* url, const char* post_body, http_response_t* out,
                  http_progress_cb_t progress_cb);
int  http_get(const char* url, http_response_t* out, http_progress_cb_t progress_cb);
void http_response_free(http_response_t* resp);

// Descompressor RFC 1951/1950/1952 (reutilizado pelo HTTP gzip e pelo decoder PNG!)
int  http_inflate_raw(const uint8_t* src, size_t src_len, uint8_t** out_buf, size_t* out_len, size_t max_out);
int  http_inflate_zlib(const uint8_t* src, size_t src_len, uint8_t** out_buf, size_t* out_len, size_t max_out);
int  http_gunzip(const uint8_t* src, size_t src_len, uint8_t** out_buf, size_t* out_len, size_t max_out);

#endif // NET_HTTP_H
