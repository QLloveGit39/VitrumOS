#pragma once
#include <stdint.h>

void pmm_init(uint32_t mbi_addr);
uint32_t pmm_alloc_frame(void);
uint32_t pmm_alloc_frames(uint32_t count);
void pmm_free_frame(uint32_t addr);
void pmm_free_frames(uint32_t addr, uint32_t count);
uint64_t pmm_usable_bytes(void);
uint64_t pmm_free_bytes(void);
uint32_t pmm_page_size(void);
