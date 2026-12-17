#include <drivers/fb.h>
#include <drivers/bga.h>
#include <drivers/gpu.h>
#include <drivers/vga.h>
#include <drivers/mouse.h>
#include <drivers/serial.h>
#include <kernel/vmm.h>
#include <arch/i386/cpu.h>
#include <libc/string.h>

static fb_info_t g_fb;

static int is_paging_enabled(void) {
    uint32_t cr0 = 0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    return (cr0 & 0x80000000U) != 0;
}

static uint32_t clamp_target_mode(uint32_t* w_inout, uint32_t* h_inout, uint32_t vram_bytes) {
    uint32_t w = *w_inout;
    uint32_t h = *h_inout;

    // BGA exige largura multipla de 8 pixels
    w &= ~7U;
    if (w < 640) w = 640;
    if (h < 480) h = 480;
    if (w > 2560) w = 2560;
    if (h > 1600) h = 1600;

    if (vram_bytes < (4U * 1024U * 1024U)) {
        vram_bytes = 16U * 1024U * 1024U;
    }

    // Se a resolucao estourar a VRAM disponivel, reduz mantendo proporcao 16:9 / 4:3
    while ((uint64_t)w * (uint64_t)h * 4ULL > (uint64_t)vram_bytes && w > 640) {
        w = ((w * 3U) / 4U) & ~7U;
        h = (h * 3U) / 4U;
        if (w < 640) w = 640;
        if (h < 480) h = 480;
    }

    *w_inout = w;
    *h_inout = h;
    return w * h * 4U;
}

const char* fb_get_aspect_name(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return "N/A";
    uint32_t r = (w * 100U) / h;
    if (r >= 225 && r <= 245) return "21:9 Ultrawide";
    if (r >= 170 && r <= 185) return "16:9 Widescreen";
    if (r >= 155 && r <= 165) return "16:10 Widescreen";
    if (r >= 130 && r <= 138) return "4:3 Classico";
    if (r >= 122 && r <= 128) return "5:4";
    return "Custom";
}

int fb_init(const mig_boot_info_t* boot_info) {
    memset(&g_fb, 0, sizeof(g_fb));

    // 0. Coleta EDID nativo do monitor (Stage 2 VBE DDC ou QEMU/Bochs PCI BAR2)
    uint32_t edid_w = 0, edid_h = 0;
    int has_edid = 0;
    if (boot_info && boot_info->magic == MIG_BOOT_MAGIC &&
        boot_info->edid_valid && boot_info->edid_width >= 640 && boot_info->edid_height >= 480) {
        edid_w = boot_info->edid_width;
        edid_h = boot_info->edid_height;
        has_edid = 1;
    }
    if (!has_edid && bga_read_edid(&edid_w, &edid_h)) {
        has_edid = 1;
    }

    g_fb.edid_valid  = has_edid;
    g_fb.edid_width  = edid_w;
    g_fb.edid_height = edid_h;
    g_fb.can_resize  = bga_is_available() ? 1 : 0;

    // 1. Prioridade: VESA VBE 2.0/3.0 configurado pelo Stage 2 (funciona em PCs reais <=2015 e QEMU!)
    if (boot_info && boot_info->magic == MIG_BOOT_MAGIC &&
        boot_info->fb_available && boot_info->fb_addr != 0 &&
        boot_info->fb_width >= 640 && boot_info->fb_height >= 480 &&
        boot_info->fb_bpp == 32) {

        g_fb.phys_addr    = boot_info->fb_addr;
        g_fb.addr         = (uint32_t*)boot_info->fb_addr;
        g_fb.width        = boot_info->fb_width;
        g_fb.height       = boot_info->fb_height;
        g_fb.pitch        = boot_info->fb_pitch ? boot_info->fb_pitch : (boot_info->fb_width * 4);
        g_fb.pitch_pixels = g_fb.pitch / 4;
        g_fb.bpp          = 32;
        g_fb.size_bytes   = g_fb.pitch * g_fb.height;
        g_fb.is_vbe       = 1;
        g_fb.is_ready     = 1;
        g_fb.backend      = has_edid ? "VESA VBE LFB (Monitor EDID)" : "VESA VBE 2.0/3.0 Linear Framebuffer";

        // Adaptador Imediato para Monitor Nativo (QEMU/Bochs BGA):
        // Se o monitor reportou EDID nativo (ex: 1920x1080 ou 2560x1440) diferente do modo VBE
        // inicial, ajusta instantaneamente via BGA para 1:1 sem bordas pretas nem distorcao!
        if (g_fb.can_resize && has_edid) {
            uint32_t tw = edid_w;
            uint32_t th = edid_h;
            clamp_target_mode(&tw, &th, bga_get_vram_size());
            if (tw != g_fb.width || th != g_fb.height) {
                if (bga_init_mode((uint16_t)tw, (uint16_t)th, 32)) {
                    g_fb.phys_addr    = bga_get_lfb_address();
                    g_fb.addr         = bga_get_framebuffer();
                    g_fb.width        = tw;
                    g_fb.height       = th;
                    g_fb.pitch        = tw * 4;
                    g_fb.pitch_pixels = tw;
                    g_fb.size_bytes   = g_fb.pitch * g_fb.height;
                    g_fb.is_vbe       = 0;
                    g_fb.backend      = "BGA Native Auto-Fit (EDID 1:1)";
                    klog("FB", "Adaptador imediato ajustou resolucao nativa EDID via BGA!");
                    return 1;
                }
            }
        }

        klog("FB", "Usando VESA VBE LFB do Stage 2");
        return 1;
    }

    // 2. Fallback: Bochs/QEMU BGA (usa resolucao EDID se disponivel, ou 1280x720 / 1024x768)
    if (g_fb.can_resize) {
        uint32_t tw = has_edid ? edid_w : 1024;
        uint32_t th = has_edid ? edid_h : 768;
        clamp_target_mode(&tw, &th, bga_get_vram_size());
        if (bga_init_mode((uint16_t)tw, (uint16_t)th, 32)) {
            g_fb.phys_addr    = bga_get_lfb_address();
            g_fb.addr         = bga_get_framebuffer();
            g_fb.width        = tw;
            g_fb.height       = th;
            g_fb.pitch        = tw * 4;
            g_fb.pitch_pixels = tw;
            g_fb.bpp          = 32;
            g_fb.size_bytes   = g_fb.pitch * g_fb.height;
            g_fb.is_vbe       = 0;
            g_fb.is_ready     = 1;
            g_fb.backend      = has_edid ? "BGA Native Auto-Fit (EDID)" : "Bochs/QEMU BGA Fallback";
            klog("FB", "Usando BGA");
            return 1;
        }
    }

    klog("FB", "ERRO: Nenhum framebuffer grafico disponivel!");
    return 0;
}

int fb_set_mode(uint32_t width, uint32_t height) {
    if (!g_fb.is_ready || !g_fb.can_resize) {
        return -1; // Troca dinamica requer BGA/QEMU; em hardware real VBE e fixado no boot
    }

    uint32_t vram_bytes = bga_get_vram_size();
    uint32_t tw = width;
    uint32_t th = height;
    clamp_target_mode(&tw, &th, vram_bytes);

    uint32_t new_phys = bga_get_lfb_address();
    uint32_t new_pitch = tw * 4U;
    uint32_t new_size = new_pitch * th;

    // Se a paginacao ja esta ativa, remapeia toda a nova area do LFB ANTES de desenhar!
    if (is_paging_enabled() && new_phys != 0) {
        uint32_t map_sz = (new_size < (4U * 1024U * 1024U)) ? (4U * 1024U * 1024U) : new_size;
        uint32_t fb_flags = VMM_PAGE_WRITABLE | VMM_PAGE_PRESENT |
                            (gpu_get_info()->pat_wc_active ? VMM_PAGE_WRITECOMBINE : 0);
        if (!vmm_ioremap(new_phys, map_sz, fb_flags)) {
            return -2;
        }
    }

    bga_set_video_mode((uint16_t)tw, (uint16_t)th, 32);

    g_fb.phys_addr    = new_phys;
    g_fb.addr         = (uint32_t*)new_phys;
    g_fb.width        = tw;
    g_fb.height       = th;
    g_fb.pitch        = new_pitch;
    g_fb.pitch_pixels = tw;
    g_fb.bpp          = 32;
    g_fb.size_bytes   = new_size;
    g_fb.is_vbe       = 0;
    g_fb.backend      = "BGA Dynamic Display Adapter";

    fb_clear(0x00000000);
    mouse_set_bounds(0, 0, (int)tw - 1, (int)th - 1);
    mouse_set_position((int)tw / 2, (int)th / 2);
    vga_resize();

    klog("FB", "Resolucao alterada dinamicamente pelo Display Adapter");
    return 0;
}

int fb_auto_fit_monitor(void) {
    if (!g_fb.edid_valid || g_fb.edid_width < 640 || g_fb.edid_height < 480) {
        return -1;
    }
    return fb_set_mode(g_fb.edid_width, g_fb.edid_height);
}

const fb_info_t* fb_get_info(void) { return &g_fb; }
uint32_t*        fb_get_buffer(void) { return g_fb.addr; }
uint32_t         fb_get_phys_addr(void) { return g_fb.phys_addr; }
uint32_t         fb_get_width(void) { return g_fb.width ? g_fb.width : 640; }
uint32_t         fb_get_height(void) { return g_fb.height ? g_fb.height : 480; }
uint32_t         fb_get_pitch_pixels(void) { return g_fb.pitch_pixels ? g_fb.pitch_pixels : 640; }
uint32_t         fb_get_size_bytes(void) { return g_fb.size_bytes; }

void fb_putpixel(int x, int y, uint32_t color) {
    if (!g_fb.is_ready || x < 0 || y < 0) return;
    if ((uint32_t)x >= g_fb.width || (uint32_t)y >= g_fb.height) return;
    g_fb.addr[(uint32_t)y * g_fb.pitch_pixels + (uint32_t)x] = color;
}

void fb_clear(uint32_t color) {
    if (!g_fb.is_ready) return;
    for (uint32_t y = 0; y < g_fb.height; y++) {
        uint32_t* row = &g_fb.addr[y * g_fb.pitch_pixels];
        for (uint32_t x = 0; x < g_fb.width; x++) {
            row[x] = color;
        }
    }
}

static void __attribute__((target("sse2"))) fb_copy_pixels_sse2(uint32_t* dst, const uint32_t* src, size_t count) {
    size_t vec_chunks = count / 4; // 4 pixels (16 bytes) por registrador XMM
    size_t rem = count % 4;

    __asm__ volatile (
        "1:\n\t"
        "movdqu (%1), %%xmm0\n\t"
        "movdqu %%xmm0, (%0)\n\t"
        "add $16, %0\n\t"
        "add $16, %1\n\t"
        "dec %2\n\t"
        "jnz 1b\n\t"
        : "+r"(dst), "+r"(src), "+r"(vec_chunks)
        :
        : "xmm0", "memory", "cc"
    );

    while (rem--) {
        *dst++ = *src++;
    }
}

// Copia acelerada de pixels 32-bit: usa SSE2 128-bit quando disponivel na CPU!
void fb_copy_pixels(uint32_t* dst, const uint32_t* src, size_t count) {
    if (!dst || !src || count == 0) return;

    if (cpu_sse_is_enabled() && count >= 16) {
        fb_copy_pixels_sse2(dst, src, count);
        return;
    }

    // Fallback rapido 32-bit rep movsd
    __asm__ volatile (
        "cld\n\t"
        "rep movsl"
        : "+D"(dst), "+S"(src), "+c"(count)
        :
        : "memory"
    );
}

void fb_blit_full(const uint32_t* backbuf) {
    if (!g_fb.is_ready || !backbuf) return;

    if (g_fb.pitch_pixels == g_fb.width) {
        fb_copy_pixels(g_fb.addr, backbuf, (size_t)g_fb.width * g_fb.height);
    } else {
        for (uint32_t y = 0; y < g_fb.height; y++) {
            fb_copy_pixels(&g_fb.addr[y * g_fb.pitch_pixels],
                           &backbuf[y * g_fb.width],
                           g_fb.width);
        }
    }
    gpu_record_blit(g_fb.width * g_fb.height);
}

void fb_blit_rect(const uint32_t* backbuf, int src_width, int x, int y, int w, int h) {
    if (!g_fb.is_ready || !backbuf || w <= 0 || h <= 0) return;

    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)g_fb.width)  w = (int)g_fb.width - x;
    if (y + h > (int)g_fb.height) h = (int)g_fb.height - y;
    if (w <= 0 || h <= 0) return;

    for (int row = 0; row < h; row++) {
        uint32_t* dst_row = &g_fb.addr[(uint32_t)(y + row) * g_fb.pitch_pixels + (uint32_t)x];
        const uint32_t* src_row = &backbuf[(size_t)(y + row) * (size_t)src_width + (size_t)x];
        fb_copy_pixels(dst_row, src_row, (size_t)w);
    }
    gpu_record_blit((uint32_t)(w * h));
}
