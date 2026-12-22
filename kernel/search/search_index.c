#include <search/migsearch.h>
#include <fs/migfs.h>
#include <kernel/kheap.h>
#include <drivers/rtc.h>
#include <drivers/serial.h>
#include <arch/i386/timer.h>
#include <net/net_sec.h>
#include <libc/string.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>

// ============================================================
// Estruturas Internas em RAM (alocadas dinamicamente no KHeap)
// ============================================================

typedef struct {
    uint16_t doc_id;
    uint8_t  tf_body;
    uint8_t  tf_title;
    uint16_t first_pos;
    uint16_t pad;
    int32_t  next;
} msearch_posting_node_t;

typedef struct {
    uint32_t term_hash;
    int32_t  head_posting;
    uint16_t doc_freq;
    uint8_t  used;
    uint8_t  pad;
    char     term[MIGSEARCH_TERM_LEN];
} msearch_term_slot_t;

// Formato compacto para persistencia em disco (/migsearch.idx)
typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t doc_count;
    uint32_t term_count;
    uint32_t posting_count;
    uint32_t total_tokens;
    uint32_t checksum;
    uint32_t reserved;
} __attribute__((packed)) msearch_disk_header_t;

typedef struct {
    uint32_t term_hash;
    uint32_t posting_offset;
    uint16_t doc_freq;
    uint16_t pad;
    char     term[MIGSEARCH_TERM_LEN];
} __attribute__((packed)) msearch_disk_term_t;

typedef struct {
    uint16_t doc_id;
    uint8_t  tf_body;
    uint8_t  tf_title;
    uint16_t first_pos;
    uint16_t pad;
} __attribute__((packed)) msearch_disk_posting_t;

// Grafo de links leve para PageRank (arestas direcionadas)
#define MSEARCH_MAX_EDGES 1024

typedef struct {
    uint16_t src_doc;
    uint16_t dst_doc;
} msearch_edge_t;

static msearch_doc_t*          g_docs         = NULL;
static msearch_term_slot_t*    g_terms        = NULL;
static msearch_posting_node_t* g_postings     = NULL;
static msearch_edge_t*         g_edges        = NULL;

static int      g_ready         = 0;
static int      g_auto_index    = 1;
static uint32_t g_doc_count     = 0;
static uint32_t g_term_count    = 0;
static uint32_t g_posting_count = 0;
static uint32_t g_total_tokens  = 0;
static uint32_t g_edge_count    = 0;
static uint32_t g_disk_bytes    = 0;
static int      g_persisted     = 0;

// ============================================================
// Utilitarios Compartilhados (Hash, UTF-8, URL Decode, Escape)
// ============================================================

uint32_t msearch_fnv1a_32(const char* s) {
    uint32_t h = 2166136261U;
    if (!s) return h;
    while (*s) {
        h ^= (uint8_t)(*s++);
        h *= 16777619U;
    }
    return h;
}

static uint32_t checksum_fnv32_bytes(const uint8_t* data, size_t len) {
    uint32_t h = 2166136261U;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 16777619U;
    }
    return h;
}

static char to_lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') return (char)(c + 32);
    return c;
}

static int is_token_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}

char msearch_utf8_to_ascii(const uint8_t* s, size_t rem, size_t* consumed) {
    *consumed = 1;
    uint8_t b0 = s[0];
    if (b0 < 0x80) return (char)b0;

    if ((b0 & 0xE0) == 0xC0 && rem >= 2) {
        *consumed = 2;
        uint8_t b1 = s[1];
        if (b0 == 0xC3) {
            switch (b1) {
                case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: return 'a';
                case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: return 'A';
                case 0xA7: return 'c'; case 0x87: return 'C';
                case 0xA8: case 0xA9: case 0xAA: case 0xAB: return 'e';
                case 0x88: case 0x89: case 0x8A: case 0x8B: return 'E';
                case 0xAC: case 0xAD: case 0xAE: case 0xAF: return 'i';
                case 0x8C: case 0x8D: case 0x8E: case 0x8F: return 'I';
                case 0xB1: return 'n'; case 0x91: return 'N';
                case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: return 'o';
                case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: return 'O';
                case 0xB9: case 0xBA: case 0xBB: case 0xBC: return 'u';
                case 0x99: case 0x9A: case 0x9B: case 0x9C: return 'U';
                default: return ' ';
            }
        }
        if (b0 == 0xC2) {
            if (b1 == 0xA0) return ' ';
            if (b1 == 0xB7) return '-';
            return ' ';
        }
        return ' ';
    }
    if ((b0 & 0xF0) == 0xE0 && rem >= 3) {
        *consumed = 3;
        if (b0 == 0xE2 && s[1] == 0x80) {
            if (s[2] == 0x93 || s[2] == 0x94) return '-';
            if (s[2] == 0x98 || s[2] == 0x99) return '\'';
            if (s[2] == 0x9C || s[2] == 0x9D) return '"';
            if (s[2] == 0xA2) return '*';
        }
        return ' ';
    }
    if ((b0 & 0xF8) == 0xF0 && rem >= 4) {
        *consumed = 4;
        return ' ';
    }
    return ' ';
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void msearch_url_decode(const char* src, char* dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t pos = 0;
    while (*src && pos + 1 < dst_sz) {
        if (*src == '+') {
            dst[pos++] = ' ';
            src++;
        } else if (*src == '%' && src[1] && src[2]) {
            int hi = hex_val(src[1]);
            int lo = hex_val(src[2]);
            if (hi >= 0 && lo >= 0) {
                char decoded = (char)((hi << 4) | lo);
                if (decoded >= 32 && decoded <= 126) dst[pos++] = decoded;
                else dst[pos++] = ' ';
                src += 3;
            } else {
                dst[pos++] = *src++;
            }
        } else {
            dst[pos++] = *src++;
        }
    }
    dst[pos] = '\0';
}

void msearch_html_escape(const char* src, char* dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    dst[0] = '\0';
    if (!src) return;
    size_t pos = 0;
    while (*src && pos + 6 < dst_sz) {
        char c = *src++;
        if (c == '<')      { memcpy(dst + pos, "&lt;", 4);  pos += 4; }
        else if (c == '>') { memcpy(dst + pos, "&gt;", 4);  pos += 4; }
        else if (c == '&') { memcpy(dst + pos, "&amp;", 5); pos += 5; }
        else if (c == '"') { memcpy(dst + pos, "&quot;", 6); pos += 6; }
        else if ((unsigned char)c >= 32 && (unsigned char)c <= 126) {
            dst[pos++] = c;
        } else if (c == '\n' || c == '\r' || c == '\t') {
            dst[pos++] = ' ';
        }
    }
    dst[pos] = '\0';
}

// ============================================================
// Stopwords (PT-BR + EN) e Stemming Leve
// ============================================================

static int is_stopword(const char* w) {
    static const char* const sw[] = {
        // Portugues
        "de", "da", "do", "das", "dos", "em", "na", "no", "nas", "nos",
        "um", "uma", "uns", "umas", "os", "as", "ao", "aos", "que", "com",
        "por", "para", "sem", "sob", "como", "mais", "mas", "ou", "se",
        "sua", "seu", "suas", "seus", "ser", "sao", "foi", "era", "tem",
        "ter", "nao", "sim", "isso", "isto", "este", "esta", "esse", "essa",
        "pelo", "pela", "entre", "sobre", "ate", "muito", "tambem",
        // Ingles
        "the", "and", "for", "that", "this", "with", "from", "are", "was",
        "were", "have", "has", "had", "not", "but", "you", "your", "all",
        "can", "will", "into", "out", "its", "they", "their", "been", "being",
        "there", "which", "when", "where", "what", "who", "how", "more",
        "about", "than", "then", "also", "other", "into", "only", "such",
        "may", "use", "used", "using"
    };
    size_t n = sizeof(sw) / sizeof(sw[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(w, sw[i]) == 0) return 1;
    }
    return 0;
}

static void normalize_stem(char* tok) {
    size_t len = strlen(tok);
    // Stemming conservador: remove plural simples em palavras >= 5 chars
    // Preserva siglas/termos tecnicos terminados em "ss", "us", "is", "os", "tls", "https", "migfs"
    if (len >= 5 && tok[len - 1] == 's') {
        char prev = tok[len - 2];
        if (prev != 's' && prev != 'u' && prev != 'i' && prev != 'o' &&
            strcmp(tok, "https") != 0 && strcmp(tok, "migfs") != 0 &&
            strcmp(tok, "migos") != 0 && strcmp(tok, "linux") != 0) {
            tok[len - 1] = '\0';
        }
    }
}

// ============================================================
// Matematica em Ponto Fixo Inteiro (Q10 = escala 1024, sem libm)
// ============================================================

// Aproxima ln(x) em Q10 dado x em Q10 (x >= 1024, ou seja, x >= 1.0)
static uint32_t fixed_ln_q10(uint32_t x_q10) {
    if (x_q10 <= 1024U) return 0;

    // Encontra MSB (maior bit ativo)
    int msb = 0;
    uint32_t tmp = x_q10;
    while (tmp > 1U) {
        tmp >>= 1;
        msb++;
    }

    // Parte inteira de log2(x) em Q10
    uint32_t int_log2_q10 = (uint32_t)(msb - 10) << 10;

    // Parte fracionaria f = (x / 2^msb) - 1 em Q10 [0..1023]
    uint32_t rem = x_q10 - (1U << msb);
    uint32_t f_q10;
    if (msb >= 10) {
        f_q10 = rem >> (msb - 10);
    } else {
        f_q10 = rem << (10 - msb);
    }
    if (f_q10 > 1023U) f_q10 = 1023U;

    // log2(1 + f) ~= f * (1.4427 - 0.4427 * f) em Q10
    // 1.4427 * 1024 = 1477; 0.4427 * 1024 = 453
    uint32_t coef = 1477U - ((453U * f_q10) >> 10);
    uint32_t frac_log2_q10 = (f_q10 * coef) >> 10;
    uint32_t log2_q10 = int_log2_q10 + frac_log2_q10;

    // ln(x) = log2(x) * ln(2), ln(2) ~= 710 / 1024
    return (log2_q10 * 710U) >> 10;
}

// ============================================================
// Tabela Hash de Termos (Open Addressing Linear Probing)
// ============================================================

static int term_find_slot(const char* term, uint32_t h, int create) {
    uint32_t mask = MIGSEARCH_HASH_SIZE - 1;
    uint32_t idx = h & mask;
    for (uint32_t step = 0; step < MIGSEARCH_HASH_SIZE; step++) {
        uint32_t slot = (idx + step) & mask;
        if (!g_terms[slot].used) {
            if (!create || g_term_count >= MIGSEARCH_MAX_TERMS) return -1;
            g_terms[slot].used = 1;
            g_terms[slot].term_hash = h;
            g_terms[slot].head_posting = -1;
            g_terms[slot].doc_freq = 0;
            strncpy(g_terms[slot].term, term, MIGSEARCH_TERM_LEN - 1);
            g_terms[slot].term[MIGSEARCH_TERM_LEN - 1] = '\0';
            g_term_count++;
            return (int)slot;
        }
        if (g_terms[slot].term_hash == h && strcmp(g_terms[slot].term, term) == 0) {
            return (int)slot;
        }
    }
    return -1;
}

static void add_posting(int term_slot, uint16_t doc_id, int is_title, uint16_t pos) {
    if (term_slot < 0) return;
    int32_t p = g_terms[term_slot].head_posting;

    // Se o head ja pertence a este doc_id (caso comum durante indexacao sequencial), atualiza O(1)!
    if (p >= 0 && g_postings[p].doc_id == doc_id) {
        if (is_title) {
            if (g_postings[p].tf_title < 255) g_postings[p].tf_title++;
        } else {
            if (g_postings[p].tf_body < 255) g_postings[p].tf_body++;
        }
        if (pos < g_postings[p].first_pos) g_postings[p].first_pos = pos;
        return;
    }

    // Verifica se ja existe na lista (caso raro fora de ordem)
    while (p >= 0) {
        if (g_postings[p].doc_id == doc_id) {
            if (is_title) {
                if (g_postings[p].tf_title < 255) g_postings[p].tf_title++;
            } else {
                if (g_postings[p].tf_body < 255) g_postings[p].tf_body++;
            }
            if (pos < g_postings[p].first_pos) g_postings[p].first_pos = pos;
            return;
        }
        p = g_postings[p].next;
    }

    if (g_posting_count >= MIGSEARCH_MAX_POSTINGS) return;

    int32_t ni = (int32_t)g_posting_count++;
    g_postings[ni].doc_id = doc_id;
    g_postings[ni].tf_body = is_title ? 0 : 1;
    g_postings[ni].tf_title = is_title ? 1 : 0;
    g_postings[ni].first_pos = pos;
    g_postings[ni].pad = 0;
    g_postings[ni].next = g_terms[term_slot].head_posting;
    g_terms[term_slot].head_posting = ni;
    g_terms[term_slot].doc_freq++;
}

// Desvincula postings antigos de um doc_id quando ele e reindexado
static void remove_doc_postings(uint16_t doc_id) {
    for (uint32_t s = 0; s < MIGSEARCH_HASH_SIZE; s++) {
        if (!g_terms[s].used || g_terms[s].head_posting < 0) continue;
        int32_t prev = -1;
        int32_t cur = g_terms[s].head_posting;
        while (cur >= 0) {
            int32_t nxt = g_postings[cur].next;
            if (g_postings[cur].doc_id == doc_id) {
                if (prev < 0) g_terms[s].head_posting = nxt;
                else          g_postings[prev].next = nxt;
                if (g_terms[s].doc_freq > 0) g_terms[s].doc_freq--;
            } else {
                prev = cur;
            }
            cur = nxt;
        }
    }
}

// ============================================================
// Ciclo de Vida & Estatisticas
// ============================================================

int migsearch_init(void) {
    if (g_ready) return 0;

    g_docs     = (msearch_doc_t*)kcalloc(MIGSEARCH_MAX_DOCS, sizeof(msearch_doc_t));
    g_terms    = (msearch_term_slot_t*)kcalloc(MIGSEARCH_HASH_SIZE, sizeof(msearch_term_slot_t));
    g_postings = (msearch_posting_node_t*)kcalloc(MIGSEARCH_MAX_POSTINGS, sizeof(msearch_posting_node_t));
    g_edges    = (msearch_edge_t*)kcalloc(MSEARCH_MAX_EDGES, sizeof(msearch_edge_t));

    if (!g_docs || !g_terms || !g_postings || !g_edges) {
        if (g_docs)     { kfree(g_docs);     g_docs = NULL; }
        if (g_terms)    { kfree(g_terms);    g_terms = NULL; }
        if (g_postings) { kfree(g_postings); g_postings = NULL; }
        if (g_edges)    { kfree(g_edges);    g_edges = NULL; }
        return -1;
    }

    g_doc_count = 0;
    g_term_count = 0;
    g_posting_count = 0;
    g_total_tokens = 0;
    g_edge_count = 0;
    g_disk_bytes = 0;
    g_persisted = 0;
    g_ready = 1;

    // Tenta carregar indice persistido do MIGFS (/migsearch.idx)
    if (migsearch_load() == 0) {
        klog("SEARCH", "Indice /migsearch.idx carregado com sucesso.");
    } else {
        // Primeira execucao: indexa arquivos locais de texto do MIGFS
        int n = migsearch_index_migfs();
        if (n > 0) {
            klog("SEARCH", "Arquivos locais do MIGFS indexados no migSearch.");
        }
    }
    return 0;
}

int migsearch_is_ready(void) {
    return g_ready;
}

void migsearch_clear(void) {
    if (!g_ready) return;
    memset(g_docs, 0, MIGSEARCH_MAX_DOCS * sizeof(msearch_doc_t));
    memset(g_terms, 0, MIGSEARCH_HASH_SIZE * sizeof(msearch_term_slot_t));
    memset(g_postings, 0, MIGSEARCH_MAX_POSTINGS * sizeof(msearch_posting_node_t));
    memset(g_edges, 0, MSEARCH_MAX_EDGES * sizeof(msearch_edge_t));
    g_doc_count = 0;
    g_term_count = 0;
    g_posting_count = 0;
    g_total_tokens = 0;
    g_edge_count = 0;
    g_persisted = 0;
}

void migsearch_set_auto_index(int enabled) {
    g_auto_index = enabled ? 1 : 0;
}

int migsearch_get_auto_index(void) {
    return g_auto_index;
}

void migsearch_get_stats(msearch_stats_t* out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->initialized = g_ready;
    out->auto_index = g_auto_index;
    if (!g_ready) return;

    uint32_t local_d = 0, web_d = 0, crawl_d = 0, active_d = 0;
    uint32_t active_postings = 0;
    for (uint32_t i = 0; i < g_doc_count; i++) {
        if (!g_docs[i].active) continue;
        active_d++;
        if (g_docs[i].src_type == MSEARCH_SRC_MIGFS) local_d++;
        else if (g_docs[i].src_type == MSEARCH_SRC_WEB_VISIT) web_d++;
        else if (g_docs[i].src_type == MSEARCH_SRC_CRAWL) crawl_d++;
    }
    for (uint32_t s = 0; s < MIGSEARCH_HASH_SIZE; s++) {
        if (g_terms[s].used) active_postings += g_terms[s].doc_freq;
    }

    out->doc_count = active_d;
    out->local_docs = local_d;
    out->web_docs = web_d;
    out->crawl_docs = crawl_d;
    out->term_count = g_term_count;
    out->posting_count = active_postings;
    out->total_tokens = g_total_tokens;
    out->avg_doc_len = (active_d > 0) ? (g_total_tokens / active_d) : 0;
    out->ram_bytes = (uint32_t)(MIGSEARCH_MAX_DOCS * sizeof(msearch_doc_t) +
                                MIGSEARCH_HASH_SIZE * sizeof(msearch_term_slot_t) +
                                MIGSEARCH_MAX_POSTINGS * sizeof(msearch_posting_node_t) +
                                MSEARCH_MAX_EDGES * sizeof(msearch_edge_t));

    migfs_file_t* idx_f = migfs_open(MIGSEARCH_IDX_FILE);
    if (idx_f) {
        out->disk_bytes = idx_f->size;
        out->persisted = 1;
    } else {
        out->disk_bytes = g_disk_bytes;
        out->persisted = g_persisted;
    }
}

const msearch_doc_t* migsearch_get_doc(int doc_id) {
    if (!g_ready || doc_id < 0 || (uint32_t)doc_id >= g_doc_count) return NULL;
    if (!g_docs[doc_id].active) return NULL;
    return &g_docs[doc_id];
}

int migsearch_find_doc_by_url(const char* url) {
    if (!g_ready || !url || !url[0]) return -1;
    uint32_t h = msearch_fnv1a_32(url);
    for (uint32_t i = 0; i < g_doc_count; i++) {
        if (g_docs[i].active && g_docs[i].url_hash == h && strcmp(g_docs[i].url, url) == 0) {
            return (int)i;
        }
    }
    return -1;
}

// ============================================================
// Indexacao de Texto Plano (Tokenizacao + Postings + Snippet)
// ============================================================

static uint16_t index_text_stream(const char* text, size_t len, uint16_t doc_id, int is_title, uint16_t start_pos) {
    char tok[MIGSEARCH_TERM_LEN];
    size_t tlen = 0;
    uint16_t pos = start_pos;
    uint16_t added = 0;

    for (size_t i = 0; i <= len; ) {
        char ch = ' ';
        if (i < len) {
            size_t cons = 1;
            ch = msearch_utf8_to_ascii((const uint8_t*)text + i, len - i, &cons);
            i += cons;
        } else {
            i++;
        }

        if (is_token_char(ch)) {
            if (tlen + 1 < MIGSEARCH_TERM_LEN) {
                tok[tlen++] = to_lower_ascii(ch);
            }
        } else if (tlen > 0) {
            tok[tlen] = '\0';
            if (tlen >= 2 && !is_stopword(tok)) {
                normalize_stem(tok);
                if (tok[0] && tok[1]) {
                    uint32_t h = msearch_fnv1a_32(tok);
                    int slot = term_find_slot(tok, h, 1);
                    if (slot >= 0) {
                        add_posting(slot, doc_id, is_title, pos);
                    }
                    added++;
                    if (pos < 65500) pos++;
                }
            }
            tlen = 0;
        }
    }
    return added;
}

static void build_clean_snippet(const char* text, size_t len, char* out, size_t out_sz) {
    if (!out || out_sz == 0) return;
    size_t opos = 0;
    int last_sp = 1;
    for (size_t i = 0; i < len && opos + 1 < out_sz; ) {
        size_t cons = 1;
        char c = msearch_utf8_to_ascii((const uint8_t*)text + i, len - i, &cons);
        i += cons;
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if ((unsigned char)c < 32 || (unsigned char)c > 126) c = ' ';
        if (c == ' ') {
            if (last_sp) continue;
            last_sp = 1;
            out[opos++] = ' ';
        } else {
            last_sp = 0;
            out[opos++] = c;
        }
    }
    while (opos > 0 && out[opos - 1] == ' ') opos--;
    out[opos] = '\0';
}

int migsearch_index_document(const char* url, const char* title,
                             const char* plain_text, size_t text_len,
                             uint8_t src_type, uint8_t depth) {
    if (!g_ready && migsearch_init() != 0) return -1;
    if (!url || !url[0] || !plain_text) return -1;

    // Verifica se documento ja existe (atualizacao in-place)
    int doc_id = migsearch_find_doc_by_url(url);
    if (doc_id >= 0) {
        if (g_total_tokens >= g_docs[doc_id].token_count) {
            g_total_tokens -= g_docs[doc_id].token_count;
        }
        remove_doc_postings((uint16_t)doc_id);
    } else {
        if (g_doc_count >= MIGSEARCH_MAX_DOCS) return -2;
        doc_id = (int)g_doc_count++;
        memset(&g_docs[doc_id], 0, sizeof(msearch_doc_t));
        g_docs[doc_id].pagerank_q10 = 1024; // 1.0 inicial
    }

    msearch_doc_t* d = &g_docs[doc_id];
    d->doc_id = (uint16_t)doc_id;
    d->active = 1;
    d->src_type = src_type;
    d->depth = depth;
    d->url_hash = msearch_fnv1a_32(url);
    d->indexed_at = rtc_get_unix_timestamp();

    strncpy(d->url, url, MIGSEARCH_URL_LEN - 1);
    d->url[MIGSEARCH_URL_LEN - 1] = '\0';

    if (title && title[0]) {
        build_clean_snippet(title, strlen(title), d->title, sizeof(d->title));
    } else {
        strncpy(d->title, url, MIGSEARCH_TITLE_LEN - 1);
        d->title[MIGSEARCH_TITLE_LEN - 1] = '\0';
    }

    // Limita tamanho processado para manter velocidade em bare-metal
    if (text_len > 65536) text_len = 65536;
    build_clean_snippet(plain_text, text_len, d->snippet, sizeof(d->snippet));

    // Indexa titulo + URL com peso de titulo, depois corpo
    uint16_t t_cnt = index_text_stream(d->title, strlen(d->title), (uint16_t)doc_id, 1, 0);
    t_cnt += index_text_stream(d->url, strlen(d->url), (uint16_t)doc_id, 1, t_cnt);
    uint16_t b_cnt = index_text_stream(plain_text, text_len, (uint16_t)doc_id, 0, t_cnt);

    d->token_count = (uint16_t)(t_cnt + b_cnt);
    if (d->token_count == 0) d->token_count = 1;
    g_total_tokens += d->token_count;
    g_persisted = 0;

    return doc_id;
}

void migsearch_auto_index_web(const char* url, const char* title,
                              const char* body, size_t body_len, int is_plain) {
    if (!g_ready || !g_auto_index || !url || !body || body_len == 0) return;
    // Privacidade: pausa auto-indexacao se migShield Stealth estiver ligado!
    const privacy_state_t* ps = privacy_get_state();
    if (ps && ps->stealth_mode) return;
    if (strncmp(url, "about:", 6) == 0 || strncmp(url, "migfs://", 8) == 0) return;

    if (is_plain) {
        migsearch_index_document(url, title, body, body_len, MSEARCH_SRC_WEB_VISIT, 0);
    } else {
        migsearch_index_html(url, title, body, body_len, MSEARCH_SRC_WEB_VISIT, 0);
    }
}

// ============================================================
// Grafo de Links & PageRank Inteiro (5 iteracoes em Q10)
// ============================================================

void migsearch_link_graph_reset(void) {
    g_edge_count = 0;
}

void migsearch_link_graph_add_edge(int src_doc_id, const char* dst_url) {
    if (!g_ready || src_doc_id < 0 || (uint32_t)src_doc_id >= g_doc_count || !dst_url) return;
    int dst_id = migsearch_find_doc_by_url(dst_url);
    if (dst_id < 0 || dst_id == src_doc_id) return;

    // Evita arestas duplicadas
    for (uint32_t i = 0; i < g_edge_count; i++) {
        if (g_edges[i].src_doc == (uint16_t)src_doc_id && g_edges[i].dst_doc == (uint16_t)dst_id) {
            return;
        }
    }
    if (g_edge_count < MSEARCH_MAX_EDGES) {
        g_edges[g_edge_count].src_doc = (uint16_t)src_doc_id;
        g_edges[g_edge_count].dst_doc = (uint16_t)dst_id;
        g_edge_count++;
    }
}

void migsearch_compute_pagerank(void) {
    if (!g_ready || g_doc_count == 0) return;

    uint16_t out_deg[MIGSEARCH_MAX_DOCS];
    uint32_t pr[MIGSEARCH_MAX_DOCS];
    uint32_t next_pr[MIGSEARCH_MAX_DOCS];
    memset(out_deg, 0, sizeof(out_deg));

    for (uint32_t i = 0; i < g_doc_count; i++) {
        g_docs[i].in_links = 0;
        pr[i] = 1024U; // 1.0 em Q10
    }
    for (uint32_t e = 0; e < g_edge_count; e++) {
        uint16_t s = g_edges[e].src_doc;
        uint16_t d = g_edges[e].dst_doc;
        if (s < g_doc_count && d < g_doc_count) {
            out_deg[s]++;
            g_docs[d].in_links++;
        }
    }

    // 5 iteracoes de PageRank com damping d = 0.85 (~870 / 1024) e redistribuicao de dangling nodes
    // PR_new(v) = (1 - d) + d * (dangling_sum / N + sum_{u -> v} PR(u) / out_deg(u))
    for (int iter = 0; iter < 5; iter++) {
        uint32_t dangling_sum = 0;
        for (uint32_t i = 0; i < g_doc_count; i++) {
            if (out_deg[i] == 0) dangling_sum += pr[i];
        }
        uint32_t base_pr = 154U + ((dangling_sum * 870U) / (1024U * g_doc_count));

        for (uint32_t i = 0; i < g_doc_count; i++) {
            next_pr[i] = base_pr;
        }
        for (uint32_t e = 0; e < g_edge_count; e++) {
            uint16_t s = g_edges[e].src_doc;
            uint16_t d = g_edges[e].dst_doc;
            if (s < g_doc_count && d < g_doc_count && out_deg[s] > 0) {
                uint32_t contrib = (pr[s] * 870U) / (1024U * (uint32_t)out_deg[s]);
                next_pr[d] += contrib;
            }
        }
        for (uint32_t i = 0; i < g_doc_count; i++) {
            if (next_pr[i] > 65000U) next_pr[i] = 65000U;
            pr[i] = next_pr[i];
        }
    }

    for (uint32_t i = 0; i < g_doc_count; i++) {
        g_docs[i].pagerank_q10 = (uint16_t)pr[i];
    }
}

// ============================================================
// Persistencia Binaria em Arquivo Unico (/migsearch.idx)
// ============================================================

int migsearch_save(void) {
    if (!g_ready) return -1;

    // Conta termos ativos e postings validos (compactacao limpa)
    uint32_t active_terms = 0;
    uint32_t valid_postings = 0;
    for (uint32_t s = 0; s < MIGSEARCH_HASH_SIZE; s++) {
        if (g_terms[s].used && g_terms[s].doc_freq > 0 && g_terms[s].head_posting >= 0) {
            active_terms++;
            int32_t p = g_terms[s].head_posting;
            while (p >= 0) {
                valid_postings++;
                p = g_postings[p].next;
            }
        }
    }

    size_t hdr_sz  = sizeof(msearch_disk_header_t);
    size_t docs_sz = g_doc_count * sizeof(msearch_doc_t);
    size_t trm_sz  = active_terms * sizeof(msearch_disk_term_t);
    size_t pst_sz  = valid_postings * sizeof(msearch_disk_posting_t);
    size_t total   = hdr_sz + docs_sz + trm_sz + pst_sz;

    uint8_t* buf = (uint8_t*)kmalloc(total);
    if (!buf) return -2;

    msearch_disk_header_t* hdr = (msearch_disk_header_t*)buf;
    memset(hdr, 0, hdr_sz);
    hdr->magic         = MIGSEARCH_MAGIC;
    hdr->version       = MIGSEARCH_VERSION;
    hdr->doc_count     = g_doc_count;
    hdr->term_count    = active_terms;
    hdr->posting_count = valid_postings;
    hdr->total_tokens  = g_total_tokens;

    uint8_t* ptr = buf + hdr_sz;
    if (docs_sz > 0) {
        memcpy(ptr, g_docs, docs_sz);
        ptr += docs_sz;
    }

    msearch_disk_term_t*    dt = (msearch_disk_term_t*)ptr;
    msearch_disk_posting_t* dp = (msearch_disk_posting_t*)(ptr + trm_sz);

    uint32_t t_idx = 0;
    uint32_t p_off = 0;
    for (uint32_t s = 0; s < MIGSEARCH_HASH_SIZE; s++) {
        if (!g_terms[s].used || g_terms[s].doc_freq == 0 || g_terms[s].head_posting < 0) continue;

        uint32_t start_off = p_off;
        uint16_t cnt = 0;
        int32_t p = g_terms[s].head_posting;
        while (p >= 0 && p_off < valid_postings) {
            dp[p_off].doc_id    = g_postings[p].doc_id;
            dp[p_off].tf_body   = g_postings[p].tf_body;
            dp[p_off].tf_title  = g_postings[p].tf_title;
            dp[p_off].first_pos = g_postings[p].first_pos;
            dp[p_off].pad       = 0;
            p_off++;
            cnt++;
            p = g_postings[p].next;
        }

        dt[t_idx].term_hash      = g_terms[s].term_hash;
        dt[t_idx].posting_offset = start_off;
        dt[t_idx].doc_freq       = cnt;
        dt[t_idx].pad            = 0;
        memset(dt[t_idx].term, 0, MIGSEARCH_TERM_LEN);
        strncpy(dt[t_idx].term, g_terms[s].term, MIGSEARCH_TERM_LEN - 1);
        t_idx++;
    }

    hdr->checksum = checksum_fnv32_bytes(buf + hdr_sz, total - hdr_sz);

    if (migfs_exists(MIGSEARCH_IDX_FILE)) migfs_delete(MIGSEARCH_IDX_FILE);
    int rc = migfs_create(MIGSEARCH_IDX_FILE, (const char*)buf, total, 0);
    kfree(buf);
    if (rc != 0) return -3;

    migfs_sync_to_disk();
    g_disk_bytes = (uint32_t)total;
    g_persisted = 1;
    return 0;
}

int migsearch_load(void) {
    if (!g_ready) return -1;
    migfs_file_t* f = migfs_open(MIGSEARCH_IDX_FILE);
    if (!f || !f->data || f->size < sizeof(msearch_disk_header_t)) return -1;

    const uint8_t* buf = (const uint8_t*)f->data;
    const msearch_disk_header_t* hdr = (const msearch_disk_header_t*)buf;

    if (hdr->magic != MIGSEARCH_MAGIC || hdr->version != MIGSEARCH_VERSION) return -2;
    if (hdr->doc_count > MIGSEARCH_MAX_DOCS ||
        hdr->term_count > MIGSEARCH_MAX_TERMS ||
        hdr->posting_count > MIGSEARCH_MAX_POSTINGS) return -3;

    size_t hdr_sz  = sizeof(msearch_disk_header_t);
    size_t docs_sz = hdr->doc_count * sizeof(msearch_doc_t);
    size_t trm_sz  = hdr->term_count * sizeof(msearch_disk_term_t);
    size_t pst_sz  = hdr->posting_count * sizeof(msearch_disk_posting_t);
    size_t expected = hdr_sz + docs_sz + trm_sz + pst_sz;
    if (f->size < expected) return -4;

    uint32_t csum = checksum_fnv32_bytes(buf + hdr_sz, expected - hdr_sz);
    if (csum != hdr->checksum) return -5;

    migsearch_clear();

    g_doc_count    = hdr->doc_count;
    g_total_tokens = hdr->total_tokens;
    if (docs_sz > 0) {
        memcpy(g_docs, buf + hdr_sz, docs_sz);
    }

    const msearch_disk_term_t*    dt = (const msearch_disk_term_t*)(buf + hdr_sz + docs_sz);
    const msearch_disk_posting_t* dp = (const msearch_disk_posting_t*)(buf + hdr_sz + docs_sz + trm_sz);

    for (uint32_t t = 0; t < hdr->term_count; t++) {
        char tbuf[MIGSEARCH_TERM_LEN];
        memcpy(tbuf, dt[t].term, MIGSEARCH_TERM_LEN);
        tbuf[MIGSEARCH_TERM_LEN - 1] = '\0';
        int slot = term_find_slot(tbuf, dt[t].term_hash, 1);
        if (slot < 0) continue;

        uint32_t off = dt[t].posting_offset;
        uint16_t cnt = dt[t].doc_freq;
        for (uint16_t k = 0; k < cnt; k++) {
            if (off + k >= hdr->posting_count || g_posting_count >= MIGSEARCH_MAX_POSTINGS) break;
            const msearch_disk_posting_t* sp = &dp[off + k];
            int32_t ni = (int32_t)g_posting_count++;
            g_postings[ni].doc_id    = sp->doc_id;
            g_postings[ni].tf_body   = sp->tf_body;
            g_postings[ni].tf_title  = sp->tf_title;
            g_postings[ni].first_pos = sp->first_pos;
            g_postings[ni].pad       = 0;
            g_postings[ni].next      = g_terms[slot].head_posting;
            g_terms[slot].head_posting = ni;
            g_terms[slot].doc_freq++;
        }
    }

    g_disk_bytes = f->size;
    g_persisted = 1;
    return 0;
}

// ============================================================
// Instant Answers (Calculadora, Conversor Hex/Bin, Ajuda migOS)
// ============================================================

typedef struct {
    const char* p;
    int err;
} calc_ctx_t;

static int32_t calc_expr(calc_ctx_t* c);

static void calc_skip_ws(calc_ctx_t* c) {
    while (*c->p == ' ' || *c->p == '\t') c->p++;
}

static int32_t calc_factor(calc_ctx_t* c) {
    calc_skip_ws(c);
    if (*c->p == '+') { c->p++; return calc_factor(c); }
    if (*c->p == '-') { c->p++; return -calc_factor(c); }
    if (*c->p == '(') {
        c->p++;
        int32_t v = calc_expr(c);
        calc_skip_ws(c);
        if (*c->p == ')') c->p++;
        else c->err = 1;
        return v;
    }
    if (*c->p == '0' && (c->p[1] == 'x' || c->p[1] == 'X')) {
        c->p += 2;
        int32_t v = 0;
        int got = 0;
        while (hex_val(*c->p) >= 0) {
            v = (v << 4) | hex_val(*c->p++);
            got = 1;
        }
        if (!got) c->err = 1;
        return v;
    }
    if (*c->p >= '0' && *c->p <= '9') {
        int32_t v = 0;
        while (*c->p >= '0' && *c->p <= '9') {
            v = v * 10 + (*c->p++ - '0');
        }
        return v;
    }
    c->err = 1;
    return 0;
}

static int32_t calc_term(calc_ctx_t* c) {
    int32_t v = calc_factor(c);
    while (!c->err) {
        calc_skip_ws(c);
        char op = *c->p;
        if (op == '*' || op == '/' || op == '%') {
            c->p++;
            int32_t r = calc_factor(c);
            if (op == '*') v *= r;
            else if (r == 0) { c->err = 1; return 0; }
            else if (op == '/') v /= r;
            else v %= r;
        } else break;
    }
    return v;
}

static int32_t calc_expr(calc_ctx_t* c) {
    int32_t v = calc_term(c);
    while (!c->err) {
        calc_skip_ws(c);
        char op = *c->p;
        if (op == '+' || op == '-') {
            c->p++;
            int32_t r = calc_term(c);
            v = (op == '+') ? (v + r) : (v - r);
        } else break;
    }
    return v;
}

static void format_bin32(uint32_t val, char* out, size_t out_sz) {
    if (out_sz < 4) return;
    if (val == 0) { strcpy(out, "0b0"); return; }
    char tmp[36];
    int len = 0;
    while (val > 0 && len < 32) {
        tmp[len++] = (char)('0' + (val & 1U));
        val >>= 1;
    }
    size_t pos = 0;
    out[pos++] = '0'; out[pos++] = 'b';
    for (int i = len - 1; i >= 0 && pos + 1 < out_sz; i--) {
        out[pos++] = tmp[i];
    }
    out[pos] = '\0';
}

int migsearch_eval_instant(const char* query_str, msearch_instant_t* out) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!query_str) return 0;

    while (*query_str == ' ') query_str++;
    if (!*query_str) return 0;

    // 1. Conversor direto de hexadecimal (ex: "0xff") ou prefixos "hex "/"bin "
    if ((query_str[0] == '0' && (query_str[1] == 'x' || query_str[1] == 'X')) ||
        strncasecmp(query_str, "hex ", 4) == 0 || strncasecmp(query_str, "bin ", 4) == 0) {
        const char* p = query_str;
        uint32_t val = 0;
        int ok = 0;
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            p += 2;
            while (hex_val(*p) >= 0) { val = (val << 4) | (uint32_t)hex_val(*p++); ok = 1; }
            while (*p == ' ') p++;
            if (*p != '\0') ok = 0;
        } else {
            p += 4;
            while (*p == ' ') p++;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
                p += 2;
                while (hex_val(*p) >= 0) { val = (val << 4) | (uint32_t)hex_val(*p++); ok = 1; }
            } else {
                while (*p >= '0' && *p <= '9') { val = val * 10U + (uint32_t)(*p++ - '0'); ok = 1; }
            }
            while (*p == ' ') p++;
            if (*p != '\0') ok = 0;
        }
        if (ok) {
            char bbuf[40];
            format_bin32(val, bbuf, sizeof(bbuf));
            out->has_answer = 1;
            strcpy(out->kind, "CONVERSOR");
            snprintf(out->title, sizeof(out->title), "Conversao de Base: %s", query_str);
            snprintf(out->answer, sizeof(out->answer), "Dec: %u | Hex: 0x%X | Bin: %s",
                     (unsigned int)val, (unsigned int)val, bbuf);
            return 1;
        }
    }

    // 2. Calculadora (prefixo '=' ou "calc ", ou expressao matematica pura com operador)
    const char* expr = NULL;
    int forced = 0;
    if (query_str[0] == '=') { expr = query_str + 1; forced = 1; }
    else if (strncasecmp(query_str, "calc ", 5) == 0) { expr = query_str + 5; forced = 1; }
    else {
        int has_digit = 0, has_op = 0, valid_chars = 1;
        for (const char* p = query_str; *p; p++) {
            char c = *p;
            if (c >= '0' && c <= '9') has_digit = 1;
            else if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%') has_op = 1;
            else if (c != ' ' && c != '(' && c != ')') { valid_chars = 0; break; }
        }
        if (valid_chars && has_digit && has_op) expr = query_str;
    }

    if (expr) {
        calc_ctx_t ctx = { expr, 0 };
        int32_t res = calc_expr(&ctx);
        calc_skip_ws(&ctx);
        if (!ctx.err && *ctx.p == '\0') {
            out->has_answer = 1;
            strcpy(out->kind, "CALCULADORA");
            snprintf(out->title, sizeof(out->title), "Expressao: %s", expr);
            snprintf(out->answer, sizeof(out->answer), "= %d  (0x%X)", (int)res, (unsigned int)res);
            return 1;
        }
        if (forced) return 0;
    }

    // 3. Cartao rapido de comandos do migOS ("cmd <nome>" ou nome exato de comando)
    const char* cname = query_str;
    if (strncasecmp(query_str, "cmd ", 4) == 0) {
        cname = query_str + 4;
        while (*cname == ' ') cname++;
    }
    static const struct { const char* name; const char* syntax; const char* desc; } cmds[] = {
        { "search",   "search <consulta>",              "Busca no indice local/web do migSearch usando BM25 + PageRank." },
        { "crawl",    "crawl <url> [prof] [max] [-ext]", "Rasteja paginas HTTP/HTTPS (com robots.txt) e alimenta o migSearch." },
        { "index",    "index [status|local|save|clear]","Gerencia o indice invertido persistido em /migsearch.idx." },
        { "browser",  "browser [url]",                  "Abre o navegador grafico migBrowser (HTML + PNG/BMP/GIF + TLS 1.2)." },
        { "curl",     "curl <url> [arquivo]",           "Cliente HTTP/HTTPS bare-metal (TLS 1.2 X25519 + AES-GCM/ChaCha20)." },
        { "shark",    "shark [all|tcp|http|dns|clear]", "Analisador de pacotes estilo Wireshark em camadas + Hex dump." },
        { "fw",       "fw [status|mode|add|log|save]",  "Firewall bare-metal migFW (OFF/BALANCED/STRICT + Anti-ARP Spoof)." },
        { "privacy",  "privacy [mac|stealth|cloak|dns]","migShield: MAC spoofing hardware, Stealth, Hostname Cloaking e DNS." },
        { "ifconfig", "ifconfig / net",                 "Mostra status da placa Intel PRO/1000 (e1000), MAC, IP e DHCP." },
        { "ping",     "ping <ip|host>",                 "Envia ICMP Echo Request real com medicao de RTT via PIT 100 Hz." },
        { "migfs",    "ls / cat / write / sync",        "Sistema de arquivos MIGFS persistente (ate 64 arquivos em disco ATA/AHCI)." }
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        if (strcasecmp(cname, cmds[i].name) == 0) {
            out->has_answer = 1;
            strcpy(out->kind, "COMANDO migOS");
            snprintf(out->title, sizeof(out->title), "%s", cmds[i].syntax);
            snprintf(out->answer, sizeof(out->answer), "%s", cmds[i].desc);
            return 1;
        }
    }

    return 0;
}

// ============================================================
// Motor de Consulta & Ranqueamento BM25 Ponto Fixo + PageRank
// ============================================================

static int ci_substr(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return 1;
    size_t nlen = strlen(needle);
    for (size_t i = 0; hay[i]; i++) {
        size_t j = 0;
        while (j < nlen && hay[i + j] &&
               to_lower_ascii(hay[i + j]) == to_lower_ascii(needle[j])) {
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

int migsearch_query(const char* query_str, msearch_query_out_t* out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!g_ready && migsearch_init() != 0) return -1;
    if (!query_str) return 0;

    uint32_t t0 = get_uptime_ms();

    // Avalia Instant Answer primeiro
    migsearch_eval_instant(query_str, &out->instant);

    // Parseia operadores (site:, type:local, type:web, -termo) e termos positivos
    char site_filter[64] = "";
    int  type_filter = 0; // 0 = all, 1 = local, 2 = web+crawl
    char neg_terms[4][MIGSEARCH_TERM_LEN];
    int  neg_count = 0;

    const char* p = query_str;
    char norm_q[128] = "";

    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;

        char word[64];
        size_t wlen = 0;
        while (*p && *p != ' ' && *p != '\t' && wlen + 1 < sizeof(word)) {
            word[wlen++] = *p++;
        }
        word[wlen] = '\0';

        if (strncasecmp(word, "site:", 5) == 0 && word[5]) {
            strncpy(site_filter, word + 5, sizeof(site_filter) - 1);
            continue;
        }
        if (strncasecmp(word, "type:", 5) == 0 && word[5]) {
            if (strcasecmp(word + 5, "local") == 0 || strcasecmp(word + 5, "migfs") == 0) type_filter = 1;
            else if (strcasecmp(word + 5, "web") == 0 || strcasecmp(word + 5, "crawl") == 0) type_filter = 2;
            continue;
        }

        int is_neg = 0;
        const char* wp = word;
        if (*wp == '-' && wp[1]) { is_neg = 1; wp++; }

        // Extrai tokens alfanumericos normalizados desta palavra
        char tok[MIGSEARCH_TERM_LEN];
        size_t tlen = 0;
        size_t wl = strlen(wp);
        for (size_t i = 0; i <= wl; ) {
            char ch = ' ';
            if (i < wl) {
                size_t cons = 1;
                ch = msearch_utf8_to_ascii((const uint8_t*)wp + i, wl - i, &cons);
                i += cons;
            } else {
                i++;
            }

            if (is_token_char(ch)) {
                if (tlen + 1 < MIGSEARCH_TERM_LEN) tok[tlen++] = to_lower_ascii(ch);
            } else if (tlen > 0) {
                tok[tlen] = '\0';
                if (tlen >= 2 && !is_stopword(tok)) {
                    normalize_stem(tok);
                    if (tok[0] && tok[1]) {
                        if (is_neg) {
                            if (neg_count < 4) {
                                strcpy(neg_terms[neg_count++], tok);
                            }
                        } else if (out->query_term_count < MIGSEARCH_MAX_QUERY_TERMS) {
                            // Evita termo duplicado na query
                            int dup = 0;
                            for (int k = 0; k < out->query_term_count; k++) {
                                if (strcmp(out->query_terms[k], tok) == 0) { dup = 1; break; }
                            }
                            if (!dup) {
                                strcpy(out->query_terms[out->query_term_count++], tok);
                                if (norm_q[0] && strlen(norm_q) + 2 < sizeof(norm_q)) strcat(norm_q, " ");
                                if (strlen(norm_q) + strlen(tok) + 1 < sizeof(norm_q)) strcat(norm_q, tok);
                            }
                        }
                    }
                }
                tlen = 0;
            }
        }
    }

    strncpy(out->normalized_query, norm_q[0] ? norm_q : query_str, sizeof(out->normalized_query) - 1);

    if (out->query_term_count == 0 || g_doc_count == 0) {
        out->elapsed_ms = get_uptime_ms() - t0;
        return 0;
    }

    // Calcula N (docs ativos) e avgdl
    uint32_t N = 0;
    for (uint32_t i = 0; i < g_doc_count; i++) {
        if (g_docs[i].active) N++;
    }
    if (N == 0) {
        out->elapsed_ms = get_uptime_ms() - t0;
        return 0;
    }
    uint32_t avgdl = g_total_tokens / N;
    if (avgdl < 1) avgdl = 1;

    uint32_t bm25_acc[MIGSEARCH_MAX_DOCS];
    uint8_t  matched[MIGSEARCH_MAX_DOCS];
    uint8_t  excluded[MIGSEARCH_MAX_DOCS];
    uint16_t min_pos[MIGSEARCH_MAX_DOCS];
    uint16_t max_pos[MIGSEARCH_MAX_DOCS];

    memset(bm25_acc, 0, sizeof(bm25_acc));
    memset(matched,  0, sizeof(matched));
    memset(excluded, 0, sizeof(excluded));
    for (uint32_t i = 0; i < g_doc_count; i++) {
        min_pos[i] = 65535;
        max_pos[i] = 0;
    }

    // Marca documentos excluidos por -termo
    for (int nt = 0; nt < neg_count; nt++) {
        uint32_t h = msearch_fnv1a_32(neg_terms[nt]);
        int slot = term_find_slot(neg_terms[nt], h, 0);
        if (slot < 0) continue;
        int32_t pn = g_terms[slot].head_posting;
        while (pn >= 0) {
            uint16_t did = g_postings[pn].doc_id;
            if (did < g_doc_count) excluded[did] = 1;
            pn = g_postings[pn].next;
        }
    }

    // Acumula BM25 em ponto fixo (Q10) para cada termo da consulta
    // k1 = 1.2 (1229/1024), b = 0.75 (768/1024)
    for (int qt = 0; qt < out->query_term_count; qt++) {
        uint32_t h = msearch_fnv1a_32(out->query_terms[qt]);
        int slot = term_find_slot(out->query_terms[qt], h, 0);
        if (slot < 0) continue;

        uint32_t df = g_terms[slot].doc_freq;
        if (df == 0) continue;

        // IDF = ln(((N - df + 0.5) / (df + 0.5)) + 1) em Q10
        // Multiplica numerador/denominador por 2 -> ((2*N - 2*df + 1) / (2*df + 1)) + 1
        uint32_t num2 = (N > df) ? (2U * (N - df) + 1U) : 1U;
        uint32_t den2 = 2U * df + 1U;
        uint32_t ratio_q10 = ((num2 << 10) / den2) + 1024U;
        uint32_t idf_q10 = fixed_ln_q10(ratio_q10);
        if (idf_q10 < 128U) idf_q10 = 128U; // Piso minimo para termos muito frequentes

        int32_t pn = g_terms[slot].head_posting;
        while (pn >= 0) {
            uint16_t did = g_postings[pn].doc_id;
            if (did < g_doc_count && g_docs[did].active && !excluded[did]) {
                uint32_t tf_eff = (uint32_t)g_postings[pn].tf_body +
                                  3U * (uint32_t)g_postings[pn].tf_title;
                if (tf_eff > 0) {
                    uint32_t dl = g_docs[did].token_count ? g_docs[did].token_count : 1U;
                    // norm = 1 - b + b * (dl / avgdl) em Q10 = 256 + (768 * dl) / avgdl
                    uint32_t norm_q10 = 256U + ((768U * dl) / avgdl);
                    // k1 * norm em Q10
                    uint32_t k1_norm_q10 = (1229U * norm_q10) >> 10;
                    // tf_num = tf_eff * (k1 + 1) em Q10 = tf_eff * 2253
                    uint32_t tf_num_q10 = tf_eff * 2253U;
                    uint32_t tf_den_q10 = (tf_eff << 10) + k1_norm_q10;
                    if (tf_den_q10 == 0) tf_den_q10 = 1;
                    uint32_t tf_comp_q10 = (tf_num_q10 << 10) / tf_den_q10;

                    bm25_acc[did] += (idf_q10 * tf_comp_q10) >> 10;
                    matched[did]++;

                    uint16_t ppos = g_postings[pn].first_pos;
                    if (ppos < min_pos[did]) min_pos[did] = ppos;
                    if (ppos > max_pos[did]) max_pos[did] = ppos;
                }
            }
            pn = g_postings[pn].next;
        }
    }

    // Monta candidatos aplicando filtros (type:, site:), bonus de cobertura, proximidade e PageRank
    for (uint32_t did = 0; did < g_doc_count; did++) {
        if (!g_docs[did].active || excluded[did] || matched[did] == 0) continue;

        if (type_filter == 1 && g_docs[did].src_type != MSEARCH_SRC_MIGFS) continue;
        if (type_filter == 2 && g_docs[did].src_type == MSEARCH_SRC_MIGFS) continue;
        if (site_filter[0] && !ci_substr(g_docs[did].url, site_filter)) continue;

        uint32_t score = bm25_acc[did];

        // Bonus de cobertura de termos (premia docs que casam todos os termos da query)
        if (out->query_term_count > 1) {
            if (matched[did] == (uint8_t)out->query_term_count) {
                score = (score * 1380U) >> 10; // +35%
                // Bonus de proximidade se os termos aparecerem perto entre si
                if (max_pos[did] >= min_pos[did] && (max_pos[did] - min_pos[did]) <= 12) {
                    score += 256U;
                }
            } else {
                score = (score * (uint32_t)matched[did]) / (uint32_t)out->query_term_count;
            }
        }

        // Bonus leve de PageRank / autoridade de links
        uint32_t pr_bonus = (g_docs[did].pagerank_q10 > 1024U)
                            ? ((g_docs[did].pagerank_q10 - 1024U) >> 2)
                            : 0U;
        if (pr_bonus > 512U) pr_bonus = 512U;
        score += pr_bonus;

        out->total_matches++;

        // Insertion sort nos Top MIGSEARCH_MAX_RESULTS
        int pos = out->result_count;
        if (pos < MIGSEARCH_MAX_RESULTS) {
            out->result_count++;
        } else if (score <= out->results[MIGSEARCH_MAX_RESULTS - 1].score_q10) {
            continue;
        } else {
            pos = MIGSEARCH_MAX_RESULTS - 1;
        }

        while (pos > 0 && score > out->results[pos - 1].score_q10) {
            out->results[pos] = out->results[pos - 1];
            pos--;
        }

        msearch_result_t* r = &out->results[pos];
        r->doc_id        = (uint16_t)did;
        r->src_type      = g_docs[did].src_type;
        r->matched_terms = matched[did];
        r->score_q10     = score;
        r->bm25_q10      = bm25_acc[did];
        r->pagerank_q10  = g_docs[did].pagerank_q10;
        r->in_links      = g_docs[did].in_links;
        strncpy(r->url,     g_docs[did].url,     sizeof(r->url) - 1);
        strncpy(r->title,   g_docs[did].title,   sizeof(r->title) - 1);
        strncpy(r->snippet, g_docs[did].snippet, sizeof(r->snippet) - 1);
    }

    out->elapsed_ms = get_uptime_ms() - t0;
    return out->result_count;
}

// ============================================================
// Gerador de Snippet HTML com Termos Destacados em <b>...</b>
// ============================================================

void migsearch_format_snippet_html(const char* snippet,
                                   const char terms[][MIGSEARCH_TERM_LEN], int term_count,
                                   char* out, size_t out_sz) {
    if (!out || out_sz < 8) return;
    out[0] = '\0';
    if (!snippet || !snippet[0]) return;

    size_t slen = strlen(snippet);
    // Encontra a primeira ocorrencia de qualquer termo para centralizar a janela
    size_t best_pos = 0;
    int found = 0;
    for (int t = 0; t < term_count && !found; t++) {
        size_t tl = strlen(terms[t]);
        if (tl < 2) continue;
        for (size_t i = 0; i + tl <= slen; i++) {
            size_t j = 0;
            while (j < tl && to_lower_ascii(snippet[i + j]) == terms[t][j]) j++;
            if (j == tl) {
                best_pos = (i > 40) ? (i - 40) : 0;
                // Ajusta inicio para fronteira de palavra
                while (best_pos > 0 && snippet[best_pos] != ' ') best_pos--;
                if (best_pos > 0 && snippet[best_pos] == ' ') best_pos++;
                found = 1;
                break;
            }
        }
    }

    size_t opos = 0;
    if (best_pos > 0 && opos + 4 < out_sz) {
        memcpy(out + opos, "...", 3);
        opos += 3;
    }

    size_t end_pos = best_pos + 190;
    if (end_pos > slen) end_pos = slen;

    size_t i = best_pos;
    while (i < end_pos && opos + 16 < out_sz) {
        if (is_token_char(snippet[i])) {
            size_t wstart = i;
            char norm[MIGSEARCH_TERM_LEN];
            size_t nlen = 0;
            while (i < end_pos && is_token_char(snippet[i])) {
                if (nlen + 1 < MIGSEARCH_TERM_LEN) norm[nlen++] = to_lower_ascii(snippet[i]);
                i++;
            }
            norm[nlen] = '\0';
            normalize_stem(norm);

            int hit = 0;
            for (int t = 0; t < term_count; t++) {
                if (strcmp(norm, terms[t]) == 0 ||
                    (strlen(terms[t]) >= 3 && strncmp(norm, terms[t], strlen(terms[t])) == 0)) {
                    hit = 1;
                    break;
                }
            }

            if (hit && opos + 3 < out_sz) { memcpy(out + opos, "<b>", 3); opos += 3; }
            for (size_t k = wstart; k < i && opos + 8 < out_sz; k++) {
                out[opos++] = snippet[k];
            }
            if (hit && opos + 4 < out_sz) { memcpy(out + opos, "</b>", 4); opos += 4; }
        } else {
            char c = snippet[i++];
            if (c == '<')      { memcpy(out + opos, "&lt;", 4);  opos += 4; }
            else if (c == '>') { memcpy(out + opos, "&gt;", 4);  opos += 4; }
            else if (c == '&') { memcpy(out + opos, "&amp;", 5); opos += 5; }
            else               { out[opos++] = c; }
        }
    }

    if (end_pos < slen && opos + 4 < out_sz) {
        memcpy(out + opos, "...", 3);
        opos += 3;
    }
    out[opos] = '\0';
}
