#include <drivers/gpu.h>
#include <drivers/pci.h>
#include <drivers/fb.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <arch/i386/cpu.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define MSR_IA32_PAT 0x00000277

static gpu_info_t g_gpu;

static const char* identify_gpu_model(uint16_t ven, uint16_t dev) {
    if (ven == 0x8086) { // Intel Integrated Graphics (2004-2015)
        if (dev == 0x2582 || dev == 0x2772 || dev == 0x27A2) return "Intel GMA 900 / 950";
        if (dev == 0x2A02 || dev == 0x2A42) return "Intel GMA X3100 / 4500MHD";
        if (dev == 0x0042 || dev == 0x0046) return "Intel HD Graphics (Ironlake 1st Gen)";
        if (dev == 0x0102 || dev == 0x0106 || dev == 0x0116 || dev == 0x0126) return "Intel HD Graphics 2000/3000 (Sandy Bridge)";
        if (dev == 0x0152 || dev == 0x0156 || dev == 0x0162 || dev == 0x0166) return "Intel HD Graphics 2500/4000 (Ivy Bridge)";
        if (dev == 0x0412 || dev == 0x0416 || dev == 0x0A16 || dev == 0x0A26) return "Intel HD Graphics 4400/4600 (Haswell)";
        if (dev == 0x1616 || dev == 0x1626) return "Intel HD Graphics 5500/6000 (Broadwell)";
        return "Intel Integrated Graphics (GMA/HD)";
    }
    if (ven == 0x10DE) return "NVIDIA GeForce / Quadro GPU";
    if (ven == 0x1002) return "AMD / ATI Radeon GPU";
    if (ven == 0x1234 && dev == 0x1111) return "QEMU / Bochs Standard VGA (VBE/BGA)";
    if (ven == 0x15AD) return "VMware SVGA II";
    if (ven == 0x80EE) return "VirtualBox Graphics Adapter";
    if (ven == 0x1013) return "Cirrus Logic GD5446";
    return "Adaptador de Video PCI Generico";
}

// Configura PAT Entry 1 (PWT=1, PCD=0) para 0x01 = Write-Combining (WC)
// Em PCs reais (Pentium III ate Core i7), WC acelera escrita na VRAM em 5x a 20x!
int gpu_enable_pat_wc(void) {
    if (!cpu_has_feature(CPU_FEAT_PAT) || !cpu_has_feature(CPU_FEAT_MSR)) {
        g_gpu.pat_wc_active = 0;
        return 0;
    }

    uint64_t pat = cpu_read_msr(MSR_IA32_PAT);
    // Entry 0 (bits 0..7)   = 0x06 (WB - RAM normal)
    // Entry 1 (bits 8..15)  = 0x01 (WC - Write-Combining para LFB/VRAM!)
    pat &= ~(0xFFULL << 8);
    pat |= (0x01ULL << 8);
    cpu_write_msr(MSR_IA32_PAT, pat);

    g_gpu.pat_wc_active = 1;
    klog("GPU", "PAT Write-Combining (WC) ativado no MSR IA32_PAT para VRAM/LFB!");
    return 1;
}

void gpu_init(void) {
    memset(&g_gpu, 0, sizeof(g_gpu));

    const pci_device_t* dev = pci_find_by_class(PCI_CLASS_DISPLAY, 0xFF, -1);
    if (dev) {
        g_gpu.detected = 1;
        g_gpu.vendor_id = dev->vendor_id;
        g_gpu.device_id = dev->device_id;
        g_gpu.bus = dev->bus;
        g_gpu.slot = dev->slot;
        g_gpu.func = dev->func;
        g_gpu.vendor_name = pci_vendor_name(dev->vendor_id);
        g_gpu.model_name = identify_gpu_model(dev->vendor_id, dev->device_id);

        // Localiza maior Memory BAR como VRAM principal
        uint32_t best_base = 0;
        uint32_t best_size = 0;
        for (int b = 0; b < 6; b++) {
            uint32_t raw = dev->bar[b];
            if (raw != 0 && !(raw & 0x01)) {
                uint32_t sz = dev->bar_size[b];
                if (sz > best_size) {
                    best_size = sz;
                    best_base = raw & 0xFFFFFFF0;
                }
            }
        }
        g_gpu.vram_base = best_base ? best_base : fb_get_phys_addr();
        g_gpu.vram_size_bytes = best_size;
        pci_enable_bus_master(dev);

        klog("GPU", g_gpu.model_name);
    } else {
        g_gpu.vendor_name = "Desconhecido";
        g_gpu.model_name = "Framebuffer Generico";
        g_gpu.vram_base = fb_get_phys_addr();
    }
}

const gpu_info_t* gpu_get_info(void) {
    return &g_gpu;
}

void gpu_record_blit(uint32_t pixels) {
    g_gpu.total_blits++;
    g_gpu.last_blit_pixels = pixels;
}

void gpu_print_info(void) {
    const fb_info_t* fb = fb_get_info();
    char buf[32];

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================== GPU & SUBSISTEMA DE VIDEO ==================\n");
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Adaptador GPU:     ");
    vga_set_color(VGA_COLOR_LIGHT_MAGENTA, VGA_COLOR_BLACK);
    vga_puts(g_gpu.model_name ? g_gpu.model_name : "N/A");
    vga_putc('\n');

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Fabricante / ID:   ");
    vga_puts(g_gpu.vendor_name ? g_gpu.vendor_name : "N/A");
    if (g_gpu.detected) {
        vga_puts(" (PCI 0x");
        itoa(g_gpu.vendor_id, buf, 16); vga_puts(buf);
        vga_puts(":0x");
        itoa(g_gpu.device_id, buf, 16); vga_puts(buf);
        vga_puts(")\n");
    } else {
        vga_putc('\n');
    }

    vga_puts(" Backend de Video:  ");
    vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
    vga_puts(fb->backend ? fb->backend : "N/A");
    vga_putc('\n');

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Resolucao Ativa:   ");
    itoa((int)fb->width, buf, 10); vga_puts(buf);
    vga_putc('x');
    itoa((int)fb->height, buf, 10); vga_puts(buf);
    vga_puts(" @ ");
    itoa((int)fb->bpp, buf, 10); vga_puts(buf);
    vga_puts(" bpp [");
    vga_puts(fb_get_aspect_name(fb->width, fb->height));
    vga_puts("] (Pitch: ");
    itoa((int)fb->pitch, buf, 10); vga_puts(buf);
    vga_puts(" B)\n");

    vga_puts(" Monitor (EDID):    ");
    if (fb->edid_valid) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        itoa((int)fb->edid_width, buf, 10); vga_puts(buf);
        vga_putc('x');
        itoa((int)fb->edid_height, buf, 10); vga_puts(buf);
        vga_puts(" nativo [");
        vga_puts(fb_get_aspect_name(fb->edid_width, fb->edid_height));
        vga_puts("]");
        if (fb->width == fb->edid_width && fb->height == fb->edid_height) {
            vga_puts(" (Ajuste 1:1 OK)");
        }
        vga_putc('\n');
    } else {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Nao reportado pelo BIOS/Monitor\n");
    }
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);

    vga_puts(" LFB Fisico:        0x");
    itoa((int)fb->phys_addr, buf, 16); vga_puts(buf);
    if (g_gpu.vram_size_bytes > 0) {
        vga_puts(" | VRAM BAR: ");
        itoa((int)(g_gpu.vram_size_bytes / (1024 * 1024)), buf, 10);
        vga_puts(buf);
        vga_puts(" MB\n");
    } else {
        vga_putc('\n');
    }

    vga_puts(" Aceleracao VRAM:   ");
    if (g_gpu.pat_wc_active) {
        vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
        vga_puts("PAT Write-Combining (WC) ATIVO");
    } else {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts("Padrao (Sem PAT WC)");
    }
    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" | SIMD Blit: ");
    vga_puts(cpu_has_feature(CPU_FEAT_SSE2) ? "SSE2 128-bit\n" : "32-bit rep movsd\n");

    vga_puts(" Blits Realizados:  ");
    itoa((int)g_gpu.total_blits, buf, 10); vga_puts(buf);
    vga_puts(" (Dirty Rects + Backbuffer)\n");

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("===============================================================\n");
}
