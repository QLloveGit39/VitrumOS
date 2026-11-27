#pragma once
#include <stdint.h>

void timer_init(uint32_t hz);
uint32_t timer_hz(void);
uint32_t timer_ticks(void);
void timer_irq(void);
void rtc_time(int *hour, int *minute, int *second);
