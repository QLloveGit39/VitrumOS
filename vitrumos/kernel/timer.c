/* VitrumOS - PIT channel 0, periodic 1000 Hz ticks */
#include "timer.h"
#include "io.h"

#define PIT_CH0 0x40
#define PIT_CMD 0x43
#define PIT_FREQ 1193182u

static volatile uint32_t ticks;
static uint32_t hz_set;

void timer_init(uint32_t hz)
{
    hz_set = hz;
    uint32_t div = PIT_FREQ / hz;
    if (div > 65535u)
        div = 65535u;
    outb(PIT_CMD, 0x36); /* ch0, lo/hi, mode 3 square wave */
    outb(PIT_CH0, (uint8_t)(div & 0xFF));
    outb(PIT_CH0, (uint8_t)((div >> 8) & 0xFF));
}

uint32_t timer_hz(void)
{
    return hz_set;
}

uint32_t timer_ticks(void)
{
    return ticks;
}

void timer_irq(void)
{
    ticks++;
}

/* ---------- CMOS real-time clock ---------- */
static uint8_t rtc_reg(uint8_t reg)
{
    outb(0x70, reg);
    return inb(0x71);
}

static uint8_t bcd2bin(uint8_t v)
{
    return (uint8_t)((v & 0x0F) + ((v >> 4) * 10));
}

void rtc_time(int *hour, int *minute, int *second)
{
    for (int i = 0; i < 100000 && (rtc_reg(0x0A) & 0x80); i++)
        ; /* wait for the RTC update cycle to finish */
    uint8_t sec = rtc_reg(0x00);
    uint8_t min = rtc_reg(0x02);
    uint8_t hr = rtc_reg(0x04);
    uint8_t stat = rtc_reg(0x0B);
    if (!(stat & 0x04)) { /* BCD mode */
        sec = bcd2bin(sec);
        min = bcd2bin(min);
        hr = (uint8_t)(hr & 0x80 ? (hr & 0x7F) : hr);
        hr = bcd2bin(hr);
    }
    if (!(stat & 0x02)) /* 12h mode */
        hr = (uint8_t)(hr & 0x7F);
    *second = sec;
    *minute = min;
    *hour = hr;
}
