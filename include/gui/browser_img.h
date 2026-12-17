#ifndef GUI_BROWSER_IMG_H
#define GUI_BROWSER_IMG_H

#include <libc/stdint.h>
#include <libc/stddef.h>

typedef struct {
    int       width;
    int       height;
    uint32_t* pixels;   // Formato 0x00RRGGBB (alpha ja composto sobre fundo branco)
} browser_img_t;

// Decodifica automaticamente BMP (24/32-bit), PNG (RGB/RGBA/Gray/Indexed) ou GIF (87a/89a LZW)
int  browser_img_decode(const uint8_t* data, size_t len, browser_img_t* out);
void browser_img_free(browser_img_t* img);

#endif // GUI_BROWSER_IMG_H
