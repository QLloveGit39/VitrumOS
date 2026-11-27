#pragma once
#include <stdint.h>

void kbd_init(void);
void mouse_init(void);
void kbd_irq(void);   /* IRQ1 */
void mouse_irq(void); /* IRQ12 */

int kbd_getc(void);   /* -1 if empty */
uint32_t kbd_events(void);

void mouse_get(int *x, int *y, int *buttons);
uint32_t mouse_packets(void);
uint32_t mouse_resyncs(void); /* bytes dropped while resyncing the stream */
