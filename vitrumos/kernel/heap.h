#pragma once
#include <stdint.h>

void heap_init(void);
void *kmalloc(uint32_t n);
void kfree(void *p);
uint32_t heap_capacity(void);
uint32_t heap_used(void);
