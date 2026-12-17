#include <drivers/ahci.h>
#include <drivers/pci.h>
#include <drivers/vga.h>
#include <drivers/serial.h>
#include <kernel/vmm.h>
#include <kernel/pmm.h>
#include <libc/string.h>
#include <libc/stdlib.h>

#define HBA_PxCMD_ST    0x0001
#define HBA_PxCMD_FRE   0x0010
#define HBA_PxCMD_FR    0x4000
#define HBA_PxCMD_CR    0x8000
#define HBA_PxIS_TFES   (1U << 30)

#define FIS_TYPE_REG_H2D 0x27

typedef volatile struct {
    uint32_t clb, clbu;
    uint32_t fb, fbu;
    uint32_t is, ie;
    uint32_t cmd, rsv0;
    uint32_t tfd, sig;
    uint32_t ssts, sctl, serr, sact, ci, sntf, fbs;
    uint32_t rsv1[11];
    uint32_t vendor[4];
} __attribute__((packed)) hba_port_t;

typedef volatile struct {
    uint32_t cap, ghc, is, pi, vs;
    uint32_t ccc_ctl, ccc_pts, em_loc, em_ctl, cap2, bohc;
    uint8_t  rsv[0xA0 - 0x2C];
    uint8_t  vendor[0x100 - 0xA0];
    hba_port_t ports[32];
} __attribute__((packed)) hba_mem_t;

typedef struct {
    uint8_t  cfl:5;
    uint8_t  a:1;
    uint8_t  w:1;
    uint8_t  p:1;
    uint8_t  r:1;
    uint8_t  b:1;
    uint8_t  c:1;
    uint8_t  rsv0:1;
    uint8_t  pmp:4;
    uint16_t prdtl;
    volatile uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t rsv1[4];
} __attribute__((packed)) hba_cmd_header_t;

typedef struct {
    uint32_t dba;
    uint32_t dbau;
    uint32_t rsv0;
    uint32_t dbc:22;
    uint32_t rsv1:9;
    uint32_t i:1;
} __attribute__((packed)) hba_prdt_entry_t;

typedef struct {
    uint8_t  cfis[64];
    uint8_t  acmd[16];
    uint8_t  rsv[48];
    hba_prdt_entry_t prdt_entry[1];
} __attribute__((packed)) hba_cmd_tbl_t;

typedef struct {
    uint8_t  fis_type;
    uint8_t  pmport:4;
    uint8_t  rsv0:3;
    uint8_t  c:1;
    uint8_t  command;
    uint8_t  featurel;
    uint8_t  lba0, lba1, lba2;
    uint8_t  device;
    uint8_t  lba3, lba4, lba5;
    uint8_t  featureh;
    uint8_t  countl, counth;
    uint8_t  icc;
    uint8_t  control;
    uint8_t  rsv1[4];
} __attribute__((packed)) fis_reg_h2d_t;

typedef struct {
    hba_cmd_header_t* cmd_list;
    void*             fis_base;
    hba_cmd_tbl_t*    cmd_tbl;
    uint8_t*          dma_buf; // 4 KB bounce buffer alinhado fisicamente (8 setores por transferencia)
} ahci_port_ctx_t;

static int ahci_detected = 0;
static hba_mem_t* ahci_hba = NULL;
static uint32_t ahci_abar_phys = 0;
static uint32_t ahci_version = 0;
static uint16_t ahci_vendor_id = 0;
static ahci_port_info_t ahci_drives[AHCI_MAX_PORTS];
static ahci_port_ctx_t  ahci_ctx[AHCI_MAX_PORTS];
static int ahci_drive_count = 0;

static void ahci_stop_cmd(hba_port_t* port) {
    port->cmd &= ~HBA_PxCMD_ST;
    port->cmd &= ~HBA_PxCMD_FRE;
    int timeout = 500000;
    while (((port->cmd & HBA_PxCMD_FR) || (port->cmd & HBA_PxCMD_CR)) && --timeout > 0) {
        __asm__ volatile ("pause");
    }
}

static void ahci_start_cmd(hba_port_t* port) {
    int timeout = 500000;
    while ((port->cmd & HBA_PxCMD_CR) && --timeout > 0) {
        __asm__ volatile ("pause");
    }
    port->cmd |= HBA_PxCMD_FRE;
    port->cmd |= HBA_PxCMD_ST;
}

static int ahci_issue_cmd(int drive_idx, uint8_t ata_cmd, uint32_t lba, uint16_t sec_count, int is_write, uint32_t byte_len) {
    if (!ahci_hba || drive_idx < 0 || drive_idx >= ahci_drive_count) return -1;
    if (!ahci_drives[drive_idx].dma_ready) return -1;

    hba_port_t* port = &ahci_hba->ports[ahci_drives[drive_idx].port_num];
    ahci_port_ctx_t* ctx = &ahci_ctx[drive_idx];

    port->is = 0xFFFFFFFF; // Limpa status de interrupcoes

    // Aguarda porta livre
    int spin = 500000;
    while ((port->tfd & (0x80 | 0x08)) && --spin > 0) {
        __asm__ volatile ("pause");
    }
    if (spin <= 0) return -2;

    hba_cmd_header_t* hdr = &ctx->cmd_list[0];
    hdr->cfl   = sizeof(fis_reg_h2d_t) / sizeof(uint32_t);
    hdr->w     = is_write ? 1 : 0;
    hdr->prdtl = 1;
    hdr->prdbc = 0;

    hba_cmd_tbl_t* tbl = ctx->cmd_tbl;
    memset(tbl, 0, sizeof(hba_cmd_tbl_t));

    tbl->prdt_entry[0].dba  = (uint32_t)ctx->dma_buf;
    tbl->prdt_entry[0].dbau = 0;
    tbl->prdt_entry[0].dbc  = byte_len - 1;
    tbl->prdt_entry[0].i    = 1;

    fis_reg_h2d_t* fis = (fis_reg_h2d_t*)(&tbl->cfis);
    fis->fis_type = FIS_TYPE_REG_H2D;
    fis->c        = 1;
    fis->command  = ata_cmd;
    fis->lba0     = (uint8_t)(lba & 0xFF);
    fis->lba1     = (uint8_t)((lba >> 8) & 0xFF);
    fis->lba2     = (uint8_t)((lba >> 16) & 0xFF);
    fis->device   = (ata_cmd == 0xEC) ? 0x00 : (1 << 6); // LBA mode
    fis->lba3     = (uint8_t)((lba >> 24) & 0xFF);
    fis->lba4     = 0;
    fis->lba5     = 0;
    fis->countl   = (uint8_t)(sec_count & 0xFF);
    fis->counth   = (uint8_t)((sec_count >> 8) & 0xFF);

    port->ci = 1U; // Dispara slot 0

    int timeout = 1000000;
    while ((port->ci & 1U) && --timeout > 0) {
        if (port->is & HBA_PxIS_TFES) return -3;
        __asm__ volatile ("pause");
    }
    if (timeout <= 0 || (port->is & HBA_PxIS_TFES)) return -4;

    return 0;
}

static int ahci_setup_port_dma(int drive_idx) {
    hba_port_t* port = &ahci_hba->ports[ahci_drives[drive_idx].port_num];
    ahci_port_ctx_t* ctx = &ahci_ctx[drive_idx];

    // Aloca 2 frames fisicos de 4 KB: Frame 0 = CLB + FIS + CMDTBL, Frame 1 = 4 KB DMA bounce buffer
    uint8_t* meta = (uint8_t*)pmm_alloc_block();
    uint8_t* dbuf = (uint8_t*)pmm_alloc_block();
    if (!meta || !dbuf) {
        if (meta) pmm_free_block(meta);
        if (dbuf) pmm_free_block(dbuf);
        return 0;
    }
    memset(meta, 0, 4096);
    memset(dbuf, 0, 4096);

    ctx->cmd_list = (hba_cmd_header_t*)(meta + 0);       // 1 KB alinhado em 1 KB
    ctx->fis_base = (void*)(meta + 1024);                // 256 B alinhado em 256 B
    ctx->cmd_tbl  = (hba_cmd_tbl_t*)(meta + 2048);       // alinhado em 128 B
    ctx->dma_buf  = dbuf;

    ahci_stop_cmd(port);
    port->clb  = (uint32_t)ctx->cmd_list;
    port->clbu = 0;
    port->fb   = (uint32_t)ctx->fis_base;
    port->fbu  = 0;

    ctx->cmd_list[0].ctba  = (uint32_t)ctx->cmd_tbl;
    ctx->cmd_list[0].ctbau = 0;

    port->serr = 0xFFFFFFFF;
    port->is   = 0xFFFFFFFF;
    ahci_start_cmd(port);

    ahci_drives[drive_idx].dma_ready = 1;

    // Executa ATA IDENTIFY (0xEC) via AHCI para obter modelo e tamanho real do HD/SSD SATA!
    if (ahci_issue_cmd(drive_idx, 0xEC, 0, 1, 0, 512) == 0) {
        const uint16_t* id = (const uint16_t*)ctx->dma_buf;
        int pos = 0;
        for (int w = 27; w <= 46; w++) {
            char c1 = (char)((id[w] >> 8) & 0xFF);
            char c2 = (char)(id[w] & 0xFF);
            ahci_drives[drive_idx].model[pos++] = (c1 >= 32 && c1 <= 126) ? c1 : ' ';
            ahci_drives[drive_idx].model[pos++] = (c2 >= 32 && c2 <= 126) ? c2 : ' ';
        }
        ahci_drives[drive_idx].model[pos] = '\0';
        while (pos > 0 && ahci_drives[drive_idx].model[pos - 1] == ' ') {
            ahci_drives[drive_idx].model[--pos] = '\0';
        }
        uint32_t lba28 = ((uint32_t)id[61] << 16) | (uint32_t)id[60];
        ahci_drives[drive_idx].total_sectors = lba28;
    }
    if (ahci_drives[drive_idx].model[0] == '\0') {
        strcpy(ahci_drives[drive_idx].model, "SATA AHCI Disk");
    }

    return 1;
}

static ahci_dev_type_t classify_port(hba_port_t* port, uint8_t* out_speed) {
    uint32_t ssts = port->ssts;
    uint8_t det = (uint8_t)(ssts & 0x0F);
    uint8_t ipm = (uint8_t)((ssts >> 8) & 0x0F);
    if (out_speed) *out_speed = (uint8_t)((ssts >> 4) & 0x0F);

    if (det != 3 || ipm != 1) return AHCI_DEV_NONE;

    switch (port->sig) {
        case 0xEB140101: return AHCI_DEV_SATAPI;
        case 0xC33C0101: return AHCI_DEV_SEMB;
        case 0x96690101: return AHCI_DEV_PM;
        default:         return AHCI_DEV_SATA;
    }
}

void ahci_init(void) {
    ahci_detected = 0;
    ahci_hba = NULL;
    ahci_drive_count = 0;
    memset(ahci_drives, 0, sizeof(ahci_drives));
    memset(ahci_ctx, 0, sizeof(ahci_ctx));

    const pci_device_t* dev = pci_find_by_class(PCI_CLASS_STORAGE, 0x06, 0x01);
    if (!dev) {
        klog("AHCI", "Nenhuma controladora SATA AHCI detectada (usando ATA/IDE)");
        return;
    }

    uint32_t abar = dev->bar[5] & 0xFFFFFFF0;
    if (abar == 0) return;

    pci_enable_bus_master(dev);
    hba_mem_t* hba = (hba_mem_t*)vmm_ioremap(abar, 0x2000, VMM_PAGE_CACHE_DISABLE);
    if (!hba) return;

    // Garante AHCI Enable (GHC.AE bit 31)
    hba->ghc |= (1U << 31);

    ahci_detected = 1;
    ahci_hba = hba;
    ahci_abar_phys = abar;
    ahci_vendor_id = dev->vendor_id;
    ahci_version = hba->vs;

    uint32_t pi = hba->pi;
    for (uint8_t i = 0; i < 32; i++) {
        if (pi & (1U << i)) {
            uint8_t spd = 0;
            ahci_dev_type_t dtype = classify_port(&hba->ports[i], &spd);
            if (dtype != AHCI_DEV_NONE && ahci_drive_count < AHCI_MAX_PORTS) {
                int idx = ahci_drive_count++;
                ahci_port_info_t* p = &ahci_drives[idx];
                p->present = 1;
                p->port_num = i;
                p->type = dtype;
                p->speed_gen = spd;
                p->signature = hba->ports[i].sig;
                if (dtype == AHCI_DEV_SATA) {
                    ahci_setup_port_dma(idx);
                } else {
                    strcpy(p->model, "SATAPI Optical Drive");
                }
            }
        }
    }

    klog_hex("AHCI", "Controladora SATA AHCI inicializada, drives=", (uint32_t)ahci_drive_count);
}

int ahci_is_available(void) { return ahci_detected; }
int ahci_get_drive_count(void) { return ahci_drive_count; }

const ahci_port_info_t* ahci_get_drive_info(int drive_idx) {
    if (drive_idx < 0 || drive_idx >= ahci_drive_count) return NULL;
    return &ahci_drives[drive_idx];
}

int ahci_read_sectors(int drive_idx, uint32_t lba, uint32_t count, void* buffer) {
    if (!buffer || count == 0 || drive_idx < 0 || drive_idx >= ahci_drive_count) return -1;
    if (!ahci_drives[drive_idx].dma_ready) return -1;

    uint8_t* out = (uint8_t*)buffer;
    uint32_t rem = count;
    uint32_t cur = lba;

    while (rem > 0) {
        uint32_t chunk = (rem > 8) ? 8 : rem; // 8 setores = 4 KB DMA buffer
        int res = ahci_issue_cmd(drive_idx, 0x25, cur, (uint16_t)chunk, 0, chunk * 512);
        if (res != 0) return res;
        memcpy(out, ahci_ctx[drive_idx].dma_buf, chunk * 512);
        out += chunk * 512;
        cur += chunk;
        rem -= chunk;
    }
    return 0;
}

int ahci_write_sectors(int drive_idx, uint32_t lba, uint32_t count, const void* buffer) {
    if (!buffer || count == 0 || drive_idx < 0 || drive_idx >= ahci_drive_count) return -1;
    if (!ahci_drives[drive_idx].dma_ready) return -1;

    const uint8_t* in = (const uint8_t*)buffer;
    uint32_t rem = count;
    uint32_t cur = lba;

    while (rem > 0) {
        uint32_t chunk = (rem > 8) ? 8 : rem;
        memcpy(ahci_ctx[drive_idx].dma_buf, in, chunk * 512);
        int res = ahci_issue_cmd(drive_idx, 0x35, cur, (uint16_t)chunk, 1, chunk * 512);
        if (res != 0) return res;
        in += chunk * 512;
        cur += chunk;
        rem -= chunk;
    }
    return 0;
}

void ahci_print_info(void) {
    char buf[32];
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("================== CONTROLADORA SATA AHCI ==================\n");
    if (!ahci_detected) {
        vga_set_color(VGA_COLOR_YELLOW, VGA_COLOR_BLACK);
        vga_puts(" Controladora SATA AHCI nao detectada neste sistema (ATA/IDE ativo).\n");
        vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
        vga_puts("============================================================\n");
        return;
    }

    vga_set_color(VGA_COLOR_WHITE, VGA_COLOR_BLACK);
    vga_puts(" Fabricante: "); vga_puts(pci_vendor_name(ahci_vendor_id));
    vga_puts(" | ABAR: 0x"); itoa((int)ahci_abar_phys, buf, 16); vga_puts(buf);
    vga_puts(" | AHCI v");
    itoa((int)(ahci_version >> 16), buf, 10); vga_puts(buf);
    vga_putc('.');
    itoa((int)(ahci_version & 0xFFFF), buf, 16); vga_puts(buf);
    vga_putc('\n');

    vga_puts(" Portas Ativas: ");
    itoa(ahci_drive_count, buf, 10); vga_puts(buf);
    vga_putc('\n');

    for (int i = 0; i < ahci_drive_count; i++) {
        const ahci_port_info_t* p = &ahci_drives[i];
        vga_puts("  - Porta "); itoa(p->port_num, buf, 10); vga_puts(buf);
        vga_puts(": "); vga_puts(p->model);
        vga_puts(" [");
        itoa((int)(p->total_sectors / 2048), buf, 10); vga_puts(buf);
        vga_puts(" MB] (");
        if (p->speed_gen == 3) vga_puts("SATA III 6.0G");
        else if (p->speed_gen == 2) vga_puts("SATA II 3.0G");
        else if (p->speed_gen == 1) vga_puts("SATA I 1.5G");
        else vga_puts("Link Ativo");
        vga_puts(p->dma_ready ? ", DMA OK)\n" : ")\n");
    }
    vga_set_color(VGA_COLOR_LIGHT_CYAN, VGA_COLOR_BLACK);
    vga_puts("============================================================\n");
}
