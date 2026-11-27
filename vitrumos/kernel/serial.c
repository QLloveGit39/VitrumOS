/* VitrumOS - 16550 UART serial console (debug) */
#include "serial.h"

static inline void outb(uint16_t port, uint8_t val)
{
    __asm__ volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t ret;
    __asm__ volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

void serial_init(void)
{
    outb(0x3F8 + 1, 0x00);    /* disable interrupts */
    outb(0x3F8 + 3, 0x80);    /* DLAB on */
    outb(0x3F8 + 0, 0x03);    /* divisor 3 -> 38400 baud */
    outb(0x3F8 + 1, 0x00);
    outb(0x3F8 + 3, 0x03);    /* 8N1 */
    outb(0x3F8 + 2, 0xC7);    /* FIFO on, clear, 14-byte threshold */
    outb(0x3F8 + 4, 0x0B);    /* DTR, RTS, OUT2 */
}

void serial_putc(char c)
{
    while (!(inb(0x3F8 + 5) & 0x20))
        ;
    outb(0x3F8, (uint8_t)c);
}

void serial_puts(const char *s)
{
    for (; *s; s++) {
        if (*s == '\n')
            serial_putc('\r');
        serial_putc(*s);
    }
}

void serial_hex(uint32_t v)
{
    serial_puts("0x");
    for (int i = 28; i >= 0; i -= 4)
        serial_putc("0123456789ABCDEF"[(v >> i) & 0xF]);
}

void serial_dec(uint32_t v)
{
    char buf[11];
    int i = 10;
    buf[i] = '\0';
    if (v == 0) {
        serial_putc('0');
        return;
    }
    while (v && i > 0) {
        buf[--i] = (char)('0' + (v % 10));
        v /= 10;
    }
    serial_puts(&buf[i]);
}
