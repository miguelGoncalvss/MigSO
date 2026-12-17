#include <drivers/pci.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <arch/i386/io.h>
#include <kernel/sync.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define PCI_CONFIG_ADDR 0x0CF8
#define PCI_CONFIG_DATA 0x0CFC

static pci_device_t pci_devices[PCI_MAX_DEVICES];
static int pci_device_count = 0;

static inline uint32_t pci_make_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    return (1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) |
           ((uint32_t)func << 8) | (offset & 0xFC);
}

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    outl(PCI_CONFIG_ADDR, pci_make_addr(bus, slot, func, offset));
    return inl(PCI_CONFIG_DATA);
}

void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val) {
    outl(PCI_CONFIG_ADDR, pci_make_addr(bus, slot, func, offset));
    outl(PCI_CONFIG_DATA, val);
}

uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t val = pci_read32(bus, slot, func, offset);
    return (uint16_t)((val >> ((offset & 2) * 8)) & 0xFFFF);
}

uint8_t pci_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t val = pci_read32(bus, slot, func, offset);
    return (uint8_t)((val >> ((offset & 3) * 8)) & 0xFF);
}

void pci_enable_bus_master(const pci_device_t* dev) {
    if (!dev) return;
    uint32_t cmd = pci_read32(dev->bus, dev->slot, dev->func, 0x04);
    cmd |= 0x0007; // IO Space + Memory Space + Bus Master
    pci_write32(dev->bus, dev->slot, dev->func, 0x04, cmd);
}

static uint32_t pci_probe_bar_size(uint8_t bus, uint8_t slot, uint8_t func, uint8_t bar_off, uint32_t orig_bar) {
    if (orig_bar == 0 || orig_bar == 0xFFFFFFFF) return 0;

    uint32_t flags = irq_save();
    uint32_t orig_cmd = pci_read32(bus, slot, func, 0x04);
    // Desabilita IO/MEM decode durante o probing do BAR (PCI Spec 6.2.5.1)
    pci_write32(bus, slot, func, 0x04, orig_cmd & ~0x03U);
    pci_write32(bus, slot, func, bar_off, 0xFFFFFFFF);
    uint32_t mask = pci_read32(bus, slot, func, bar_off);
    pci_write32(bus, slot, func, bar_off, orig_bar);
    pci_write32(bus, slot, func, 0x04, orig_cmd);
    irq_restore(flags);

    if (mask == 0 || mask == 0xFFFFFFFF) return 0;

    if (orig_bar & 0x01) {
        // I/O BAR
        mask &= 0xFFFFFFFC;
        return (~mask) + 1;
    } else {
        // Memory BAR
        mask &= 0xFFFFFFF0;
        return (~mask) + 1;
    }
}

static void pci_scan_function(uint8_t bus, uint8_t slot, uint8_t func) {
    if (pci_device_count >= PCI_MAX_DEVICES) return;

    uint32_t id_reg = pci_read32(bus, slot, func, 0x00);
    uint16_t vendor = (uint16_t)(id_reg & 0xFFFF);
    if (vendor == 0xFFFF || vendor == 0x0000) return;

    pci_device_t* dev = &pci_devices[pci_device_count++];
    memset(dev, 0, sizeof(pci_device_t));

    dev->bus = bus;
    dev->slot = slot;
    dev->func = func;
    dev->vendor_id = vendor;
    dev->device_id = (uint16_t)((id_reg >> 16) & 0xFFFF);

    uint32_t class_reg = pci_read32(bus, slot, func, 0x08);
    dev->revision   = (uint8_t)(class_reg & 0xFF);
    dev->prog_if    = (uint8_t)((class_reg >> 8) & 0xFF);
    dev->subclass   = (uint8_t)((class_reg >> 16) & 0xFF);
    dev->class_code = (uint8_t)((class_reg >> 24) & 0xFF);

    dev->header_type = pci_read8(bus, slot, func, 0x0E);
    dev->irq_line    = pci_read8(bus, slot, func, 0x3C);

    uint8_t htype = dev->header_type & 0x7F;
    if (htype == 0x00) {
        for (int b = 0; b < 6; b++) {
            uint8_t off = (uint8_t)(0x10 + b * 4);
            uint32_t raw = pci_read32(bus, slot, func, off);
            dev->bar[b] = raw;
            // Sonda o tamanho de BARs de memoria para GPU (0x03), Storage (0x01) e Rede (0x02)
            if (raw != 0 && (dev->class_code == PCI_CLASS_DISPLAY || dev->class_code == PCI_CLASS_STORAGE || dev->class_code == PCI_CLASS_NETWORK)) {
                dev->bar_size[b] = pci_probe_bar_size(bus, slot, func, off, raw);
            }
            // Se for BAR 64-bit, pula a metade superior
            if (!(raw & 0x01) && ((raw >> 1) & 0x03) == 0x02) {
                b++;
            }
        }
    }
}

void pci_init(void) {
    pci_device_count = 0;
    memset(pci_devices, 0, sizeof(pci_devices));

    // Varre barramentos 0..31 (cobre desktops e notebooks pre-2015 com latencia < 1ms)
    for (uint8_t bus = 0; bus < 32; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            uint16_t vendor = pci_read16(bus, slot, 0, 0x00);
            if (vendor == 0xFFFF || vendor == 0x0000) continue;

            pci_scan_function(bus, slot, 0);

            uint8_t htype = pci_read8(bus, slot, 0, 0x0E);
            if (htype & 0x80) {
                for (uint8_t func = 1; func < 8; func++) {
                    uint16_t fv = pci_read16(bus, slot, func, 0x00);
                    if (fv != 0xFFFF && fv != 0x0000) {
                        pci_scan_function(bus, slot, func);
                    }
                }
            }
        }
    }

    klog_hex("PCI", "Enumeração concluida, dispositivos encontrados=", (uint32_t)pci_device_count);
}

int pci_get_device_count(void) {
    return pci_device_count;
}

const pci_device_t* pci_get_device(int index) {
    if (index < 0 || index >= pci_device_count) return NULL;
    return &pci_devices[index];
}

const pci_device_t* pci_find_by_class(uint8_t class_code, uint8_t subclass, int prog_if) {
    for (int i = 0; i < pci_device_count; i++) {
        if (pci_devices[i].class_code == class_code) {
            if (subclass != 0xFF && pci_devices[i].subclass != subclass) continue;
            if (prog_if >= 0 && pci_devices[i].prog_if != (uint8_t)prog_if) continue;
            return &pci_devices[i];
        }
    }
    return NULL;
}

const char* pci_vendor_name(uint16_t vendor_id) {
    switch (vendor_id) {
        case 0x8086: return "Intel Corp.";
        case 0x1022: return "AMD";
        case 0x1002: return "AMD / ATI Technologies";
        case 0x10DE: return "NVIDIA Corp.";
        case 0x10EC: return "Realtek Semiconductor";
        case 0x14E4: return "Broadcom";
        case 0x168C: return "Qualcomm Atheros";
        case 0x1106: return "VIA Technologies";
        case 0x1039: return "SiS";
        case 0x1234: return "QEMU / Bochs";
        case 0x1AF4: return "Red Hat / VirtIO";
        case 0x15AD: return "VMware";
        case 0x80EE: return "VirtualBox";
        case 0x1013: return "Cirrus Logic";
        default:     return "Desconhecido";
    }
}

const char* pci_class_name(uint8_t class_code, uint8_t subclass, uint8_t prog_if) {
    switch (class_code) {
        case 0x01:
            if (subclass == 0x01) return "IDE Storage";
            if (subclass == 0x06 && prog_if == 0x01) return "SATA AHCI";
            if (subclass == 0x06) return "SATA Controller";
            if (subclass == 0x08) return "NVMe Storage";
            return "Mass Storage";
        case 0x02:
            if (subclass == 0x00) return "Ethernet NIC";
            if (subclass == 0x80) return "Wireless NIC";
            return "Network Controller";
        case 0x03:
            if (subclass == 0x00) return "VGA GPU / Display";
            if (subclass == 0x02) return "3D GPU Controller";
            return "Display Controller";
        case 0x04:
            if (subclass == 0x01) return "Audio AC97";
            if (subclass == 0x03) return "HD Audio (HDA)";
            return "Multimedia";
        case 0x06:
            if (subclass == 0x00) return "Host Bridge";
            if (subclass == 0x01) return "ISA / LPC Bridge";
            if (subclass == 0x04) return "PCI-to-PCI Bridge";
            return "System Bridge";
        case 0x0C:
            if (subclass == 0x03) {
                if (prog_if == 0x00) return "USB 1.1 UHCI";
                if (prog_if == 0x10) return "USB 1.1 OHCI";
                if (prog_if == 0x20) return "USB 2.0 EHCI";
                if (prog_if == 0x30) return "USB 3.0 xHCI";
                return "USB Controller";
            }
            if (subclass == 0x05) return "SMBus Controller";
            return "Serial Bus";
        default:
            return "PCI Device";
    }
}

static void print_hex_pad(uint32_t val, int digits) {
    static const char hx[] = "0123456789ABCDEF";
    for (int i = (digits - 1) * 4; i >= 0; i -= 4) {
        vga_putc(hx[(val >> i) & 0xF]);
    }
}

void pci_print_devices(void) {
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("==================== BARRAMENTO PCI / HARDWARE (LSPCI) ====================\n");
    vga_puts(" END      VEN:DEV    CLASSE               FABRICANTE\n");
    vga_puts("---------------------------------------------------------------------------\n");

    for (int i = 0; i < pci_device_count; i++) {
        const pci_device_t* d = &pci_devices[i];
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(" ");
        print_hex_pad(d->bus, 2); vga_putc(':');
        print_hex_pad(d->slot, 2); vga_putc('.');
        print_hex_pad(d->func, 1);

        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts("  ");
        print_hex_pad(d->vendor_id, 4); vga_putc(':');
        print_hex_pad(d->device_id, 4);
        vga_puts("  ");

        const char* cname = pci_class_name(d->class_code, d->subclass, d->prog_if);
        vga_set_color((d->class_code == PCI_CLASS_DISPLAY) ? VGA_COLOR_LIGHT_MAGENTA :
                      (d->class_code == PCI_CLASS_STORAGE) ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_LIGHT_GREY,
                      VGA_COLOR_BLACK);
        vga_puts(cname);
        int clen = (int)strlen(cname);
        for (int s = clen; s < 21; s++) vga_putc(' ');

        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts(pci_vendor_name(d->vendor_id));
        vga_putc('\n');
    }

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("===========================================================================\n");
}
