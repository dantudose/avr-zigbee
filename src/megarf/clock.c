#include "clock.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/atomic.h>

/* Timer1 at clk/64: at 16 MHz 250 kHz (4 us/tick), overflowing every 65536 ticks = 262.144 ms;
 * at 8 MHz 8 us/tick, 524.288 ms. Milliseconds are accumulated per overflow so they wrap at
 * 2^32 like a plain counter (ticks/250 would wrap at 2^32/250 after 4.8 h and break interval
 * arithmetic). F_CPU must divide 64 MHz: 16, 8, 4, 2 or 1 MHz. */
#if (64000000UL % F_CPU) != 0 || F_CPU > 16000000UL
#error "clock.c: F_CPU must be 16, 8, 4, 2 or 1 MHz"
#endif
#define US_PER_TICK (64000000UL / F_CPU)
#define OVF_US      (65536UL * US_PER_TICK)
#define OVF_MS      ((uint32_t)(OVF_US / 1000UL))          /* 262 at 16 MHz */
#define OVF_REM_US  ((uint16_t)(OVF_US % 1000UL))          /* 144 at 16 MHz */
static volatile uint16_t ovf_hi;   /* Timer1 overflows: bits 16..31 of the tick count */
static volatile uint32_t ms_base;  /* ms at the last overflow (plus sleep time) */
static volatile uint16_t us_rem;   /* sub-ms remainder of ms_base, 0..999 us */

ISR(TIMER1_OVF_vect)
{
    ovf_hi++;
    uint32_t m = ms_base + OVF_MS;
    uint16_t r = us_rem + OVF_REM_US;
    if (r >= 1000) { r -= 1000; m++; }
    ms_base = m;
    us_rem = r;
}

void clock_init(void)
{
    TCCR1A = 0;
    TCCR1B = _BV(CS11) | _BV(CS10);   /* clk/64 */
    TCNT1 = 0;
    TIFR1 = _BV(TOV1);
    TIMSK1 = _BV(TOIE1);
}

static uint32_t ticks(void)
{
    uint16_t hi, lo;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        lo = TCNT1;
        hi = ovf_hi;
        /* overflow happened but its ISR hasn't run yet */
        if ((TIFR1 & _BV(TOV1)) && lo < 0x8000) hi++;
    }
    return ((uint32_t)hi << 16) | lo;
}

uint32_t clock_us(void) { return ticks() * US_PER_TICK; }

uint32_t clock_ms(void)
{
    uint16_t lo, rem;
    uint32_t base;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        lo = TCNT1;
        base = ms_base;
        rem = us_rem;
        if ((TIFR1 & _BV(TOV1)) && lo < 0x8000) {      /* pending overflow */
            base += OVF_MS;
            rem += OVF_REM_US;
            if (rem >= 1000) { rem -= 1000; base++; }
        }
    }
    return base + ((uint32_t)lo * US_PER_TICK + rem) / 1000u;
}

void clock_advance_ms(uint32_t ms)
{
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { ms_base += ms; }
}

void clock_delay_ms(uint16_t ms)
{
    uint32_t t0 = clock_ms();
    while ((uint32_t)(clock_ms() - t0) < ms) { }
}
