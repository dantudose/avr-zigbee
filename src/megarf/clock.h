/* Free-running time base on Timer1: 4 us resolution at 16 MHz, 32-bit microseconds
 * (wraps every ~71.6 min) and 32-bit milliseconds (wraps after 49.7 days).
 * Timer1 stops in power-save sleep: the sleep code adds the slept time to the
 * millisecond clock with clock_advance_ms() (microseconds are not adjusted). */
#ifndef MEGARF_CLOCK_H
#define MEGARF_CLOCK_H
#include <stdint.h>

void clock_init(void);
uint32_t clock_us(void);
uint32_t clock_ms(void);
void clock_delay_ms(uint16_t ms);
void clock_advance_ms(uint32_t ms);

#endif
