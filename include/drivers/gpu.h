#ifndef DRIVERS_GPU_H
#define DRIVERS_GPU_H

#include <libc/stdint.h>

typedef struct {
    int      detected;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t  bus, slot, func;
    const char* vendor_name;
    const char* model_name;
    uint32_t vram_base;
    uint32_t vram_size_bytes;
    int      pat_wc_active;
    uint32_t total_blits;
    uint32_t last_blit_pixels;
} gpu_info_t;

void              gpu_init(void);
int               gpu_enable_pat_wc(void);
const gpu_info_t* gpu_get_info(void);
void              gpu_record_blit(uint32_t pixels);
void              gpu_print_info(void);

#endif // DRIVERS_GPU_H
