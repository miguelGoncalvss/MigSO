#include <search/migsearch.h>
#include <net/http.h>
#include <net/net.h>
#include <fs/migfs.h>
#include <kernel/kheap.h>
#include <drivers/keyboard.h>
#include <arch/i386/timer.h>
#include <libc/string.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>

// ============================================================
// Extracao de Texto, Titulo e Links (<a href>) de HTML
// ============================================================

#define CRAWL_MAX_LINKS_PER_PAGE  32
#define CRAWL_MAX_FRONTIER        64
#define CRAWL_MAX_SEEN            128
#define CRAWL_MAX_ROBOTS_RULES    16
#define CRAWL_MAX_PENDING_EDGES   256

typedef struct {
    char     url[MIGSEARCH_URL_LEN];
    uint8_t  depth;
} crawl_frontier_item_t;

typedef struct {
    int  src_doc_id;
    char dst_url[MIGSEARCH_URL_LEN];
} crawl_pending_edge_t;

typedef struct {
    char host[128];
    char rules[CRAWL_MAX_ROBOTS_RULES][64];
    int  rule_count;
} crawl_robots_t;

static int ci_has_str(const char* hay, const char* needle) {
    if (!hay || !needle) return 0;
    size_t nlen = strlen(needle);
    for (size_t i = 0; hay[i]; i++) {
        size_t j = 0;
        while (j < nlen && hay[i + j]) {
            char a = hay[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

static void normalize_crawl_url(const char* in, char* out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!in) return;
    while (*in == ' ' || *in == '\t') in++;

    size_t pos = 0;
    while (*in && *in != '#' && *in != ' ' && *in != '\r' && *in != '\n' && pos + 1 < out_sz) {
        out[pos++] = *in++;
    }
    out[pos] = '\0';

    // Remove barra final redundante apos caminho nao-raiz (ex: http://host/abc/ -> mantem se for so http://host/)
    if (pos > 8) {
        char* scheme_end = strstr(out, "://");
        if (scheme_end) {
            char* first_slash = strchr(scheme_end + 3, '/');
            if (!first_slash && pos + 1 < out_sz) {
                out[pos++] = '/';
                out[pos] = '\0';
            }
        }
    }
}

static char decode_html_entity(const char* s, size_t rem, size_t* consumed) {
    *consumed = 1;
    if (rem < 3 || s[0] != '&') return '&';
    size_t semi = 1;
    while (semi < rem && semi < 10 && s[semi] != ';' && s[semi] != ' ') semi++;
    if (semi >= rem || s[semi] != ';') return '&';

    *consumed = semi + 1;
    if (semi == 4 && strncasecmp(s + 1, "amp", 3) == 0)  return '&';
    if (semi == 3 && strncasecmp(s + 1, "lt", 2) == 0)   return '<';
    if (semi == 3 && strncasecmp(s + 1, "gt", 2) == 0)   return '>';
    if (semi == 5 && strncasecmp(s + 1, "quot", 4) == 0) return '"';
    if (semi == 5 && strncasecmp(s + 1, "apos", 4) == 0) return '\'';
    if (semi == 5 && strncasecmp(s + 1, "nbsp", 4) == 0) return ' ';
    if (semi >= 3 && s[1] == '#') {
        int val = 0;
        if (s[2] == 'x' || s[2] == 'X') {
            for (size_t k = 3; k < semi; k++) {
                char c = s[k];
                int d = (c >= '0' && c <= '9') ? (c - '0') :
                        (c >= 'a' && c <= 'f') ? (c - 'a' + 10) :
                        (c >= 'A' && c <= 'F') ? (c - 'A' + 10) : -1;
                if (d < 0) break;
                val = (val << 4) | d;
            }
        } else {
            for (size_t k = 2; k < semi && s[k] >= '0' && s[k] <= '9'; k++) {
                val = val * 10 + (s[k] - '0');
            }
        }
        if (val >= 32 && val <= 126) return (char)val;
        return ' ';
    }
    return ' ';
}

static int extract_href_attr(const char* tag, char* out, size_t out_sz) {
    out[0] = '\0';
    const char* p = tag;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char* kstart = p;
        while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '>') p++;
        size_t klen = (size_t)(p - kstart);
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '=') {
            while (*p && *p != ' ' && *p != '\t') p++;
            continue;
        }
        p++;
        while (*p == ' ' || *p == '\t') p++;

        char q = 0;
        if (*p == '"' || *p == '\'') q = *p++;
        const char* vstart = p;
        if (q) {
            while (*p && *p != q) p++;
        } else {
            while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '>') p++;
        }
        size_t vlen = (size_t)(p - vstart);
        if (q && *p == q) p++;

        if (klen == 4 && strncasecmp(kstart, "href", 4) == 0) {
            if (vlen >= out_sz) vlen = out_sz - 1;
            memcpy(out, vstart, vlen);
            out[vlen] = '\0';
            return 1;
        }
    }
    return 0;
}

static int extract_html_content(const char* base_url, const char* html, size_t len,
                                char* out_title, size_t title_sz,
                                char* out_text, size_t text_sz, size_t* out_text_len,
                                char out_links[][MIGSEARCH_URL_LEN], int max_links, int* out_link_count) {
    if (out_title && title_sz > 0) out_title[0] = '\0';
    if (out_text && text_sz > 0) out_text[0] = '\0';
    if (out_text_len) *out_text_len = 0;
    if (out_link_count) *out_link_count = 0;
    if (!html || len == 0) return -1;

    size_t tpos = 0;
    size_t title_pos = 0;
    int in_skip = 0;
    char skip_tag[16] = "";
    int in_title = 0;
    int last_space = 1;

    size_t i = 0;
    while (i < len) {
        if (html[i] == '<') {
            // Comentario <!-- ... -->
            if (i + 3 < len && html[i + 1] == '!' && html[i + 2] == '-' && html[i + 3] == '-') {
                i += 4;
                while (i + 2 < len && !(html[i] == '-' && html[i + 1] == '-' && html[i + 2] == '>')) i++;
                if (i + 2 < len) i += 3;
                continue;
            }

            size_t tag_start = i + 1;
            size_t tag_end = tag_start;
            char q = 0;
            while (tag_end < len) {
                char c = html[tag_end];
                if (q) { if (c == q) q = 0; }
                else {
                    if (c == '"' || c == '\'') q = c;
                    else if (c == '>') break;
                }
                tag_end++;
            }
            if (tag_end >= len) break;

            char tag_raw[320];
            size_t tlen = tag_end - tag_start;
            if (tlen >= sizeof(tag_raw)) tlen = sizeof(tag_raw) - 1;
            memcpy(tag_raw, html + tag_start, tlen);
            tag_raw[tlen] = '\0';
            i = tag_end + 1;

            const char* tp = tag_raw;
            while (*tp == ' ' || *tp == '\t') tp++;
            int is_close = 0;
            if (*tp == '/') { is_close = 1; tp++; }

            char tname[16];
            size_t tn = 0;
            while (*tp && *tp != ' ' && *tp != '\t' && *tp != '\n' && *tp != '\r' && *tp != '/' && tn + 1 < sizeof(tname)) {
                char c = *tp++;
                if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                tname[tn++] = c;
            }
            tname[tn] = '\0';

            if (in_skip) {
                if (is_close && strcmp(tname, skip_tag) == 0) in_skip = 0;
                continue;
            }

            if (!is_close && (strcmp(tname, "script") == 0 || strcmp(tname, "style") == 0 ||
                              strcmp(tname, "noscript") == 0 || strcmp(tname, "svg") == 0)) {
                in_skip = 1;
                strncpy(skip_tag, tname, sizeof(skip_tag) - 1);
                continue;
            }

            if (strcmp(tname, "title") == 0) {
                in_title = !is_close;
                continue;
            }

            // Extrai links <a href="..."> se solicitado pelo crawler
            if (!is_close && strcmp(tname, "a") == 0 && out_links && out_link_count && *out_link_count < max_links) {
                char raw_href[MIGSEARCH_URL_LEN];
                if (extract_href_attr(tp, raw_href, sizeof(raw_href)) && raw_href[0] &&
                    raw_href[0] != '#' &&
                    strncasecmp(raw_href, "javascript:", 11) != 0 &&
                    strncasecmp(raw_href, "mailto:", 7) != 0 &&
                    strncasecmp(raw_href, "tel:", 4) != 0) {
                    char resolved[MIGSEARCH_URL_LEN];
                    char norm[MIGSEARCH_URL_LEN];
                    http_resolve_url(base_url, raw_href, resolved, sizeof(resolved));
                    normalize_crawl_url(resolved, norm, sizeof(norm));
                    if (strncasecmp(norm, "http://", 7) == 0 || strncasecmp(norm, "https://", 8) == 0) {
                        // Evita duplicata na mesma pagina
                        int dup = 0;
                        for (int k = 0; k < *out_link_count; k++) {
                            if (strcmp(out_links[k], norm) == 0) { dup = 1; break; }
                        }
                        if (!dup) {
                            strncpy(out_links[*out_link_count], norm, MIGSEARCH_URL_LEN - 1);
                            out_links[*out_link_count][MIGSEARCH_URL_LEN - 1] = '\0';
                            (*out_link_count)++;
                        }
                    }
                }
            }

            // Separa palavras em fronteiras de tags de bloco
            if (!last_space && tpos + 1 < text_sz) {
                out_text[tpos++] = ' ';
                last_space = 1;
            }
            continue;
        }

        if (in_skip) {
            i++;
            continue;
        }

        char ch;
        if (html[i] == '&') {
            size_t c = 1;
            ch = decode_html_entity(html + i, len - i, &c);
            i += c;
        } else {
            size_t c = 1;
            ch = msearch_utf8_to_ascii((const uint8_t*)html + i, len - i, &c);
            i += c;
        }

        if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
        if ((unsigned char)ch < 32 || (unsigned char)ch > 126) ch = ' ';

        if (in_title) {
            if (out_title && title_pos + 1 < title_sz) {
                if (ch == ' ' && (title_pos == 0 || out_title[title_pos - 1] == ' ')) continue;
                out_title[title_pos++] = ch;
                out_title[title_pos] = '\0';
            }
            continue;
        }

        if (ch == ' ') {
            if (last_space) continue;
            last_space = 1;
        } else {
            last_space = 0;
        }

        if (tpos + 1 < text_sz) {
            out_text[tpos++] = ch;
        }
    }

    if (out_text && text_sz > 0) out_text[tpos] = '\0';
    if (out_text_len) *out_text_len = tpos;
    if (out_title && title_pos > 0) {
        while (title_pos > 0 && out_title[title_pos - 1] == ' ') out_title[--title_pos] = '\0';
    }
    return 0;
}

int migsearch_index_html(const char* url, const char* fallback_title,
                         const char* html, size_t html_len,
                         uint8_t src_type, uint8_t depth) {
    if (!url || !html || html_len == 0) return -1;

    size_t cap = (html_len < 65536) ? (html_len + 64) : 65536;
    char* plain = (char*)kmalloc(cap);
    if (!plain) return -2;

    char title[MIGSEARCH_TITLE_LEN];
    size_t plen = 0;
    extract_html_content(url, html, html_len, title, sizeof(title),
                         plain, cap, &plen, NULL, 0, NULL);

    const char* use_title = title[0] ? title : (fallback_title && fallback_title[0] ? fallback_title : url);
    int doc_id = migsearch_index_document(url, use_title, plain, plen, src_type, depth);
    kfree(plain);
    return doc_id;
}

// ============================================================
// Indexador de Arquivos Locais do MIGFS
// ============================================================

static int is_text_migfs_file(const migfs_file_t* f) {
    if (!f || !f->in_use || !f->data || f->size == 0) return 0;
    if (f->flags & MIGFS_FILE_DIRECTORY) return 0;

    // Ignora indice proprio, saves, ROMs, WADs e binarios
    if (strcasecmp(f->name, MIGSEARCH_IDX_FILE) == 0) return 0;
    if (ci_has_str(f->name, ".sav") || ci_has_str(f->name, ".gb") ||
        ci_has_str(f->name, ".wad") || ci_has_str(f->name, ".bin") ||
        ci_has_str(f->name, ".bmp") || ci_has_str(f->name, ".png") ||
        ci_has_str(f->name, ".gif")) {
        return 0;
    }

    // Heuristica de binario: verifica primeiros 128 bytes
    size_t check = (f->size < 128) ? f->size : 128;
    size_t non_text = 0;
    for (size_t i = 0; i < check; i++) {
        uint8_t b = (uint8_t)f->data[i];
        if (b == 0) return 0;
        if (b < 9 || (b > 13 && b < 32)) non_text++;
    }
    if (non_text * 8 > check) return 0;
    return 1;
}

int migsearch_index_migfs(void) {
    if (!migsearch_is_ready() && migsearch_init() != 0) return -1;

    int count = 0;
    for (size_t i = 0; i < MIGFS_MAX_FILES; i++) {
        migfs_file_t* f = migfs_get_file_by_index(i);
        if (!is_text_migfs_file(f)) continue;

        char vurl[MIGSEARCH_URL_LEN];
        const char* clean = (f->name[0] == '/') ? (f->name + 1) : f->name;
        snprintf(vurl, sizeof(vurl), "migfs:///%s", clean);

        int is_html = (ci_has_str(f->name, ".htm") || ci_has_str(f->name, ".html"));
        int rc;
        if (is_html) {
            rc = migsearch_index_html(vurl, clean, f->data, f->size, MSEARCH_SRC_MIGFS, 0);
        } else {
            rc = migsearch_index_document(vurl, clean, f->data, f->size, MSEARCH_SRC_MIGFS, 0);
        }
        if (rc >= 0) count++;
    }
    return count;
}

// ============================================================
// Parser Leve de robots.txt (User-agent: * + Disallow:)
// ============================================================

static void robots_fetch(const char* seed_url, crawl_robots_t* rb) {
    memset(rb, 0, sizeof(*rb));
    http_url_t u;
    if (http_parse_url(seed_url, &u) != 0) return;

    strncpy(rb->host, u.host, sizeof(rb->host) - 1);

    char rurl[256];
    if ((!u.is_https && u.port != 80) || (u.is_https && u.port != 443)) {
        snprintf(rurl, sizeof(rurl), "%s://%s:%u/robots.txt",
                 u.is_https ? "https" : "http", u.host, (unsigned int)u.port);
    } else {
        snprintf(rurl, sizeof(rurl), "%s://%s/robots.txt",
                 u.is_https ? "https" : "http", u.host);
    }

    http_response_t resp;
    if (http_get(rurl, &resp, NULL) == 0 && resp.ok && resp.status_code == 200 && resp.body && resp.body_len > 0) {
        int in_star = 0;
        const char* p = (const char*)resp.body;
        const char* end = p + resp.body_len;
        while (p < end && rb->rule_count < CRAWL_MAX_ROBOTS_RULES) {
            const char* nl = p;
            while (nl < end && *nl != '\n' && *nl != '\r') nl++;
            size_t llen = (size_t)(nl - p);
            char line[128];
            if (llen >= sizeof(line)) llen = sizeof(line) - 1;
            memcpy(line, p, llen);
            line[llen] = '\0';

            // Remove comentario '#'
            char* hash = strchr(line, '#');
            if (hash) *hash = '\0';

            char* lp = line;
            while (*lp == ' ' || *lp == '\t') lp++;

            if (strncasecmp(lp, "User-agent:", 11) == 0) {
                char* ua = lp + 11;
                while (*ua == ' ' || *ua == '\t') ua++;
                in_star = (ua[0] == '*') ? 1 : 0;
            } else if (in_star && strncasecmp(lp, "Disallow:", 9) == 0) {
                char* path = lp + 9;
                while (*path == ' ' || *path == '\t') path++;
                // Trim trailing space
                size_t pl = strlen(path);
                while (pl > 0 && (path[pl - 1] == ' ' || path[pl - 1] == '\t')) path[--pl] = '\0';
                if (pl > 0) {
                    strncpy(rb->rules[rb->rule_count], path, 63);
                    rb->rules[rb->rule_count][63] = '\0';
                    rb->rule_count++;
                }
            }

            p = nl;
            while (p < end && (*p == '\n' || *p == '\r')) p++;
        }
    }
    http_response_free(&resp);
}

static int robots_is_disallowed(const crawl_robots_t* rb, const char* url) {
    if (!rb || rb->rule_count == 0) return 0;
    http_url_t u;
    if (http_parse_url(url, &u) != 0) return 0;
    if (strcasecmp(u.host, rb->host) != 0) return 0;

    for (int i = 0; i < rb->rule_count; i++) {
        size_t rlen = strlen(rb->rules[i]);
        if (rlen > 0 && strncmp(u.path, rb->rules[i], rlen) == 0) {
            return 1;
        }
    }
    return 0;
}

static int check_user_abort(void) {
    key_event_t ev;
    while (keyboard_poll_event(&ev)) {
        if (ev.pressed && (ev.key == KEY_ESCAPE || (ev.ctrl && (ev.key == 'c' || ev.key == 'C')))) {
            return 1;
        }
    }
    return 0;
}

static int is_crawlable_url_ext(const char* url) {
    if (ci_has_str(url, ".png") || ci_has_str(url, ".jpg") || ci_has_str(url, ".jpeg") ||
        ci_has_str(url, ".gif") || ci_has_str(url, ".bmp") || ci_has_str(url, ".ico") ||
        ci_has_str(url, ".pdf") || ci_has_str(url, ".zip") || ci_has_str(url, ".tar") ||
        ci_has_str(url, ".gz")  || ci_has_str(url, ".mp4") || ci_has_str(url, ".mp3") ||
        ci_has_str(url, ".css") || ci_has_str(url, ".js")  || ci_has_str(url, ".svg")) {
        return 0;
    }
    return 1;
}

// ============================================================
// Mini-Crawler Bare-Metal BFS (migCrawler)
// ============================================================

int migsearch_crawl(const char* seed_url, int max_depth, int max_pages,
                    int allow_external, msearch_crawl_stats_t* out_stats,
                    msearch_crawl_cb_t cb) {
    msearch_crawl_stats_t local_st;
    memset(&local_st, 0, sizeof(local_st));

    if (!migsearch_is_ready() && migsearch_init() != 0) {
        strcpy(local_st.last_error, "Falha ao inicializar migSearch");
        if (out_stats) *out_stats = local_st;
        return -1;
    }
    if (!seed_url || !seed_url[0]) {
        strcpy(local_st.last_error, "URL semente vazia");
        if (out_stats) *out_stats = local_st;
        return -1;
    }

    if (max_depth < 0) max_depth = 0;
    if (max_depth > 2) max_depth = 2;
    if (max_pages < 1) max_pages = 1;
    if (max_pages > 32) max_pages = 32;

    uint32_t t0 = get_uptime_ms();

    char norm_seed[MIGSEARCH_URL_LEN];
    char pref_seed[MIGSEARCH_URL_LEN];
    if (strncasecmp(seed_url, "http://", 7) != 0 && strncasecmp(seed_url, "https://", 8) != 0) {
        snprintf(pref_seed, sizeof(pref_seed), "http://%s", seed_url);
    } else {
        strncpy(pref_seed, seed_url, sizeof(pref_seed) - 1);
        pref_seed[sizeof(pref_seed) - 1] = '\0';
    }
    normalize_crawl_url(pref_seed, norm_seed, sizeof(norm_seed));

    http_url_t seed_u;
    if (http_parse_url(norm_seed, &seed_u) != 0) {
        strcpy(local_st.last_error, "URL invalida");
        if (out_stats) *out_stats = local_st;
        return -2;
    }

    // Aloca estruturas temporarias no KHeap
    crawl_frontier_item_t* frontier = (crawl_frontier_item_t*)kcalloc(CRAWL_MAX_FRONTIER, sizeof(crawl_frontier_item_t));
    uint32_t*              seen     = (uint32_t*)kcalloc(CRAWL_MAX_SEEN, sizeof(uint32_t));
    crawl_pending_edge_t*  edges    = (crawl_pending_edge_t*)kcalloc(CRAWL_MAX_PENDING_EDGES, sizeof(crawl_pending_edge_t));
    crawl_robots_t*        robots   = (crawl_robots_t*)kcalloc(1, sizeof(crawl_robots_t));
    char (*page_links)[MIGSEARCH_URL_LEN] = (char (*)[MIGSEARCH_URL_LEN])kcalloc(CRAWL_MAX_LINKS_PER_PAGE, MIGSEARCH_URL_LEN);

    if (!frontier || !seen || !edges || !robots || !page_links) {
        if (frontier) kfree(frontier);
        if (seen) kfree(seen);
        if (edges) kfree(edges);
        if (robots) kfree(robots);
        if (page_links) kfree(page_links);
        strcpy(local_st.last_error, "Sem memoria no KHeap para o crawler");
        if (out_stats) *out_stats = local_st;
        return -3;
    }

    // Baixa robots.txt apenas quando ha profundidade > 0
    if (max_depth > 0) {
        robots_fetch(norm_seed, robots);
    }

    int q_head = 0, q_tail = 0;
    int seen_count = 0;
    int pending_edge_count = 0;

    strncpy(frontier[q_tail].url, norm_seed, MIGSEARCH_URL_LEN - 1);
    frontier[q_tail].depth = 0;
    q_tail++;
    seen[seen_count++] = msearch_fnv1a_32(norm_seed);

    while (q_head < q_tail && local_st.pages_fetched < max_pages) {
        if (check_user_abort()) {
            local_st.aborted = 1;
            break;
        }

        crawl_frontier_item_t cur = frontier[q_head++];

        if (robots_is_disallowed(robots, cur.url)) {
            local_st.robots_blocked++;
            if (cb) cb(local_st.pages_fetched, max_pages, cur.url, 0, 0, "bloqueado por robots.txt");
            continue;
        }

        http_response_t resp;
        int rc = http_get(cur.url, &resp, NULL);
        local_st.pages_fetched++;

        if (rc != 0 || !resp.ok || !resp.body || resp.body_len == 0) {
            local_st.pages_skipped++;
            strncpy(local_st.last_error, resp.error_msg[0] ? resp.error_msg : "Falha HTTP/TLS",
                    sizeof(local_st.last_error) - 1);
            if (cb) cb(local_st.pages_fetched, max_pages, cur.url, resp.status_code, 0,
                       resp.error_msg[0] ? resp.error_msg : "erro rede");
            http_response_free(&resp);
            continue;
        }

        // Aceita apenas HTML ou texto puro
        int is_html = (!resp.content_type[0] || ci_has_str(resp.content_type, "text/html") ||
                       ci_has_str(resp.content_type, "xhtml"));
        int is_plain = ci_has_str(resp.content_type, "text/plain");
        if (!is_html && !is_plain) {
            local_st.pages_skipped++;
            if (cb) cb(local_st.pages_fetched, max_pages, cur.url, resp.status_code, 0, "nao-texto ignorado");
            http_response_free(&resp);
            continue;
        }

        char final_norm[MIGSEARCH_URL_LEN];
        normalize_crawl_url(resp.final_url[0] ? resp.final_url : cur.url, final_norm, sizeof(final_norm));

        int doc_id = -1;
        int link_cnt = 0;

        if (is_html) {
            size_t cap = (resp.body_len < 65536) ? (resp.body_len + 64) : 65536;
            char* plain = (char*)kmalloc(cap);
            if (plain) {
                char title[MIGSEARCH_TITLE_LEN];
                size_t plen = 0;
                extract_html_content(final_norm, (const char*)resp.body, resp.body_len,
                                     title, sizeof(title), plain, cap, &plen,
                                     page_links, CRAWL_MAX_LINKS_PER_PAGE, &link_cnt);
                doc_id = migsearch_index_document(final_norm, title[0] ? title : final_norm,
                                                  plain, plen, MSEARCH_SRC_CRAWL, cur.depth);
                kfree(plain);
            }
        } else {
            doc_id = migsearch_index_document(final_norm, final_norm,
                                              (const char*)resp.body, resp.body_len,
                                              MSEARCH_SRC_CRAWL, cur.depth);
        }

        if (doc_id >= 0) {
            local_st.pages_indexed++;
            const msearch_doc_t* d = migsearch_get_doc(doc_id);
            int toks = d ? (int)d->token_count : 0;
            if (cb) cb(local_st.pages_fetched, max_pages, final_norm, resp.status_code, toks,
                       resp.is_https ? "HTTPS OK" : "HTTP OK");

            // Registra outlinks descobertos e enfileira na fronteira BFS se depth < max_depth
            for (int li = 0; li < link_cnt; li++) {
                local_st.links_discovered++;

                if (pending_edge_count < CRAWL_MAX_PENDING_EDGES) {
                    edges[pending_edge_count].src_doc_id = doc_id;
                    strncpy(edges[pending_edge_count].dst_url, page_links[li], MIGSEARCH_URL_LEN - 1);
                    pending_edge_count++;
                }

                if (cur.depth < (uint8_t)max_depth && q_tail < CRAWL_MAX_FRONTIER &&
                    is_crawlable_url_ext(page_links[li])) {
                    http_url_t lu;
                    if (http_parse_url(page_links[li], &lu) == 0) {
                        if (!allow_external && strcasecmp(lu.host, seed_u.host) != 0) continue;

                        uint32_t lh = msearch_fnv1a_32(page_links[li]);
                        int already = 0;
                        for (int s = 0; s < seen_count; s++) {
                            if (seen[s] == lh) { already = 1; break; }
                        }
                        if (!already && seen_count < CRAWL_MAX_SEEN) {
                            seen[seen_count++] = lh;
                            strncpy(frontier[q_tail].url, page_links[li], MIGSEARCH_URL_LEN - 1);
                            frontier[q_tail].depth = (uint8_t)(cur.depth + 1);
                            q_tail++;
                        }
                    }
                }
            }
        } else {
            local_st.pages_skipped++;
            if (cb) cb(local_st.pages_fetched, max_pages, final_norm, resp.status_code, 0, "indice cheio");
        }

        http_response_free(&resp);
    }

    // Resolve grafo de links e recalcula PageRank
    for (int e = 0; e < pending_edge_count; e++) {
        migsearch_link_graph_add_edge(edges[e].src_doc_id, edges[e].dst_url);
    }
    if (local_st.pages_indexed > 0) {
        migsearch_compute_pagerank();
        migsearch_save();
    }

    kfree(frontier);
    kfree(seen);
    kfree(edges);
    kfree(robots);
    kfree(page_links);

    local_st.elapsed_ms = get_uptime_ms() - t0;
    if (out_stats) *out_stats = local_st;
    return local_st.pages_indexed;
}
