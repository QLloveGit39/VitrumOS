#pragma once
#include <stdint.h>

void pic_remap(void);
void pic_eoi(uint32_t irq);
void pic_unmask(uint32_t irq);
void pic_mask(uint32_t irq);
