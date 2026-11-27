/* ============================================================
 * VitrumOS - kernel heap: free-list over contiguous pages
 * from the PMM. First-fit with splitting; no coalescing (M2).
 * ============================================================ */
#include "heap.h"
#include "pmm.h"

#define SEG_FRAMES 32u /* 128 KiB per growth segment */
#define ALIGN8(x) (((x) + 7u) & ~7u)

typedef struct blk {
    uint32_t size; /* usable bytes */
    struct blk *next;
} blk_t;

static blk_t *free_list;
static uint32_t cap, used;
static int grow_failed;

static void heap_grow(void)
{
    uint32_t base = pmm_alloc_frames(SEG_FRAMES);
    if (!base) {
        grow_failed = 1;
        return;
    }
    blk_t *b = (blk_t *)(uintptr_t)base;
    b->size = SEG_FRAMES * pmm_page_size() - (uint32_t)sizeof(blk_t);
    b->next = free_list;
    free_list = b;
    cap += SEG_FRAMES * pmm_page_size();
}

void heap_init(void)
{
    free_list = 0;
    cap = used = 0;
    grow_failed = 0;
    heap_grow();
}

void *kmalloc(uint32_t n)
{
    n = ALIGN8(n);
    if (n == 0)
        return 0;

    for (int attempt = 0; attempt < 64; attempt++) {
        blk_t **pp = &free_list;
        while (*pp) {
            blk_t *b = *pp;
            if (b->size >= n) {
                if (b->size >= n + (uint32_t)sizeof(blk_t) + 16u) {
                    blk_t *rest = (blk_t *)((uint8_t *)b + sizeof(blk_t) + n);
                    rest->size = b->size - n - (uint32_t)sizeof(blk_t);
                    rest->next = b->next;
                    *pp = rest;
                    b->size = n;
                } else {
                    *pp = b->next;
                }
                used += b->size + (uint32_t)sizeof(blk_t);
                return (uint8_t *)b + sizeof(blk_t);
            }
            pp = &b->next;
        }
        grow_failed = 0;
        heap_grow();
        if (grow_failed)
            return 0;
    }
    return 0;
}

void kfree(void *p)
{
    if (!p)
        return;
    blk_t *b = (blk_t *)((uint8_t *)p - sizeof(blk_t));
    b->next = free_list;
    free_list = b;
    if (used >= b->size + (uint32_t)sizeof(blk_t))
        used -= b->size + (uint32_t)sizeof(blk_t);
}

uint32_t heap_capacity(void) { return cap; }
uint32_t heap_used(void) { return used; }
