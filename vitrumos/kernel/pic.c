/* VitrumOS - 8259 PIC */
#include "pic.h"
#include "io.h"

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1
#define ICW1_INIT 0x10
#define ICW1_ICW4 0x01
#define ICW4_8086 0x01

void pic_remap(void)
{
    outb(PIC1_CMD, ICW1_INIT | ICW1_ICW4);
    io_wait();
    outb(PIC2_CMD, ICW1_INIT | ICW1_ICW4);
    io_wait();
    outb(PIC1_DATA, 0x20); /* master vector offset 32 */
    io_wait();
    outb(PIC2_DATA, 0x28); /* slave vector offset 40 */
    io_wait();
    outb(PIC1_DATA, 0x04); /* slave at IRQ2 */
    io_wait();
    outb(PIC2_DATA, 0x02); /* cascade identity */
    io_wait();
    outb(PIC1_DATA, ICW4_8086);
    io_wait();
    outb(PIC2_DATA, ICW4_8086);
    io_wait();

    outb(PIC1_DATA, 0xFF); /* mask all */
    outb(PIC2_DATA, 0xFF);
}

void pic_eoi(uint32_t irq)
{
    if (irq >= 8)
        outb(PIC2_CMD, 0x20);
    outb(PIC1_CMD, 0x20);
}

void pic_unmask(uint32_t irq)
{
    if (irq < 8) {
        uint8_t m = inb(PIC1_DATA);
        m &= (uint8_t)~(1u << irq);
        outb(PIC1_DATA, m);
        /* make sure cascade is open when using slave */
    } else {
        uint8_t m = inb(PIC2_DATA);
        m &= (uint8_t)~(1u << (irq - 8));
        outb(PIC2_DATA, m);
        uint8_t m1 = inb(PIC1_DATA);
        m1 &= (uint8_t)~(1u << 2);
        outb(PIC1_DATA, m1);
    }
}

void pic_mask(uint32_t irq)
{
    if (irq < 8) {
        uint8_t m = inb(PIC1_DATA);
        m |= (uint8_t)(1u << irq);
        outb(PIC1_DATA, m);
    } else {
        uint8_t m = inb(PIC2_DATA);
        m |= (uint8_t)(1u << (irq - 8));
        outb(PIC2_DATA, m);
    }
}
