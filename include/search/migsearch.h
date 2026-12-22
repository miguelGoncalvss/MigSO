#ifndef SEARCH_MIGSEARCH_H
#define SEARCH_MIGSEARCH_H

#include <libc/stdint.h>
#include <libc/stddef.h>

// ============================================================
// migSearch v1.0 - Motor de Busca Bare-Metal para o migOS x86
// Indice Invertido + BM25 Ponto Fixo + Mini-Crawler + PageRank
// ============================================================

#define MIGSEARCH_IDX_FILE         "migsearch.idx"
#define MIGSEARCH_MAGIC            0x4843534DU   // "MSCH"
#define MIGSEARCH_VERSION          1U

#define MIGSEARCH_MAX_DOCS         256
#define MIGSEARCH_MAX_TERMS        4096
#define MIGSEARCH_HASH_SIZE        8192          // Potencia de 2 (>= 2 * MAX_TERMS)
#define MIGSEARCH_MAX_POSTINGS     32768
#define MIGSEARCH_MAX_RESULTS      24
#define MIGSEARCH_MAX_QUERY_TERMS  12

#define MIGSEARCH_TERM_LEN         28
#define MIGSEARCH_URL_LEN          192
#define MIGSEARCH_TITLE_LEN        80
#define MIGSEARCH_SNIPPET_LEN      256

// Origem do documento indexado
#define MSEARCH_SRC_MIGFS          1
#define MSEARCH_SRC_WEB_VISIT      2
#define MSEARCH_SRC_CRAWL          3

// Metadados de um documento no indice
typedef struct {
    uint16_t doc_id;
    uint8_t  active;
    uint8_t  src_type;                  // MSEARCH_SRC_*
    uint8_t  depth;                     // Profundidade no crawl (0 = local/seed)
    uint8_t  reserved0;
    uint16_t token_count;               // |D| (quantidade de tokens indexados)
    uint16_t in_links;                  // Grau de entrada no grafo de links
    uint16_t pagerank_q10;              // PageRank inteiro em escala Q10 (1024 = 1.0)
    uint32_t url_hash;                  // FNV-1a 32-bit da URL normalizada
    uint32_t indexed_at;                // Timestamp UNIX (RTC)
    char     url[MIGSEARCH_URL_LEN];
    char     title[MIGSEARCH_TITLE_LEN];
    char     snippet[MIGSEARCH_SNIPPET_LEN];
} msearch_doc_t;

// Resultado ranqueado retornado pelo motor de consulta
typedef struct {
    uint16_t doc_id;
    uint8_t  src_type;
    uint8_t  matched_terms;
    uint32_t score_q10;                 // Score final combinado (escala 1024)
    uint32_t bm25_q10;                  // Componente BM25 (escala 1024)
    uint16_t pagerank_q10;              // Componente PageRank (escala 1024)
    uint16_t in_links;
    char     url[MIGSEARCH_URL_LEN];
    char     title[MIGSEARCH_TITLE_LEN];
    char     snippet[MIGSEARCH_SNIPPET_LEN];
} msearch_result_t;

// Resposta instantanea (calculadora, conversor hex/bin, comandos migOS)
typedef struct {
    int  has_answer;
    char kind[24];
    char title[64];
    char answer[192];
} msearch_instant_t;

// Saida completa de uma consulta
typedef struct {
    msearch_instant_t instant;
    msearch_result_t  results[MIGSEARCH_MAX_RESULTS];
    int               result_count;
    int               total_matches;
    uint32_t          elapsed_ms;
    char              normalized_query[128];
    char              query_terms[MIGSEARCH_MAX_QUERY_TERMS][MIGSEARCH_TERM_LEN];
    int               query_term_count;
} msearch_query_out_t;

// Estatisticas do motor de busca
typedef struct {
    int      initialized;
    int      auto_index;
    uint32_t doc_count;
    uint32_t local_docs;
    uint32_t web_docs;
    uint32_t crawl_docs;
    uint32_t term_count;
    uint32_t posting_count;
    uint32_t total_tokens;
    uint32_t avg_doc_len;
    uint32_t ram_bytes;
    uint32_t disk_bytes;
    int      persisted;
} msearch_stats_t;

// Estatisticas de execucao do mini-crawler
typedef struct {
    int      pages_fetched;
    int      pages_indexed;
    int      pages_skipped;
    int      links_discovered;
    int      robots_blocked;
    int      aborted;
    uint32_t elapsed_ms;
    char     last_error[96];
} msearch_crawl_stats_t;

// Callback opcional de progresso durante crawl (CLI ou log)
typedef void (*msearch_crawl_cb_t)(int done, int max_pages, const char* url,
                                   int status, int tokens, const char* note);

// ============================================================
// API Publica - Ciclo de Vida & Persistencia (search_index.c)
// ============================================================
int  migsearch_init(void);
int  migsearch_is_ready(void);
void migsearch_clear(void);
void migsearch_set_auto_index(int enabled);
int  migsearch_get_auto_index(void);
void migsearch_get_stats(msearch_stats_t* out);

int  migsearch_save(void);
int  migsearch_load(void);

// ============================================================
// API Publica - Indexacao (search_index.c & search_crawl.c)
// ============================================================
int  migsearch_index_document(const char* url, const char* title,
                              const char* plain_text, size_t text_len,
                              uint8_t src_type, uint8_t depth);

int  migsearch_index_html(const char* url, const char* fallback_title,
                          const char* html, size_t html_len,
                          uint8_t src_type, uint8_t depth);

int  migsearch_index_migfs(void);

// Hook seguro chamado pelo migBrowser (respeita auto_index e migShield Stealth)
void migsearch_auto_index_web(const char* url, const char* title,
                              const char* body, size_t body_len, int is_plain);

// Acesso a documentos e Grafo de Links / PageRank
const msearch_doc_t* migsearch_get_doc(int doc_id);
int                  migsearch_find_doc_by_url(const char* url);
void                 migsearch_link_graph_reset(void);
void                 migsearch_link_graph_add_edge(int src_doc_id, const char* dst_url);
void                 migsearch_compute_pagerank(void);

// ============================================================
// API Publica - Consulta, Instant Answers & Snippets
// ============================================================
int  migsearch_query(const char* query_str, msearch_query_out_t* out);
int  migsearch_eval_instant(const char* query_str, msearch_instant_t* out);
void migsearch_format_snippet_html(const char* snippet,
                                   const char terms[][MIGSEARCH_TERM_LEN], int term_count,
                                   char* out, size_t out_sz);

// ============================================================
// API Publica - Mini-Crawler Bare-Metal (search_crawl.c)
// ============================================================
int  migsearch_crawl(const char* seed_url, int max_depth, int max_pages,
                     int allow_external, msearch_crawl_stats_t* out_stats,
                     msearch_crawl_cb_t cb);

// ============================================================
// API Publica - Interface HTML Dinamica about:search (search_html.c)
// ============================================================
int  migsearch_render_html(const char* about_url, char* out_buf, size_t out_sz);

// ============================================================
// Utilitarios Compartilhados entre Modulos do migSearch
// ============================================================
uint32_t msearch_fnv1a_32(const char* s);
char     msearch_utf8_to_ascii(const uint8_t* s, size_t rem, size_t* consumed);
void     msearch_url_decode(const char* src, char* dst, size_t dst_sz);
void     msearch_html_escape(const char* src, char* dst, size_t dst_sz);

#endif // SEARCH_MIGSEARCH_H
