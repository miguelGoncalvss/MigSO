#ifndef DRIVERS_FB_H
#define DRIVERS_FB_H

#include <libc/stdint.h>
#include <libc/stddef.h>
#include <kernel/boot_info.h>

typedef struct {
    uint32_t* addr;
    uint32_t  phys_addr;
    uint32_t  width;
    uint32_t  height;
    uint32_t  pitch;        // Bytes por linha
    uint32_t  pitch_pixels; // Pixels 32-bit por linha (pitch / 4)
    uint32_t  bpp;
    uint32_t  size_bytes;
    int       is_vbe;
    int       is_ready;
    int       can_resize;   // 1 se suporta troca dinamica de resolucao (BGA/QEMU)
    int       edid_valid;   // 1 se resolucao nativa do monitor foi lida via EDID
    uint32_t  edid_width;   // Largura nativa do monitor (EDID)
    uint32_t  edid_height;  // Altura nativa do monitor (EDID)
    const char* backend;
} fb_info_t;

int              fb_init(const mig_boot_info_t* boot_info);
int              fb_set_mode(uint32_t width, uint32_t height);
int              fb_auto_fit_monitor(void);
const char*      fb_get_aspect_name(uint32_t width, uint32_t height);
const fb_info_t* fb_get_info(void);
uint32_t*        fb_get_buffer(void);
uint32_t         fb_get_phys_addr(void);
uint32_t         fb_get_width(void);
uint32_t         fb_get_height(void);
uint32_t         fb_get_pitch_pixels(void);
uint32_t         fb_get_size_bytes(void);

void fb_putpixel(int x, int y, uint32_t color);
void fb_clear(uint32_t color);
void fb_copy_pixels(uint32_t* dst, const uint32_t* src, size_t count);
void fb_blit_full(const uint32_t* backbuf);
void fb_blit_rect(const uint32_t* backbuf, int src_width, int x, int y, int w, int h);

#endif // DRIVERS_FB_H
