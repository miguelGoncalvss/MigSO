#include <drivers/serial.h>
#include <arch/i386/io.h>

static int serial_ready = 0;

void serial_init(void) {
    outb(SERIAL_COM1_PORT + 1, 0x00); // Desabilita interrupcoes
    outb(SERIAL_COM1_PORT + 3, 0x80); // Habilita DLAB (divisor baud rate)
    outb(SERIAL_COM1_PORT + 0, 0x03); // Divisor low = 3 (38400 baud)
    outb(SERIAL_COM1_PORT + 1, 0x00); // Divisor high = 0
    outb(SERIAL_COM1_PORT + 3, 0x03); // 8 bits, sem paridade, 1 stop bit
    outb(SERIAL_COM1_PORT + 2, 0xC7); // Habilita FIFO, limpa, threshold 14 bytes
    outb(SERIAL_COM1_PORT + 4, 0x0B); // IRQs habilitadas, RTS/DSR set

    // Teste de loopback para detectar se ha UART real/virtual (evita travar em hardware sem COM1)
    outb(SERIAL_COM1_PORT + 4, 0x1E);
    outb(SERIAL_COM1_PORT + 0, 0xAE);
    if (inb(SERIAL_COM1_PORT + 0) != 0xAE) {
        serial_ready = 0;
        return;
    }

    // Volta para operacao normal
    outb(SERIAL_COM1_PORT + 4, 0x0F);
    serial_ready = 1;
}

int serial_is_available(void) {
    return serial_ready;
}

void serial_putc(char c) {
    if (!serial_ready) return;

    int timeout = 100000;
    while (((inb(SERIAL_COM1_PORT + 5) & 0x20) == 0) && --timeout > 0) {
        __asm__ volatile ("pause");
    }
    if (timeout <= 0) return;

    outb(SERIAL_COM1_PORT, (unsigned char)c);
}

void serial_puts(const char* str) {
    if (!serial_ready || !str) return;
    for (int i = 0; str[i] != '\0'; i++) {
        if (str[i] == '\n') {
            serial_putc('\r');
        }
        serial_putc(str[i]);
    }
}

void klog(const char* subsystem, const char* message) {
    if (!serial_ready) return;
    serial_puts("[");
    serial_puts(subsystem ? subsystem : "KERN");
    serial_puts("] ");
    serial_puts(message ? message : "");
    serial_puts("\n");
}

void klog_hex(const char* subsystem, const char* message, uint32_t value) {
    if (!serial_ready) return;
    static const char hex_chars[] = "0123456789ABCDEF";
    serial_puts("[");
    serial_puts(subsystem ? subsystem : "KERN");
    serial_puts("] ");
    serial_puts(message ? message : "");
    serial_puts("0x");
    for (int i = 28; i >= 0; i -= 4) {
        serial_putc(hex_chars[(value >> i) & 0xF]);
    }
    serial_puts("\n");
}
