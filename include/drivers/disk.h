#ifndef DRIVERS_DISK_H
#define DRIVERS_DISK_H

#include <libc/stdint.h>

#define DISK_MAX_DEVICES 16

typedef enum {
    DISK_BUS_NONE = 0,
    DISK_BUS_ATA_IDE,
    DISK_BUS_SATA_AHCI
} disk_bus_t;

typedef struct {
    int        id;
    disk_bus_t bus;
    int        bus_index;      // ATA drive_idx (0..3) ou AHCI drive_idx
    char       bus_label[24];  // ex: "IDE Pri-Master", "SATA Port 0"
    char       model[44];
    uint32_t   total_sectors;
    uint32_t   size_mb;
    int        is_boot_media;
    int        has_migfs;
} disk_device_t;

void                 disk_init(void);
int                  disk_get_count(void);
const disk_device_t* disk_get(int id);
int                  disk_get_boot_id(void);

int  disk_read(int disk_id, uint32_t lba, uint32_t count, void* buffer);
int  disk_write(int disk_id, uint32_t lba, uint32_t count, const void* buffer);
int  disk_flush(int disk_id);
void disk_print_all(void);

#endif // DRIVERS_DISK_H
