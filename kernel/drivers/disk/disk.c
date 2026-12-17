#include <drivers/disk.h>
#include <drivers/ata.h>
#include <drivers/ahci.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <fs/migfs.h>
#include <libc/string.h>
#include <libc/stdlib.h>

static disk_device_t g_disks[DISK_MAX_DEVICES];
static int g_disk_count = 0;
static int g_boot_disk_id = -1;

static void probe_disk_signatures(disk_device_t* d) {
    uint8_t sec[512];
    if (disk_read(d->id, 0, 1, sec) == 0) {
        if (sec[510] == 0x55 && sec[511] == 0xAA) {
            // Verifica se ha superbloco MIGFS no LBA 1025
            migfs_superblock_t sb;
            if (disk_read(d->id, MIGFS_SUPER_LBA, 1, &sb) == 0 && sb.magic == MIGFS_MAGIC) {
                d->has_migfs = 1;
                if (g_boot_disk_id < 0) {
                    d->is_boot_media = 1;
                    g_boot_disk_id = d->id;
                }
            }
        }
    }
}

void disk_init(void) {
    g_disk_count = 0;
    g_boot_disk_id = -1;
    memset(g_disks, 0, sizeof(g_disks));

    static const char* ata_labels[4] = {
        "IDE Pri-Master", "IDE Pri-Slave", "IDE Sec-Master", "IDE Sec-Slave"
    };

    // 1. Registra todos os discos ATA/IDE detectados
    for (int i = 0; i < ATA_MAX_DRIVES && g_disk_count < DISK_MAX_DEVICES; i++) {
        const ata_drive_info_t* a = ata_get_drive_info(i);
        if (!a || !a->present) continue;

        disk_device_t* d = &g_disks[g_disk_count];
        d->id = g_disk_count;
        d->bus = DISK_BUS_ATA_IDE;
        d->bus_index = i;
        strncpy(d->bus_label, ata_labels[i], sizeof(d->bus_label) - 1);
        strncpy(d->model, a->model, sizeof(d->model) - 1);
        d->total_sectors = a->total_sectors;
        d->size_mb = a->total_sectors / 2048;
        g_disk_count++;
        probe_disk_signatures(d);
    }

    // 2. Registra todos os discos SATA AHCI com DMA pronto
    int ahci_cnt = ahci_get_drive_count();
    for (int i = 0; i < ahci_cnt && g_disk_count < DISK_MAX_DEVICES; i++) {
        const ahci_port_info_t* p = ahci_get_drive_info(i);
        if (!p || !p->present || p->type != AHCI_DEV_SATA || !p->dma_ready) continue;

        disk_device_t* d = &g_disks[g_disk_count];
        d->id = g_disk_count;
        d->bus = DISK_BUS_SATA_AHCI;
        d->bus_index = i;
        char num[8];
        strcpy(d->bus_label, "SATA AHCI P");
        itoa(p->port_num, num, 10);
        strcat(d->bus_label, num);
        strncpy(d->model, p->model, sizeof(d->model) - 1);
        d->total_sectors = p->total_sectors;
        d->size_mb = p->total_sectors / 2048;
        g_disk_count++;
        probe_disk_signatures(d);
    }

    if (g_boot_disk_id < 0 && g_disk_count > 0) {
        g_boot_disk_id = 0;
        g_disks[0].is_boot_media = 1;
    }

    klog_hex("DISK", "Unidades fisicas unificadas detectadas=", (uint32_t)g_disk_count);
}

int disk_get_count(void) { return g_disk_count; }
int disk_get_boot_id(void) { return g_boot_disk_id; }

const disk_device_t* disk_get(int id) {
    if (id < 0 || id >= g_disk_count) return NULL;
    return &g_disks[id];
}

int disk_read(int disk_id, uint32_t lba, uint32_t count, void* buffer) {
    const disk_device_t* d = disk_get(disk_id);
    if (!d || !buffer || count == 0) return -1;
    if (d->bus == DISK_BUS_ATA_IDE) {
        return ata_drive_read_sectors(d->bus_index, lba, count, buffer);
    } else if (d->bus == DISK_BUS_SATA_AHCI) {
        return ahci_read_sectors(d->bus_index, lba, count, buffer);
    }
    return -2;
}

int disk_write(int disk_id, uint32_t lba, uint32_t count, const void* buffer) {
    const disk_device_t* d = disk_get(disk_id);
    if (!d || !buffer || count == 0) return -1;
    if (d->bus == DISK_BUS_ATA_IDE) {
        return ata_drive_write_sectors(d->bus_index, lba, count, buffer);
    } else if (d->bus == DISK_BUS_SATA_AHCI) {
        return ahci_write_sectors(d->bus_index, lba, count, buffer);
    }
    return -2;
}

int disk_flush(int disk_id) {
    const disk_device_t* d = disk_get(disk_id);
    if (!d) return -1;
    if (d->bus == DISK_BUS_ATA_IDE) {
        return ata_drive_flush(d->bus_index);
    }
    return 0;
}

void disk_print_all(void) {
    char buf[32];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("==================== DISCOS FISICOS DETECTADOS (LSBLK) ====================\n");
    vga_puts(" ID  BARRAMENTO       MODELO                     TAMANHO     STATUS\n");
    vga_puts("---------------------------------------------------------------------------\n");

    if (g_disk_count == 0) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(" Nenhum disco fisico IDE ou SATA AHCI detectado.\n");
    }

    for (int i = 0; i < g_disk_count; i++) {
        const disk_device_t* d = &g_disks[i];
        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        vga_puts(" ");
        itoa(d->id, buf, 10); vga_puts(buf);
        vga_puts("   ");

        vga_set_color(d->bus == DISK_BUS_SATA_AHCI ? VGA_COLOR_LIGHT_GREEN : VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(d->bus_label);
        for (int s = (int)strlen(d->bus_label); s < 17; s++) vga_putc(' ');

        vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
        int mlen = (int)strlen(d->model);
        for (int k = 0; k < 26 && k < mlen; k++) vga_putc(d->model[k]);
        for (int s = (mlen < 26 ? mlen : 26); s < 27; s++) vga_putc(' ');

        if (d->size_mb >= 1024) {
            itoa((int)(d->size_mb / 1024), buf, 10); vga_puts(buf); vga_puts(" GB");
            for (int s = (int)strlen(buf) + 3; s < 12; s++) vga_putc(' ');
        } else {
            itoa((int)d->size_mb, buf, 10); vga_puts(buf); vga_puts(" MB");
            for (int s = (int)strlen(buf) + 3; s < 12; s++) vga_putc(' ');
        }

        if (d->is_boot_media) {
            vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
            vga_puts("[BOOT / MIGFS]");
        } else if (d->has_migfs) {
            vga_set_color(VGA_COLOR_LIGHT_GREEN, VGA_COLOR_BLACK);
            vga_puts("[MIGFS]");
        } else {
            vga_set_color(VGA_COLOR_LIGHT_GREY, VGA_COLOR_BLACK);
            vga_puts("[LIVRE / RAW]");
        }
        vga_putc('\n');
    }

    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("===========================================================================\n");
}
