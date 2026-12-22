#include <drivers/ata.h>
#include <drivers/serial.h>
#include <arch/i386/io.h>
#include <libc/string.h>

static ata_drive_info_t ata_drives[ATA_MAX_DRIVES];
static int ata_drive_total = 0;
static int ata_primary_idx = -1;

// Consultas ao status antes de desistir: alguns segundos, pois um disco lento nao e um disco com defeito
#define ATA_TIMEOUT 5000000

static inline void ata_delay_400ns(uint16_t ctrl_port) {
    inb(ctrl_port);
    inb(ctrl_port);
    inb(ctrl_port);
    inb(ctrl_port);
}

static int ata_wait_ready_port(uint16_t io_base) {
    int timeout = ATA_TIMEOUT;
    while (timeout--) {
        unsigned char status = inb(io_base + 7);
        if (!(status & ATA_STATUS_BSY)) return 0;
    }
    return -1;
}

static int ata_wait_drq_port(uint16_t io_base) {
    int timeout = ATA_TIMEOUT;
    while (timeout--) {
        unsigned char status = inb(io_base + 7);
        if (status & ATA_STATUS_ERR) return -1;
        if (!(status & ATA_STATUS_BSY) && (status & ATA_STATUS_DRQ)) return 0;
    }
    return -1;
}

static int ata_identify_drive(int idx, uint16_t io_base, uint16_t ctrl_base, int channel, int is_slave) {
    ata_drive_info_t* d = &ata_drives[idx];
    memset(d, 0, sizeof(ata_drive_info_t));
    d->channel   = channel;
    d->is_slave  = is_slave;
    d->io_base   = io_base;
    d->ctrl_base = ctrl_base;

    // Floating bus check
    if (inb(io_base + 7) == 0xFF) return 0;

    outb(io_base + 6, (unsigned char)(is_slave ? 0xB0 : 0xA0));
    ata_delay_400ns(ctrl_base);

    outb(io_base + 2, 0);
    outb(io_base + 3, 0);
    outb(io_base + 4, 0);
    outb(io_base + 5, 0);
    outb(io_base + 7, ATA_CMD_IDENTIFY);
    ata_delay_400ns(ctrl_base);

    unsigned char status = inb(io_base + 7);
    if (status == 0x00 || status == 0xFF) return 0;

    int timeout = 100000;
    while ((status & ATA_STATUS_BSY) && --timeout > 0) {
        status = inb(io_base + 7);
    }
    if (timeout <= 0) return 0;

    // Rejeita dispositivos ATAPI (CD-ROM) checando LBA_MID / LBA_HI
    unsigned char mid = inb(io_base + 4);
    unsigned char hi  = inb(io_base + 5);
    if (mid != 0 || hi != 0) return 0;

    timeout = 100000;
    while (!(status & (ATA_STATUS_DRQ | ATA_STATUS_ERR)) && --timeout > 0) {
        status = inb(io_base + 7);
    }
    if (timeout <= 0 || (status & ATA_STATUS_ERR)) return 0;

    uint16_t id_buf[256];
    uint16_t* ptr = id_buf;
    uint32_t words = 256;
    __asm__ volatile ("cld; rep insw" : "+D"(ptr), "+c"(words) : "d"(io_base) : "memory");

    // Extrai nome do modelo (palavras 27..46, big-endian por palavra)
    int pos = 0;
    for (int w = 27; w <= 46; w++) {
        char c1 = (char)((id_buf[w] >> 8) & 0xFF);
        char c2 = (char)(id_buf[w] & 0xFF);
        d->model[pos++] = (c1 >= 32 && c1 <= 126) ? c1 : ' ';
        d->model[pos++] = (c2 >= 32 && c2 <= 126) ? c2 : ' ';
    }
    d->model[pos] = '\0';
    while (pos > 0 && d->model[pos - 1] == ' ') {
        d->model[--pos] = '\0';
    }
    if (d->model[0] == '\0') {
        strcpy(d->model, "ATA IDE Disk");
    }

    // Total de setores LBA28 (palavras 60 e 61)
    uint32_t lba28 = ((uint32_t)id_buf[61] << 16) | (uint32_t)id_buf[60];
    d->total_sectors = lba28;
    d->present = 1;
    return 1;
}

int ata_init(void) {
    ata_drive_total = 0;
    ata_primary_idx = -1;
    memset(ata_drives, 0, sizeof(ata_drives));

    const uint16_t bases[4] = { ATA_PRIMARY_DATA, ATA_PRIMARY_DATA, ATA_SECONDARY_DATA, ATA_SECONDARY_DATA };
    const uint16_t ctrls[4] = { ATA_PRIMARY_CTRL, ATA_PRIMARY_CTRL, ATA_SECONDARY_CTRL, ATA_SECONDARY_CTRL };
    const int chans[4]      = { 0, 0, 1, 1 };
    const int slaves[4]     = { 0, 1, 0, 1 };

    for (int i = 0; i < ATA_MAX_DRIVES; i++) {
        if (ata_identify_drive(i, bases[i], ctrls[i], chans[i], slaves[i])) {
            ata_drive_total++;
            if (ata_primary_idx < 0) ata_primary_idx = i;
            klog("ATA", ata_drives[i].model);
        }
    }

    return (ata_drive_total > 0) ? 0 : -1;
}

int ata_is_available(void) {
    return (ata_primary_idx >= 0) ? 1 : 0;
}

int ata_get_drive_count(void) {
    return ata_drive_total;
}

const ata_drive_info_t* ata_get_drive_info(int drive_idx) {
    if (drive_idx < 0 || drive_idx >= ATA_MAX_DRIVES) return NULL;
    if (!ata_drives[drive_idx].present) return NULL;
    return &ata_drives[drive_idx];
}

int ata_drive_read_sectors(int drive_idx, uint32_t lba, uint32_t count, void* buffer) {
    if (drive_idx < 0 || drive_idx >= ATA_MAX_DRIVES || !ata_drives[drive_idx].present) return -1;
    if (!buffer || count == 0) return -1;

    const ata_drive_info_t* d = &ata_drives[drive_idx];
    uint16_t io = d->io_base;
    uint16_t ctrl = d->ctrl_base;
    unsigned char drv_sel = d->is_slave ? 0xF0 : 0xE0;

    uint16_t* ptr = (uint16_t*)buffer;
    uint32_t remaining = count;
    uint32_t cur_lba = lba;

    while (remaining > 0) {
        uint32_t batch = (remaining > 128) ? 128 : remaining;

        if (ata_wait_ready_port(io) != 0) return -2;

        outb(io + 6, (unsigned char)(drv_sel | ((cur_lba >> 24) & 0x0F)));
        ata_delay_400ns(ctrl);

        if (ata_wait_ready_port(io) != 0) return -2;

        outb(io + 1, 0x00);
        outb(io + 2, (unsigned char)batch);
        outb(io + 3, (unsigned char)(cur_lba & 0xFF));
        outb(io + 4, (unsigned char)((cur_lba >> 8) & 0xFF));
        outb(io + 5, (unsigned char)((cur_lba >> 16) & 0xFF));
        outb(io + 7, ATA_CMD_READ_PIO);

        for (uint32_t s = 0; s < batch; s++) {
            if (ata_wait_drq_port(io) != 0) return -3;
            uint32_t words = 256;
            __asm__ volatile ("cld; rep insw" : "+D"(ptr), "+c"(words) : "d"(io) : "memory");
        }

        cur_lba += batch;
        remaining -= batch;
    }

    return 0;
}

int ata_drive_write_sectors(int drive_idx, uint32_t lba, uint32_t count, const void* buffer) {
    if (drive_idx < 0 || drive_idx >= ATA_MAX_DRIVES || !ata_drives[drive_idx].present) return -1;
    if (!buffer || count == 0) return -1;

    const ata_drive_info_t* d = &ata_drives[drive_idx];
    uint16_t io = d->io_base;
    uint16_t ctrl = d->ctrl_base;
    unsigned char drv_sel = d->is_slave ? 0xF0 : 0xE0;

    const uint16_t* ptr = (const uint16_t*)buffer;
    uint32_t remaining = count;
    uint32_t cur_lba = lba;

    while (remaining > 0) {
        uint32_t batch = (remaining > 128) ? 128 : remaining;

        if (ata_wait_ready_port(io) != 0) return -2;

        outb(io + 6, (unsigned char)(drv_sel | ((cur_lba >> 24) & 0x0F)));
        ata_delay_400ns(ctrl);

        if (ata_wait_ready_port(io) != 0) return -2;

        outb(io + 1, 0x00);
        outb(io + 2, (unsigned char)batch);
        outb(io + 3, (unsigned char)(cur_lba & 0xFF));
        outb(io + 4, (unsigned char)((cur_lba >> 8) & 0xFF));
        outb(io + 5, (unsigned char)((cur_lba >> 16) & 0xFF));
        outb(io + 7, ATA_CMD_WRITE_PIO);

        for (uint32_t s = 0; s < batch; s++) {
            if (ata_wait_drq_port(io) != 0) return -3;
            uint32_t words = 256;
            __asm__ volatile ("cld; rep outsw" : "+S"(ptr), "+c"(words) : "d"(io) : "memory");
            ata_delay_400ns(ctrl);
        }

        // O erro do ultimo setor so aparece no status depois que o disco termina de gravar
        if (ata_wait_ready_port(io) != 0 || (inb(io + 7) & ATA_STATUS_ERR)) return -3;

        cur_lba += batch;
        remaining -= batch;
    }

    return 0;
}

int ata_drive_flush(int drive_idx) {
    if (drive_idx < 0 || drive_idx >= ATA_MAX_DRIVES || !ata_drives[drive_idx].present) return -1;
    const ata_drive_info_t* d = &ata_drives[drive_idx];
    uint16_t io = d->io_base;

    outb(io + 6, (unsigned char)(d->is_slave ? 0xF0 : 0xE0));
    ata_delay_400ns(d->ctrl_base);
    if (ata_wait_ready_port(io) != 0) return -2;
    outb(io + 7, ATA_CMD_CACHE_FLUSH);
    if (ata_wait_ready_port(io) != 0) return -2;
    return 0;
}

int ata_read_sectors(uint32_t lba, uint32_t count, void* buffer) {
    return ata_drive_read_sectors(ata_primary_idx, lba, count, buffer);
}

int ata_write_sectors(uint32_t lba, uint32_t count, const void* buffer) {
    return ata_drive_write_sectors(ata_primary_idx, lba, count, buffer);
}

int ata_flush(void) {
    return ata_drive_flush(ata_primary_idx);
}
