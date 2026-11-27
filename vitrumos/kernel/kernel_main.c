/* ============================================================
 * VitrumOS - kernel entry
 * by The CongaHub Team
 *
 * M0: boot, Multiboot2, VBE framebuffer detection
 * M2: GDT/IDT/PIC/PIT, PMM, heap, PS/2 input, 60fps loop
 * ============================================================ */
#include <stdint.h>
#include "serial.h"
#include "gfx.h"
#include "demo.h"
#include "io.h"
#include "gdt.h"
#include "idt.h"
#include "pic.h"
#include "timer.h"
#include "pmm.h"
#include "heap.h"
#include "ps2.h"
#include "mtrr.h"

#define VITRUMOS_VERSION "0.3.0"
#define MULTIBOOT2_BOOTLOADER_MAGIC 0x36d76289u /* EAX value at entry (header magic is 0xE85250D6) */

/* ---------- error path: VGA text mode fallback ---------- */
static void panic_vga(const char *msg)
{
    volatile uint16_t *vga = (volatile uint16_t *)0xB8000;
    for (int i = 0; msg[i] && i < 80 * 25; i++)
        vga[i] = (uint16_t)msg[i] | 0x4F00u; /* white on red */
    serial_puts("\nPANIC: ");
    serial_puts(msg);
    for (;;)
        __asm__ volatile("hlt");
}

/* ---------- Multiboot2 parsing ---------- */
struct fb_info {
    uint64_t addr;
    uint32_t pitch;
    uint32_t width;
    uint32_t height;
    uint8_t bpp;
    uint8_t color_type;
    int valid;
};

static struct fb_info parse_multiboot2(uint32_t mbi_addr)
{
    struct fb_info fi = { 0, 0, 0, 0, 0, 0, 0 };
    uint32_t total_size = *(volatile uint32_t *)(uintptr_t)mbi_addr;
    uint8_t *tag = (uint8_t *)(uintptr_t)mbi_addr + 8;
    uint8_t *end = (uint8_t *)(uintptr_t)mbi_addr + total_size;

    while (tag + 8 <= end) {
        uint32_t type = *(volatile uint32_t *)tag;
        uint32_t size = *(volatile uint32_t *)(tag + 4);
        if (size < 8 || type == 0)
            break;
        if (type == 8 && size >= 30) { /* framebuffer */
            fi.addr = *(volatile uint64_t *)(tag + 8);
            fi.pitch = *(volatile uint32_t *)(tag + 16);
            fi.width = *(volatile uint32_t *)(tag + 20);
            fi.height = *(volatile uint32_t *)(tag + 24);
            fi.bpp = *(volatile uint8_t *)(tag + 28);
            fi.color_type = *(volatile uint8_t *)(tag + 29);
            fi.valid = 1;
        }
        tag += (size + 7u) & ~7u;
    }
    return fi;
}

/* ---------- entry ---------- */
void kernel_main(uint32_t magic, uint32_t mbi_addr)
{
    serial_init();
    serial_puts("\nVitrumOS " VITRUMOS_VERSION " - M3 glass desktop\n");
    serial_puts("magic=");
    serial_hex(magic);
    serial_puts(" mbi=");
    serial_hex(mbi_addr);
    serial_puts("\n");

    if (magic != MULTIBOOT2_BOOTLOADER_MAGIC)
        panic_vga("VitrumOS: ERROR - not multiboot2 (EAX bad)");

    struct fb_info fi = parse_multiboot2(mbi_addr);
    if (!fi.valid)
        panic_vga("VitrumOS: ERROR - no framebuffer tag");
    if (fi.bpp != 32 || fi.color_type != 1)
        panic_vga("VitrumOS: ERROR - need 32bpp RGB framebuffer");
    if (fi.addr == 0 || fi.addr > 0xFFFFFFFFull)
        panic_vga("VitrumOS: ERROR - bad framebuffer address");
    if ((uint64_t)fi.width * fi.height > 1024ull * 768ull)
        panic_vga("VitrumOS: ERROR - mode larger than 1024x768 backbuffer");

    serial_puts("fb ");
    serial_hex(fi.width);
    serial_puts("x");
    serial_hex(fi.height);
    serial_puts(" @ ");
    serial_hex((uint32_t)fi.addr);
    serial_puts("\n");

    /* -- memory -- */
    pmm_init(mbi_addr);
    heap_init();

    /* -- CPU tables & IRQs -- */
    gdt_init();
    serial_puts("gdt ok\n");
    idt_init();
    serial_puts("idt ok\n");
    pic_remap();
    serial_puts("pic remapped\n");

    timer_init(1000);
    serial_puts("pit 1000 Hz\n");

    /* -- framebuffer cache policy: WC is a huge win on real hardware -- */
    serial_puts("fb bytes=");
    serial_hex(fi.pitch * fi.height);
    serial_puts(" mtrr_type_before=");
    serial_dec((uint32_t)(int32_t)mtrr_type_of((uint32_t)fi.addr));
    serial_puts("\n");
    if (!mtrr_set_wc((uint32_t)fi.addr, fi.pitch * fi.height))
        serial_puts("mtrr: WC not enabled, drawing will be slow\n");

    gfx_init((uint32_t *)(uintptr_t)fi.addr, fi.width, fi.height, fi.pitch);
    serial_puts("gfx init OK (RAM backbuffer -> VRAM present)\n");
    kbd_init();
    mouse_init();
    serial_puts("ps2 init\n");

    pic_unmask(0);  /* timer */
    pic_unmask(1);  /* keyboard */
    pic_unmask(12); /* mouse */

    serial_puts("M3 entering desktop loop\n");
    cpu_sti();

    demo_m3_run();

    for (;;)
        __asm__ volatile("hlt");
}
