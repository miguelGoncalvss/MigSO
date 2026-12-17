#ifndef KERNEL_BOOT_INFO_H
#define KERNEL_BOOT_INFO_H

#include <libc/stdint.h>

#define MIG_BOOT_INFO_ADDR  0x00005000
#define MIG_BOOT_MAGIC      0x4D494732  // "MIG2"
#define MIG_MAX_E820_ENTRIES 48

#define E820_TYPE_USABLE        1
#define E820_TYPE_RESERVED      2
#define E820_TYPE_ACPI_RECLAIM  3
#define E820_TYPE_ACPI_NVS      4
#define E820_TYPE_BAD_MEMORY    5

typedef struct {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t acpi_ext;
} __attribute__((packed)) e820_entry_t;

typedef struct {
    uint32_t magic;             // 0x4D494732 ("MIG2")
    uint32_t boot_drive;        // Drive BIOS (DL)
    uint32_t kernel_sectors;    // Setores do kernel carregados

    // Informacoes de Video (VESA VBE 2.0/3.0 LFB)
    uint32_t fb_available;      // 1 se VBE LFB foi configurado com sucesso
    uint32_t fb_addr;           // Endereco fisico do Linear Framebuffer
    uint32_t fb_width;          // Largura em pixels (ex: 1024, 800, 640)
    uint32_t fb_height;         // Altura em pixels (ex: 768, 600, 480)
    uint32_t fb_pitch;          // Bytes por linha (scanline stride)
    uint32_t fb_bpp;            // Bits por pixel (32)
    uint32_t fb_mode;           // Numero do modo VBE selecionado

    // Mapa de Memoria Fisica (BIOS INT 15h, EAX=E820h)
    uint32_t e820_count;
    e820_entry_t e820_entries[MIG_MAX_E820_ENTRIES];

    // Resolucao Nativa do Monitor via EDID (VBE DDC INT 10h AX=4F15h)
    uint32_t edid_valid;        // 1 se EDID valido foi detectado no boot
    uint32_t edid_width;        // Largura nativa preferida do monitor (ex: 1920)
    uint32_t edid_height;       // Altura nativa preferida do monitor (ex: 1080)
} __attribute__((packed)) mig_boot_info_t;

#endif // KERNEL_BOOT_INFO_H
