#include <gui/app_browser.h>
#include <gui/browser_html.h>
#include <gui/browser_img.h>
#include <net/http.h>
#include <net/net.h>
#include <net/net_sec.h>
#include <search/migsearch.h>
#include <fs/migfs.h>
#include <drivers/keyboard.h>
#include <drivers/sound.h>
#include <kernel/kheap.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>
#include <libc/string.h>

#define BROWSER_MAX_TABS      4
#define BROWSER_MAX_HISTORY   16
#define BROWSER_MAX_BOOKMARKS 12
#define BROWSER_BOOKMARKS_FILE "bookmarks.cfg"

typedef struct {
    int        used;
    char       url[HTTP_MAX_URL];
    char       title[64];
    char       history[BROWSER_MAX_HISTORY][HTTP_MAX_URL];
    int        hist_count;
    int        hist_pos;
    int        scroll_y;
    int        view_source;
    int        is_https;
    int        status_code;
    uint32_t   elapsed_ms;
    size_t     raw_len;
    char*      raw_body;
    char       content_type[64];
    char       tls_cipher[48];
    char       cert_cn[64];
    char       cert_issuer[64];
    char       status_msg[96];
    html_doc_t doc;
    int        direct_img_ok;
    browser_img_t direct_img;
} browser_tab_t;

typedef struct {
    char label[24];
    char url[256];
} browser_bookmark_t;

static browser_tab_t      g_tabs[BROWSER_MAX_TABS];
static int                g_active_tab = 0;
static int                g_initialized = 0;

static char               g_url_input[HTTP_MAX_URL];
static int                g_url_focus = 0;
static int                g_focus_node = -1; // Indice de HTML_NODE_INPUT focado na aba atual
static int                g_show_cert_info = 0;

static browser_bookmark_t g_bookmarks[BROWSER_MAX_BOOKMARKS];
static int                g_bookmark_count = 0;

// Navegacao diferida (para renderizar status "Carregando..." antes de bloquear na rede)
static int                g_pending_nav = 0;
static int                g_pending_tab = 0;
static char               g_pending_url[HTTP_MAX_URL];
static char               g_pending_post[256];
static int                g_pending_is_post = 0;
static int                g_pending_push_hist = 1;

// ============================================================
// Favoritos Persistentes no MIGFS (/bookmarks.cfg)
// ============================================================

static void bookmarks_add_default(void) {
    g_bookmark_count = 0;
    static const char* defs[][2] = {
        { "Home",       "about:home" },
        { "migSearch",  "about:search" },
        { "Example",    "https://example.com" },
        { "CERN 1991",  "http://info.cern.ch" },
        { "DuckDuckGo", "https://lite.duckduckgo.com/lite/" },
        { "FrogFind",   "http://frogfind.com" },
        { "PNG HTTPS",  "https://httpbin.org/image/png" },
        { "Sobre",      "about:migos" }
    };
    for (int i = 0; i < 8 && g_bookmark_count < BROWSER_MAX_BOOKMARKS; i++) {
        strncpy(g_bookmarks[g_bookmark_count].label, defs[i][0], 23);
        strncpy(g_bookmarks[g_bookmark_count].url,   defs[i][1], 255);
        g_bookmark_count++;
    }
}

static void bookmarks_load(void) {
    bookmarks_add_default();
    migfs_file_t* f = migfs_open(BROWSER_BOOKMARKS_FILE);
    if (!f || !f->data || f->size == 0) return;

    g_bookmark_count = 0;
    const char* p = f->data;
    const char* end = f->data + f->size;
    while (p < end && g_bookmark_count < BROWSER_MAX_BOOKMARKS) {
        const char* nl = p;
        while (nl < end && *nl != '\n' && *nl != '\r') nl++;
        const char* sep = p;
        while (sep < nl && *sep != '|') sep++;
        if (sep < nl) {
            size_t llen = (size_t)(sep - p);
            size_t ulen = (size_t)(nl - (sep + 1));
            if (llen > 0 && ulen > 0) {
                if (llen > 23) llen = 23;
                if (ulen > 255) ulen = 255;
                memcpy(g_bookmarks[g_bookmark_count].label, p, llen);
                g_bookmarks[g_bookmark_count].label[llen] = '\0';
                memcpy(g_bookmarks[g_bookmark_count].url, sep + 1, ulen);
                g_bookmarks[g_bookmark_count].url[ulen] = '\0';
                g_bookmark_count++;
            }
        }
        p = nl;
        while (p < end && (*p == '\n' || *p == '\r')) p++;
    }
    if (g_bookmark_count == 0) bookmarks_add_default();
}

static void bookmarks_save(void) {
    char* buf = (char*)kmalloc(4096);
    if (!buf) return;
    size_t pos = 0;
    for (int i = 0; i < g_bookmark_count && pos + 300 < 4096; i++) {
        pos += (size_t)snprintf(buf + pos, 4096 - pos, "%s|%s\n", g_bookmarks[i].label, g_bookmarks[i].url);
    }
    if (migfs_exists(BROWSER_BOOKMARKS_FILE)) migfs_delete(BROWSER_BOOKMARKS_FILE);
    if (migfs_create(BROWSER_BOOKMARKS_FILE, buf, pos, 0) == 0) {
        migfs_sync_to_disk();
    }
    kfree(buf);
}

static void tab_free_content(browser_tab_t* t) {
    if (t->raw_body) { kfree(t->raw_body); t->raw_body = NULL; }
    t->raw_len = 0;
    html_doc_free(&t->doc);
    if (t->direct_img_ok) {
        browser_img_free(&t->direct_img);
        t->direct_img_ok = 0;
    }
}

static void tab_schedule_nav(int tab_idx, const char* url, const char* post_body, int push_hist) {
    if (tab_idx < 0 || tab_idx >= BROWSER_MAX_TABS || !url || !url[0]) return;
    g_pending_nav = 1;
    g_pending_tab = tab_idx;
    strncpy(g_pending_url, url, sizeof(g_pending_url) - 1);
    g_pending_url[sizeof(g_pending_url) - 1] = '\0';
    if (post_body && post_body[0]) {
        strncpy(g_pending_post, post_body, sizeof(g_pending_post) - 1);
        g_pending_post[sizeof(g_pending_post) - 1] = '\0';
        g_pending_is_post = 1;
    } else {
        g_pending_post[0] = '\0';
        g_pending_is_post = 0;
    }
    g_pending_push_hist = push_hist;
    snprintf(g_tabs[tab_idx].status_msg, sizeof(g_tabs[tab_idx].status_msg), "Carregando %s...", url);
}

static int ci_has(const char* haystack, const char* needle) {
    if (!haystack || !needle) return 0;
    size_t nlen = strlen(needle);
    for (size_t i = 0; haystack[i]; i++) {
        size_t j = 0;
        while (j < nlen && haystack[i + j]) {
            char a = haystack[i + j], b = needle[j];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (j == nlen) return 1;
    }
    return 0;
}

static void browser_load_inline_images(browser_tab_t* t) {
    for (int i = 0; i < t->doc.image_count && i < HTML_MAX_IMAGES; i++) {
        html_img_slot_t* slot = &t->doc.images[i];
        if (!slot->url[0] || slot->loaded || slot->failed) continue;
        // Baixa apenas formatos suportados (BMP/PNG/GIF) ou qualquer imagem pequena
        http_response_t ir;
        if (http_get(slot->url, &ir, NULL) == 0 && ir.ok && ir.body && ir.body_len > 8) {
            if (browser_img_decode(ir.body, ir.body_len, &slot->img) == 0) {
                slot->loaded = 1;
            } else {
                slot->failed = 1;
            }
        } else {
            slot->failed = 1;
        }
        http_response_free(&ir);
    }
}

static void browser_url_encode_q(const char* src, char* dst, size_t dst_sz) {
    static const char hx[] = "0123456789ABCDEF";
    size_t pos = 0;
    while (src && *src && pos + 4 < dst_sz) {
        unsigned char c = (unsigned char)*src++;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[pos++] = (char)c;
        } else if (c == ' ') {
            dst[pos++] = '+';
        } else {
            dst[pos++] = '%';
            dst[pos++] = hx[(c >> 4) & 0xF];
            dst[pos++] = hx[c & 0xF];
        }
    }
    dst[pos] = '\0';
}

static void tab_execute_nav(int tab_idx, const char* url_in, const char* post_body, int push_hist, int vp_w) {
    browser_tab_t* t = &g_tabs[tab_idx];
    tab_free_content(t);
    t->scroll_y = 0;
    t->view_source = 0;
    g_focus_node = -1;
    g_show_cert_info = 0;

    char url[HTTP_MAX_URL];
    strncpy(url, url_in, sizeof(url) - 1);
    url[sizeof(url) - 1] = '\0';

    // Se o usuario digitou termo de busca sem ponto nem esquema, busca no migSearch bare-metal
    if (!ci_has(url, "://") && strncmp(url, "about:", 6) != 0 && !strchr(url, '.')) {
        char q[192];
        browser_url_encode_q(url, q, sizeof(q));
        snprintf(url, sizeof(url), "about:search?q=%s", q);
    }

    if (strncmp(url, "about:search", 12) == 0) {
        char* page_buf = (char*)kmalloc(24576);
        if (page_buf && migsearch_render_html(url, page_buf, 24576) > 0) {
            size_t plen = strlen(page_buf);
            t->raw_body = page_buf;
            t->raw_len = plen;
            strncpy(t->url, url, sizeof(t->url) - 1);
            t->is_https = 0;
            t->status_code = 200;
            t->elapsed_ms = 0;
            strcpy(t->content_type, "text/html");
            t->tls_cipher[0] = '\0'; t->cert_cn[0] = '\0'; t->cert_issuer[0] = '\0';
            html_parse(&t->doc, page_buf, plen, url, 0);
            html_layout(&t->doc, vp_w);
            strncpy(t->title, t->doc.title[0] ? t->doc.title : "migSearch", sizeof(t->title) - 1);
            strcpy(t->status_msg, "migSearch Bare-Metal (Indice Invertido + BM25 Q10 + PageRank)");
            sound_play_sfx(SFX_CLICK);
        } else {
            if (page_buf) kfree(page_buf);
            strcpy(t->title, "migSearch");
            strcpy(t->status_msg, "[ERRO] Falha ao renderizar about:search");
        }
    } else if (strncmp(url, "migfs://", 8) == 0) {
        const char* fpath = url + 8;
        while (*fpath == '/') fpath++;
        migfs_file_t* mf = migfs_open(fpath);
        strncpy(t->url, url, sizeof(t->url) - 1);
        t->is_https = 0;
        t->elapsed_ms = 0;
        t->tls_cipher[0] = '\0'; t->cert_cn[0] = '\0'; t->cert_issuer[0] = '\0';
        if (mf && mf->data) {
            t->status_code = 200;
            t->raw_body = (char*)kmalloc(mf->size + 1);
            if (t->raw_body) {
                memcpy(t->raw_body, mf->data, mf->size);
                t->raw_body[mf->size] = '\0';
                t->raw_len = mf->size;
            }
            int is_html = (ci_has(fpath, ".htm") || ci_has(fpath, ".html"));
            strcpy(t->content_type, is_html ? "text/html" : "text/plain");
            html_parse(&t->doc, mf->data, mf->size, url, is_html ? 0 : 1);
            html_layout(&t->doc, vp_w);
            strncpy(t->title, fpath, sizeof(t->title) - 1);
            snprintf(t->status_msg, sizeof(t->status_msg), "MIGFS local: /%s (%u B)", fpath, (unsigned int)mf->size);
        } else {
            t->status_code = 404;
            const char* nf = "<html><head><title>Arquivo nao encontrado</title></head><body>"
                             "<h1>Arquivo MIGFS nao encontrado</h1>"
                             "<p><a href=\"about:search\">Voltar ao migSearch</a></p></body></html>";
            html_parse(&t->doc, nf, strlen(nf), url, 0);
            html_layout(&t->doc, vp_w);
            strcpy(t->title, "MIGFS 404");
            strcpy(t->status_msg, "[ERRO] Arquivo nao encontrado no MIGFS");
        }
    } else if (strncmp(url, "about:", 6) == 0) {
        const char* page = html_get_builtin_page(url);
        size_t plen = strlen(page);
        t->raw_body = (char*)kmalloc(plen + 1);
        if (t->raw_body) { memcpy(t->raw_body, page, plen + 1); t->raw_len = plen; }
        strncpy(t->url, url, sizeof(t->url) - 1);
        t->is_https = 0;
        t->status_code = 200;
        t->elapsed_ms = 0;
        strcpy(t->content_type, "text/html");
        t->tls_cipher[0] = '\0'; t->cert_cn[0] = '\0'; t->cert_issuer[0] = '\0';
        html_parse(&t->doc, page, plen, url, 0);
        html_layout(&t->doc, vp_w);
        strncpy(t->title, t->doc.title, sizeof(t->title) - 1);
        strcpy(t->status_msg, "Pagina local pronta (migBrowser v0.6)");
    } else {
        http_response_t resp;
        int rc = http_request(url, post_body, &resp, NULL);
        if (rc != 0 || !resp.ok) {
            strncpy(t->url, resp.final_url[0] ? resp.final_url : url, sizeof(t->url) - 1);
            t->is_https = resp.is_https;
            t->status_code = resp.status_code;
            t->elapsed_ms = resp.elapsed_ms;
            char err_html[640];
            snprintf(err_html, sizeof(err_html),
                "<html><head><title>Erro de Conexao</title></head><body>"
                "<h1>Nao foi possivel carregar a pagina</h1>"
                "<p><b>URL:</b> %s</p>"
                "<p><b>Detalhe:</b> %s</p>"
                "<hr>"
                "<p>Verifique se a rede eth0 esta conectada, se o Firewall migFW nao bloqueou TCP ou tente outra URL.</p>"
                "<p><a href=\"about:home\">Voltar para a Pagina Inicial</a></p>"
                "</body></html>",
                t->url, resp.error_msg[0] ? resp.error_msg : "Timeout ou erro de rede");
            html_parse(&t->doc, err_html, strlen(err_html), t->url, 0);
            html_layout(&t->doc, vp_w);
            strcpy(t->title, "Erro de Rede");
            snprintf(t->status_msg, sizeof(t->status_msg), "[ERRO] %s",
                     resp.error_msg[0] ? resp.error_msg : "Falha HTTP/TLS");
            http_response_free(&resp);
            sound_play_sfx(SFX_ALERT);
        } else {
            strncpy(t->url, resp.final_url, sizeof(t->url) - 1);
            t->is_https    = resp.is_https;
            t->status_code = resp.status_code;
            t->elapsed_ms  = resp.elapsed_ms;
            strncpy(t->content_type, resp.content_type, sizeof(t->content_type) - 1);
            strncpy(t->tls_cipher,   resp.tls_cipher,   sizeof(t->tls_cipher) - 1);
            strncpy(t->cert_cn,      resp.cert_cn,      sizeof(t->cert_cn) - 1);
            strncpy(t->cert_issuer,  resp.cert_issuer,  sizeof(t->cert_issuer) - 1);

            // Detecta se a propria URL retornou uma imagem BMP/PNG/GIF direta!
            if (ci_has(t->content_type, "image/") &&
                browser_img_decode(resp.body, resp.body_len, &t->direct_img) == 0) {
                t->direct_img_ok = 1;
                t->raw_len = resp.body_len;
                snprintf(t->title, sizeof(t->title), "Imagem %dx%d", t->direct_img.width, t->direct_img.height);
                snprintf(t->status_msg, sizeof(t->status_msg), "%s %d | Imagem %dx%d (%u B) em %u ms",
                         t->is_https ? "HTTPS" : "HTTP", t->status_code,
                         t->direct_img.width, t->direct_img.height,
                         (unsigned int)resp.body_len, (unsigned int)t->elapsed_ms);
            } else {
                t->raw_body = (char*)kmalloc(resp.body_len + 1);
                if (t->raw_body) {
                    memcpy(t->raw_body, resp.body, resp.body_len);
                    t->raw_body[resp.body_len] = '\0';
                    t->raw_len = resp.body_len;
                }
                int is_plain = ci_has(t->content_type, "text/plain") || ci_has(t->content_type, "application/json");
                html_parse(&t->doc, (const char*)resp.body, resp.body_len, t->url, is_plain);
                if (resp.status_code == 200) {
                    migsearch_auto_index_web(t->url, t->doc.title, (const char*)resp.body, resp.body_len, is_plain);
                }
                if (t->doc.image_count > 0) {
                    browser_load_inline_images(t);
                }
                html_layout(&t->doc, vp_w);
                strncpy(t->title, t->doc.title, sizeof(t->title) - 1);
                snprintf(t->status_msg, sizeof(t->status_msg), "%s %d | %u B | %u ms%s%s",
                         t->is_https ? "HTTPS TLS1.2" : "HTTP", t->status_code,
                         (unsigned int)resp.body_len, (unsigned int)t->elapsed_ms,
                         t->is_https ? " | " : "", t->is_https ? t->tls_cipher : "");
            }
            http_response_free(&resp);
            sound_play_sfx(SFX_SUCCESS);
        }
    }

    if (push_hist) {
        if (t->hist_pos + 1 < BROWSER_MAX_HISTORY) {
            t->hist_pos++;
            t->hist_count = t->hist_pos + 1;
        } else {
            for (int i = 1; i < BROWSER_MAX_HISTORY; i++) {
                strcpy(t->history[i - 1], t->history[i]);
            }
            t->hist_pos = BROWSER_MAX_HISTORY - 1;
            t->hist_count = BROWSER_MAX_HISTORY;
        }
        strncpy(t->history[t->hist_pos], t->url, HTTP_MAX_URL - 1);
    }

    if (tab_idx == g_active_tab) {
        strncpy(g_url_input, t->url, sizeof(g_url_input) - 1);
    }
}

void app_browser_init(void) {
    if (g_initialized) return;
    memset(g_tabs, 0, sizeof(g_tabs));
    bookmarks_load();
    g_tabs[0].used = 1;
    g_tabs[0].hist_pos = -1;
    g_active_tab = 0;
    g_initialized = 1;
    tab_execute_nav(0, "about:home", NULL, 1, 740);
}

void app_browser_open_url(const char* url) {
    app_browser_init();
    if (url && url[0]) {
        tab_schedule_nav(g_active_tab, url, NULL, 1);
    }
}

void app_browser_tick(gui_window_t* win) {
    if (!g_initialized) app_browser_init();
    if (!g_pending_nav) return;

    int tab = g_pending_tab;
    char u[HTTP_MAX_URL];
    char pb[256];
    int is_p = g_pending_is_post;
    int ph   = g_pending_push_hist;
    strcpy(u, g_pending_url);
    strcpy(pb, g_pending_post);
    g_pending_nav = 0;

    int vp_w = win ? (win->w - 28) : 740;
    tab_execute_nav(tab, u, is_p ? pb : NULL, ph, vp_w);
}

// ============================================================
// Renderizacao 2x para titulos H1/H2 + Blit de Imagens no Viewport
// ============================================================

static void draw_str_clipped_rect(int x, int y, const char* s, uint32_t fg,
                                  int min_x, int max_x, int min_y, int max_y, int scale2x) {
    int cx = x;
    int step = scale2x ? 16 : 8;
    while (*s) {
        if (cx + step > max_x) break;
        if (scale2x) {
            // Renderizacao nitida 2x usando a fonte 8x8 em negrito/ampliada
            gui_draw_char_clipped(cx,     y,     *s, fg, min_x, max_x, min_y, max_y);
            gui_draw_char_clipped(cx + 1, y,     *s, fg, min_x, max_x, min_y, max_y);
            gui_draw_char_clipped(cx,     y + 1, *s, fg, min_x, max_x, min_y, max_y);
            gui_draw_char_clipped(cx + 1, y + 1, *s, fg, min_x, max_x, min_y, max_y);
            cx += 9;
        } else {
            gui_draw_char_clipped(cx, y, *s, fg, min_x, max_x, min_y, max_y);
            cx += 8;
        }
        s++;
    }
}

static void draw_wrapped_text(int x, int y, int max_w, const char* text, uint32_t fg,
                              int scale2x, int underline,
                              int min_x, int max_x, int min_y, int max_y) {
    int char_w = scale2x ? 9 : 8;
    int row_h  = scale2x ? 18 : 15;
    int cpl = max_w / char_w;
    if (cpl < 8) cpl = 8;

    size_t len = strlen(text);
    size_t pos = 0;
    int cy = y;

    while (pos < len) {
        size_t take = len - pos;
        if ((int)take > cpl) {
            take = (size_t)cpl;
            // Tenta quebrar em espaco
            size_t back = take;
            while (back > 4 && text[pos + back] != ' ') back--;
            if (text[pos + back] == ' ') take = back;
        }

        if (cy + row_h >= min_y && cy <= max_y) {
            char line[160];
            if (take >= sizeof(line)) take = sizeof(line) - 1;
            memcpy(line, text + pos, take);
            line[take] = '\0';
            draw_str_clipped_rect(x, cy, line, fg, min_x, max_x, min_y, max_y, scale2x);
            if (underline && cy + 12 >= min_y && cy + 12 <= max_y) {
                int lw = (int)take * char_w;
                if (x + lw > max_x) lw = max_x - x;
                if (lw > 0) gui_draw_line_h(x, cy + 12, lw, fg);
            }
        }
        pos += take;
        while (pos < len && text[pos] == ' ') pos++;
        cy += row_h;
    }
}

static void blit_image_clipped(const browser_img_t* img, int dx, int dy, int dw, int dh,
                               int min_x, int max_x, int min_y, int max_y) {
    if (!img || !img->pixels || img->width <= 0 || img->height <= 0 || dw <= 0 || dh <= 0) return;
    for (int py = 0; py < dh; py++) {
        int sy = dy + py;
        if (sy < min_y || sy >= max_y) continue;
        int iy = (py * img->height) / dh;
        for (int px = 0; px < dw; px++) {
            int sx = dx + px;
            if (sx < min_x || sx >= max_x) continue;
            int ix = (px * img->width) / dw;
            gui_draw_pixel(sx, sy, img->pixels[iy * img->width + ix]);
        }
    }
}

// Coordenadas fixas da Chrome UI do migBrowser dentro da janela
// y+22..y+44: Barra de Abas
// y+46..y+72: Barra de Navegacao (Voltar, Avancar, Reload, Home, [HTTPS], URL, Ir, Fav, Src, Save)
// y+74..y+94: Barra de Favoritos
// y+96..y+h-24: Viewport
// y+h-22..y+h-2: Barra de Status

void app_browser_render(gui_window_t* win, int mx, int my) {
    if (!g_initialized) app_browser_init();
    browser_tab_t* t = &g_tabs[g_active_tab];

    int wx = win->x, wy = win->y, ww = win->w, wh = win->h;

    // 1. Barra de Abas (y+22..y+44)
    gui_draw_rect_fill(wx + 4, wy + 22, ww - 8, 22, 0x00C8CED8);
    gui_draw_line_h(wx + 4, wy + 44, ww - 8, GUI_COLOR_DARK_GRAY);

    int tx = wx + 8;
    int tab_w = 148;
    for (int i = 0; i < BROWSER_MAX_TABS; i++) {
        if (!g_tabs[i].used) continue;
        int act = (i == g_active_tab);
        uint32_t bg = act ? GUI_COLOR_WHITE : 0x00D8DDE6;
        gui_draw_rect_fill(tx, wy + 24, tab_w, 20, bg);
        gui_draw_rect(tx, wy + 24, tab_w, 20, GUI_COLOR_DARK_GRAY);
        if (act) gui_draw_line_h(tx + 1, wy + 44, tab_w - 2, GUI_COLOR_WHITE);

        char tlbl[20];
        strncpy(tlbl, g_tabs[i].title[0] ? g_tabs[i].title : "Nova Aba", 15);
        tlbl[15] = '\0';
        gui_draw_string_clipped(tx + 6, wy + 28, tlbl, act ? GUI_COLOR_BLACK : GUI_COLOR_DARK_GRAY, tx + tab_w - 18);
        gui_draw_string_clipped(tx + tab_w - 14, wy + 28, "x", GUI_COLOR_LIGHT_RED, tx + tab_w - 2);
        tx += tab_w + 3;
    }
    // Botao '+' Nova Aba
    gui_draw_button(tx, wy + 25, 22, 18, "+", 0);

    // 2. Barra de Navegacao (y+46..y+72)
    gui_draw_rect_fill(wx + 4, wy + 45, ww - 8, 28, GUI_COLOR_LIGHT_GRAY);
    gui_draw_button(wx + 8,   wy + 49, 26, 20, "<", 0);
    gui_draw_button(wx + 36,  wy + 49, 26, 20, ">", 0);
    gui_draw_button(wx + 64,  wy + 49, 26, 20, "R", 0);
    gui_draw_button(wx + 92,  wy + 49, 44, 20, "Home", 0);

    // Cadeado HTTPS / HTTP / LOCAL clicavel
    int lock_x = wx + 140;
    int lock_w = 56;
    uint32_t lock_bg = t->is_https ? 0x001E7E34 : (strncmp(t->url, "about:", 6) == 0 ? 0x00336699 : 0x00B8860B);
    const char* lock_lbl = t->is_https ? "HTTPS" : (strncmp(t->url, "about:", 6) == 0 ? "LOCAL" : "HTTP");
    gui_draw_rect_fill(lock_x, wy + 49, lock_w, 20, lock_bg);
    gui_draw_rect(lock_x, wy + 49, lock_w, 20, GUI_COLOR_BLACK);
    gui_draw_string_clipped(lock_x + 8, wy + 53, lock_lbl, GUI_COLOR_WHITE, lock_x + lock_w - 2);

    // Botoes a direita: [Ir] [Fav] [Src] [Save]
    int save_x = wx + ww - 48;
    int src_x  = save_x - 38;
    int fav_x  = src_x - 38;
    int go_x   = fav_x - 32;
    gui_draw_button(go_x,   wy + 49, 28, 20, "Ir", 0);
    gui_draw_button(fav_x,  wy + 49, 34, 20, "Fav", 0);
    gui_draw_button(src_x,  wy + 49, 34, 20, "Src", t->view_source);
    gui_draw_button(save_x, wy + 49, 42, 20, "Save", 0);

    // Campo de URL
    int url_x = lock_x + lock_w + 4;
    int url_w = go_x - url_x - 4;
    gui_draw_rect_fill(url_x, wy + 49, url_w, 20, GUI_COLOR_WHITE);
    gui_draw_rect(url_x, wy + 49, url_w, 20, g_url_focus ? GUI_COLOR_ACCENT_BLUE : GUI_COLOR_DARK_GRAY);
    if (g_url_focus) gui_draw_rect(url_x + 1, wy + 50, url_w - 2, 18, GUI_COLOR_LIGHT_BLUE);

    // Mostra o final da URL se nao couber inteira
    int max_url_chars = (url_w - 14) / 8;
    if (max_url_chars < 10) max_url_chars = 10;
    const char* uview = g_url_input;
    size_t ulen = strlen(g_url_input);
    if ((int)ulen > max_url_chars) uview = g_url_input + (ulen - (size_t)max_url_chars);
    gui_draw_string_clipped(url_x + 5, wy + 53, uview, GUI_COLOR_BLACK, url_x + url_w - 6);
    if (g_url_focus) {
        int cur_x = url_x + 5 + (int)strlen(uview) * 8;
        if (cur_x < url_x + url_w - 4) gui_draw_line_v(cur_x, wy + 52, 14, GUI_COLOR_BLACK);
    }

    // 3. Barra de Favoritos (y+74..y+94)
    gui_draw_rect_fill(wx + 4, wy + 73, ww - 8, 21, 0x00ECEFF4);
    gui_draw_line_h(wx + 4, wy + 94, ww - 8, GUI_COLOR_MID_GRAY);
    int bx = wx + 8;
    for (int i = 0; i < g_bookmark_count; i++) {
        int bw = (int)strlen(g_bookmarks[i].label) * 8 + 12;
        if (bx + bw > wx + ww - 8) break;
        gui_draw_rect_fill(bx, wy + 76, bw, 15, GUI_COLOR_WHITE);
        gui_draw_rect(bx, wy + 76, bw, 15, GUI_COLOR_MID_GRAY);
        gui_draw_string_clipped(bx + 6, wy + 78, g_bookmarks[i].label, GUI_COLOR_ACCENT_BLUE, bx + bw - 2);
        bx += bw + 4;
    }

    // 4. Viewport (y+96..y+h-24)
    int vp_x = wx + 6;
    int vp_y = wy + 96;
    int vp_w = ww - 26;
    int vp_h = wh - 120;
    if (vp_h < 60) vp_h = 60;

    gui_draw_rect_fill(vp_x, vp_y, vp_w, vp_h, GUI_COLOR_WHITE);
    gui_draw_rect(vp_x, vp_y, vp_w, vp_h, GUI_COLOR_DARK_GRAY);

    // Recalcula layout se a largura mudou
    if (!t->direct_img_ok && t->doc.nodes && t->doc.layout_width != vp_w) {
        html_layout(&t->doc, vp_w);
    }

    int max_scroll = 0;
    if (t->direct_img_ok) {
        int ih = t->direct_img.height + 24;
        max_scroll = (ih > vp_h) ? (ih - vp_h) : 0;
    } else {
        max_scroll = (t->doc.content_height > vp_h) ? (t->doc.content_height - vp_h) : 0;
    }
    if (t->scroll_y < 0) t->scroll_y = 0;
    if (t->scroll_y > max_scroll) t->scroll_y = max_scroll;

    int min_x = vp_x + 2, max_x = vp_x + vp_w - 2;
    int min_y = vp_y + 2, max_y = vp_y + vp_h - 2;

    const char* hover_url = NULL;

    if (t->direct_img_ok && !t->view_source) {
        int iw = t->direct_img.width;
        int ih = t->direct_img.height;
        if (iw > vp_w - 24 && iw > 0) { ih = (ih * (vp_w - 24)) / iw; iw = vp_w - 24; }
        blit_image_clipped(&t->direct_img, vp_x + 12, vp_y + 12 - t->scroll_y, iw, ih, min_x, max_x, min_y, max_y);
    } else if (t->doc.nodes) {
        for (int i = 0; i < t->doc.node_count; i++) {
            const html_node_t* n = &t->doc.nodes[i];
            int nx = vp_x + n->x;
            int ny = vp_y + n->y - t->scroll_y;
            if (ny + n->h < min_y || ny > max_y) continue;

            if (n->type == HTML_NODE_HR) {
                if (ny >= min_y && ny < max_y) {
                    gui_draw_line_h(nx, ny, n->w, GUI_COLOR_MID_GRAY);
                }
            } else if (n->type == HTML_NODE_IMG) {
                if (n->img_idx >= 0 && n->img_idx < t->doc.image_count &&
                    t->doc.images[n->img_idx].loaded) {
                    blit_image_clipped(&t->doc.images[n->img_idx].img, nx, ny, n->w, n->h,
                                       min_x, max_x, min_y, max_y);
                } else {
                    int fy = (ny < min_y) ? min_y : ny;
                    int fh = (ny + n->h > max_y) ? (max_y - fy) : (ny + n->h - fy);
                    if (fh > 2) {
                        gui_draw_rect_fill(nx, fy, n->w, fh, 0x00F0F2F5);
                        gui_draw_rect(nx, fy, n->w, fh, GUI_COLOR_MID_GRAY);
                        draw_str_clipped_rect(nx + 6, ny + 8, n->text, GUI_COLOR_DARK_GRAY, min_x, max_x, min_y, max_y, 0);
                    }
                }
            } else if (n->type == HTML_NODE_INPUT) {
                int focused = (g_focus_node == i && !g_url_focus);
                if (ny >= min_y && ny + n->h <= max_y) {
                    gui_draw_rect_fill(nx, ny, n->w, n->h, 0x00FAFAFA);
                    gui_draw_rect(nx, ny, n->w, n->h, focused ? GUI_COLOR_ACCENT_BLUE : GUI_COLOR_DARK_GRAY);
                    if (focused) gui_draw_rect(nx + 1, ny + 1, n->w - 2, n->h - 2, GUI_COLOR_LIGHT_BLUE);
                    draw_str_clipped_rect(nx + 6, ny + 6, n->text, GUI_COLOR_BLACK, nx + 2, nx + n->w - 4, min_y, max_y, 0);
                    if (focused) {
                        int cx = nx + 6 + (int)strlen(n->text) * 8;
                        if (cx < nx + n->w - 4) gui_draw_line_v(cx, ny + 4, 15, GUI_COLOR_BLACK);
                    }
                }
            } else if (n->type == HTML_NODE_SUBMIT) {
                if (ny >= min_y && ny + n->h <= max_y) {
                    gui_draw_button(nx, ny, n->w, n->h, n->text, 0);
                }
            } else if (n->type == HTML_NODE_TEXT) {
                uint32_t fg = GUI_COLOR_BLACK;
                int sc2 = 0, ul = 0;
                if (n->style == HTML_STYLE_H1)      { fg = 0x000A2E6E; sc2 = 1; }
                else if (n->style == HTML_STYLE_H2) { fg = 0x001E4477; sc2 = 1; }
                else if (n->style == HTML_STYLE_H3) { fg = 0x00222222; }
                else if (n->style == HTML_STYLE_BOLD) { fg = 0x00111111; }
                else if (n->style == HTML_STYLE_LINK) {
                    fg = 0x000044CC; ul = 1;
                    if (mx >= nx && mx <= nx + n->w && my >= ny && my <= ny + n->h &&
                        my >= min_y && my <= max_y) {
                        fg = 0x00CC0000;
                        hover_url = n->attr;
                    }
                } else if (n->style == HTML_STYLE_CODE) {
                    fg = 0x00224422;
                    int by = (ny < min_y) ? min_y : ny;
                    int bh = (ny + n->h > max_y) ? (max_y - by) : (ny + n->h - by);
                    if (bh > 2) gui_draw_rect_fill(nx - 2, by, n->w + 4, bh, 0x00F4F6F8);
                } else if (n->style == HTML_STYLE_QUOTE) {
                    fg = 0x00444455;
                    int by = (ny < min_y) ? min_y : ny;
                    int bh = (ny + n->h > max_y) ? (max_y - by) : (ny + n->h - by);
                    if (bh > 2) gui_draw_rect_fill(nx - 8, by, 3, bh, GUI_COLOR_TITLE_BLUE);
                }
                draw_wrapped_text(nx, ny, n->w, n->text, fg, sc2, ul, min_x, max_x, min_y, max_y);
            }
        }
    }

    // Pop-up informativo do Certificado TLS 1.2 (ao clicar no cadeado HTTPS!)
    if (g_show_cert_info && t->is_https) {
        int px = vp_x + 12, py = vp_y + 8, pw = 450, ph = 84;
        if (pw > vp_w - 24) pw = vp_w - 24;
        gui_draw_rect_fill(px, py, pw, ph, 0x00E8F5E9);
        gui_draw_rect(px, py, pw, ph, 0x001E7E34);
        gui_draw_string_clipped(px + 10, py + 8,  "CONEXAO SEGURA - TLS 1.2 BARE-METAL (X25519 + AEAD)", 0x001B5E20, px + pw - 8);
        char cl[96];
        snprintf(cl, sizeof(cl), "Cifra:   %s", t->tls_cipher[0] ? t->tls_cipher : "AEAD");
        gui_draw_string_clipped(px + 10, py + 26, cl, GUI_COLOR_BLACK, px + pw - 8);
        snprintf(cl, sizeof(cl), "Cert CN: %s", t->cert_cn[0] ? t->cert_cn : "(nao informado)");
        gui_draw_string_clipped(px + 10, py + 44, cl, GUI_COLOR_BLACK, px + pw - 8);
        snprintf(cl, sizeof(cl), "Emissor: %s", t->cert_issuer[0] ? t->cert_issuer : "(nao informado)");
        gui_draw_string_clipped(px + 10, py + 62, cl, GUI_COLOR_DARK_GRAY, px + pw - 8);
    }

    // 5. Barra de Rolagem Vertical (direita do viewport)
    int sb_x = vp_x + vp_w + 2;
    int sb_w = 14;
    gui_draw_rect_fill(sb_x, vp_y, sb_w, vp_h, 0x00E0E0E0);
    gui_draw_rect(sb_x, vp_y, sb_w, vp_h, GUI_COLOR_DARK_GRAY);
    if (max_scroll > 0) {
        int thumb_h = (vp_h * vp_h) / (vp_h + max_scroll);
        if (thumb_h < 24) thumb_h = 24;
        if (thumb_h > vp_h - 4) thumb_h = vp_h - 4;
        int thumb_y = vp_y + 2 + ((vp_h - thumb_h - 4) * t->scroll_y) / max_scroll;
        gui_draw_rect_fill(sb_x + 2, thumb_y, sb_w - 4, thumb_h, GUI_COLOR_TITLE_BLUE);
    }

    // 6. Barra de Status Inferior (y+h-22..y+h-2)
    gui_draw_rect_fill(wx + 4, wy + wh - 22, ww - 8, 19, GUI_COLOR_LIGHT_GRAY);
    gui_draw_line_h(wx + 4, wy + wh - 22, ww - 8, GUI_COLOR_MID_GRAY);
    const char* st = hover_url ? hover_url : t->status_msg;
    gui_draw_string_clipped(wx + 10, wy + wh - 17, st, hover_url ? GUI_COLOR_ACCENT_BLUE : GUI_COLOR_DARK_GRAY, wx + ww - 10);
}

void app_browser_handle_click(gui_window_t* win, int mx, int my) {
    if (!g_initialized) app_browser_init();
    browser_tab_t* t = &g_tabs[g_active_tab];
    int wx = win->x, wy = win->y, ww = win->w, wh = win->h;

    // 1. Cliques na Barra de Abas (y+22..y+44)
    if (my >= wy + 22 && my <= wy + 44) {
        int tx = wx + 8;
        int tab_w = 148;
        for (int i = 0; i < BROWSER_MAX_TABS; i++) {
            if (!g_tabs[i].used) continue;
            if (mx >= tx && mx <= tx + tab_w) {
                if (mx >= tx + tab_w - 18) {
                    // Fecha aba (se houver mais de 1 aberta)
                    int cnt = 0;
                    for (int k = 0; k < BROWSER_MAX_TABS; k++) if (g_tabs[k].used) cnt++;
                    if (cnt > 1) {
                        tab_free_content(&g_tabs[i]);
                        g_tabs[i].used = 0;
                        if (g_active_tab == i) {
                            for (int k = 0; k < BROWSER_MAX_TABS; k++) {
                                if (g_tabs[k].used) { g_active_tab = k; break; }
                            }
                            strncpy(g_url_input, g_tabs[g_active_tab].url, sizeof(g_url_input) - 1);
                        }
                        sound_play_sfx(SFX_CLICK);
                    }
                    return;
                }
                g_active_tab = i;
                g_url_focus = 0;
                g_focus_node = -1;
                strncpy(g_url_input, g_tabs[i].url, sizeof(g_url_input) - 1);
                sound_play_sfx(SFX_CLICK);
                return;
            }
            tx += tab_w + 3;
        }
        // Botao '+'
        if (mx >= tx && mx <= tx + 24) {
            for (int i = 0; i < BROWSER_MAX_TABS; i++) {
                if (!g_tabs[i].used) {
                    memset(&g_tabs[i], 0, sizeof(browser_tab_t));
                    g_tabs[i].used = 1;
                    g_tabs[i].hist_pos = -1;
                    g_active_tab = i;
                    tab_execute_nav(i, "about:home", NULL, 1, ww - 28);
                    sound_play_sfx(SFX_CLICK);
                    return;
                }
            }
        }
        return;
    }

    // 2. Barra de Navegacao (y+46..y+72)
    if (my >= wy + 46 && my <= wy + 72) {
        int lock_x = wx + 140, lock_w = 56;
        int save_x = wx + ww - 48;
        int src_x  = save_x - 38;
        int fav_x  = src_x - 38;
        int go_x   = fav_x - 32;
        int url_x  = lock_x + lock_w + 4;
        int url_w  = go_x - url_x - 4;

        if (mx >= wx + 8 && mx <= wx + 34) {
            // Voltar
            if (t->hist_pos > 0) {
                t->hist_pos--;
                tab_schedule_nav(g_active_tab, t->history[t->hist_pos], NULL, 0);
                sound_play_sfx(SFX_CLICK);
            }
        } else if (mx >= wx + 36 && mx <= wx + 62) {
            // Avancar
            if (t->hist_pos + 1 < t->hist_count) {
                t->hist_pos++;
                tab_schedule_nav(g_active_tab, t->history[t->hist_pos], NULL, 0);
                sound_play_sfx(SFX_CLICK);
            }
        } else if (mx >= wx + 64 && mx <= wx + 90) {
            // Reload
            tab_schedule_nav(g_active_tab, t->url, NULL, 0);
            sound_play_sfx(SFX_CLICK);
        } else if (mx >= wx + 92 && mx <= wx + 136) {
            // Home
            tab_schedule_nav(g_active_tab, "about:home", NULL, 1);
            sound_play_sfx(SFX_CLICK);
        } else if (mx >= lock_x && mx <= lock_x + lock_w) {
            // Mostra detalhes do certificado TLS 1.2
            g_show_cert_info = !g_show_cert_info;
            sound_play_sfx(SFX_CLICK);
        } else if (mx >= url_x && mx <= url_x + url_w) {
            g_url_focus = 1;
            g_focus_node = -1;
            g_show_cert_info = 0;
        } else if (mx >= go_x && mx <= go_x + 28) {
            g_url_focus = 0;
            tab_schedule_nav(g_active_tab, g_url_input, NULL, 1);
            sound_play_sfx(SFX_CLICK);
        } else if (mx >= fav_x && mx <= fav_x + 34) {
            // Adiciona pagina atual aos Favoritos no MIGFS
            if (g_bookmark_count < BROWSER_MAX_BOOKMARKS) {
                int dup = 0;
                for (int i = 0; i < g_bookmark_count; i++) {
                    if (strcmp(g_bookmarks[i].url, t->url) == 0) { dup = 1; break; }
                }
                if (!dup) {
                    strncpy(g_bookmarks[g_bookmark_count].label, t->title[0] ? t->title : "Site", 14);
                    g_bookmarks[g_bookmark_count].label[14] = '\0';
                    strncpy(g_bookmarks[g_bookmark_count].url, t->url, 255);
                    g_bookmark_count++;
                    bookmarks_save();
                    strcpy(t->status_msg, "[FAV] Adicionado aos Favoritos e salvo no MIGFS!");
                    sound_play_sfx(SFX_SUCCESS);
                }
            }
        } else if (mx >= src_x && mx <= src_x + 34) {
            // Alterna Ver Codigo-Fonte HTML
            if (t->raw_body && t->raw_len > 0) {
                t->view_source = !t->view_source;
                t->scroll_y = 0;
                html_parse(&t->doc, t->raw_body, t->raw_len, t->url, t->view_source);
                html_layout(&t->doc, ww - 26);
                sound_play_sfx(SFX_CLICK);
            }
        } else if (mx >= save_x && mx <= save_x + 42) {
            // Salva pagina no MIGFS
            if (t->raw_body && t->raw_len > 0) {
                if (migfs_exists("web_page.html")) migfs_delete("web_page.html");
                if (migfs_create("web_page.html", t->raw_body, t->raw_len, 0) == 0) {
                    migfs_sync_to_disk();
                    strcpy(t->status_msg, "[SALVO] Pagina gravada em /web_page.html no MIGFS!");
                    sound_play_sfx(SFX_SUCCESS);
                }
            }
        }
        return;
    }

    // 3. Barra de Favoritos (y+74..y+94)
    if (my >= wy + 74 && my <= wy + 94) {
        int bx = wx + 8;
        for (int i = 0; i < g_bookmark_count; i++) {
            int bw = (int)strlen(g_bookmarks[i].label) * 8 + 12;
            if (mx >= bx && mx <= bx + bw) {
                g_url_focus = 0;
                tab_schedule_nav(g_active_tab, g_bookmarks[i].url, NULL, 1);
                sound_play_sfx(SFX_CLICK);
                return;
            }
            bx += bw + 4;
        }
        return;
    }

    // 4. Cliques no Viewport / Scrollbar
    int vp_x = wx + 6, vp_y = wy + 96, vp_w = ww - 26, vp_h = wh - 120;
    if (mx >= vp_x + vp_w && mx <= vp_x + vp_w + 18 && my >= vp_y && my <= vp_y + vp_h) {
        int max_scroll = (t->doc.content_height > vp_h) ? (t->doc.content_height - vp_h) : 0;
        if (max_scroll > 0) {
            t->scroll_y = ((my - vp_y) * max_scroll) / vp_h;
        }
        return;
    }

    if (mx >= vp_x && mx <= vp_x + vp_w && my >= vp_y && my <= vp_y + vp_h) {
        g_url_focus = 0;
        g_show_cert_info = 0;
        g_focus_node = -1;

        if (!t->doc.nodes) return;
        for (int i = 0; i < t->doc.node_count; i++) {
            html_node_t* n = &t->doc.nodes[i];
            int nx = vp_x + n->x;
            int ny = vp_y + n->y - t->scroll_y;
            if (mx >= nx && mx <= nx + n->w && my >= ny && my <= ny + n->h) {
                if (n->type == HTML_NODE_TEXT && n->style == HTML_STYLE_LINK && n->attr[0]) {
                    tab_schedule_nav(g_active_tab, n->attr, NULL, 1);
                    sound_play_sfx(SFX_CLICK);
                    return;
                }
                if (n->type == HTML_NODE_INPUT) {
                    g_focus_node = i;
                    sound_play_sfx(SFX_CLICK);
                    return;
                }
                if (n->type == HTML_NODE_SUBMIT && n->form_idx >= 0) {
                    char f_url[HTTP_MAX_URL], f_post[256];
                    int is_post = 0;
                    html_build_form_submit(&t->doc, n->form_idx, f_url, sizeof(f_url), f_post, sizeof(f_post), &is_post);
                    if (f_url[0]) {
                        tab_schedule_nav(g_active_tab, f_url, is_post ? f_post : NULL, 1);
                        sound_play_sfx(SFX_CLICK);
                    }
                    return;
                }
            }
        }
    }
}

void app_browser_handle_key(unsigned char key) {
    if (!g_initialized) app_browser_init();
    browser_tab_t* t = &g_tabs[g_active_tab];

    if (g_url_focus) {
        size_t len = strlen(g_url_input);
        if (key == KEY_ENTER) {
            g_url_focus = 0;
            tab_schedule_nav(g_active_tab, g_url_input, NULL, 1);
            sound_play_sfx(SFX_CLICK);
        } else if (key == KEY_BACKSPACE) {
            if (len > 0) g_url_input[len - 1] = '\0';
        } else if (key >= 32 && key <= 126 && len + 1 < sizeof(g_url_input)) {
            g_url_input[len] = (char)key;
            g_url_input[len + 1] = '\0';
        }
        return;
    }

    if (g_focus_node >= 0 && t->doc.nodes && g_focus_node < t->doc.node_count) {
        html_node_t* n = &t->doc.nodes[g_focus_node];
        if (n->type == HTML_NODE_INPUT) {
            size_t len = strlen(n->text);
            if (key == KEY_ENTER && n->form_idx >= 0) {
                char f_url[HTTP_MAX_URL], f_post[256];
                int is_post = 0;
                html_build_form_submit(&t->doc, n->form_idx, f_url, sizeof(f_url), f_post, sizeof(f_post), &is_post);
                if (f_url[0]) {
                    tab_schedule_nav(g_active_tab, f_url, is_post ? f_post : NULL, 1);
                    sound_play_sfx(SFX_CLICK);
                }
            } else if (key == KEY_BACKSPACE) {
                if (len > 0) n->text[len - 1] = '\0';
            } else if (key >= 32 && key <= 126 && len + 1 < sizeof(n->text)) {
                n->text[len] = (char)key;
                n->text[len + 1] = '\0';
            }
            return;
        }
    }

    // Rolagem pelo teclado
    if (key == KEY_DOWN_ARROW)    t->scroll_y += 40;
    else if (key == KEY_UP_ARROW) t->scroll_y -= 40;
    else if (key == KEY_PAGEDOWN) t->scroll_y += 220;
    else if (key == KEY_PAGEUP)   t->scroll_y -= 220;
    else if (key == KEY_HOME)     t->scroll_y = 0;
    if (t->scroll_y < 0) t->scroll_y = 0;
}

void app_browser_handle_scroll(int delta) {
    if (!g_initialized) return;
    g_tabs[g_active_tab].scroll_y -= delta * 48;
    if (g_tabs[g_active_tab].scroll_y < 0) g_tabs[g_active_tab].scroll_y = 0;
}
