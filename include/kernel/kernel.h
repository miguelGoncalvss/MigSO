#ifndef KERNEL_KERNEL_H
#define KERNEL_KERNEL_H

#include <kernel/boot_info.h>

#define MIVOS_VERSION "v0.6"

void kernel_main(mig_boot_info_t* boot_info);
const mig_boot_info_t* kernel_get_boot_info(void);

#endif // KERNEL_KERNEL_H
