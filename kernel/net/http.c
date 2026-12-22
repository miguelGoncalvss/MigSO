#include <net/http.h>
#include <net/net.h>
#include <net/net_sec.h>
#include <net/tcp.h>
#include <net/tls.h>
#include <kernel/kheap.h>
#include <arch/i386/timer.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>
#include <libc/string.h>

// ============================================================
// 1. Descompressor DEFLATE / ZLIB / GZIP (RFC 1951 / 1950 / 1952)
//    Compacto, 100% C freestanding, reutilizado pelo HTTP e pelo PNG!
// ============================================================

typedef struct {
    const uint8_t* src;
    size_t         src_len;
    size_t         pos;
    uint32_t       bitbuf;
    int            bitcnt;
} bit_reader_t;

static inline uint32_t br_bits(bit_reader_t* br, int n) {
    while (br->bitcnt < n) {
        uint8_t b = (br->pos < br->src_len) ? br->src[br->pos++] : 0;
        br->bitbuf |= ((uint32_t)b << br->bitcnt);
        br->bitcnt += 8;
    }
    uint32_t v = br->bitbuf & ((1U << n) - 1U);
    br->bitbuf >>= n;
    br->bitcnt -= n;
    return v;
}

static inline void br_align(bit_reader_t* br) {
    int drop = br->bitcnt & 7;
    br->bitbuf >>= drop;
    br->bitcnt -= drop;
}

typedef struct {
    uint16_t count[16];
    uint16_t symbol[288];
} huff_t;

static int huff_build(huff_t* h, const uint8_t* lengths, int num) {
    memset(h->count, 0, sizeof(h->count));
    for (int i = 0; i < num; i++) {
        if (lengths[i] > 15) return -1;
        h->count[lengths[i]]++;
    }
    h->count[0] = 0;
    uint16_t offs[16];
    uint16_t sum = 0;
    for (int i = 1; i <= 15; i++) {
        offs[i] = sum;
        sum = (uint16_t)(sum + h->count[i]);
    }
    for (int i = 0; i < num; i++) {
        if (lengths[i]) {
            h->symbol[offs[lengths[i]]++] = (uint16_t)i;
        }
    }
    return 0;
}

static int huff_decode(bit_reader_t* br, const huff_t* h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= (int)br_bits(br, 1);
        int cnt = h->count[len];
        if (code - cnt < first) {
            return h->symbol[index + (code - first)];
        }
        index += cnt;
        first = (first + cnt) << 1;
        code <<= 1;
    }
    return -1;
}

int http_inflate_raw(const uint8_t* src, size_t src_len, uint8_t** out_buf, size_t* out_len, size_t max_out) {
    static const uint16_t lbase[29] = {
        3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
    };
    static const uint8_t lextra[29] = {
        0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
    };
    static const uint16_t dbase[30] = {
        1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
    };
    static const uint8_t dextra[30] = {
        0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
    };
    static const uint8_t cl_order[19] = {
        16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
    };

    if (!src || !out_buf || !out_len) return -1;
    size_t cap = (src_len * 4 < 8192) ? 8192 : (src_len * 4);
    if (cap > max_out) cap = max_out;
    uint8_t* out = (uint8_t*)kmalloc(cap + 1);
    if (!out) return -2;
    size_t olen = 0;

    bit_reader_t br = { src, src_len, 0, 0, 0 };
    huff_t* lit_h  = (huff_t*)kmalloc(sizeof(huff_t));
    huff_t* dist_h = (huff_t*)kmalloc(sizeof(huff_t));
    huff_t* cl_h   = (huff_t*)kmalloc(sizeof(huff_t));
    if (!lit_h || !dist_h || !cl_h) {
        if (lit_h) kfree(lit_h);
        if (dist_h) kfree(dist_h);
        if (cl_h) kfree(cl_h);
        kfree(out);
        return -2;
    }

    int bfinal = 0;
    while (!bfinal) {
        bfinal = (int)br_bits(&br, 1);
        int btype = (int)br_bits(&br, 2);

        if (btype == 0) {
            br_align(&br);
            uint16_t len  = (uint16_t)br_bits(&br, 16);
            uint16_t nlen = (uint16_t)br_bits(&br, 16);
            if ((uint16_t)(len ^ nlen) != 0xFFFFU) goto fail;
            for (uint16_t i = 0; i < len; i++) {
                if (olen >= max_out) goto fail;
                if (olen >= cap) {
                    size_t ncap = cap * 2;
                    if (ncap > max_out) ncap = max_out;
                    uint8_t* nb = (uint8_t*)krealloc(out, ncap + 1);
                    if (!nb) goto fail;
                    out = nb; cap = ncap;
                }
                out[olen++] = (uint8_t)br_bits(&br, 8);
            }
        } else if (btype == 1 || btype == 2) {
            uint8_t lens[320];
            int hlit = 288, hdist = 32;
            if (btype == 1) {
                for (int i = 0; i <= 143; i++) lens[i] = 8;
                for (int i = 144; i <= 255; i++) lens[i] = 9;
                for (int i = 256; i <= 279; i++) lens[i] = 7;
                for (int i = 280; i <= 287; i++) lens[i] = 8;
                for (int i = 288; i < 320; i++) lens[i] = 5;
            } else {
                hlit  = (int)br_bits(&br, 5) + 257;
                hdist = (int)br_bits(&br, 5) + 1;
                int hclen = (int)br_bits(&br, 4) + 4;
                if (hlit > 286 || hdist > 30) goto fail;
                uint8_t clens[19];
                memset(clens, 0, sizeof(clens));
                for (int i = 0; i < hclen; i++) clens[cl_order[i]] = (uint8_t)br_bits(&br, 3);
                if (huff_build(cl_h, clens, 19) != 0) goto fail;

                int idx = 0;
                while (idx < hlit + hdist) {
                    int sym = huff_decode(&br, cl_h);
                    if (sym < 0) goto fail;
                    if (sym < 16) {
                        lens[idx++] = (uint8_t)sym;
                    } else if (sym == 16) {
                        if (idx == 0) goto fail;
                        int rep = (int)br_bits(&br, 2) + 3;
                        uint8_t prev = lens[idx - 1];
                        while (rep-- > 0 && idx < hlit + hdist) lens[idx++] = prev;
                    } else if (sym == 17) {
                        int rep = (int)br_bits(&br, 3) + 3;
                        while (rep-- > 0 && idx < hlit + hdist) lens[idx++] = 0;
                    } else if (sym == 18) {
                        int rep = (int)br_bits(&br, 7) + 11;
                        while (rep-- > 0 && idx < hlit + hdist) lens[idx++] = 0;
                    } else {
                        goto fail;
                    }
                }
            }
            if (huff_build(lit_h, lens, hlit) != 0) goto fail;
            if (huff_build(dist_h, lens + hlit, hdist) != 0) goto fail;

            while (1) {
                int sym = huff_decode(&br, lit_h);
                if (sym < 0) goto fail;
                if (sym < 256) {
                    if (olen >= max_out) goto fail;
                    if (olen >= cap) {
                        size_t ncap = cap * 2;
                        if (ncap > max_out) ncap = max_out;
                        uint8_t* nb = (uint8_t*)krealloc(out, ncap + 1);
                        if (!nb) goto fail;
                        out = nb; cap = ncap;
                    }
                    out[olen++] = (uint8_t)sym;
                } else if (sym == 256) {
                    break;
                } else {
                    int li = sym - 257;
                    if (li < 0 || li >= 29) goto fail;
                    size_t mlen = (size_t)lbase[li] + br_bits(&br, lextra[li]);
                    int di = huff_decode(&br, dist_h);
                    if (di < 0 || di >= 30) goto fail;
                    size_t dist = (size_t)dbase[di] + br_bits(&br, dextra[di]);
                    if (dist == 0 || dist > olen) goto fail;

                    while (olen + mlen > cap) {
                        if (olen + mlen > max_out) goto fail;
                        size_t ncap = cap * 2;
                        if (ncap < olen + mlen) ncap = olen + mlen;
                        if (ncap > max_out) ncap = max_out;
                        uint8_t* nb = (uint8_t*)krealloc(out, ncap + 1);
                        if (!nb) goto fail;
                        out = nb; cap = ncap;
                    }
                    for (size_t k = 0; k < mlen; k++) {
                        out[olen] = out[olen - dist];
                        olen++;
                    }
                }
            }
        } else {
            goto fail;
        }
    }

    out[olen] = '\0';
    *out_buf = out;
    *out_len = olen;
    kfree(lit_h); kfree(dist_h); kfree(cl_h);
    return 0;

fail:
    kfree(lit_h); kfree(dist_h); kfree(cl_h);
    kfree(out);
    return -3;
}

int http_inflate_zlib(const uint8_t* src, size_t src_len, uint8_t** out_buf, size_t* out_len, size_t max_out) {
    if (!src || src_len < 6) return -1;
    uint8_t cmf = src[0], flg = src[1];
    if ((cmf & 0x0F) != 8) return -2;
    size_t off = (flg & 0x20) ? 6 : 2;
    if (off >= src_len) return -3;
    return http_inflate_raw(src + off, src_len - off, out_buf, out_len, max_out);
}

int http_gunzip(const uint8_t* src, size_t src_len, uint8_t** out_buf, size_t* out_len, size_t max_out) {
    if (!src || src_len < 18) return -1;
    if (src[0] != 0x1F || src[1] != 0x8B || src[2] != 8) return -2;
    uint8_t flg = src[3];
    size_t off = 10;
    if (flg & 0x04) { // FEXTRA
        if (off + 2 > src_len) return -3;
        uint16_t xlen = (uint16_t)(src[off] | ((uint16_t)src[off + 1] << 8));
        off += 2 + xlen;
    }
    if (flg & 0x08) { while (off < src_len && src[off] != 0) off++; off++; } // FNAME
    if (flg & 0x10) { while (off < src_len && src[off] != 0) off++; off++; } // FCOMMENT
    if (flg & 0x02) off += 2; // FHCRC
    if (off >= src_len - 8) return -4;
    return http_inflate_raw(src + off, src_len - off - 8, out_buf, out_len, max_out);
}

// ============================================================
// 2. Parser e Resolvedor de URLs (HTTP / HTTPS / Relativas)
// ============================================================

static int ci_starts_with(const char* s, const char* pref) {
    while (*pref) {
        char a = *s++, b = *pref++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

int http_parse_url(const char* url, http_url_t* out) {
    if (!url || !out) return -1;
    memset(out, 0, sizeof(http_url_t));
    while (*url == ' ') url++;

    if (ci_starts_with(url, "https://")) {
        out->is_https = 1;
        out->port = 443;
        url += 8;
    } else if (ci_starts_with(url, "http://")) {
        out->is_https = 0;
        out->port = 80;
        url += 7;
    } else {
        // Sem esquema -> tenta HTTP padrao (redirect 301/302 sobe para HTTPS automatico!)
        out->is_https = 0;
        out->port = 80;
    }

    size_t hpos = 0;
    while (*url && *url != '/' && *url != ':' && *url != '?' && *url != '#') {
        if (hpos + 1 < sizeof(out->host)) out->host[hpos++] = *url;
        url++;
    }
    out->host[hpos] = '\0';
    if (out->host[0] == '\0') return -2;

    if (*url == ':') {
        url++;
        int pv = 0;
        while (*url >= '0' && *url <= '9') {
            pv = pv * 10 + (*url - '0');
            url++;
        }
        if (pv > 0 && pv <= 65535) out->port = (uint16_t)pv;
    }

    if (*url == '/') {
        size_t ppos = 0;
        while (*url && *url != '#') {
            if (ppos + 1 < sizeof(out->path)) out->path[ppos++] = *url;
            url++;
        }
        out->path[ppos] = '\0';
    } else if (*url == '?') {
        out->path[0] = '/';
        size_t ppos = 1;
        while (*url && *url != '#') {
            if (ppos + 1 < sizeof(out->path)) out->path[ppos++] = *url;
            url++;
        }
        out->path[ppos] = '\0';
    } else {
        strcpy(out->path, "/");
    }
    return 0;
}

void http_resolve_url(const char* base_url, const char* rel_url, char* out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!rel_url) return;
    while (*rel_url == ' ') rel_url++;

    if (ci_starts_with(rel_url, "http://") || ci_starts_with(rel_url, "https://") ||
        ci_starts_with(rel_url, "about:") || ci_starts_with(rel_url, "migfs://")) {
        strncpy(out, rel_url, out_sz - 1);
        out[out_sz - 1] = '\0';
        return;
    }

    http_url_t bu;
    if (!base_url || http_parse_url(base_url, &bu) != 0) {
        strncpy(out, rel_url, out_sz - 1);
        out[out_sz - 1] = '\0';
        return;
    }

    const char* scheme = bu.is_https ? "https://" : "http://";
    if (rel_url[0] == '/' && rel_url[1] == '/') {
        snprintf(out, out_sz, "%s%s", scheme, rel_url + 2);
        return;
    }

    char port_s[12] = "";
    if ((!bu.is_https && bu.port != 80) || (bu.is_https && bu.port != 443)) {
        snprintf(port_s, sizeof(port_s), ":%u", (unsigned int)bu.port);
    }

    if (rel_url[0] == '/') {
        snprintf(out, out_sz, "%s%s%s%s", scheme, bu.host, port_s, rel_url);
        return;
    }

    // Relativo ao diretorio atual do base path
    char dir[256];
    strncpy(dir, bu.path, sizeof(dir) - 1);
    dir[sizeof(dir) - 1] = '\0';
    char* q = strchr(dir, '?');
    if (q) *q = '\0';
    char* last_sl = strrchr(dir, '/');
    if (last_sl) *(last_sl + 1) = '\0';
    else strcpy(dir, "/");

    snprintf(out, out_sz, "%s%s%s%s%s", scheme, bu.host, port_s, dir, rel_url);
}

// ============================================================
// 3. Decodificador Transfer-Encoding: chunked
// ============================================================

static int http_decode_chunked(const uint8_t* in, size_t in_len, uint8_t** out_buf, size_t* out_len) {
    uint8_t* out = (uint8_t*)kmalloc(in_len + 1);
    if (!out) return -1;
    size_t pos = 0, opos = 0;

    while (pos < in_len) {
        size_t chunk_sz = 0;
        int got_hex = 0;
        while (pos < in_len) {
            char c = (char)in[pos];
            if (c >= '0' && c <= '9')      { chunk_sz = (chunk_sz << 4) | (size_t)(c - '0'); got_hex = 1; pos++; }
            else if (c >= 'a' && c <= 'f') { chunk_sz = (chunk_sz << 4) | (size_t)(c - 'a' + 10); got_hex = 1; pos++; }
            else if (c >= 'A' && c <= 'F') { chunk_sz = (chunk_sz << 4) | (size_t)(c - 'A' + 10); got_hex = 1; pos++; }
            else break;
        }
        while (pos < in_len && in[pos] != '\n') pos++;
        if (pos < in_len && in[pos] == '\n') pos++;
        if (!got_hex || chunk_sz == 0) break;

        if (pos + chunk_sz > in_len) chunk_sz = in_len - pos;
        memcpy(out + opos, in + pos, chunk_sz);
        opos += chunk_sz;
        pos  += chunk_sz;

        if (pos < in_len && in[pos] == '\r') pos++;
        if (pos < in_len && in[pos] == '\n') pos++;
    }

    out[opos] = '\0';
    *out_buf = out;
    *out_len = opos;
    return 0;
}

// ============================================================
// 4. Cliente HTTP/1.1 + HTTPS (TLS 1.2 Bare-Metal) com Redirects
// ============================================================

static int http_fetch_once(const char* url, const char* post_body, http_response_t* out,
                           char* redirect_out, size_t redir_sz, http_progress_cb_t cb) {
    http_url_t u;
    if (http_parse_url(url, &u) != 0) {
        strcpy(out->error_msg, "URL invalida");
        return -1;
    }

    const net_state_t* ns = net_get_state();
    if (!ns || !ns->connected) {
        strcpy(out->error_msg, "Sem conexao de rede (eth0 desconectado)");
        return -2;
    }

    if (cb) cb("Resolvendo DNS...", 0);
    uint32_t ip = 0;
    if (!net_parse_ip(u.host, &ip)) {
        if (net_dns_resolve(u.host, &ip, 3500) != 0) {
            snprintf(out->error_msg, sizeof(out->error_msg), "DNS falhou para '%s'", u.host);
            return -3;
        }
    }

    int sock = -1;
    tls_conn_t* tls = NULL;

    if (u.is_https) {
        if (cb) cb("Handshake TLS 1.2 (X25519)...", 0);
        tls = (tls_conn_t*)kmalloc(sizeof(tls_conn_t));
        if (!tls) { strcpy(out->error_msg, "Sem memoria RAM para TLS"); return -4; }
        int trc = tls_connect(tls, ip, u.port, u.host, 8000);
        if (trc != 0) {
            strncpy(out->error_msg, tls->last_error[0] ? tls->last_error : "Falha no handshake TLS 1.2",
                    sizeof(out->error_msg) - 1);
            kfree(tls);
            return -5;
        }
        out->is_https = 1;
        strncpy(out->tls_cipher, tls->cipher_name, sizeof(out->tls_cipher) - 1);
        strncpy(out->cert_cn, tls->cert_cn, sizeof(out->cert_cn) - 1);
        strncpy(out->cert_issuer, tls->cert_issuer, sizeof(out->cert_issuer) - 1);
    } else {
        if (cb) cb("Conectando TCP...", 0);
        sock = tcp_connect(ip, u.port, 5000);
        if (sock < 0) {
            strcpy(out->error_msg, (sock == -10) ? "Bloqueado pelo Firewall migFW" : "Timeout na conexao TCP");
            return -5;
        }
        out->is_https = 0;
    }

    // Monta requisicao HTTP/1.1 (respeitando privacidade migShield no User-Agent)
    const char* ua = (privacy_get_state()->stealth_mode || privacy_get_state()->cloak_hostname)
                   ? "Mozilla/5.0 (compatible)"
                   : "migBrowser/0.6 (migOS x86 bare-metal)";

    size_t post_len = post_body ? strlen(post_body) : 0;
    char* req = (char*)kmalloc(1024 + post_len);
    if (!req) {
        if (tls) { tls_close(tls); kfree(tls); } else tcp_close(sock);
        strcpy(out->error_msg, "Sem memoria para requisicao HTTP");
        return -6;
    }

    int rlen = 0;
    if (post_body) {
        rlen = snprintf(req, 1024 + post_len,
            "POST %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "User-Agent: %s\r\n"
            "Accept: text/html,text/plain,image/*,*/*;q=0.8\r\n"
            "Accept-Encoding: gzip, identity\r\n"
            "Content-Type: application/x-www-form-urlencoded\r\n"
            "Content-Length: %u\r\n"
            "Connection: close\r\n\r\n%s",
            u.path, u.host, ua, (unsigned int)post_len, post_body);
    } else {
        rlen = snprintf(req, 1024,
            "GET %s HTTP/1.1\r\n"
            "Host: %s\r\n"
            "User-Agent: %s\r\n"
            "Accept: text/html,text/plain,image/*,*/*;q=0.8\r\n"
            "Accept-Encoding: gzip, identity\r\n"
            "Connection: close\r\n\r\n",
            u.path, u.host, ua);
    }

    if (cb) cb("Enviando requisicao HTTP...", 0);
    int sret = tls ? tls_send(tls, req, (size_t)rlen, 5000)
                   : tcp_send(sock, req, (size_t)rlen, 5000);
    kfree(req);
    if (sret < 0) {
        if (tls) { tls_close(tls); kfree(tls); } else tcp_close(sock);
        strcpy(out->error_msg, "Erro enviando requisicao HTTP");
        return -7;
    }

    // Recebe resposta completa ate EOF ou Content-Length
    size_t cap = 16384;
    uint8_t* raw = (uint8_t*)kmalloc(cap + 1);
    if (!raw) {
        if (tls) { tls_close(tls); kfree(tls); } else tcp_close(sock);
        strcpy(out->error_msg, "Sem memoria para resposta HTTP");
        return -8;
    }

    size_t total = 0;
    int hdr_end = -1;
    int content_len = -1;
    uint8_t tmp[4096];

    while (total < HTTP_MAX_BODY_SIZE + 8192) {
        int r = tls ? tls_recv(tls, tmp, sizeof(tmp), 6000)
                    : tcp_recv(sock, tmp, sizeof(tmp), 6000);
        if (r == 0) break;
        if (r < 0) {
            if (total > 0 && hdr_end >= 0) break;
            kfree(raw);
            if (tls) { tls_close(tls); kfree(tls); } else tcp_close(sock);
            strcpy(out->error_msg, "Timeout recebendo dados HTTP");
            return -9;
        }

        if (total + (size_t)r > cap) {
            size_t ncap = cap * 2;
            while (ncap < total + (size_t)r) ncap *= 2;
            if (ncap > HTTP_MAX_BODY_SIZE + 8192) ncap = HTTP_MAX_BODY_SIZE + 8192;
            uint8_t* nb = (uint8_t*)krealloc(raw, ncap + 1);
            if (!nb) break;
            raw = nb; cap = ncap;
        }
        size_t cp = (size_t)r;
        if (total + cp > cap) cp = cap - total;
        memcpy(raw + total, tmp, cp);
        total += cp;
        raw[total] = '\0';

        if (cb) cb(u.is_https ? "Baixando HTTPS..." : "Baixando HTTP...", total);

        if (hdr_end < 0 && total >= 4) {
            for (size_t i = 0; i + 3 < total; i++) {
                if (raw[i] == '\r' && raw[i + 1] == '\n' && raw[i + 2] == '\r' && raw[i + 3] == '\n') {
                    hdr_end = (int)(i + 4);
                    // Checa Content-Length rapido para nao esperar timeout se servidor mantiver keep-alive
                    const char* p = (const char*)raw;
                    const char* end = p + i;
                    while (p < end) {
                        if (ci_starts_with(p, "content-length:")) {
                            p += 15;
                            while (*p == ' ') p++;
                            content_len = atoi(p);
                            break;
                        }
                        while (p < end && *p != '\n') p++;
                        if (p < end) p++;
                    }
                    break;
                }
            }
        }
        if (hdr_end >= 0 && content_len >= 0 && (int)(total - (size_t)hdr_end) >= content_len) {
            break;
        }
    }

    if (tls) { tls_close(tls); kfree(tls); }
    else     { tcp_close(sock); }

    if (hdr_end < 0 || total < 12) {
        kfree(raw);
        strcpy(out->error_msg, "Resposta HTTP invalida/vazia");
        return -10;
    }

    // Parse status line: HTTP/1.x 200 OK
    const char* sp = strchr((const char*)raw, ' ');
    if (sp) out->status_code = atoi(sp + 1);

    // Parse cabecalhos principais
    int is_chunked = 0;
    int is_gzip = 0;
    int is_deflate = 0;
    const char* lp = (const char*)raw;
    const char* hend = (const char*)raw + hdr_end;

    while (lp < hend) {
        const char* nl = lp;
        while (nl < hend && *nl != '\r' && *nl != '\n') nl++;
        size_t llen = (size_t)(nl - lp);

        if (llen > 13 && ci_starts_with(lp, "content-type:")) {
            const char* v = lp + 13;
            while (v < nl && *v == ' ') v++;
            size_t vl = (size_t)(nl - v);
            if (vl >= sizeof(out->content_type)) vl = sizeof(out->content_type) - 1;
            memcpy(out->content_type, v, vl);
            out->content_type[vl] = '\0';
        } else if (llen > 9 && ci_starts_with(lp, "location:") && redirect_out && redir_sz > 0) {
            const char* v = lp + 9;
            while (v < nl && *v == ' ') v++;
            size_t vl = (size_t)(nl - v);
            if (vl >= redir_sz) vl = redir_sz - 1;
            memcpy(redirect_out, v, vl);
            redirect_out[vl] = '\0';
        } else if (llen > 18 && ci_starts_with(lp, "transfer-encoding:")) {
            for (const char* q = lp + 18; q + 7 <= nl; q++) {
                if (ci_starts_with(q, "chunked")) { is_chunked = 1; break; }
            }
        } else if (llen > 17 && ci_starts_with(lp, "content-encoding:")) {
            for (const char* q = lp + 17; q + 4 <= nl; q++) {
                if (ci_starts_with(q, "gzip")) { is_gzip = 1; break; }
                if (q + 7 <= nl && ci_starts_with(q, "deflate")) { is_deflate = 1; break; }
            }
        }

        lp = nl;
        while (lp < hend && (*lp == '\r' || *lp == '\n')) lp++;
    }

    // Se for redirect 3xx com Location, retorna codigo especial 1
    if ((out->status_code == 301 || out->status_code == 302 ||
         out->status_code == 303 || out->status_code == 307 || out->status_code == 308) &&
        redirect_out && redirect_out[0] != '\0') {
        kfree(raw);
        return 1;
    }

    // Extrai corpo
    const uint8_t* body_ptr = raw + hdr_end;
    size_t body_sz = total - (size_t)hdr_end;
    if (content_len >= 0 && (size_t)content_len < body_sz) body_sz = (size_t)content_len;

    uint8_t* final_body = NULL;
    size_t   final_len  = 0;

    if (is_chunked) {
        if (http_decode_chunked(body_ptr, body_sz, &final_body, &final_len) != 0) {
            kfree(raw);
            strcpy(out->error_msg, "Erro decodificando chunked");
            return -11;
        }
    } else {
        final_body = (uint8_t*)kmalloc(body_sz + 1);
        if (!final_body) { kfree(raw); strcpy(out->error_msg, "Sem memoria para corpo"); return -12; }
        memcpy(final_body, body_ptr, body_sz);
        final_body[body_sz] = '\0';
        final_len = body_sz;
    }
    kfree(raw);

    // Descompressao automatica gzip / deflate!
    if (is_gzip && final_len >= 18) {
        uint8_t* dec = NULL;
        size_t dlen = 0;
        if (http_gunzip(final_body, final_len, &dec, &dlen, HTTP_MAX_BODY_SIZE) == 0) {
            kfree(final_body);
            final_body = dec;
            final_len  = dlen;
        }
    } else if (is_deflate && final_len >= 6) {
        uint8_t* dec = NULL;
        size_t dlen = 0;
        if (http_inflate_zlib(final_body, final_len, &dec, &dlen, HTTP_MAX_BODY_SIZE) == 0 ||
            http_inflate_raw(final_body, final_len, &dec, &dlen, HTTP_MAX_BODY_SIZE) == 0) {
            kfree(final_body);
            final_body = dec;
            final_len  = dlen;
        }
    }

    out->body     = final_body;
    out->body_len = final_len;
    out->ok       = 1;
    return 0;
}

int http_request(const char* url, const char* post_body, http_response_t* out,
                 http_progress_cb_t progress_cb) {
    if (!url || !out) return -1;
    memset(out, 0, sizeof(http_response_t));
    unsigned int start_ticks = timer_get_ticks();

    char cur_url[HTTP_MAX_URL];
    strncpy(cur_url, url, sizeof(cur_url) - 1);
    cur_url[sizeof(cur_url) - 1] = '\0';

    const char* cur_post = post_body;
    for (int hop = 0; hop < 5; hop++) {
        char loc[HTTP_MAX_URL];
        loc[0] = '\0';
        out->status_code = 0;
        out->error_msg[0] = '\0';

        int rc = http_fetch_once(cur_url, cur_post, out, loc, sizeof(loc), progress_cb);
        if (rc == 0) {
            strncpy(out->final_url, cur_url, sizeof(out->final_url) - 1);
            out->elapsed_ms = (timer_get_ticks() - start_ticks) * 10;
            return 0;
        }
        if (rc == 1 && loc[0] != '\0') {
            char next_url[HTTP_MAX_URL];
            http_resolve_url(cur_url, loc, next_url, sizeof(next_url));
            strncpy(cur_url, next_url, sizeof(cur_url) - 1);
            cur_url[sizeof(cur_url) - 1] = '\0';
            if (out->status_code == 301 || out->status_code == 302 || out->status_code == 303) {
                cur_post = NULL; // RFC: redirect 301/302/303 muda POST para GET
            }
            continue;
        }
        strncpy(out->final_url, cur_url, sizeof(out->final_url) - 1);
        out->elapsed_ms = (timer_get_ticks() - start_ticks) * 10;
        return rc;
    }

    strcpy(out->error_msg, "Muitos redirecionamentos (max 5)");
    out->elapsed_ms = (timer_get_ticks() - start_ticks) * 10;
    return -20;
}

int http_get(const char* url, http_response_t* out, http_progress_cb_t progress_cb) {
    return http_request(url, NULL, out, progress_cb);
}

void http_response_free(http_response_t* resp) {
    if (!resp) return;
    if (resp->body) {
        kfree(resp->body);
        resp->body = NULL;
    }
    resp->body_len = 0;
}
