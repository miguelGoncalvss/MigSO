#ifndef DRIVERS_AHCI_H
#define DRIVERS_AHCI_H

#include <libc/stdint.h>

#define AHCI_MAX_PORTS 32

typedef enum {
    AHCI_DEV_NONE = 0,
    AHCI_DEV_SATA,
    AHCI_DEV_SATAPI,
    AHCI_DEV_SEMB,
    AHCI_DEV_PM
} ahci_dev_type_t;

typedef struct {
    int             present;
    uint8_t         port_num;
    ahci_dev_type_t type;
    uint8_t         speed_gen; // 1 = 1.5Gbps, 2 = 3.0Gbps, 3 = 6.0Gbps
    uint32_t        signature;
    uint32_t        total_sectors;
    char            model[44];
    int             dma_ready;
} ahci_port_info_t;

void ahci_init(void);
int  ahci_is_available(void);
int  ahci_get_drive_count(void);
const ahci_port_info_t* ahci_get_drive_info(int drive_idx);

// Leitura e Escrita SATA DMA reais (para HDs/SSDs SATA em notebooks 2008-2015)
int  ahci_read_sectors(int drive_idx, uint32_t lba, uint32_t count, void* buffer);
int  ahci_write_sectors(int drive_idx, uint32_t lba, uint32_t count, const void* buffer);
void ahci_print_info(void);

#endif // DRIVERS_AHCI_H
