/* VitrumOS - IDT with 48 vectors (32 exceptions + 16 IRQs) */
#include "idt.h"
#include "io.h"
#include "serial.h"
#include "pic.h"
#include "timer.h"
#include "ps2.h"

struct idt_entry {
    uint16_t base_lo;
    uint16_t sel;
    uint8_t zero;
    uint8_t flags;
    uint16_t base_hi;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct idt_ptr ip;

extern uint32_t isr_stub_table[48];

static void idt_set_gate(int n, uint32_t base, uint16_t sel, uint8_t flags)
{
    idt[n].base_lo = (uint16_t)(base & 0xFFFF);
    idt[n].sel = sel;
    idt[n].zero = 0;
    idt[n].flags = flags;
    idt[n].base_hi = (uint16_t)((base >> 16) & 0xFFFF);
}

void idt_init(void)
{
    for (int i = 0; i < 256; i++)
        idt_set_gate(i, 0, 0, 0);
    for (int i = 0; i < 48; i++)
        idt_set_gate(i, isr_stub_table[i], 0x08, 0x8E); /* ring0 present 32-bit */

    ip.limit = (uint16_t)(sizeof(idt) - 1);
    ip.base = (uint32_t)(uintptr_t)&idt;
    __asm__ volatile("lidt (%0)" : : "r"(&ip) : "memory");
}

void isr_dispatch(isr_regs_t *r)
{
    if (r->int_no < 32) {
        serial_puts("\nEXCEPTION ");
        serial_dec(r->int_no);
        serial_puts(" err=");
        serial_hex(r->err);
        serial_puts(" eip=");
        serial_hex(r->eip);
        serial_puts(" cs=");
        serial_hex(r->cs);
        serial_puts(" eflags=");
        serial_hex(r->eflags);
        if (r->int_no == 14) {
            uint32_t cr2;
            __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
            serial_puts(" cr2=");
            serial_hex(cr2);
        }
        serial_puts("\nREGS eax=");
        serial_hex(r->eax);
        serial_puts(" ebx=");
        serial_hex(r->ebx);
        serial_puts(" ecx=");
        serial_hex(r->ecx);
        serial_puts(" edx=");
        serial_hex(r->edx);
        serial_puts(" esi=");
        serial_hex(r->esi);
        serial_puts(" edi=");
        serial_hex(r->edi);
        serial_puts(" ebp=");
        serial_hex(r->ebp);
        serial_puts(" esp_frame=");
        serial_hex(r->esp);
        serial_puts("\nSTACK ");
        {
            uint32_t *sp = (uint32_t *)r;
            for (int i = 0; i < 12; i++) {
                serial_hex(sp[i]);
                serial_puts(" ");
            }
        }
        serial_puts("\n");
        for (;;)
            __asm__ volatile("cli; hlt");
    }

    if (r->int_no >= 32 && r->int_no < 48) {
        uint32_t irq = r->int_no - 32;
        switch (irq) {
        case 0:
            timer_irq();
            break;
        case 1:
            kbd_irq();
            break;
        case 12:
            mouse_irq();
            break;
        default:
            break;
        }
        pic_eoi(irq);
    }
}
