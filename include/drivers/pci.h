#ifndef DRIVERS_PCI_H
#define DRIVERS_PCI_H

#include <libc/stdint.h>

#define PCI_MAX_DEVICES 64

#define PCI_CLASS_STORAGE   0x01
#define PCI_CLASS_NETWORK   0x02
#define PCI_CLASS_DISPLAY   0x03
#define PCI_CLASS_MULTIMEDIA 0x04
#define PCI_CLASS_MEMORY    0x05
#define PCI_CLASS_BRIDGE    0x06
#define PCI_CLASS_SERIAL    0x0C

typedef struct {
    uint8_t  bus;
    uint8_t  slot;
    uint8_t  func;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  class_code;
    uint8_t  subclass;
    uint8_t  prog_if;
    uint8_t  revision;
    uint8_t  header_type;
    uint8_t  irq_line;
    uint32_t bar[6];
    uint32_t bar_size[6];
} pci_device_t;

void     pci_init(void);
uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void     pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t val);
uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
uint8_t  pci_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void     pci_enable_bus_master(const pci_device_t* dev);

int                 pci_get_device_count(void);
const pci_device_t* pci_get_device(int index);
const pci_device_t* pci_find_by_class(uint8_t class_code, uint8_t subclass, int prog_if);

const char* pci_vendor_name(uint16_t vendor_id);
const char* pci_class_name(uint8_t class_code, uint8_t subclass, uint8_t prog_if);
void        pci_print_devices(void);

#endif // DRIVERS_PCI_H
