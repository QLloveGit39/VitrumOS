#pragma once
#include <stdint.h>

typedef struct {
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax; /* pusha layout */
    uint32_t int_no, err, eip, cs, eflags;
} isr_regs_t;

void idt_init(void);
void isr_dispatch(isr_regs_t *r);
