#ifndef DRIVERS_SERIAL_H
#define DRIVERS_SERIAL_H

#include <libc/stdint.h>

#define SERIAL_COM1_PORT 0x3F8

void serial_init(void);
int  serial_is_available(void);
void serial_putc(char c);
void serial_puts(const char* str);

// Logger estruturado para debug no QEMU (-serial stdio)
void klog(const char* subsystem, const char* message);
void klog_hex(const char* subsystem, const char* message, uint32_t value);

#endif // DRIVERS_SERIAL_H
