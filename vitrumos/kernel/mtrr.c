/* ============================================================
 * VitrumOS - MTRR: write-combining for the linear framebuffer
 *
 * On real hardware the LFB is memory-mapped over PCIe. Reads are
 * uncached (~hundreds of cycles) and plain uncached writes go out
 * one dword per transaction, which is why a software renderer can
 * drop to single-digit fps. Marking the LFB range as WC lets the
 * CPU merge sequential writes into full cache lines.
 *
 * MTRR types: 0=UC 1=WC 4=WT 5=WP 6=WB
 * ============================================================ */
#include "mtrr.h"
#include "serial.h"

#define MTRR_CAP        0xFE /* IA32_MTRRCAP */
#define MTRR_DEF_TYPE   0x2FF
#define MTRR_PHYSBASE(i) (0x200u + (uint32_t)(i) * 2u)
#define MTRR_PHYSMASK(i) (0x201u + (uint32_t)(i) * 2u)

#define MTRR_TYPE_UC 0
#define MTRR_TYPE_WC 1
#define MTRR_TYPE_WB 6

int mtrr_wc_state = -1;

static inline uint64_t rdmsr(uint32_t msr){
    uint32_t lo, hi;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return ((uint64_t)hi << 32) | lo;
}

static inline void wrmsr(uint32_t msr, uint64_t v)
{
    __asm__ volatile("wrmsr" ::"c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}

static int have_msr(void)
{
    uint32_t a, b, c, d;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    (void)a;
    (void)b;
    (void)c;
    return (d >> 12) & 1; /* EDX bit 12: MTRR present */
}

int mtrr_var_count(void)
{
    if (!have_msr())
        return 0;
    return (int)(rdmsr(MTRR_CAP) & 0xFF);
}

/* region described by variable range i */
static void range_of(int i, uint32_t *base, uint32_t *size, int *type, int *valid)
{
    uint64_t b = rdmsr(MTRR_PHYSBASE(i));
    uint64_t m = rdmsr(MTRR_PHYSMASK(i));
    *valid = (int)((m >> 11) & 1);
    *type = (int)(b & 0xFF);
    uint32_t mask = (uint32_t)(m & 0xFFFFF000u);
    if (!mask) {
        *base = 0;
        *size = 0;
        return;
    }
    /* size = lowest set bit of the mask, extended */
    uint32_t bit = mask & (~mask + 1u);
    *size = bit ? bit : 0xFFFFFFFFu;
    *base = (uint32_t)(b & 0xFFFFFFFFu) & mask;
}

int mtrr_type_of(uint32_t addr)
{
    int n = mtrr_var_count();
    for (int i = 0; i < n; i++) {
        uint32_t b, s;
        int t, v;
        range_of(i, &b, &s, &t, &v);
        if (v && addr >= b && addr - b < s)
            return t;
    }
    return -1;
}

/* round [base,base+size) up to a single power-of-two aligned range */
static void align_range(uint32_t *base, uint32_t *size)
{
    uint32_t b = *base, s = *size;
    if (s < 0x1000u)
        s = 0x1000u;
    /* size -> next power of two */
    uint32_t p = 0x1000u;
    while (p < s)
        p <<= 1;
    s = p;
    /* base -> aligned down to size */
    uint32_t rb = b & ~(s - 1u);
    /* grow until it covers the original range */
    while ((uint64_t)rb + s < (uint64_t)b + *size) {
        s <<= 1;
        rb = b & ~(s - 1u);
    }
    *base = rb;
    *size = s;
}

static int mtrr_wc_impl(uint32_t base, uint32_t size)
{
    if (!have_msr()) {
        uint32_t a, b, c, d;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
        (void)a;
        (void)b;
        (void)c;
        serial_puts("mtrr: no MSR/MTRR support (cpuid1.edx=");
        serial_hex(d);
        serial_puts(")\n");
        return 0;
    }

    uint64_t cap = rdmsr(MTRR_CAP);
    if (!((cap >> 10) & 1)) { /* IA32_MTRRCAP.WC */
        serial_puts("mtrr: write-combining not supported\n");
        return 0;
    }

    int n = (int)(cap & 0xFF);

    /* make sure MTRRs are enabled */
    uint64_t def = rdmsr(MTRR_DEF_TYPE);
    if (!((def >> 11) & 1)) {
        def |= (1u << 11);
        wrmsr(MTRR_DEF_TYPE, def);
        serial_puts("mtrr: MTRR enable bit was off, set it\n");
    }

    uint32_t want_base = base, want_size = size;
    align_range(&want_base, &want_size);

    serial_puts("mtrr: want ");
    serial_hex(want_base);
    serial_puts("..+");
    serial_hex(want_size);
    serial_puts(" ranges=");
    serial_dec((uint32_t)n);
    serial_puts("\n");

    /* 1) an existing range covers the LFB: UC wins over WC, so retype it */
    int free_slot = -1;
    for (int i = 0; i < n; i++) {
        uint32_t b, s;
        int t, v;
        range_of(i, &b, &s, &t, &v);
        if (!v) {
            if (free_slot < 0)
                free_slot = i;
            continue;
        }
        int covers = (want_base >= b) &&
                     ((uint64_t)b + s >= (uint64_t)want_base + want_size);
        serial_puts("mtrr: range ");
        serial_dec((uint32_t)i);
        serial_puts(" base=");
        serial_hex(b);
        serial_puts(" size=");
        serial_hex(s);
        serial_puts(" type=");
        serial_dec((uint32_t)t);
        serial_puts(covers ? " (covers fb)\n" : "\n");
        if (covers) {
            if (t == MTRR_TYPE_WC) {
                serial_puts("mtrr: fb already write-combining\n");
                return 1;
            }
            if (t == MTRR_TYPE_UC) {
                uint64_t pb = rdmsr(MTRR_PHYSBASE(i));
                pb = (pb & ~0xFFull) | MTRR_TYPE_WC;
                wrmsr(MTRR_PHYSBASE(i), pb);
                __asm__ volatile("wbinvd");
                serial_puts("mtrr: retyped covering range UC -> WC\n");
                return 1;
            }
            /* WB range covering us: WC + WB already combines */
            serial_puts("mtrr: fb inside cached range, nothing to do\n");
            return 1;
        }
    }

    /* 2) program a fresh range */
    if (free_slot < 0) {
        serial_puts("mtrr: no free variable range\n");
        return 0;
    }
    uint64_t pb = (uint64_t)(want_base & 0xFFFFF000u) | MTRR_TYPE_WC;
    uint32_t mask_bits = ~(want_size - 1u) & 0xFFFFF000u;
    uint64_t pm = (uint64_t)mask_bits | (1ull << 11);
    wrmsr(MTRR_PHYSMASK(free_slot), 0); /* disable while reprogramming */
    wrmsr(MTRR_PHYSBASE(free_slot), pb);
    wrmsr(MTRR_PHYSMASK(free_slot), pm);
    __asm__ volatile("wbinvd");
    serial_puts("mtrr: programmed range ");
    serial_dec((uint32_t)free_slot);
    serial_puts(" as WC\n");
    return 1;
}


int mtrr_set_wc(uint32_t base, uint32_t size)
{
    int r = mtrr_wc_impl(base, size);
    mtrr_wc_state = r;
    return r;
}
