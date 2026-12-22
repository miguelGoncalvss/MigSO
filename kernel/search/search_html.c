#include <search/migsearch.h>
#include <net/net_sec.h>
#include <kernel/kheap.h>
#include <libc/string.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>

// ============================================================
// Gerador Dinamico de Paginas HTML para about:search
// Compativel com o motor de layout do migBrowser (browser_html.c)
// ============================================================

static void html_append(char* buf, size_t max_sz, size_t* pos, const char* str) {
    if (!buf || !pos || !str || *pos >= max_sz - 1) return;
    size_t len = strlen(str);
    if (*pos + len >= max_sz) len = max_sz - 1 - *pos;
    memcpy(buf + *pos, str, len);
    *pos += len;
    buf[*pos] = '\0';
}

static void url_encode_simple(const char* src, char* dst, size_t dst_sz) {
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

static int query_get_param(const char* url, const char* key, char* out, size_t out_sz) {
    out[0] = '\0';
    if (!url || !key) return 0;
    const char* q = strchr(url, '?');
    if (!q) return 0;
    q++;

    size_t klen = strlen(key);
    while (*q) {
        const char* amp = strchr(q, '&');
        size_t seg_len = amp ? (size_t)(amp - q) : strlen(q);
        if (seg_len > klen && strncasecmp(q, key, klen) == 0 && q[klen] == '=') {
            char raw[256];
            size_t vlen = seg_len - (klen + 1);
            if (vlen >= sizeof(raw)) vlen = sizeof(raw) - 1;
            memcpy(raw, q + klen + 1, vlen);
            raw[vlen] = '\0';
            msearch_url_decode(raw, out, out_sz);
            return 1;
        }
        if (!amp) break;
        q = amp + 1;
    }
    return 0;
}

static void fmt_q10(uint32_t v_q10, char* out, size_t out_sz) {
    uint32_t ip = v_q10 / 1024U;
    uint32_t fp = ((v_q10 % 1024U) * 100U) / 1024U;
    snprintf(out, out_sz, "%u.%u%u", (unsigned int)ip, (unsigned int)(fp / 10U), (unsigned int)(fp % 10U));
}

static const char* src_badge(uint8_t src_type) {
    if (src_type == MSEARCH_SRC_MIGFS)     return "[LOCAL]";
    if (src_type == MSEARCH_SRC_CRAWL)     return "[CRAWL]";
    if (src_type == MSEARCH_SRC_WEB_VISIT) return "[WEB]";
    return "[DOC]";
}

static void render_header_nav(char* out, size_t out_sz, size_t* pos, const char* cur_q) {
    char esc_q[160];
    msearch_html_escape(cur_q ? cur_q : "", esc_q, sizeof(esc_q));

    html_append(out, out_sz, pos,
        "<h1>migSearch v1.0 - Motor de Busca Bare-Metal</h1>"
        "<form action=\"about:search\" method=\"GET\">"
        "<input type=\"text\" name=\"q\" value=\"");
    html_append(out, out_sz, pos, esc_q);
    html_append(out, out_sz, pos,
        "\">"
        "<input type=\"submit\" value=\"Pesquisar\">"
        "</form>"
        "<p><a href=\"about:search\">Inicio</a> | "
        "<a href=\"about:search?mode=crawl\">Mini-Crawler</a> | "
        "<a href=\"about:search?stats=1\">Indice e Estatisticas</a> | "
        "<a href=\"about:search?action=reindex\">Reindexar MIGFS</a> | "
        "<a href=\"about:home\">migBrowser Home</a></p>"
        "<hr>");
}

int migsearch_render_html(const char* about_url, char* out_buf, size_t out_sz) {
    if (!out_buf || out_sz < 512) return -1;
    out_buf[0] = '\0';
    size_t pos = 0;

    if (!migsearch_is_ready()) migsearch_init();

    char q_param[128] = "";
    char mode[32]     = "";
    char action[32]   = "";
    char stats_p[16]  = "";
    char notice[192]  = "";

    query_get_param(about_url, "q",      q_param, sizeof(q_param));
    query_get_param(about_url, "mode",   mode,    sizeof(mode));
    query_get_param(about_url, "action", action,  sizeof(action));
    query_get_param(about_url, "stats",  stats_p, sizeof(stats_p));

    // Acoes administrativas rapidas
    if (strcmp(action, "reindex") == 0) {
        int n = migsearch_index_migfs();
        migsearch_save();
        snprintf(notice, sizeof(notice), "Reindexacao concluida: %d arquivo(s) do MIGFS indexado(s) e salvo(s) em /migsearch.idx.", n > 0 ? n : 0);
    } else if (strcmp(action, "save") == 0) {
        int rc = migsearch_save();
        snprintf(notice, sizeof(notice), rc == 0 ? "Indice salvo com sucesso em /migsearch.idx!" : "Erro ao salvar /migsearch.idx.");
    } else if (strcmp(action, "clear") == 0) {
        migsearch_clear();
        migsearch_save();
        strcpy(notice, "Indice limpo. Use 'Reindexar MIGFS' ou 'Mini-Crawler' para adicionar documentos.");
    } else if (strcmp(action, "toggle_auto") == 0) {
        migsearch_set_auto_index(!migsearch_get_auto_index());
        snprintf(notice, sizeof(notice), "Auto-indexacao de paginas visitadas: %s.",
                 migsearch_get_auto_index() ? "ATIVADA" : "DESATIVADA");
    }

    char tmp[640];

    // ============================================================
    // 1. Modo Mini-Crawler (about:search?mode=crawl)
    // ============================================================
    if (strcmp(mode, "crawl") == 0) {
        char curl_u[192] = "";
        char cdepth[16]  = "";
        char cmax[16]    = "";
        query_get_param(about_url, "url",   curl_u, sizeof(curl_u));
        query_get_param(about_url, "depth", cdepth, sizeof(cdepth));
        query_get_param(about_url, "max",   cmax,   sizeof(cmax));

        html_append(out_buf, out_sz, &pos, "<html><head><title>migSearch - Mini-Crawler Bare-Metal</title></head><body>");
        render_header_nav(out_buf, out_sz, &pos, "");

        html_append(out_buf, out_sz, &pos,
            "<h2>Mini-Crawler HTTP/HTTPS (BFS + robots.txt + PageRank)</h2>"
            "<p>Informe uma URL semente para rastejar paginas diretamente sobre TCP + TLS 1.2 bare-metal e alimentar o indice /migsearch.idx.</p>"
            "<form action=\"about:search?mode=crawl\" method=\"GET\">"
            "<p>URL semente: <input type=\"text\" name=\"url\" value=\"");
        char esc_u[256];
        msearch_html_escape(curl_u[0] ? curl_u : "http://info.cern.ch", esc_u, sizeof(esc_u));
        html_append(out_buf, out_sz, &pos, esc_u);
        html_append(out_buf, out_sz, &pos,
            "\"></p>"
            "<p>Profundidade (0 a 2): <input type=\"text\" name=\"depth\" value=\"");
        html_append(out_buf, out_sz, &pos, cdepth[0] ? cdepth : "1");
        html_append(out_buf, out_sz, &pos,
            "\"></p>"
            "<p>Max paginas (1 a 16): <input type=\"text\" name=\"max\" value=\"");
        html_append(out_buf, out_sz, &pos, cmax[0] ? cmax : "6");
        html_append(out_buf, out_sz, &pos,
            "\"> <input type=\"submit\" value=\"Iniciar Crawl\"></p>"
            "</form>"
            "<p>Seeds rapidas: "
            "<a href=\"about:search?mode=crawl&url=http://info.cern.ch&depth=1&max=6\">CERN 1991 (HTTP)</a> | "
            "<a href=\"about:search?mode=crawl&url=https://example.com&depth=0&max=1\">example.com (HTTPS)</a> | "
            "<a href=\"about:search?mode=crawl&url=https://httpbin.org/html&depth=0&max=1\">httpbin HTML (HTTPS)</a></p>");

        if (curl_u[0]) {
            int dp = cdepth[0] ? atoi(cdepth) : 1;
            int mp = cmax[0]   ? atoi(cmax)   : 6;
            if (dp < 0) dp = 0;
            if (dp > 2) dp = 2;
            if (mp < 1) mp = 1;
            if (mp > 16) mp = 16;

            msearch_crawl_stats_t cst;
            migsearch_crawl(curl_u, dp, mp, 0, &cst, NULL);

            html_append(out_buf, out_sz, &pos, "<hr><h3>Resultado do Crawl</h3>");
            snprintf(tmp, sizeof(tmp),
                "<blockquote><b>Seed:</b> %s<br>"
                "<b>Paginas baixadas:</b> %d | <b>Indexadas:</b> %d | <b>Ignoradas:</b> %d<br>"
                "<b>Links descobertos:</b> %d | <b>Bloqueios robots.txt:</b> %d | <b>Tempo:</b> %u ms%s</blockquote>",
                esc_u, cst.pages_fetched, cst.pages_indexed, cst.pages_skipped,
                cst.links_discovered, cst.robots_blocked, (unsigned int)cst.elapsed_ms,
                cst.aborted ? " (Cancelado pelo usuario)" : "");
            html_append(out_buf, out_sz, &pos, tmp);

            if (cst.last_error[0] && cst.pages_indexed == 0) {
                char esc_e[128];
                msearch_html_escape(cst.last_error, esc_e, sizeof(esc_e));
                snprintf(tmp, sizeof(tmp), "<p><b>Erro:</b> %s</p>", esc_e);
                html_append(out_buf, out_sz, &pos, tmp);
            } else {
                html_append(out_buf, out_sz, &pos,
                    "<p>Indice atualizado e salvo em <b>/migsearch.idx</b>! "
                    "<a href=\"about:search?stats=1\">Ver documentos indexados</a></p>");
            }
        }

        html_append(out_buf, out_sz, &pos, "</body></html>");
        return (int)pos;
    }

    // ============================================================
    // 2. Pagina de Estatisticas e Documentos (about:search?stats=1)
    // ============================================================
    if (stats_p[0] == '1') {
        msearch_stats_t st;
        migsearch_get_stats(&st);
        const privacy_state_t* ps = privacy_get_state();

        html_append(out_buf, out_sz, &pos, "<html><head><title>migSearch - Indice e Estatisticas</title></head><body>");
        render_header_nav(out_buf, out_sz, &pos, "");

        if (notice[0]) {
            snprintf(tmp, sizeof(tmp), "<blockquote><b>%s</b></blockquote>", notice);
            html_append(out_buf, out_sz, &pos, tmp);
        }

        snprintf(tmp, sizeof(tmp),
            "<h2>Status do Indice Invertido (BM25 Q10 + PageRank)</h2>"
            "<ul>"
            "<li><b>Documentos ativos:</b> %u / %d (MIGFS Local: %u | Web Visitados: %u | Crawler: %u)</li>"
            "<li><b>Vocabulario:</b> %u / %d termos unicos | <b>Postings:</b> %u / %d</li>"
            "<li><b>Tokens indexados:</b> %u (Media: %u tokens/doc)</li>"
            "<li><b>Memoria RAM (KHeap):</b> %u KB | <b>Disco (/migsearch.idx):</b> %u bytes (%s)</li>"
            "<li><b>Auto-indexacao migBrowser:</b> %s%s</li>"
            "</ul>"
            "<p><a href=\"about:search?action=reindex\">Reindexar MIGFS</a> | "
            "<a href=\"about:search?action=save\">Salvar /migsearch.idx</a> | "
            "<a href=\"about:search?action=toggle_auto\">Alternar Auto-index</a> | "
            "<a href=\"about:search?action=clear\">Limpar Indice</a></p>"
            "<hr><h3>Documentos Indexados (Top 32)</h3><ul>",
            (unsigned int)st.doc_count, MIGSEARCH_MAX_DOCS,
            (unsigned int)st.local_docs, (unsigned int)st.web_docs, (unsigned int)st.crawl_docs,
            (unsigned int)st.term_count, MIGSEARCH_MAX_TERMS,
            (unsigned int)st.posting_count, MIGSEARCH_MAX_POSTINGS,
            (unsigned int)st.total_tokens, (unsigned int)st.avg_doc_len,
            (unsigned int)(st.ram_bytes / 1024U), (unsigned int)st.disk_bytes,
            st.persisted ? "Persistido" : "Pendente",
            st.auto_index ? "ON" : "OFF",
            (ps && ps->stealth_mode) ? " (pausada por migShield Stealth)" : "");
        html_append(out_buf, out_sz, &pos, tmp);

        int shown = 0;
        for (int i = 0; i < MIGSEARCH_MAX_DOCS && shown < 32 && pos + 320 < out_sz; i++) {
            const msearch_doc_t* d = migsearch_get_doc(i);
            if (!d) continue;
            char et[110], eu[220], pr_s[16];
            msearch_html_escape(d->title, et, sizeof(et));
            msearch_html_escape(d->url,   eu, sizeof(eu));
            fmt_q10(d->pagerank_q10, pr_s, sizeof(pr_s));
            snprintf(tmp, sizeof(tmp),
                "<li><b>%s</b> <a href=\"%s\">%s</a> - %u tokens | PR %s | In-links: %u</li>",
                src_badge(d->src_type), eu, et,
                (unsigned int)d->token_count,
                pr_s,
                (unsigned int)d->in_links);
            html_append(out_buf, out_sz, &pos, tmp);
            shown++;
        }
        if (shown == 0) {
            html_append(out_buf, out_sz, &pos, "<li>Nenhum documento indexado ainda.</li>");
        }
        html_append(out_buf, out_sz, &pos, "</ul></body></html>");
        return (int)pos;
    }

    // ============================================================
    // 3. Resultados de Busca (about:search?q=...)
    // ============================================================
    if (q_param[0]) {
        msearch_query_out_t* qout = (msearch_query_out_t*)kmalloc(sizeof(msearch_query_out_t));
        if (!qout) return -2;
        migsearch_query(q_param, qout);

        char esc_q[160], enc_q[192];
        msearch_html_escape(q_param, esc_q, sizeof(esc_q));
        url_encode_simple(q_param, enc_q, sizeof(enc_q));

        snprintf(tmp, sizeof(tmp), "<html><head><title>migSearch: %s</title></head><body>", esc_q);
        html_append(out_buf, out_sz, &pos, tmp);
        render_header_nav(out_buf, out_sz, &pos, q_param);

        // Card de Instant Answer (se houver)
        if (qout->instant.has_answer) {
            char ek[40], et[96], ea[240];
            msearch_html_escape(qout->instant.kind,   ek, sizeof(ek));
            msearch_html_escape(qout->instant.title,  et, sizeof(et));
            msearch_html_escape(qout->instant.answer, ea, sizeof(ea));
            snprintf(tmp, sizeof(tmp),
                "<blockquote><b>[%s] %s</b><br><code>%s</code></blockquote>",
                ek, et, ea);
            html_append(out_buf, out_sz, &pos, tmp);
        }

        snprintf(tmp, sizeof(tmp),
            "<p><b>%d resultado(s)</b> encontrados em <b>%u ms</b> (BM25 Ponto Fixo + PageRank)</p>",
            qout->total_matches, (unsigned int)qout->elapsed_ms);
        html_append(out_buf, out_sz, &pos, tmp);

        if (qout->result_count == 0) {
            html_append(out_buf, out_sz, &pos,
                "<p>Nenhum documento no indice local/cache correspondeu a esta consulta.</p>"
                "<p>Dica: navegue em sites no <b>migBrowser</b> (auto-indexacao) ou use o "
                "<a href=\"about:search?mode=crawl\">Mini-Crawler</a> para indexar sites da Web!</p>");
        } else {
            for (int i = 0; i < qout->result_count && pos + 512 < out_sz; i++) {
                const msearch_result_t* r = &qout->results[i];
                char et[110], eu[220], snip_html[384];
                char sc_s[16], bm_s[16], pr_s[16];
                msearch_html_escape(r->title, et, sizeof(et));
                msearch_html_escape(r->url,   eu, sizeof(eu));
                fmt_q10(r->score_q10, sc_s, sizeof(sc_s));
                fmt_q10(r->bm25_q10, bm_s, sizeof(bm_s));
                fmt_q10(r->pagerank_q10, pr_s, sizeof(pr_s));
                migsearch_format_snippet_html(r->snippet, qout->query_terms, qout->query_term_count,
                                              snip_html, sizeof(snip_html));

                snprintf(tmp, sizeof(tmp),
                    "<h3><a href=\"%s\">%s</a></h3>"
                    "<p><code>%s %s</code> | Score %s (BM25 %s, PR %s)</p>"
                    "<p>%s</p>",
                    eu, et,
                    src_badge(r->src_type), eu,
                    sc_s, bm_s, pr_s,
                    snip_html[0] ? snip_html : "(sem preview disponivel)");
                html_append(out_buf, out_sz, &pos, tmp);
            }
        }

        // Fallback de 1 clique para buscadores externos
        snprintf(tmp, sizeof(tmp),
            "<hr><p>Quer expandir para a Web aberta? "
            "<a href=\"https://lite.duckduckgo.com/lite/?q=%s\">Buscar no DuckDuckGo Lite (HTTPS)</a> | "
            "<a href=\"http://frogfind.com/?q=%s\">Buscar no FrogFind (HTTP)</a></p>"
            "</body></html>", enc_q, enc_q);
        html_append(out_buf, out_sz, &pos, tmp);

        kfree(qout);
        return (int)pos;
    }

    // ============================================================
    // 4. Pagina Inicial do migSearch (about:search)
    // ============================================================
    msearch_stats_t st;
    migsearch_get_stats(&st);

    html_append(out_buf, out_sz, &pos, "<html><head><title>migSearch - Motor de Busca Bare-Metal</title></head><body>");
    render_header_nav(out_buf, out_sz, &pos, "");

    if (notice[0]) {
        snprintf(tmp, sizeof(tmp), "<blockquote><b>%s</b></blockquote>", notice);
        html_append(out_buf, out_sz, &pos, tmp);
    }

    snprintf(tmp, sizeof(tmp),
        "<p>Motor de busca <b>100%% nativo em C freestanding</b> rodando dentro do kernel do <b>migOS x86</b>, "
        "com indice invertido em RAM, ranqueamento <b>BM25 em ponto fixo</b>, <b>PageRank</b> sobre links rastreados "
        "e persistencia binaria em <code>/migsearch.idx</code>.</p>"
        "<blockquote><b>Indice Atual:</b> %u documentos (%u MIGFS local, %u Web visitados, %u Crawler) | "
        "%u termos unicos | %u postings | %u B em disco</blockquote>",
        (unsigned int)st.doc_count, (unsigned int)st.local_docs,
        (unsigned int)st.web_docs, (unsigned int)st.crawl_docs,
        (unsigned int)st.term_count, (unsigned int)st.posting_count,
        (unsigned int)st.disk_bytes);
    html_append(out_buf, out_sz, &pos, tmp);

    html_append(out_buf, out_sz, &pos,
        "<h2>Operadores e Respostas Instantaneas</h2>"
        "<ul>"
        "<li><b>Busca multi-termo BM25:</b> <a href=\"about:search?q=migos\">migos</a> | "
        "<a href=\"about:search?q=type:local+sistema\">type:local sistema</a> | "
        "<a href=\"about:search?q=type:web\">type:web</a></li>"
        "<li><b>Filtros avancados:</b> <code>site:example.com</code>, <code>type:local</code>, <code>type:web</code>, <code>-exclusao</code></li>"
        "<li><b>Instant Answers:</b> <a href=\"about:search?q=%3D(1024*480)/512\">=(1024*480)/512</a> | "
        "<a href=\"about:search?q=0xFF\">0xFF</a> | "
        "<a href=\"about:search?q=cmd+curl\">cmd curl</a> | "
        "<a href=\"about:search?q=cmd+crawl\">cmd crawl</a></li>"
        "</ul>"
        "<p><b>Dica:</b> Voce tambem pode usar no terminal: <code>search &lt;consulta&gt;</code>, "
        "<code>crawl &lt;url&gt; [prof] [max]</code> e <code>index status|local|save</code>.</p>"
        "</body></html>");

    return (int)pos;
}
