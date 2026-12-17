#ifndef DRIVERS_ATA_H
#define DRIVERS_ATA_H

#include <libc/stdint.h>

#define ATA_PRIMARY_DATA      0x1F0
#define ATA_PRIMARY_ERR       0x1F1
#define ATA_PRIMARY_SEC_CNT   0x1F2
#define ATA_PRIMARY_LBA_LO    0x1F3
#define ATA_PRIMARY_LBA_MID   0x1F4
#define ATA_PRIMARY_LBA_HI    0x1F5
#define ATA_PRIMARY_DRIVE     0x1F6
#define ATA_PRIMARY_STATUS    0x1F7
#define ATA_PRIMARY_CMD       0x1F7
#define ATA_PRIMARY_CTRL      0x3F6

#define ATA_SECONDARY_DATA    0x170
#define ATA_SECONDARY_CTRL    0x376

#define ATA_STATUS_ERR        0x01
#define ATA_STATUS_DRQ        0x08
#define ATA_STATUS_RDY        0x40
#define ATA_STATUS_BSY        0x80

#define ATA_CMD_READ_PIO      0x20
#define ATA_CMD_WRITE_PIO     0x30
#define ATA_CMD_CACHE_FLUSH   0xE7
#define ATA_CMD_IDENTIFY      0xEC

#define ATA_MAX_DRIVES        4

typedef struct {
    int      present;
    int      channel;        // 0 = Primary (0x1F0), 1 = Secondary (0x170)
    int      is_slave;       // 0 = Master, 1 = Slave
    uint16_t io_base;
    uint16_t ctrl_base;
    uint32_t total_sectors;  // LBA28 sector count
    char     model[44];
} ata_drive_info_t;

int  ata_init(void);
int  ata_is_available(void);
int  ata_get_drive_count(void);
const ata_drive_info_t* ata_get_drive_info(int drive_idx);

// API multi-drive (drive_idx: 0..3)
int  ata_drive_read_sectors(int drive_idx, uint32_t lba, uint32_t count, void* buffer);
int  ata_drive_write_sectors(int drive_idx, uint32_t lba, uint32_t count, const void* buffer);
int  ata_drive_flush(int drive_idx);

// API legada (aponta para o primeiro drive ATA disponivel / boot drive)
int  ata_read_sectors(uint32_t lba, uint32_t count, void* buffer);
int  ata_write_sectors(uint32_t lba, uint32_t count, const void* buffer);
int  ata_flush(void);

#endif // DRIVERS_ATA_H
