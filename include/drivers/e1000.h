#ifndef DRIVERS_E1000_H
#define DRIVERS_E1000_H

#include <libc/stdint.h>
#include <libc/stddef.h>

#define E1000_NUM_RX_DESC   256     // 1 pagina de descritores; cobre as 4 conexoes TCP com a janela cheia

typedef struct {
    int      detected;        // 1 se alguma placa de rede PCI (Class 0x02) foi encontrada
    int      driver_ready;    // 1 se o driver ativo (Intel e1000) foi inicializado com DMA RX/TX
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  bus, slot, func;
    uint8_t  irq_line;
    uint32_t mmio_base;
    uint32_t mmio_size;
    uint8_t  mac[6];
    uint8_t  hw_mac[6];       // MAC original de fabrica (EEPROM) para restauracao
    int      mac_spoofed;     // 1 se MAC ativo foi mascarado via software
    const char* vendor_name;
    const char* model_name;
    const char* driver_name;
    uint32_t rx_packets;
    uint32_t tx_packets;
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint32_t tx_errors;
} e1000_info_t;

int                 e1000_init(void);
void                e1000_handler_c(void);
int                 e1000_is_ready(void);
int                 e1000_link_up(void);
uint32_t            e1000_get_speed_mbps(void);
int                 e1000_is_full_duplex(void);
void                e1000_get_mac(uint8_t out_mac[6]);
void                e1000_get_hw_mac(uint8_t out_mac[6]);
int                 e1000_set_mac(const uint8_t new_mac[6]);
int                 e1000_restore_hw_mac(void);
int                 e1000_send_packet(const void* data, uint16_t len);
int                 e1000_poll_packet(void* out_buf, uint16_t max_len);
const e1000_info_t* e1000_get_info(void);

#endif // DRIVERS_E1000_H
