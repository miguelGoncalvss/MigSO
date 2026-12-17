#include <drivers/bga.h>
#include <arch/i386/io.h>
#include <libc/string.h>

#define VBE_DISPI_IOPORT_INDEX          0x01CE
#define VBE_DISPI_IOPORT_DATA           0x01CF

#define VBE_DISPI_INDEX_ID              0x0
#define VBE_DISPI_INDEX_XRES            0x1
#define VBE_DISPI_INDEX_YRES            0x2
#define VBE_DISPI_INDEX_BPP             0x3
#define VBE_DISPI_INDEX_ENABLE          0x4
#define VBE_DISPI_INDEX_BANK            0x5
#define VBE_DISPI_INDEX_VIRT_WIDTH      0x6
#define VBE_DISPI_INDEX_VIRT_HEIGHT     0x7
#define VBE_DISPI_INDEX_X_OFFSET        0x8
#define VBE_DISPI_INDEX_Y_OFFSET        0x9

#define VBE_DISPI_DISABLED              0x00
#define VBE_DISPI_ENABLED               0x01
#define VBE_DISPI_LFB_ENABLED           0x40
#define VBE_DISPI_NOCLEARMEM            0x80

static uint32_t lfb_physical_address = 0xFD000000;
static uint32_t* lfb_pointer = (uint32_t*)0xFD000000;
static uint32_t bga_vram_size = 16U * 1024U * 1024U;
static uint32_t bga_cur_width = SCREEN_WIDTH;
static uint32_t bga_cur_height = SCREEN_HEIGHT;
static int bga_initialized = 0;

static void bga_write_register(uint16_t index, uint16_t value) {
    outw(VBE_DISPI_IOPORT_INDEX, index);
    outw(VBE_DISPI_IOPORT_DATA, value);
}

static uint16_t bga_read_register(uint16_t index) {
    outw(VBE_DISPI_IOPORT_INDEX, index);
    return inw(VBE_DISPI_IOPORT_DATA);
}

static uint32_t pci_read_config_32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    uint32_t address = (uint32_t)((1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (offset & 0xFC));
    outl(0xCF8, address);
    return inl(0xCFC);
}

static void pci_write_config_32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value) {
    uint32_t address = (uint32_t)((1U << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (offset & 0xFC));
    outl(0xCF8, address);
    outl(0xCFC, value);
}

static int find_bga_pci_device(uint8_t* out_bus, uint8_t* out_slot) {
    for (uint8_t bus = 0; bus < 8; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            uint32_t dev_ven = pci_read_config_32(bus, slot, 0, 0x00);
            if (dev_ven == 0xFFFFFFFF || dev_ven == 0) continue;

            uint32_t class_rev = pci_read_config_32(bus, slot, 0, 0x08);
            uint8_t base_class = (uint8_t)((class_rev >> 24) & 0xFF);

            if ((dev_ven & 0xFFFF) == 0x1234 || base_class == 0x03) {
                *out_bus = bus;
                *out_slot = slot;
                return 1;
            }
        }
    }
    return 0;
}

static uint32_t detect_pci_lfb_address(void) {
    uint8_t bus = 0, slot = 0;
    if (find_bga_pci_device(&bus, &slot)) {
        uint32_t bar0 = pci_read_config_32(bus, slot, 0, 0x10);
        if (bar0 != 0 && bar0 != 0xFFFFFFFF) {
            // Sonda tamanho real da VRAM no BAR0
            pci_write_config_32(bus, slot, 0, 0x10, 0xFFFFFFFF);
            uint32_t mask = pci_read_config_32(bus, slot, 0, 0x10);
            pci_write_config_32(bus, slot, 0, 0x10, bar0);
            uint32_t sz = (~(mask & 0xFFFFFFF0)) + 1;
            if (sz >= (4U * 1024U * 1024U) && sz <= (256U * 1024U * 1024U)) {
                bga_vram_size = sz;
            }
            return (bar0 & 0xFFFFFFF0);
        }
    }
    return 0xFD000000; // Fallback padrao QEMU
}

int bga_is_available(void) {
    uint16_t id = bga_read_register(VBE_DISPI_INDEX_ID);
    return (id >= 0xB0C0 && id <= 0xB0C6);
}

uint32_t bga_get_vram_size(void) {
    detect_pci_lfb_address();
    return bga_vram_size;
}

int bga_read_edid(uint32_t* out_width, uint32_t* out_height) {
    if (!out_width || !out_height) return 0;
    *out_width = 0;
    *out_height = 0;

    uint8_t bus = 0, slot = 0;
    if (!find_bga_pci_device(&bus, &slot)) return 0;

    uint32_t dev_ven = pci_read_config_32(bus, slot, 0, 0x00);
    // QEMU Standard VGA / Bochs VBE expoe EDID 128B no offset 0x0000 do PCI BAR2 (MMIO)
    if ((dev_ven & 0xFFFF) != 0x1234 || ((dev_ven >> 16) & 0xFFFF) != 0x1111) {
        return 0;
    }

    uint32_t bar2 = pci_read_config_32(bus, slot, 0, 0x18);
    if (bar2 == 0 || bar2 == 0xFFFFFFFF || (bar2 & 0x01)) {
        return 0;
    }

    // Garante Memory Space Enable (bit 1 do PCI Command Register)
    uint32_t cmd = pci_read_config_32(bus, slot, 0, 0x04);
    if (!(cmd & 0x02)) {
        pci_write_config_32(bus, slot, 0, 0x04, cmd | 0x02);
    }

    const volatile uint8_t* edid = (const volatile uint8_t*)(bar2 & 0xFFFFFFF0);

    // Assinatura obrigatoria EDID: 00 FF FF FF FF FF FF 00
    if (edid[0] != 0x00 || edid[1] != 0xFF || edid[2] != 0xFF || edid[3] != 0xFF ||
        edid[4] != 0xFF || edid[5] != 0xFF || edid[6] != 0xFF || edid[7] != 0x00) {
        return 0;
    }

    // Preferred Detailed Timing Descriptor (bytes 54..71)
    uint16_t pixel_clock = (uint16_t)edid[54] | ((uint16_t)edid[55] << 8);
    if (pixel_clock == 0) return 0;

    uint32_t w = (uint32_t)edid[56] | (((uint32_t)edid[58] & 0xF0U) << 4);
    uint32_t h = (uint32_t)edid[59] | (((uint32_t)edid[61] & 0xF0U) << 4);

    if (w < 640 || w > 3840 || h < 480 || h > 2160) {
        return 0;
    }

    *out_width = w;
    *out_height = h;
    return 1;
}

int bga_init_mode(uint16_t width, uint16_t height, uint16_t bpp) {
    if (!bga_is_available()) {
        return 0;
    }

    lfb_physical_address = detect_pci_lfb_address();
    lfb_pointer = (uint32_t*)lfb_physical_address;

    bga_set_video_mode(width, height, bpp);
    bga_clear(0x00000000);
    bga_initialized = 1;
    return 1;
}

int bga_init(void) {
    return bga_init_mode(SCREEN_WIDTH, SCREEN_HEIGHT, SCREEN_BPP);
}

uint32_t bga_get_lfb_address(void) {
    if (lfb_physical_address == 0xFD000000) {
        lfb_physical_address = detect_pci_lfb_address();
        lfb_pointer = (uint32_t*)lfb_physical_address;
    }
    return lfb_physical_address;
}

uint32_t* bga_get_framebuffer(void) {
    return lfb_pointer;
}

void bga_set_video_mode(uint16_t width, uint16_t height, uint16_t bpp) {
    bga_cur_width = width;
    bga_cur_height = height;
    bga_write_register(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    bga_write_register(VBE_DISPI_INDEX_XRES, width);
    bga_write_register(VBE_DISPI_INDEX_YRES, height);
    bga_write_register(VBE_DISPI_INDEX_BPP, bpp);
    bga_write_register(VBE_DISPI_INDEX_VIRT_WIDTH, width);
    bga_write_register(VBE_DISPI_INDEX_VIRT_HEIGHT, height);
    bga_write_register(VBE_DISPI_INDEX_X_OFFSET, 0);
    bga_write_register(VBE_DISPI_INDEX_Y_OFFSET, 0);
    bga_write_register(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB_ENABLED);
}

void bga_disable(void) {
    bga_write_register(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    bga_initialized = 0;
}

void bga_putpixel(int x, int y, uint32_t color) {
    if (x < 0 || (uint32_t)x >= bga_cur_width || y < 0 || (uint32_t)y >= bga_cur_height) return;
    lfb_pointer[(uint32_t)y * bga_cur_width + (uint32_t)x] = color;
}

void bga_clear(uint32_t color) {
    uint32_t total = bga_cur_width * bga_cur_height;
    for (uint32_t i = 0; i < total; i++) {
        lfb_pointer[i] = color;
    }
}

void bga_blit(const uint32_t* buffer) {
    if (!buffer) return;
    memcpy(lfb_pointer, buffer, bga_cur_width * bga_cur_height * 4);
}
