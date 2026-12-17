#ifndef GUI_BROWSER_HTML_H
#define GUI_BROWSER_HTML_H

#include <libc/stdint.h>
#include <libc/stddef.h>
#include <gui/browser_img.h>

#define HTML_MAX_NODES   768
#define HTML_MAX_FORMS   16
#define HTML_MAX_IMAGES  6

#define HTML_NODE_TEXT    0
#define HTML_NODE_HR      1
#define HTML_NODE_INPUT   2
#define HTML_NODE_SUBMIT  3
#define HTML_NODE_IMG     4

#define HTML_STYLE_NORMAL 0
#define HTML_STYLE_H1     1
#define HTML_STYLE_H2     2
#define HTML_STYLE_H3     3
#define HTML_STYLE_BOLD   4
#define HTML_STYLE_CODE   5
#define HTML_STYLE_QUOTE  6
#define HTML_STYLE_LINK   7
#define HTML_STYLE_META   8

typedef struct {
    char action[256];
    int  is_post;
} html_form_t;

typedef struct {
    uint8_t type;       // HTML_NODE_*
    uint8_t style;      // HTML_STYLE_*
    uint8_t new_line;   // 1 = comeca em nova linha
    uint8_t indent;     // recuo em pixels (listas, blockquote)
    int     form_idx;   // indice do form associado (-1 se nenhum)
    int     img_idx;    // indice da imagem em doc->images (-1 se nenhum)

    // Geometria calculada por html_layout()
    int     x, y, w, h;

    char    text[160];  // Texto visivel / valor atual do input / alt da imagem
    char    attr[256];  // href (link), name (input), src (img)
} html_node_t;

typedef struct {
    char          url[256];
    int           loaded;
    int           failed;
    browser_img_t img;
} html_img_slot_t;

typedef struct {
    char            title[96];
    char            base_url[384];
    html_node_t*    nodes;
    int             node_count;
    html_form_t     forms[HTML_MAX_FORMS];
    int             form_count;
    html_img_slot_t images[HTML_MAX_IMAGES];
    int             image_count;
    int             content_height;
    int             layout_width;
} html_doc_t;

void html_doc_init(html_doc_t* doc);
void html_doc_free(html_doc_t* doc);

// Faz parse de HTML (ou texto puro se is_plain_text=1)
int  html_parse(html_doc_t* doc, const char* html, size_t len, const char* base_url, int is_plain_text);

// Recalcula posicoes (x, y, w, h) de todos os nos para a largura de viewport informada
void html_layout(html_doc_t* doc, int viewport_w);

// Monta URL/corpo para submissao de um formulario HTML
void html_build_form_submit(const html_doc_t* doc, int form_idx,
                            char* out_url, size_t url_sz,
                            char* out_post, size_t post_sz, int* out_is_post);

// Paginas embutidas (about:home e about:migOS)
const char* html_get_builtin_page(const char* url);

#endif // GUI_BROWSER_HTML_H
