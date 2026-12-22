#include <drivers/e1000.h>
#include <drivers/pci.h>
#include <drivers/serial.h>
#include <kernel/pmm.h>
#include <kernel/vmm.h>
#include <arch/i386/idt.h>
#include <arch/i386/pic.h>
#include <libc/string.h>

// Registradores MMIO Intel PRO/1000 (baseado em drivers/net/ethernet/intel/e1000 do Linux)
#define E1000_REG_CTRL      0x0000
#define E1000_REG_STATUS    0x0008
#define E1000_REG_EERD      0x0014
#define E1000_REG_ICR       0x00C0
#define E1000_REG_IMS       0x00D0
#define E1000_REG_IMC       0x00D8
#define E1000_REG_RCTL      0x0100
#define E1000_REG_TCTL      0x0400
#define E1000_REG_TIPG      0x0410
#define E1000_REG_RDBAL     0x2800
#define E1000_REG_RDBAH     0x2804
#define E1000_REG_RDLEN     0x2808
#define E1000_REG_RDH       0x2810
#define E1000_REG_RDT       0x2818
#define E1000_REG_TDBAL     0x3800
#define E1000_REG_TDBAH     0x3804
#define E1000_REG_TDLEN     0x3808
#define E1000_REG_TDH       0x3810
#define E1000_REG_TDT       0x3818
#define E1000_REG_MTA       0x5200
#define E1000_REG_RAL0      0x5400
#define E1000_REG_RAH0      0x5404

#define E1000_CTRL_ASDE     (1U << 5)
#define E1000_CTRL_SLU      (1U << 6)
#define E1000_CTRL_RST      (1U << 26)

#define E1000_STATUS_FD     (1U << 0)
#define E1000_STATUS_LU     (1U << 1)
#define E1000_STATUS_SPEED_SHIFT 6
#define E1000_STATUS_SPEED_MASK  (3U << 6)

#define E1000_RCTL_EN       (1U << 1)
#define E1000_RCTL_SBP      (1U << 2)
#define E1000_RCTL_UPE      (1U << 3)
#define E1000_RCTL_MPE      (1U << 4)
#define E1000_RCTL_BAM      (1U << 15)
#define E1000_RCTL_BSIZE_2K (0U << 16)
#define E1000_RCTL_SECRC    (1U << 26)

#define E1000_TCTL_EN       (1U << 1)
#define E1000_TCTL_PSP      (1U << 3)
#define E1000_TCTL_CT_SHIFT 4
#define E1000_TCTL_COLD_SHIFT 12

#define E1000_TX_CMD_EOP    (1U << 0)
#define E1000_TX_CMD_IFCS   (1U << 1)
#define E1000_TX_CMD_RS     (1U << 3)
#define E1000_TX_STAT_DD    (1U << 0)

#define E1000_RX_STAT_DD    (1U << 0)

#define E1000_INT_RXDMT0    (1U << 4)   // Poucos descritores livres
#define E1000_INT_RXO       (1U << 6)   // Pacote perdido por falta de descritor
#define E1000_INT_RXT0      (1U << 7)   // Pacote recebido
#define E1000_MAX_FOREIGN_IRQS 1000     // Interrupcoes seguidas que nao sao da placa

#define E1000_NUM_TX_DESC   8
#define E1000_BUF_SIZE      2048

typedef struct {
    volatile uint64_t addr;
    volatile uint16_t length;
    volatile uint16_t checksum;
    volatile uint8_t  status;
    volatile uint8_t  errors;
    volatile uint16_t special;
} __attribute__((packed)) e1000_rx_desc_t;

typedef struct {
    volatile uint64_t addr;
    volatile uint16_t length;
    volatile uint8_t  cso;
    volatile uint8_t  cmd;
    volatile uint8_t  status;
    volatile uint8_t  css;
    volatile uint16_t special;
} __attribute__((packed)) e1000_tx_desc_t;

static e1000_info_t g_nic;
static volatile uint8_t* g_mmio = NULL;

static e1000_rx_desc_t* g_rx_descs = NULL;
static e1000_tx_desc_t* g_tx_descs = NULL;
static uint8_t* g_rx_bufs[E1000_NUM_RX_DESC];
static uint8_t* g_tx_bufs[E1000_NUM_TX_DESC];
static uint16_t g_rx_cur = 0;
static uint16_t g_tx_cur = 0;

static uint32_t g_foreign_irqs = 0;

extern void e1000_isr_wrapper(void);

static inline uint32_t e1000_read(uint32_t reg) {
    return *(const volatile uint32_t*)(g_mmio + reg);
}

static inline void e1000_write(uint32_t reg, uint32_t val) {
    *(volatile uint32_t*)(g_mmio + reg) = val;
}

static const char* identify_nic_model(uint16_t ven, uint16_t dev) {
    if (ven == 0x8086) {
        if (dev == 0x100E) return "Intel PRO/1000 MT Desktop (82540EM)";
        if (dev == 0x100F) return "Intel PRO/1000 MT (82545EM)";
        if (dev == 0x1004) return "Intel PRO/1000 T (82543GC)";
        if (dev == 0x10D3) return "Intel 82574L Gigabit Ethernet";
        if (dev == 0x10EA || dev == 0x1502 || dev == 0x1503) return "Intel 82577/82579LM Gigabit";
        if (dev == 0x153A || dev == 0x153B) return "Intel I217/I218 Gigabit Ethernet";
        if (dev == 0x156F || dev == 0x1570 || dev == 0x15B7) return "Intel I219 Gigabit Ethernet";
        return "Intel Ethernet / Wireless PCI Controller";
    }
    if (ven == 0x10EC) {
        if (dev == 0x8139) return "Realtek RTL8139 Fast Ethernet";
        if (dev == 0x8168 || dev == 0x8169 || dev == 0x8136) return "Realtek RTL8168/8111 Gigabit";
        return "Realtek Network Controller";
    }
    if (ven == 0x14E4) return "Broadcom NetXtreme / BCM Network";
    if (ven == 0x168C || ven == 0x1969) return "Qualcomm Atheros Network Controller";
    if (ven == 0x1AF4) return "VirtIO Paravirtual Network Device";
    if (ven == 0x1022 && dev == 0x2000) return "AMD PCnet-PCI II Ethernet";
    return "Adaptador de Rede PCI Generico";
}

static int is_intel_e1000_device(uint16_t ven, uint16_t dev) {
    if (ven != 0x8086) return 0;
    switch (dev) {
        case 0x1000: case 0x1001: case 0x1004: case 0x1008: case 0x1009:
        case 0x100C: case 0x100D: case 0x100E: case 0x100F: case 0x1010:
        case 0x1011: case 0x1012: case 0x1013: case 0x1015: case 0x1016:
        case 0x1017: case 0x1019: case 0x101D: case 0x101E: case 0x1026:
        case 0x1027: case 0x1028: case 0x1049: case 0x104A: case 0x104B:
        case 0x104C: case 0x1075: case 0x1076: case 0x1077: case 0x107C:
        case 0x107D: case 0x109A: case 0x10B9: case 0x10BD: case 0x10BF:
        case 0x10C0: case 0x10D3: case 0x10DE: case 0x10EA: case 0x10EB:
        case 0x10EF: case 0x10F0: case 0x1502: case 0x1503: case 0x153A:
        case 0x153B:
            return 1;
        default:
            return 0;
    }
}

static int e1000_read_eeprom(uint8_t addr, uint16_t* out_val) {
    e1000_write(E1000_REG_EERD, ((uint32_t)addr << 8) | 0x01U);
    for (int i = 0; i < 20000; i++) {
        uint32_t val = e1000_read(E1000_REG_EERD);
        if (val & (1U << 4)) { // DONE bit (e1000 classico 8254x)
            *out_val = (uint16_t)((val >> 16) & 0xFFFFU);
            return 1;
        }
    }
    return 0;
}

static int mac_is_valid(const uint8_t m[6]) {
    int all_zero = 1, all_ff = 1;
    for (int i = 0; i < 6; i++) {
        if (m[i] != 0x00) all_zero = 0;
        if (m[i] != 0xFF) all_ff = 0;
    }
    return (!all_zero && !all_ff);
}

static void e1000_read_mac_address(void) {
    uint8_t mac[6] = {0};

    // 1. Tenta ler da EEPROM (padrao QEMU 82540EM e placas Intel PCI)
    uint16_t w0 = 0, w1 = 0, w2 = 0;
    if (e1000_read_eeprom(0, &w0) && e1000_read_eeprom(1, &w1) && e1000_read_eeprom(2, &w2)) {
        mac[0] = (uint8_t)(w0 & 0xFF);
        mac[1] = (uint8_t)(w0 >> 8);
        mac[2] = (uint8_t)(w1 & 0xFF);
        mac[3] = (uint8_t)(w1 >> 8);
        mac[4] = (uint8_t)(w2 & 0xFF);
        mac[5] = (uint8_t)(w2 >> 8);
    }

    // 2. Fallback: registradores Receive Address Low/High (RAL0 / RAH0)
    if (!mac_is_valid(mac)) {
        uint32_t ral = e1000_read(E1000_REG_RAL0);
        uint32_t rah = e1000_read(E1000_REG_RAH0);
        mac[0] = (uint8_t)(ral & 0xFF);
        mac[1] = (uint8_t)((ral >> 8) & 0xFF);
        mac[2] = (uint8_t)((ral >> 16) & 0xFF);
        mac[3] = (uint8_t)((ral >> 24) & 0xFF);
        mac[4] = (uint8_t)(rah & 0xFF);
        mac[5] = (uint8_t)((rah >> 8) & 0xFF);
    }

    // 3. Fallback deterministico (nunca deixa MAC zerado)
    if (!mac_is_valid(mac)) {
        mac[0] = 0x52; mac[1] = 0x54; mac[2] = 0x00;
        mac[3] = 0x12; mac[4] = 0x34; mac[5] = 0x56;
    }

    memcpy(g_nic.mac, mac, 6);
    memcpy(g_nic.hw_mac, mac, 6);
    g_nic.mac_spoofed = 0;

    // Programa RAL0 / RAH0 com Address Valid (bit 31)
    uint32_t ral = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) |
                   ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24);
    uint32_t rah = (uint32_t)mac[4] | ((uint32_t)mac[5] << 8) | (1U << 31);
    e1000_write(E1000_REG_RAL0, ral);
    e1000_write(E1000_REG_RAH0, rah);
}

// So acorda a CPU do hlt: quem espera na rede chama net_poll logo depois. Os pacotes
// nao sao tratados aqui porque net_poll nao e reentrante.
void e1000_handler_c(void) {
    if (e1000_read(E1000_REG_ICR) != 0) { // Ler o ICR limpa a causa e baixa a linha de IRQ
        g_foreign_irqs = 0;
    } else if (++g_foreign_irqs >= E1000_MAX_FOREIGN_IRQS) {
        // Outro dispositivo prende a linha compartilhada: volta a consulta por tick
        pic_mask_irq(g_nic.irq_line);
        klog("NET", "IRQ da e1000 desativada (linha ocupada por outro dispositivo)");
    }
    pic_send_eoi(g_nic.irq_line);
}

static void e1000_enable_rx_irq(void) {
    uint8_t irq = g_nic.irq_line;
    // Timer, teclado, cascata, RTC, mouse, FPU ou linha invalida: segue so com a consulta por tick
    if (irq < 3 || irq == 8 || irq == 12 || irq == 13 || irq > 15) {
        klog("NET", "e1000 sem IRQ utilizavel: recepcao por consulta a cada tick");
        return;
    }
    g_foreign_irqs = 0;
    idt_set_gate(32 + irq, (unsigned int)e1000_isr_wrapper);
    if (irq >= 8) pic_unmask_irq(2); // Cascata do segundo PIC
    pic_unmask_irq(irq);
    e1000_write(E1000_REG_IMS, E1000_INT_RXT0 | E1000_INT_RXO | E1000_INT_RXDMT0);
}

int e1000_init(void) {
    memset(&g_nic, 0, sizeof(g_nic));
    g_mmio = NULL;

    // Procura primeira controladora de rede PCI (priorizando Intel e1000)
    const pci_device_t* best = NULL;
    int count = pci_get_device_count();
    for (int i = 0; i < count; i++) {
        const pci_device_t* d = pci_get_device(i);
        if (!d || d->class_code != PCI_CLASS_NETWORK) continue;
        if (!best) best = d;
        if (is_intel_e1000_device(d->vendor_id, d->device_id)) {
            best = d;
            break;
        }
    }

    if (!best) {
        klog("NET", "Nenhuma placa de rede PCI encontrada");
        return 0;
    }

    g_nic.detected    = 1;
    g_nic.vendor_id   = best->vendor_id;
    g_nic.device_id   = best->device_id;
    g_nic.bus         = best->bus;
    g_nic.slot        = best->slot;
    g_nic.func        = best->func;
    g_nic.irq_line    = best->irq_line;
    g_nic.vendor_name = pci_vendor_name(best->vendor_id);
    g_nic.model_name  = identify_nic_model(best->vendor_id, best->device_id);
    g_nic.driver_name = "Sem driver ativo";

    if (!is_intel_e1000_device(best->vendor_id, best->device_id)) {
        klog("NET", "Placa de rede PCI detectada (nao-e1000)");
        return 0;
    }

    // Localiza Memory BAR0 da Intel e1000
    uint32_t bar0 = best->bar[0];
    if (bar0 == 0 || (bar0 & 0x01)) {
        klog("NET", "BAR0 MMIO da Intel e1000 invalido");
        return 0;
    }

    uint32_t mmio_phys = bar0 & 0xFFFFFFF0U;
    uint32_t mmio_sz   = best->bar_size[0];
    if (mmio_sz < (128U * 1024U)) mmio_sz = 128U * 1024U;

    pci_enable_bus_master(best);

    // Mapeia registradores MMIO sem cache (Uncacheable)
    if (!vmm_ioremap(mmio_phys, mmio_sz, VMM_PAGE_WRITABLE | VMM_PAGE_PRESENT | VMM_PAGE_CACHE_DISABLE)) {
        klog("NET", "Falha no vmm_ioremap da e1000");
        return 0;
    }

    g_nic.mmio_base = mmio_phys;
    g_nic.mmio_size = mmio_sz;
    g_mmio = (volatile uint8_t*)mmio_phys;

    // 1. Mascara interrupcoes e realiza reset limpo do controlador
    e1000_write(E1000_REG_IMC, 0xFFFFFFFFU);
    e1000_write(E1000_REG_CTRL, e1000_read(E1000_REG_CTRL) | E1000_CTRL_RST);
    for (volatile int i = 0; i < 100000; i++) {
        if (!(e1000_read(E1000_REG_CTRL) & E1000_CTRL_RST)) break;
    }
    e1000_write(E1000_REG_IMC, 0xFFFFFFFFU);
    (void)e1000_read(E1000_REG_ICR);

    // 2. Ativa Link Up (SLU) + Auto-Speed Detection (ASDE)
    uint32_t ctrl = e1000_read(E1000_REG_CTRL);
    ctrl |= (E1000_CTRL_SLU | E1000_CTRL_ASDE);
    ctrl &= ~(1U << 3);  // Limpa LRST
    ctrl &= ~(1U << 31); // Limpa PHY_RST
    e1000_write(E1000_REG_CTRL, ctrl);

    // 3. Limpa tabela multicast (MTA: 128 dwords)
    for (uint32_t i = 0; i < 128; i++) {
        e1000_write(E1000_REG_MTA + i * 4, 0);
    }

    // 4. Le endereco MAC real e programa RAL0/RAH0
    e1000_read_mac_address();

    // 5. Aloca anel DMA RX (256 descritores em 4 KB + 256 buffers de 2 KB = 512 KB)
    g_rx_descs = (e1000_rx_desc_t*)pmm_alloc_block();
    uint8_t* rx_pool = (uint8_t*)pmm_alloc_blocks((E1000_NUM_RX_DESC * E1000_BUF_SIZE) / PMM_BLOCK_SIZE);
    g_tx_descs = (e1000_tx_desc_t*)pmm_alloc_block();
    uint8_t* tx_pool = (uint8_t*)pmm_alloc_blocks((E1000_NUM_TX_DESC * E1000_BUF_SIZE) / PMM_BLOCK_SIZE);

    if (!g_rx_descs || !rx_pool || !g_tx_descs || !tx_pool) {
        klog("NET", "Falha ao alocar aneis DMA RX/TX da e1000");
        return 0;
    }

    memset(g_rx_descs, 0, PMM_BLOCK_SIZE);
    memset(g_tx_descs, 0, PMM_BLOCK_SIZE);

    for (int i = 0; i < E1000_NUM_RX_DESC; i++) {
        g_rx_bufs[i] = rx_pool + (i * E1000_BUF_SIZE);
        g_rx_descs[i].addr = (uint64_t)(uint32_t)g_rx_bufs[i];
        g_rx_descs[i].status = 0;
    }

    for (int i = 0; i < E1000_NUM_TX_DESC; i++) {
        g_tx_bufs[i] = tx_pool + (i * E1000_BUF_SIZE);
        g_tx_descs[i].addr = (uint64_t)(uint32_t)g_tx_bufs[i];
        g_tx_descs[i].cmd = 0;
        g_tx_descs[i].status = E1000_TX_STAT_DD; // Pronto para uso
    }

    g_rx_cur = 0;
    g_tx_cur = 0;

    // 6. Configura registradores RX
    e1000_write(E1000_REG_RDBAL, (uint32_t)g_rx_descs);
    e1000_write(E1000_REG_RDBAH, 0);
    e1000_write(E1000_REG_RDLEN, E1000_NUM_RX_DESC * sizeof(e1000_rx_desc_t));
    e1000_write(E1000_REG_RDH, 0);
    e1000_write(E1000_REG_RDT, E1000_NUM_RX_DESC - 1);
    e1000_write(E1000_REG_RCTL,
                E1000_RCTL_EN | E1000_RCTL_BAM | E1000_RCTL_BSIZE_2K | E1000_RCTL_SECRC);

    // 7. Configura registradores TX
    e1000_write(E1000_REG_TDBAL, (uint32_t)g_tx_descs);
    e1000_write(E1000_REG_TDBAH, 0);
    e1000_write(E1000_REG_TDLEN, E1000_NUM_TX_DESC * sizeof(e1000_tx_desc_t));
    e1000_write(E1000_REG_TDH, 0);
    e1000_write(E1000_REG_TDT, 0);
    e1000_write(E1000_REG_TCTL,
                E1000_TCTL_EN | E1000_TCTL_PSP |
                (0x10U << E1000_TCTL_CT_SHIFT) | (0x40U << E1000_TCTL_COLD_SHIFT));
    e1000_write(E1000_REG_TIPG, 0x0060200AU);

    // 8. Interrupcao de recepcao
    e1000_enable_rx_irq();

    g_nic.driver_ready = 1;
    g_nic.driver_name  = "e1000 (Intel PRO/1000 DMA)";
    klog("NET", "Intel e1000 inicializada com sucesso (DMA RX/TX ativo)");
    return 1;
}

int e1000_is_ready(void) {
    return g_nic.driver_ready && g_mmio != NULL;
}

int e1000_link_up(void) {
    if (!e1000_is_ready()) return 0;
    return (e1000_read(E1000_REG_STATUS) & E1000_STATUS_LU) ? 1 : 0;
}

uint32_t e1000_get_speed_mbps(void) {
    if (!e1000_is_ready()) return 0;
    uint32_t spd = (e1000_read(E1000_REG_STATUS) & E1000_STATUS_SPEED_MASK) >> E1000_STATUS_SPEED_SHIFT;
    if (spd == 0) return 10;
    if (spd == 1) return 100;
    return 1000;
}

int e1000_is_full_duplex(void) {
    if (!e1000_is_ready()) return 0;
    return (e1000_read(E1000_REG_STATUS) & E1000_STATUS_FD) ? 1 : 0;
}

void e1000_get_mac(uint8_t out_mac[6]) {
    if (!out_mac) return;
    memcpy(out_mac, g_nic.mac, 6);
}

void e1000_get_hw_mac(uint8_t out_mac[6]) {
    if (!out_mac) return;
    memcpy(out_mac, g_nic.hw_mac, 6);
}

int e1000_set_mac(const uint8_t new_mac[6]) {
    if (!e1000_is_ready() || !new_mac || !mac_is_valid(new_mac)) return -1;

    uint8_t safe_mac[6];
    memcpy(safe_mac, new_mac, 6);
    // Garante endereco unicast (bit 0 = 0) para o filtro de hardware aceitar quadros
    safe_mac[0] &= 0xFEU;

    memcpy(g_nic.mac, safe_mac, 6);
    g_nic.mac_spoofed = (memcmp(g_nic.mac, g_nic.hw_mac, 6) != 0) ? 1 : 0;

    // Reprograma diretamente os registradores RAL0/RAH0 da placa Intel e1000
    uint32_t ral = (uint32_t)safe_mac[0] | ((uint32_t)safe_mac[1] << 8) |
                   ((uint32_t)safe_mac[2] << 16) | ((uint32_t)safe_mac[3] << 24);
    uint32_t rah = (uint32_t)safe_mac[4] | ((uint32_t)safe_mac[5] << 8) | (1U << 31);
    e1000_write(E1000_REG_RAL0, ral);
    e1000_write(E1000_REG_RAH0, rah);
    klog("NET", "Endereco MAC da placa e1000 reprogramado em hardware (RAL0/RAH0)");
    return 0;
}

int e1000_restore_hw_mac(void) {
    return e1000_set_mac(g_nic.hw_mac);
}

int e1000_send_packet(const void* data, uint16_t len) {
    if (!e1000_is_ready() || !data || len == 0 || len > E1000_BUF_SIZE) {
        return -1;
    }

    uint16_t idx = g_tx_cur;
    e1000_tx_desc_t* desc = &g_tx_descs[idx];

    // Aguarda descritor livre (DD=1)
    int timeout = 100000;
    while (!(desc->status & E1000_TX_STAT_DD) && --timeout > 0) {
        __asm__ volatile ("pause");
    }
    if (timeout <= 0) {
        g_nic.tx_errors++;
        return -2;
    }

    memcpy(g_tx_bufs[idx], data, len);
    desc->length = len;
    desc->cmd    = E1000_TX_CMD_EOP | E1000_TX_CMD_IFCS | E1000_TX_CMD_RS;
    desc->status = 0;

    g_tx_cur = (uint16_t)((idx + 1) % E1000_NUM_TX_DESC);
    e1000_write(E1000_REG_TDT, g_tx_cur);

    // Espera confirmacao de envio pelo DMA (em QEMU e quase instantaneo)
    timeout = 100000;
    while (!(desc->status & E1000_TX_STAT_DD) && --timeout > 0) {
        __asm__ volatile ("pause");
    }

    g_nic.tx_packets++;
    g_nic.tx_bytes += len;
    return 0;
}

int e1000_poll_packet(void* out_buf, uint16_t max_len) {
    if (!e1000_is_ready() || !out_buf || max_len == 0) return 0;

    uint16_t idx = g_rx_cur;
    e1000_rx_desc_t* desc = &g_rx_descs[idx];

    if (!(desc->status & E1000_RX_STAT_DD)) {
        return 0; // Nenhum pacote novo
    }

    uint16_t pkt_len = desc->length;
    uint16_t copy_len = (pkt_len > max_len) ? max_len : pkt_len;
    if (copy_len > 0) {
        memcpy(out_buf, g_rx_bufs[idx], copy_len);
    }

    // Recicla descritor e avanca RDT para devolver ao hardware
    desc->status = 0;
    g_rx_cur = (uint16_t)((idx + 1) % E1000_NUM_RX_DESC);
    e1000_write(E1000_REG_RDT, idx);

    g_nic.rx_packets++;
    g_nic.rx_bytes += pkt_len;
    return (int)copy_len;
}

const e1000_info_t* e1000_get_info(void) {
    return &g_nic;
}
