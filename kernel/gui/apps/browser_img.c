#include <gui/browser_img.h>
#include <net/http.h>
#include <kernel/kheap.h>
#include <libc/string.h>

#define IMG_MAX_DIM 1024

static inline uint16_t rd_le16(const uint8_t* p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static inline uint32_t rd_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint32_t rd_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline uint32_t blend_white(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (a == 255) return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
    if (a == 0)   return 0x00FFFFFFU;
    uint32_t rr = ((uint32_t)r * a + 255U * (255U - a)) / 255U;
    uint32_t gg = ((uint32_t)g * a + 255U * (255U - a)) / 255U;
    uint32_t bb = ((uint32_t)b * a + 255U * (255U - a)) / 255U;
    return (rr << 16) | (gg << 8) | bb;
}

// ============================================================
// 1. Decodificador BMP (24-bit e 32-bit uncompressed)
// ============================================================

static int decode_bmp(const uint8_t* data, size_t len, browser_img_t* out) {
    if (len < 54 || data[0] != 'B' || data[1] != 'M') return -1;
    uint32_t pix_off = rd_le32(data + 10);
    int32_t  w       = (int32_t)rd_le32(data + 18);
    int32_t  h_raw   = (int32_t)rd_le32(data + 22);
    uint16_t bpp     = rd_le16(data + 28);
    uint32_t comp    = rd_le32(data + 30);

    int top_down = 0;
    int h = h_raw;
    if (h < 0) { h = -h; top_down = 1; }
    if (w <= 0 || h <= 0 || w > IMG_MAX_DIM || h > IMG_MAX_DIM) return -2;
    if ((bpp != 24 && bpp != 32) || comp != 0) return -3;

    uint32_t bytes_pp = bpp / 8;
    uint32_t row_stride = ((uint32_t)w * bytes_pp + 3U) & ~3U;
    if (pix_off + row_stride * (uint32_t)h > len) return -4;

    uint32_t* px = (uint32_t*)kmalloc((size_t)w * (size_t)h * sizeof(uint32_t));
    if (!px) return -5;

    for (int y = 0; y < h; y++) {
        int dst_y = top_down ? y : (h - 1 - y);
        const uint8_t* row = data + pix_off + (size_t)y * row_stride;
        for (int x = 0; x < w; x++) {
            uint8_t b = row[x * bytes_pp + 0];
            uint8_t g = row[x * bytes_pp + 1];
            uint8_t r = row[x * bytes_pp + 2];
            uint8_t a = (bytes_pp == 4) ? row[x * bytes_pp + 3] : 255;
            px[dst_y * w + x] = blend_white(r, g, b, a);
        }
    }

    out->width  = w;
    out->height = h;
    out->pixels = px;
    return 0;
}

// ============================================================
// 2. Decodificador PNG (RFC 2083 - Gray/RGB/RGBA/Palette + Filtros)
//    Reutiliza http_inflate_zlib() do kernel/net/http.c!
// ============================================================

static inline uint8_t paeth_pred(int a, int b, int c) {
    int p  = a + b - c;
    int pa = p - a; if (pa < 0) pa = -pa;
    int pb = p - b; if (pb < 0) pb = -pb;
    int pc = p - c; if (pc < 0) pc = -pc;
    if (pa <= pb && pa <= pc) return (uint8_t)a;
    if (pb <= pc)             return (uint8_t)b;
    return (uint8_t)c;
}

static int decode_png(const uint8_t* data, size_t len, browser_img_t* out) {
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (len < 33 || memcmp(data, sig, 8) != 0) return -1;

    int w = 0, h = 0, bit_depth = 0, color_type = 0, interlace = 0;
    uint8_t palette[256 * 3];
    uint8_t trns[256];
    int has_plte = 0, trns_len = 0;
    memset(trns, 255, sizeof(trns));

    // Coleta todos os chunks IDAT em um buffer continuo
    uint8_t* idat = NULL;
    size_t   idat_len = 0, idat_cap = 0;

    size_t pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = rd_be32(data + pos);
        const uint8_t* ctype = data + pos + 4;
        const uint8_t* cdata = data + pos + 8;
        if (pos + 12 + clen > len) break;

        if (memcmp(ctype, "IHDR", 4) == 0 && clen >= 13) {
            w          = (int)rd_be32(cdata);
            h          = (int)rd_be32(cdata + 4);
            bit_depth  = cdata[8];
            color_type = cdata[9];
            interlace  = cdata[12];
        } else if (memcmp(ctype, "PLTE", 4) == 0 && clen <= sizeof(palette)) {
            memcpy(palette, cdata, clen);
            has_plte = 1;
        } else if (memcmp(ctype, "tRNS", 4) == 0) {
            trns_len = (clen > 256) ? 256 : (int)clen;
            memcpy(trns, cdata, (size_t)trns_len);
        } else if (memcmp(ctype, "IDAT", 4) == 0 && clen > 0) {
            if (idat_len + clen > idat_cap) {
                size_t ncap = (idat_cap == 0) ? (clen * 2) : (idat_cap * 2);
                if (ncap < idat_len + clen) ncap = idat_len + clen;
                if (ncap > 512 * 1024) { if (idat) kfree(idat); return -2; }
                uint8_t* nb = idat ? (uint8_t*)krealloc(idat, ncap) : (uint8_t*)kmalloc(ncap);
                if (!nb) { if (idat) kfree(idat); return -3; }
                idat = nb; idat_cap = ncap;
            }
            memcpy(idat + idat_len, cdata, clen);
            idat_len += clen;
        } else if (memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + clen;
    }

    if (!idat || w <= 0 || h <= 0 || w > IMG_MAX_DIM || h > IMG_MAX_DIM || bit_depth != 8 || interlace != 0) {
        if (idat) kfree(idat);
        return -4;
    }

    int bpp = 0;
    if (color_type == 0) bpp = 1;      // Grayscale
    else if (color_type == 2) bpp = 3; // RGB
    else if (color_type == 3 && has_plte) bpp = 1; // Indexed
    else if (color_type == 4) bpp = 2; // Gray+Alpha
    else if (color_type == 6) bpp = 4; // RGBA
    else { kfree(idat); return -5; }

    size_t row_bytes = (size_t)w * (size_t)bpp;
    size_t need_raw  = (size_t)h * (row_bytes + 1);
    uint8_t* raw = NULL;
    size_t raw_len = 0;
    if (http_inflate_zlib(idat, idat_len, &raw, &raw_len, need_raw + 64) != 0 || raw_len < need_raw) {
        kfree(idat);
        if (raw) kfree(raw);
        return -6;
    }
    kfree(idat);

    uint8_t* prev_row = (uint8_t*)kmalloc(row_bytes);
    uint8_t* cur_row  = (uint8_t*)kmalloc(row_bytes);
    uint32_t* px      = (uint32_t*)kmalloc((size_t)w * (size_t)h * sizeof(uint32_t));
    if (!prev_row || !cur_row || !px) {
        if (prev_row) kfree(prev_row);
        if (cur_row)  kfree(cur_row);
        if (px)       kfree(px);
        kfree(raw);
        return -7;
    }
    memset(prev_row, 0, row_bytes);

    for (int y = 0; y < h; y++) {
        const uint8_t* src = raw + (size_t)y * (row_bytes + 1);
        uint8_t ftype = src[0];
        src++;

        for (size_t i = 0; i < row_bytes; i++) {
            uint8_t x = src[i];
            uint8_t a = (i >= (size_t)bpp) ? cur_row[i - (size_t)bpp] : 0;
            uint8_t b = prev_row[i];
            uint8_t c = (i >= (size_t)bpp) ? prev_row[i - (size_t)bpp] : 0;
            if (ftype == 0)      cur_row[i] = x;
            else if (ftype == 1) cur_row[i] = (uint8_t)(x + a);
            else if (ftype == 2) cur_row[i] = (uint8_t)(x + b);
            else if (ftype == 3) cur_row[i] = (uint8_t)(x + (((int)a + (int)b) >> 1));
            else if (ftype == 4) cur_row[i] = (uint8_t)(x + paeth_pred(a, b, c));
            else                 cur_row[i] = x;
        }

        for (int x = 0; x < w; x++) {
            uint8_t r = 255, g = 255, b = 255, a = 255;
            if (color_type == 0) {
                r = g = b = cur_row[x];
            } else if (color_type == 2) {
                r = cur_row[x * 3]; g = cur_row[x * 3 + 1]; b = cur_row[x * 3 + 2];
            } else if (color_type == 3) {
                uint8_t idx = cur_row[x];
                r = palette[idx * 3]; g = palette[idx * 3 + 1]; b = palette[idx * 3 + 2];
                if (idx < trns_len) a = trns[idx];
            } else if (color_type == 4) {
                r = g = b = cur_row[x * 2]; a = cur_row[x * 2 + 1];
            } else if (color_type == 6) {
                r = cur_row[x * 4]; g = cur_row[x * 4 + 1]; b = cur_row[x * 4 + 2]; a = cur_row[x * 4 + 3];
            }
            px[y * w + x] = blend_white(r, g, b, a);
        }
        memcpy(prev_row, cur_row, row_bytes);
    }

    kfree(prev_row);
    kfree(cur_row);
    kfree(raw);
    out->width  = w;
    out->height = h;
    out->pixels = px;
    return 0;
}

// ============================================================
// 3. Decodificador GIF (GIF87a / GIF89a com LZW)
// ============================================================

static int decode_gif(const uint8_t* data, size_t len, browser_img_t* out) {
    if (len < 14 || (memcmp(data, "GIF87a", 6) != 0 && memcmp(data, "GIF89a", 6) != 0)) return -1;
    int gw = rd_le16(data + 6);
    int gh = rd_le16(data + 8);
    if (gw <= 0 || gh <= 0 || gw > IMG_MAX_DIM || gh > IMG_MAX_DIM) return -2;

    uint8_t gflags = data[10];
    size_t pos = 13;
    const uint8_t* gct = NULL;
    int gct_sz = 0;
    if (gflags & 0x80) {
        gct_sz = 1 << ((gflags & 7) + 1);
        if (pos + (size_t)gct_sz * 3 > len) return -3;
        gct = data + pos;
        pos += (size_t)gct_sz * 3;
    }

    int transp_idx = -1;
    // Procura o primeiro Image Descriptor (0x2C)
    while (pos < len) {
        uint8_t blk = data[pos++];
        if (blk == 0x21) { // Extension
            if (pos >= len) break;
            uint8_t ext = data[pos++];
            if (ext == 0xF9 && pos + 5 <= len && data[pos] == 4) {
                if (data[pos + 1] & 1) transp_idx = data[pos + 4];
            }
            while (pos < len) {
                uint8_t sub = data[pos++];
                if (sub == 0) break;
                pos += sub;
            }
        } else if (blk == 0x2C) {
            break;
        } else if (blk == 0x3B) {
            return -4;
        } else {
            return -4;
        }
    }

    if (pos + 10 > len) return -5;
    int iw = rd_le16(data + pos + 4);
    int ih = rd_le16(data + pos + 6);
    uint8_t iflags = data[pos + 8];
    pos += 9;
    if (iw <= 0 || ih <= 0 || iw > IMG_MAX_DIM || ih > IMG_MAX_DIM) return -6;

    const uint8_t* ct = gct;
    int ct_sz = gct_sz;
    if (iflags & 0x80) {
        ct_sz = 1 << ((iflags & 7) + 1);
        if (pos + (size_t)ct_sz * 3 > len) return -7;
        ct = data + pos;
        pos += (size_t)ct_sz * 3;
    }
    if (!ct || pos >= len) return -8;

    int min_code = data[pos++];
    if (min_code < 2 || min_code > 8) return -9;

    // Concatena sub-blocos LZW
    uint8_t* lzw = (uint8_t*)kmalloc(len);
    if (!lzw) return -10;
    size_t lzw_len = 0;
    while (pos < len) {
        uint8_t sub = data[pos++];
        if (sub == 0) break;
        if (pos + sub > len) break;
        memcpy(lzw + lzw_len, data + pos, sub);
        lzw_len += sub;
        pos += sub;
    }

    uint16_t* prefix = (uint16_t*)kmalloc(4096 * sizeof(uint16_t));
    uint8_t*  suffix = (uint8_t*)kmalloc(4096);
    uint8_t*  stack  = (uint8_t*)kmalloc(4096);
    uint32_t* px     = (uint32_t*)kmalloc((size_t)iw * (size_t)ih * sizeof(uint32_t));
    if (!prefix || !suffix || !stack || !px) {
        if (prefix) kfree(prefix);
        if (suffix) kfree(suffix);
        if (stack)  kfree(stack);
        if (px)     kfree(px);
        kfree(lzw);
        return -11;
    }
    for (int i = 0; i < iw * ih; i++) px[i] = 0x00FFFFFFU;

    int clear_code = 1 << min_code;
    int eoi_code   = clear_code + 1;
    int code_size  = min_code + 1;
    int next_code  = eoi_code + 1;
    int prev_code  = -1;

    uint32_t bitbuf = 0;
    int bitcnt = 0;
    size_t lpos = 0;
    int out_idx = 0;
    int total_px = iw * ih;

    while (out_idx < total_px) {
        while (bitcnt < code_size && lpos < lzw_len) {
            bitbuf |= ((uint32_t)lzw[lpos++] << bitcnt);
            bitcnt += 8;
        }
        if (bitcnt < code_size) break;
        int code = (int)(bitbuf & ((1U << code_size) - 1U));
        bitbuf >>= code_size;
        bitcnt -= code_size;

        if (code == clear_code) {
            code_size = min_code + 1;
            next_code = eoi_code + 1;
            prev_code = -1;
            continue;
        }
        if (code == eoi_code) break;

        int sp = 0;
        int cur = code;
        if (cur >= next_code) {
            if (prev_code < 0) break;
            int tmp = prev_code;
            while (tmp >= clear_code && sp < 4094) tmp = prefix[tmp];
            stack[sp++] = (uint8_t)tmp;
            cur = prev_code;
        }
        while (cur >= clear_code && sp < 4095) {
            stack[sp++] = suffix[cur];
            cur = prefix[cur];
        }
        stack[sp++] = (uint8_t)cur;
        uint8_t first_char = (uint8_t)cur;

        for (int k = sp - 1; k >= 0 && out_idx < total_px; k--) {
            uint8_t cidx = stack[k];
            if ((int)cidx == transp_idx || cidx >= ct_sz) {
                px[out_idx++] = 0x00FFFFFFU;
            } else {
                px[out_idx++] = ((uint32_t)ct[cidx * 3] << 16) |
                                ((uint32_t)ct[cidx * 3 + 1] << 8) |
                                (uint32_t)ct[cidx * 3 + 2];
            }
        }

        if (prev_code >= 0 && next_code < 4096) {
            prefix[next_code] = (uint16_t)prev_code;
            suffix[next_code] = first_char;
            next_code++;
            if (next_code == (1 << code_size) && code_size < 12) code_size++;
        }
        prev_code = code;
    }

    kfree(prefix); kfree(suffix); kfree(stack); kfree(lzw);
    out->width  = iw;
    out->height = ih;
    out->pixels = px;
    return 0;
}

int browser_img_decode(const uint8_t* data, size_t len, browser_img_t* out) {
    if (!data || len < 8 || !out) return -1;
    memset(out, 0, sizeof(browser_img_t));
    if (data[0] == 'B' && data[1] == 'M') return decode_bmp(data, len, out);
    if (data[0] == 137 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G') return decode_png(data, len, out);
    if (data[0] == 'G' && data[1] == 'I' && data[2] == 'F') return decode_gif(data, len, out);
    return -2;
}

void browser_img_free(browser_img_t* img) {
    if (!img) return;
    if (img->pixels) {
        kfree(img->pixels);
        img->pixels = NULL;
    }
    img->width = 0;
    img->height = 0;
}
