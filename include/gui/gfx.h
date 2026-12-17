#ifndef GUI_GFX_H
#define GUI_GFX_H

#include <libc/stdint.h>
#include <libc/stddef.h>

#define GUI_MAX_WIDTH   3840
#define GUI_MAX_HEIGHT  2160

int       gfx_init(void);
void      gfx_shutdown(void);
uint32_t* gfx_get_backbuffer(void);
uint32_t  gfx_get_width(void);
uint32_t  gfx_get_height(void);

// Rastreador de Dirty Rectangles (envia a VRAM apenas a regiao alterada via SSE2 + PAT WC)
void      gfx_mark_dirty(int x, int y, int w, int h);
void      gfx_mark_full_dirty(void);
void      gfx_present(void);
void      gfx_present_rect(int x, int y, int w, int h);

#endif // GUI_GFX_H
