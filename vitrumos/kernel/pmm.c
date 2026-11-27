/* ============================================================
 * VitrumOS - Physical memory manager (4 KiB frames, bitmap)
 * Parses the Multiboot2 memory map and manages usable RAM.
 * ============================================================ */
#include "pmm.h"
#include "serial.h"

#define PAGE 4096u
#define MAX_PAGES (1024u * 1024u) /* 4 GiB addressable with 4 KiB pages */

extern uint8_t _kernel_start[], _kernel_end[];

static uint8_t bitmap[MAX_PAGES / 8]; /* 128 KiB */
static uint32_t max_page;
static uint32_t total_frames; /* usable frames at init */
static uint32_t free_frames;
static uint64_t usable_bytes;

static inline int bit_get(uint32_t i) { return (bitmap[i >> 3] >> (i & 7)) & 1; }
static inline void bit_set(uint32_t i) { bitmap[i >> 3] |= (uint8_t)(1u << (i & 7)); }
static inline void bit_clear(uint32_t i) { bitmap[i >> 3] &= (uint8_t)~(1u << (i & 7)); }

static void mark_used_range(uint32_t base, uint32_t len)
{
    if (len == 0)
        return;
    uint32_t s = base / PAGE;
    uint32_t e = (base + len + PAGE - 1) / PAGE;
    if (e > max_page)
        e = max_page;
    for (uint32_t p = s; p < e; p++) {
        if (!bit_get(p)) {
            bit_set(p);
            if (free_frames)
                free_frames--;
        }
    }
}

static void mark_free_range(uint64_t base, uint64_t len)
{
    if (len == 0)
        return;
    uint64_t s = base / PAGE;
    uint64_t e = (base + len) / PAGE; /* only fully inside pages */
    if (e > max_page)
        e = max_page;
    for (uint64_t p = s; p < e; p++) {
        if (bit_get((uint32_t)p)) {
            bit_clear((uint32_t)p);
            free_frames++;
        }
    }
}

void pmm_init(uint32_t mbi_addr)
{
    uint32_t total_size = *(volatile uint32_t *)(uintptr_t)mbi_addr;
    uint8_t *tag = (uint8_t *)(uintptr_t)mbi_addr + 8;
    uint8_t *end = (uint8_t *)(uintptr_t)mbi_addr + total_size;

    uint64_t highest = 0;
    uint8_t *mmap = 0;
    uint32_t mmap_size = 0;

    while (tag + 8 <= end) {
        uint32_t type = *(volatile uint32_t *)tag;
        uint32_t size = *(volatile uint32_t *)(tag + 4);
        if (size < 8 || type == 0)
            break;
        if (type == 6) { /* memory map */
            mmap = tag;
            mmap_size = size;
        }
        tag += (size + 7u) & ~7u;
    }

    if (!mmap) {
        serial_puts("PMM: no memory map tag!\n");
        max_page = 0;
        return;
    }

    uint32_t entry_size = *(volatile uint32_t *)(mmap + 8);
    if (entry_size < 24)
        entry_size = 24;

    /* first pass: highest usable address */
    for (uint8_t *e = mmap + 16; e < mmap + mmap_size; e += entry_size) {
        uint64_t addr = *(volatile uint64_t *)e;
        uint64_t len = *(volatile uint64_t *)(e + 8);
        uint32_t t = *(volatile uint32_t *)(e + 16);
        if (t == 1) {
            uint64_t hi = addr + len;
            if (hi > highest)
                highest = hi;
        }
    }
    if (highest > (uint64_t)MAX_PAGES * PAGE)
        highest = (uint64_t)MAX_PAGES * PAGE;
    max_page = (uint32_t)(highest / PAGE);

    /* everything used, then free type-1 ranges */
    for (uint32_t i = 0; i < max_page; i++)
        bit_set(i);
    free_frames = 0;
    usable_bytes = 0;

    for (uint8_t *e = mmap + 16; e < mmap + mmap_size; e += entry_size) {
        uint64_t addr = *(volatile uint64_t *)e;
        uint64_t len = *(volatile uint64_t *)(e + 8);
        uint32_t t = *(volatile uint32_t *)(e + 16);
        if (t == 1) {
            usable_bytes += len;
            mark_free_range(addr, len);
        }
    }

    /* reserve: low 1 MiB (BIOS/VGA), our kernel image, multiboot info */
    mark_used_range(0, 0x100000u);
    mark_used_range((uint32_t)(uintptr_t)_kernel_start,
                    (uint32_t)((uintptr_t)_kernel_end - (uintptr_t)_kernel_start));
    mark_used_range(mbi_addr, total_size);

    total_frames = free_frames;

    serial_puts("PMM: usable=");
    serial_hex((uint32_t)(usable_bytes / (1024u * 1024u)));
    serial_puts("MB free=");
    serial_hex((uint32_t)((uint64_t)free_frames * PAGE / (1024u * 1024u)));
    serial_puts("MB maxpage=");
    serial_hex(max_page);
    serial_puts("\n");
}

uint32_t pmm_alloc_frames(uint32_t count)
{
    if (count == 0 || count > free_frames)
        return 0;
    uint32_t run = 0;
    for (uint32_t p = 0; p < max_page; p++) {
        if (bit_get(p)) {
            run = 0;
            continue;
        }
        if (++run == count) {
            uint32_t base = p + 1 - count;
            for (uint32_t i = 0; i < count; i++)
                bit_set(base + i);
            free_frames -= count;
            return base * PAGE;
        }
    }
    return 0;
}

uint32_t pmm_alloc_frame(void)
{
    return pmm_alloc_frames(1);
}

void pmm_free_frames(uint32_t addr, uint32_t count)
{
    uint32_t p = addr / PAGE;
    for (uint32_t i = 0; i < count; i++) {
        if (p + i < max_page && bit_get(p + i)) {
            bit_clear(p + i);
            free_frames++;
        }
    }
}

void pmm_free_frame(uint32_t addr)
{
    pmm_free_frames(addr, 1);
}

uint64_t pmm_usable_bytes(void) { return usable_bytes; }

uint64_t pmm_free_bytes(void)
{
    return (uint64_t)free_frames * PAGE;
}

uint32_t pmm_page_size(void) { return PAGE; }

/* silence unused warning for total_frames if not exposed */
uint32_t pmm_total_frames(void) { return total_frames; }
