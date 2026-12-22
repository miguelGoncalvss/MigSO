#include <gui/browser_html.h>
#include <net/http.h>
#include <kernel/kheap.h>
#include <libc/stdio.h>
#include <libc/stdlib.h>
#include <libc/string.h>

static int ci_eq(const char* a, const char* b) {
    while (*a && *b) {
        char ca = *a++, cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return 0;
    }
    return (*a == '\0' && *b == '\0');
}

static int ci_starts(const char* s, const char* pref) {
    while (*pref) {
        char ca = *s++, cb = *pref++;
        if (ca >= 'A' && ca <= 'Z') ca = (char)(ca + 32);
        if (cb >= 'A' && cb <= 'Z') cb = (char)(cb + 32);
        if (ca != cb) return 0;
    }
    return 1;
}

// Normaliza sequencias UTF-8 comuns (PT-BR e pontuacao) para ASCII legivel na fonte 8x8
static char utf8_to_ascii(const uint8_t* p, size_t rem, size_t* consumed) {
    uint8_t c = p[0];
    *consumed = 1;
    if (c < 0x80) return (char)c;
    if ((c == 0xC3) && rem >= 2) {
        uint8_t b = p[1];
        *consumed = 2;
        if (b >= 0xA0 && b <= 0xA5) return 'a';
        if (b >= 0x80 && b <= 0x85) return 'A';
        if (b == 0xA7) return 'c';
        if (b == 0x87) return 'C';
        if (b >= 0xA8 && b <= 0xAB) return 'e';
        if (b >= 0x88 && b <= 0x8B) return 'E';
        if (b >= 0xAC && b <= 0xAF) return 'i';
        if (b >= 0x8C && b <= 0x8F) return 'I';
        if (b == 0xB1) return 'n';
        if (b == 0x91) return 'N';
        if (b >= 0xB2 && b <= 0xB6) return 'o';
        if (b >= 0x92 && b <= 0x96) return 'O';
        if (b >= 0xB9 && b <= 0xBC) return 'u';
        if (b >= 0x99 && b <= 0x9C) return 'U';
        return ' ';
    }
    if (c == 0xC2 && rem >= 2) {
        uint8_t b = p[1];
        *consumed = 2;
        if (b == 0xA0) return ' ';
        if (b == 0xA9) return 'c';
        if (b == 0xAB || b == 0xBB) return '"';
        if (b == 0xB7) return '*';
        return ' ';
    }
    if (c == 0xE2 && rem >= 3) {
        *consumed = 3;
        if (p[1] == 0x80 && (p[2] == 0x93 || p[2] == 0x94)) return '-';
        if (p[1] == 0x80 && (p[2] == 0x98 || p[2] == 0x99)) return '\'';
        if (p[1] == 0x80 && (p[2] == 0x9C || p[2] == 0x9D)) return '"';
        if (p[1] == 0x80 && p[2] == 0xA2) return '*';
        if (p[1] == 0x80 && p[2] == 0xA6) return '.';
        if (p[1] == 0x86 && p[2] == 0x92) return '>';
        return ' ';
    }
    if ((c & 0xE0) == 0xC0 && rem >= 2) *consumed = 2;
    else if ((c & 0xF0) == 0xE0 && rem >= 3) *consumed = 3;
    else if ((c & 0xF8) == 0xF0 && rem >= 4) *consumed = 4;
    return ' ';
}

static char decode_entity(const char* s, size_t rem, size_t* consumed) {
    *consumed = 1;
    if (rem < 3 || s[0] != '&') return '&';
    size_t semi = 0;
    for (size_t i = 1; i < rem && i < 10; i++) {
        if (s[i] == ';') { semi = i; break; }
        if (s[i] == ' ' || s[i] == '<' || s[i] == '&') break;
    }
    if (semi == 0) return '&';

    char ent[12];
    memcpy(ent, s + 1, semi - 1);
    ent[semi - 1] = '\0';
    *consumed = semi + 1;

    if (ci_eq(ent, "amp"))   return '&';
    if (ci_eq(ent, "lt"))    return '<';
    if (ci_eq(ent, "gt"))    return '>';
    if (ci_eq(ent, "quot"))  return '"';
    if (ci_eq(ent, "apos"))  return '\'';
    if (ci_eq(ent, "nbsp"))  return ' ';
    if (ci_eq(ent, "mdash") || ci_eq(ent, "ndash")) return '-';
    if (ci_eq(ent, "bull"))  return '*';
    if (ci_eq(ent, "raquo")) return '>';
    if (ci_eq(ent, "laquo")) return '<';
    if (ci_eq(ent, "copy"))  return 'c';
    if (ent[0] == '#') {
        int val = 0;
        if (ent[1] == 'x' || ent[1] == 'X') {
            for (int k = 2; ent[k]; k++) {
                char c = ent[k];
                val <<= 4;
                if (c >= '0' && c <= '9') val |= (c - '0');
                else if (c >= 'a' && c <= 'f') val |= (c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') val |= (c - 'A' + 10);
            }
        } else {
            val = atoi(ent + 1);
        }
        if (val >= 32 && val <= 126) return (char)val;
        if (val == 160) return ' ';
        return '-';
    }
    return ' ';
}

static int html_get_attr(const char* tag, const char* attr_name, char* out, size_t out_sz) {
    out[0] = '\0';
    size_t nlen = strlen(attr_name);
    const char* p = tag;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '>') p++;

    while (*p && *p != '>') {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '/') p++;
        if (!*p || *p == '>') break;

        const char* ks = p;
        while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '>') p++;
        size_t klen = (size_t)(p - ks);
        while (*p == ' ' || *p == '\t') p++;

        int match = (klen == nlen && ci_starts(ks, attr_name));
        if (*p == '=') {
            p++;
            while (*p == ' ' || *p == '\t') p++;
            char q = 0;
            if (*p == '"' || *p == '\'') q = *p++;
            const char* vs = p;
            if (q) {
                while (*p && *p != q) p++;
            } else {
                while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '>') p++;
            }
            size_t vlen = (size_t)(p - vs);
            if (q && *p == q) p++;

            if (match) {
                size_t opos = 0;
                for (size_t i = 0; i < vlen && opos + 1 < out_sz; ) {
                    if (vs[i] == '&') {
                        size_t c = 0;
                        out[opos++] = decode_entity(vs + i, vlen - i, &c);
                        i += c;
                    } else {
                        out[opos++] = vs[i++];
                    }
                }
                out[opos] = '\0';
                return 1;
            }
        }
    }
    return 0;
}

void html_doc_init(html_doc_t* doc) {
    if (!doc) return;
    memset(doc, 0, sizeof(html_doc_t));
}

void html_doc_free(html_doc_t* doc) {
    if (!doc) return;
    if (doc->nodes) {
        kfree(doc->nodes);
        doc->nodes = NULL;
    }
    for (int i = 0; i < doc->image_count; i++) {
        browser_img_free(&doc->images[i].img);
    }
    memset(doc, 0, sizeof(html_doc_t));
}

static html_node_t* add_node(html_doc_t* doc, uint8_t type, uint8_t style, int new_line, int indent) {
    if (!doc || !doc->nodes || doc->node_count >= HTML_MAX_NODES) return NULL;
    html_node_t* n = &doc->nodes[doc->node_count++];
    memset(n, 0, sizeof(html_node_t));
    n->type     = type;
    n->style    = style;
    n->new_line = (uint8_t)(new_line ? 1 : 0);
    n->indent   = (uint8_t)indent;
    n->form_idx = -1;
    n->img_idx  = -1;
    return n;
}

static void emit_text_chunks(html_doc_t* doc, const char* txt, uint8_t style,
                             const char* href, int* pending_nl, int indent, int keep_nl) {
    if (!txt || !txt[0]) return;
    size_t len = strlen(txt);
    size_t pos = 0;

    while (pos < len && doc->node_count < HTML_MAX_NODES) {
        char buf[156];
        size_t blen = 0;
        int nl_here = *pending_nl;
        *pending_nl = 0;

        while (pos < len && blen < 140) {
            char c = txt[pos++];
            if (keep_nl && c == '\n') {
                *pending_nl = 1;
                break;
            }
            buf[blen++] = c;
            if (blen >= 110 && c == ' ') break;
        }
        buf[blen] = '\0';

        // Remove espacos vazios de blocos novos
        const char* start = buf;
        if (nl_here && !keep_nl) {
            while (*start == ' ') start++;
        }
        if (start[0] == '\0') continue;

        html_node_t* n = add_node(doc, HTML_NODE_TEXT, style, nl_here, indent);
        if (!n) break;
        strncpy(n->text, start, sizeof(n->text) - 1);
        if (href && href[0]) {
            strncpy(n->attr, href, sizeof(n->attr) - 1);
        }
    }
}

int html_parse(html_doc_t* doc, const char* html, size_t len, const char* base_url, int is_plain_text) {
    if (!doc) return -1;
    html_doc_free(doc);

    doc->nodes = (html_node_t*)kmalloc(sizeof(html_node_t) * HTML_MAX_NODES);
    if (!doc->nodes) return -2;
    if (base_url) strncpy(doc->base_url, base_url, sizeof(doc->base_url) - 1);
    strcpy(doc->title, base_url ? base_url : "migBrowser");

    if (!html || len == 0) return 0;

    if (is_plain_text) {
        int pnl = 1;
        char line[148];
        size_t lpos = 0;
        for (size_t i = 0; i < len && doc->node_count < HTML_MAX_NODES; ) {
            size_t c = 0;
            char ch = utf8_to_ascii((const uint8_t*)html + i, len - i, &c);
            i += c;
            if (ch == '\r') continue;
            if (ch == '\n' || lpos >= 120) {
                line[lpos] = '\0';
                emit_text_chunks(doc, line[0] ? line : " ", HTML_STYLE_CODE, NULL, &pnl, 0, 1);
                pnl = 1;
                lpos = 0;
                if (ch != '\n') line[lpos++] = ch;
            } else if (ch == '\t') {
                if (lpos + 2 < sizeof(line)) { line[lpos++] = ' '; line[lpos++] = ' '; }
            } else if (ch >= 32 && ch <= 126) {
                line[lpos++] = ch;
            }
        }
        if (lpos > 0) {
            line[lpos] = '\0';
            emit_text_chunks(doc, line, HTML_STYLE_CODE, NULL, &pnl, 0, 1);
        }
        return 0;
    }

    int in_skip = 0;
    char skip_tag[16] = "";
    int in_title = 0, in_pre = 0, in_a = 0, in_bold = 0, in_quote = 0;
    int heading = 0;
    int list_depth = 0;
    int cur_form = -1;
    int pending_nl = 1;
    char cur_href[256] = "";
    char text_acc[512];
    size_t text_len = 0;
    char title_buf[96] = "";
    size_t title_len = 0;

    #define FLUSH_TEXT() do { \
        if (text_len > 0) { \
            text_acc[text_len] = '\0'; \
            uint8_t st = HTML_STYLE_NORMAL; \
            if (in_a && cur_href[0]) st = HTML_STYLE_LINK; \
            else if (heading == 1)   st = HTML_STYLE_H1; \
            else if (heading == 2)   st = HTML_STYLE_H2; \
            else if (heading >= 3)   st = HTML_STYLE_H3; \
            else if (in_pre)         st = HTML_STYLE_CODE; \
            else if (in_quote)       st = HTML_STYLE_QUOTE; \
            else if (in_bold)        st = HTML_STYLE_BOLD; \
            int ind = list_depth * 18 + (in_quote ? 16 : 0); \
            emit_text_chunks(doc, text_acc, st, in_a ? cur_href : NULL, &pending_nl, ind, in_pre); \
            text_len = 0; \
        } \
    } while (0)

    size_t i = 0;
    while (i < len && doc->node_count < HTML_MAX_NODES - 2) {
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

            char tag_raw[384];
            size_t tlen = tag_end - tag_start;
            if (tlen >= sizeof(tag_raw)) tlen = sizeof(tag_raw) - 1;
            memcpy(tag_raw, html + tag_start, tlen);
            tag_raw[tlen] = '\0';
            i = tag_end + 1;

            // Extrai nome da tag
            const char* tp = tag_raw;
            while (*tp == ' ' || *tp == '\t') tp++;
            int is_close = 0;
            if (*tp == '/') { is_close = 1; tp++; }
            char tname[20];
            size_t tn = 0;
            while (*tp && *tp != ' ' && *tp != '\t' && *tp != '\n' && *tp != '\r' && *tp != '/' && tn + 1 < sizeof(tname)) {
                char c = *tp++;
                if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
                tname[tn++] = c;
            }
            tname[tn] = '\0';

            if (in_skip) {
                if (is_close && ci_eq(tname, skip_tag)) in_skip = 0;
                continue;
            }

            if (!is_close && (ci_eq(tname, "script") || ci_eq(tname, "style") ||
                              ci_eq(tname, "noscript") || ci_eq(tname, "svg"))) {
                FLUSH_TEXT();
                in_skip = 1;
                strncpy(skip_tag, tname, sizeof(skip_tag) - 1);
                continue;
            }

            if (ci_eq(tname, "title")) {
                in_title = !is_close;
                continue;
            }

            // Fecha/abre elementos de bloco e inline
            if (ci_eq(tname, "p") || ci_eq(tname, "div") || ci_eq(tname, "section") ||
                ci_eq(tname, "article") || ci_eq(tname, "header") || ci_eq(tname, "footer") ||
                ci_eq(tname, "tr") || ci_eq(tname, "nav") || ci_eq(tname, "main")) {
                FLUSH_TEXT();
                pending_nl = 1;
            } else if (ci_eq(tname, "br")) {
                FLUSH_TEXT();
                pending_nl = 1;
            } else if (ci_eq(tname, "hr")) {
                FLUSH_TEXT();
                add_node(doc, HTML_NODE_HR, HTML_STYLE_NORMAL, 1, 0);
                pending_nl = 1;
            } else if (ci_eq(tname, "h1") || ci_eq(tname, "h2") || ci_eq(tname, "h3") || ci_eq(tname, "h4")) {
                FLUSH_TEXT();
                heading = is_close ? 0 : (tname[1] - '0');
                pending_nl = 1;
            } else if (ci_eq(tname, "b") || ci_eq(tname, "strong")) {
                FLUSH_TEXT();
                in_bold = !is_close;
            } else if (ci_eq(tname, "pre") || ci_eq(tname, "code")) {
                FLUSH_TEXT();
                in_pre = !is_close;
                if (ci_eq(tname, "pre")) pending_nl = 1;
            } else if (ci_eq(tname, "blockquote")) {
                FLUSH_TEXT();
                in_quote = !is_close;
                pending_nl = 1;
            } else if (ci_eq(tname, "ul") || ci_eq(tname, "ol")) {
                FLUSH_TEXT();
                if (!is_close) { if (list_depth < 3) list_depth++; }
                else           { if (list_depth > 0) list_depth--; }
                pending_nl = 1;
            } else if (ci_eq(tname, "li")) {
                FLUSH_TEXT();
                pending_nl = 1;
                if (!is_close) {
                    text_acc[0] = '*'; text_acc[1] = ' ';
                    text_len = 2;
                }
            } else if (ci_eq(tname, "a")) {
                FLUSH_TEXT();
                if (!is_close) {
                    char raw_href[256];
                    if (html_get_attr(tag_raw, "href", raw_href, sizeof(raw_href)) && raw_href[0] &&
                        !ci_starts(raw_href, "javascript:") && raw_href[0] != '#') {
                        http_resolve_url(doc->base_url, raw_href, cur_href, sizeof(cur_href));
                        in_a = 1;
                    }
                } else {
                    in_a = 0;
                    cur_href[0] = '\0';
                }
            } else if (ci_eq(tname, "form")) {
                FLUSH_TEXT();
                if (!is_close && doc->form_count < HTML_MAX_FORMS) {
                    int fi = doc->form_count++;
                    char act[256], met[16];
                    if (html_get_attr(tag_raw, "action", act, sizeof(act)) && act[0]) {
                        http_resolve_url(doc->base_url, act, doc->forms[fi].action, sizeof(doc->forms[fi].action));
                    } else {
                        strncpy(doc->forms[fi].action, doc->base_url, sizeof(doc->forms[fi].action) - 1);
                    }
                    doc->forms[fi].is_post = (html_get_attr(tag_raw, "method", met, sizeof(met)) && ci_eq(met, "post")) ? 1 : 0;
                    cur_form = fi;
                    pending_nl = 1;
                } else if (is_close) {
                    cur_form = -1;
                    pending_nl = 1;
                }
            } else if (!is_close && ci_eq(tname, "input")) {
                FLUSH_TEXT();
                char itype[24], iname[64], ival[128], iph[64];
                html_get_attr(tag_raw, "type", itype, sizeof(itype));
                html_get_attr(tag_raw, "name", iname, sizeof(iname));
                html_get_attr(tag_raw, "value", ival, sizeof(ival));
                html_get_attr(tag_raw, "placeholder", iph, sizeof(iph));

                if (ci_eq(itype, "hidden")) {
                    // Ignora inputs ocultos visuais
                } else if (ci_eq(itype, "submit") || ci_eq(itype, "button")) {
                    html_node_t* n = add_node(doc, HTML_NODE_SUBMIT, HTML_STYLE_BOLD, 0, 0);
                    if (n) {
                        n->form_idx = cur_form;
                        strncpy(n->text, ival[0] ? ival : "Enviar", sizeof(n->text) - 1);
                    }
                } else if (!itype[0] || ci_eq(itype, "text") || ci_eq(itype, "search") || ci_eq(itype, "url")) {
                    html_node_t* n = add_node(doc, HTML_NODE_INPUT, HTML_STYLE_NORMAL, pending_nl, 0);
                    pending_nl = 0;
                    if (n) {
                        n->form_idx = cur_form;
                        strncpy(n->attr, iname[0] ? iname : "q", sizeof(n->attr) - 1);
                        strncpy(n->text, ival[0] ? ival : "", sizeof(n->text) - 1);
                    }
                }
            } else if (!is_close && ci_eq(tname, "button")) {
                FLUSH_TEXT();
                html_node_t* n = add_node(doc, HTML_NODE_SUBMIT, HTML_STYLE_BOLD, 0, 0);
                if (n) {
                    n->form_idx = cur_form;
                    strcpy(n->text, "Buscar");
                }
            } else if (!is_close && ci_eq(tname, "img")) {
                FLUSH_TEXT();
                char src[256], alt[96];
                if (html_get_attr(tag_raw, "src", src, sizeof(src)) && src[0] && !ci_starts(src, "data:")) {
                    html_get_attr(tag_raw, "alt", alt, sizeof(alt));
                    char abs_src[256];
                    http_resolve_url(doc->base_url, src, abs_src, sizeof(abs_src));
                    int slot = -1;
                    if (doc->image_count < HTML_MAX_IMAGES) {
                        slot = doc->image_count++;
                        memset(&doc->images[slot], 0, sizeof(html_img_slot_t));
                        strncpy(doc->images[slot].url, abs_src, sizeof(doc->images[slot].url) - 1);
                    }
                    html_node_t* n = add_node(doc, HTML_NODE_IMG, HTML_STYLE_META, 1, 0);
                    if (n) {
                        n->img_idx = slot;
                        strncpy(n->attr, abs_src, sizeof(n->attr) - 1);
                        snprintf(n->text, sizeof(n->text), "[IMG: %s]", alt[0] ? alt : "imagem");
                    }
                    pending_nl = 1;
                }
            }
            continue;
        }

        if (in_skip) { i++; continue; }

        char ch;
        if (html[i] == '&') {
            size_t c = 0;
            ch = decode_entity(html + i, len - i, &c);
            i += c;
        } else {
            size_t c = 0;
            ch = utf8_to_ascii((const uint8_t*)html + i, len - i, &c);
            i += c;
        }

        if (in_title) {
            if (ch >= 32 && ch <= 126 && title_len + 1 < sizeof(title_buf)) {
                title_buf[title_len++] = ch;
                title_buf[title_len] = '\0';
            }
            continue;
        }

        if (!in_pre) {
            if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
            if (ch == ' ' && text_len > 0 && text_acc[text_len - 1] == ' ') continue;
        } else {
            if (ch == '\r') continue;
        }

        if (text_len + 2 >= sizeof(text_acc)) {
            FLUSH_TEXT();
        }
        text_acc[text_len++] = ch;
    }

    FLUSH_TEXT();
    #undef FLUSH_TEXT

    if (title_buf[0]) {
        strncpy(doc->title, title_buf, sizeof(doc->title) - 1);
    }
    return 0;
}

void html_layout(html_doc_t* doc, int viewport_w) {
    if (!doc || !doc->nodes) return;
    if (viewport_w < 200) viewport_w = 200;
    doc->layout_width = viewport_w;

    int pad_x = 16;
    int cur_x = pad_x;
    int cur_y = 14;
    int line_h = 16;

    for (int i = 0; i < doc->node_count; i++) {
        html_node_t* n = &doc->nodes[i];

        if (n->type == HTML_NODE_HR) {
            if (cur_x > pad_x) { cur_y += line_h + 4; cur_x = pad_x; }
            n->x = pad_x;
            n->y = cur_y + 4;
            n->w = viewport_w - pad_x * 2;
            n->h = 2;
            cur_y += 14;
            line_h = 16;
            continue;
        }

        if (n->type == HTML_NODE_IMG) {
            if (cur_x > pad_x) { cur_y += line_h + 6; cur_x = pad_x; }
            int iw = 240, ih = 28;
            if (n->img_idx >= 0 && n->img_idx < doc->image_count &&
                doc->images[n->img_idx].loaded && doc->images[n->img_idx].img.pixels) {
                iw = doc->images[n->img_idx].img.width;
                ih = doc->images[n->img_idx].img.height;
                int max_w = viewport_w - pad_x * 2;
                if (iw > max_w && iw > 0) {
                    ih = (ih * max_w) / iw;
                    iw = max_w;
                }
                if (ih > 360 && ih > 0) {
                    iw = (iw * 360) / ih;
                    ih = 360;
                }
            }
            n->x = pad_x + n->indent;
            n->y = cur_y;
            n->w = iw;
            n->h = ih;
            cur_y += ih + 10;
            cur_x = pad_x;
            line_h = 16;
            continue;
        }

        if (n->type == HTML_NODE_INPUT) {
            if (n->new_line && cur_x > pad_x) { cur_y += line_h + 6; cur_x = pad_x; }
            int iw = 280;
            if (iw > viewport_w - pad_x * 2 - 100) iw = viewport_w - pad_x * 2 - 100;
            if (iw < 120) iw = 120;
            n->x = cur_x;
            n->y = cur_y;
            n->w = iw;
            n->h = 24;
            cur_x += iw + 8;
            if (line_h < 28) line_h = 28;
            continue;
        }

        if (n->type == HTML_NODE_SUBMIT) {
            int bw = (int)strlen(n->text) * 8 + 20;
            if (bw < 72) bw = 72;
            if (cur_x + bw > viewport_w - pad_x) { cur_y += line_h + 6; cur_x = pad_x; }
            n->x = cur_x;
            n->y = cur_y;
            n->w = bw;
            n->h = 24;
            cur_x += bw + 10;
            if (line_h < 28) line_h = 28;
            continue;
        }

        // HTML_NODE_TEXT
        int char_w = (n->style == HTML_STYLE_H1 || n->style == HTML_STYLE_H2) ? 16 : 8;
        int row_h  = (n->style == HTML_STYLE_H1) ? 26 :
                     (n->style == HTML_STYLE_H2) ? 22 :
                     (n->style == HTML_STYLE_H3) ? 18 : 16;

        if (n->new_line || cur_x == pad_x) {
            if (cur_x > pad_x) cur_y += line_h + ((n->style == HTML_STYLE_H1 || n->style == HTML_STYLE_H2) ? 8 : 3);
            cur_x = pad_x + n->indent;
            line_h = row_h;
        }

        int max_w = viewport_w - pad_x - cur_x;
        if (max_w < char_w * 8) {
            cur_y += line_h + 2;
            cur_x = pad_x + n->indent;
            line_h = row_h;
            max_w = viewport_w - pad_x - cur_x;
        }

        int tlen = (int)strlen(n->text);
        int tw = tlen * char_w;

        if (tw <= max_w) {
            n->x = cur_x;
            n->y = cur_y;
            n->w = tw;
            n->h = row_h;
            cur_x += tw + (char_w == 8 ? 4 : 8);
            if (row_h > line_h) line_h = row_h;
        } else {
            // Multi-linha dentro do bloco
            if (cur_x > pad_x + n->indent) {
                cur_y += line_h + 2;
                cur_x = pad_x + n->indent;
                max_w = viewport_w - pad_x - cur_x;
            }
            int chars_per_line = max_w / char_w;
            if (chars_per_line < 10) chars_per_line = 10;
            int lines = (tlen + chars_per_line - 1) / chars_per_line;
            if (lines < 1) lines = 1;

            n->x = cur_x;
            n->y = cur_y;
            n->w = max_w;
            n->h = lines * row_h;
            cur_y += n->h + 2;
            cur_x = pad_x;
            line_h = 16;
        }
    }

    doc->content_height = cur_y + line_h + 24;
}

static void url_encode_append(char* dst, size_t dst_sz, const char* src) {
    static const char hx[] = "0123456789ABCDEF";
    size_t pos = strlen(dst);
    while (*src && pos + 4 < dst_sz) {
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

void html_build_form_submit(const html_doc_t* doc, int form_idx,
                            char* out_url, size_t url_sz,
                            char* out_post, size_t post_sz, int* out_is_post) {
    out_url[0] = '\0';
    out_post[0] = '\0';
    *out_is_post = 0;
    if (!doc || form_idx < 0 || form_idx >= doc->form_count) return;

    const html_form_t* f = &doc->forms[form_idx];
    char query[256] = "";
    int first = 1;
    for (int i = 0; i < doc->node_count; i++) {
        const html_node_t* n = &doc->nodes[i];
        if (n->type == HTML_NODE_INPUT && n->form_idx == form_idx && n->attr[0]) {
            if (!first && strlen(query) + 2 < sizeof(query)) strcat(query, "&");
            first = 0;
            url_encode_append(query, sizeof(query), n->attr);
            if (strlen(query) + 2 < sizeof(query)) strcat(query, "=");
            url_encode_append(query, sizeof(query), n->text);
        }
    }

    if (f->is_post) {
        strncpy(out_url, f->action, url_sz - 1);
        out_url[url_sz - 1] = '\0';
        strncpy(out_post, query, post_sz - 1);
        out_post[post_sz - 1] = '\0';
        *out_is_post = 1;
    } else {
        const char* sep = strchr(f->action, '?') ? "&" : "?";
        snprintf(out_url, url_sz, "%s%s%s", f->action, sep, query);
        *out_is_post = 0;
    }
}

const char* html_get_builtin_page(const char* url) {
    if (url && ci_eq(url, "about:migos")) {
        return
            "<html><head><title>Sobre o migBrowser v0.6</title></head><body>"
            "<h1>migBrowser v0.6 - Bare-Metal Web Engine</h1>"
            "<hr>"
            "<p>Navegador web 100% nativo desenvolvido do zero em C freestanding para o <b>migOS x86 (IA-32)</b>.</p>"
            "<h2>Arquitetura Interna</h2>"
            "<ul>"
            "<li><b>Camada 2/3/4:</b> Intel PRO/1000 (e1000 DMA) + Ethernet/ARP/IPv4/DHCP/DNS + <b>TCP RFC 793</b></li>"
            "<li><b>Seguranca HTTPS Bare-Metal:</b> <b>TLS 1.2 proprio</b> com X25519 (Curve25519), AES-128-GCM, ChaCha20-Poly1305, SHA-256, SNI e extracao de certificados X.509</li>"
            "<li><b>Protocolo Web:</b> HTTP/1.1, redirects 3xx, Transfer-Encoding chunked e descompressao GZIP/Deflate</li>"
            "<li><b>Renderizacao:</b> Parser HTML + layout em fluxo + formularios interativos + decoder nativo de imagens BMP/PNG/GIF</li>"
            "<li><b>Privacidade & Analise:</b> Integrado ao migFW (firewall), migShield (MAC spoofing + stealth) e migShark (pacotes TLS/HTTP)</li>"
            "</ul>"
            "<p><a href=\"about:home\">Voltar para a Pagina Inicial</a></p>"
            "</body></html>";
    }

    return
        "<html><head><title>migBrowser - Pagina Inicial</title></head><body>"
        "<h1>migBrowser v0.6 (HTTPS Bare-Metal)</h1>"
        "<p>Bem-vindo a Web diretamente no <b>migOS x86</b> com pilha <b>TCP + TLS 1.2 + HTTP/1.1</b> nativa!</p>"
        "<hr>"
        "<h2>Pesquisar com migSearch (Motor Bare-Metal Nativo)</h2>"
        "<form action=\"about:search\" method=\"GET\">"
        "<input type=\"text\" name=\"q\" value=\"\">"
        "<input type=\"submit\" value=\"Buscar no migSearch (BM25)\">"
        "</form>"
        "<p><a href=\"about:search\">Abrir migSearch</a> | "
        "<a href=\"about:search?mode=crawl\">Mini-Crawler HTTP/HTTPS</a> | "
        "<a href=\"about:search?stats=1\">Indice /migsearch.idx</a></p>"
        "<hr>"
        "<h2>Pesquisar na Internet (HTTPS / HTTP)</h2>"
        "<form action=\"https://lite.duckduckgo.com/lite/\" method=\"POST\">"
        "<input type=\"text\" name=\"q\" value=\"\">"
        "<input type=\"submit\" value=\"Buscar no DuckDuckGo (HTTPS)\">"
        "</form>"
        "<form action=\"http://frogfind.com/\" method=\"GET\">"
        "<input type=\"text\" name=\"q\" value=\"\">"
        "<input type=\"submit\" value=\"Buscar no FrogFind (HTTP)\">"
        "</form>"
        "<hr>"
        "<h2>Links Rapidos Testados</h2>"
        "<ul>"
        "<li><a href=\"about:search\">about:search</a> - Motor de busca proprio migSearch (BM25 + PageRank + MIGFS)</li>"
        "<li><a href=\"https://example.com\">https://example.com</a> - Teste oficial HTTPS (TLS 1.2 + Cloudflare)</li>"
        "<li><a href=\"http://info.cern.ch\">http://info.cern.ch</a> - O primeiro site da historia da Web (CERN, 1991)</li>"
        "<li><a href=\"https://lite.duckduckgo.com/lite/\">https://lite.duckduckgo.com/lite/</a> - Buscador DuckDuckGo Lite sobre HTTPS</li>"
        "<li><a href=\"http://frogfind.com\">http://frogfind.com</a> - Buscador retro amigavel a navegadores bare-metal</li>"
        "<li><a href=\"https://httpbin.org/html\">https://httpbin.org/html</a> - Pagina HTML completa sobre TLS 1.2</li>"
        "<li><a href=\"https://httpbin.org/image/png\">https://httpbin.org/image/png</a> - Teste de decodificador PNG nativo sobre HTTPS!</li>"
        "<li><a href=\"about:migos\">about:migos</a> - Arquitetura interna do migBrowser e criptografia TLS</li>"
        "</ul>"
        "<hr>"
        "<p>Dica: use <b>+</b> na barra de abas para abrir novas abas, <b>Fav</b> para salvar favoritos no MIGFS, <b>Src</b> para ver o codigo-fonte HTML e o icone <b>migShark</b> para inspecionar os pacotes TLS/HTTP ao vivo!</p>"
        "</body></html>";
}
