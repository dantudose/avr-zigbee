#include "sleep.h"
#include "clock.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/sleep.h>

#define T2_HZ       32                  /* 32768 Hz / 1024 */
#define BUSY        (_BV(TCN2UB) | _BV(OCR2AUB) | _BV(OCR2BUB) | _BV(TCR2AUB) | _BV(TCR2BUB))

static bool ok;
static volatile uint8_t wd_count, wd_limit;
static uint8_t wd_bits;                 /* TIMSK2 bits kept on outside sleep_ms() */

#define WD_MAGIC 0xD06Au
static uint16_t wd_mark __attribute__((section(".noinit")));   /* survives the jump to 0 */

ISR(TIMER2_COMPA_vect) { }

ISR(TIMER2_OVF_vect)
{
    if (!wd_limit || ++wd_count < wd_limit) return;
    /* hung: quiet every interrupt source we use, then start over like a reset */
    wd_mark = WD_MAGIC;
    TIMSK0 = 0; TIMSK1 = 0; TIMSK2 = 0; TIMSK3 = 0; TIMSK4 = 0; TIMSK5 = 0;
    UCSR0B = 0; UCSR1B = 0; ADCSRA = 0; EIMSK = 0; PCICR = 0; SPCR = 0; TWCR = 0;
    IRQ_MASK = 0;                       /* transceiver (radio_init resets it anyway) */
    BATMON = 0;
    asm volatile("jmp 0");
}

void watchdog_start(uint8_t periods)
{
    if (!ok) return;
    wd_count = 0;
    wd_limit = periods;
    TIFR2 = _BV(TOV2);
    wd_bits = _BV(TOIE2);
    TIMSK2 = wd_bits;
}

void watchdog_kick(void) { wd_count = 0; }

boot_cause_t boot_cause(void)
{
    uint8_t m = MCUSR;
    MCUSR = 0;
    bool soft = m == 0 && wd_mark == WD_MAGIC;
    wd_mark = 0;
    if (soft) return BOOT_SOFT_WATCHDOG;
    if (m & _BV(WDRF)) return BOOT_WATCHDOG_HW;
    if (m & _BV(BORF)) return BOOT_BROWN_OUT;
    if (m & _BV(EXTRF)) return BOOT_EXTERNAL;
    if (m & _BV(PORF)) return BOOT_POWER_ON;
    if (m & _BV(JTRF)) return BOOT_JTAG;
    return BOOT_UNKNOWN;
}

const char *boot_cause_name(boot_cause_t c)
{
    static const char *const n[] = { "power-on", "reset pin", "brown-out", "hardware watchdog",
                                     "JTAG", "software watchdog (hang)", "unknown" };
    return c <= BOOT_UNKNOWN ? n[c] : "?";
}

static bool wait_sync(uint8_t mask, uint16_t timeout_ms)
{
    uint32_t t0 = clock_ms();
    while (ASSR & mask)
        if ((uint32_t)(clock_ms() - t0) > timeout_ms) return false;
    return true;
}

bool sleep_init(void)
{
    TIMSK2 = 0;
    ASSR = _BV(AS2);                    /* clock Timer2 from the TOSC crystal */
    TCNT2 = 0;
    OCR2A = 0;
    OCR2B = 0;
    TCCR2A = 0;                         /* normal mode */
    TCCR2B = _BV(CS22) | _BV(CS21) | _BV(CS20);   /* /1024 -> 32 Hz, wraps every 8 s */
    /* the update-busy flags clear only if the crystal runs; give it 1 s to start */
    ok = wait_sync(BUSY, 1000);
    if (ok) {
        uint8_t t0 = TCNT2;
        uint32_t m = clock_ms();
        while ((uint32_t)(clock_ms() - m) < 100) { }
        ok = (uint8_t)(TCNT2 - t0) >= 2;   /* ~3 ticks expected in 100 ms */
    }
    TIFR2 = _BV(OCF2A) | _BV(OCF2B) | _BV(TOV2);
    if (!ok) { TCCR2B = 0; ASSR = 0; wd_limit = 0; }
    TIMSK2 = wd_bits;
    return ok;
}

bool sleep_available(void) { return ok; }

uint32_t sleep_ms(uint32_t ms)
{
    if (!ok) return 0;
    uint32_t total = 0;                 /* Timer2 ticks slept */
    uint32_t want = ms * T2_HZ / 1000;  /* ms < 2^32/32 always holds for our callers */
    while (total + 2 <= want) {
        wd_count = 0;                   /* asleep counts as alive */
        uint32_t left = want - total;
        uint8_t n = left > 240 ? 240 : (uint8_t)left;   /* < 256: one compare per wrap */
        if (!wait_sync(_BV(OCR2AUB) | _BV(TCR2AUB), 100)) { ok = false; break; }
        uint8_t t0 = TCNT2;
        OCR2A = (uint8_t)(t0 + n);
        /* the compare value must be in the timer before we sleep */
        if (!wait_sync(_BV(OCR2AUB), 100)) { ok = false; break; }
        TIFR2 = _BV(OCF2A);
        TIMSK2 = (uint8_t)(_BV(OCIE2A) | wd_bits);
        set_sleep_mode(SLEEP_MODE_PWR_SAVE);
        cli();
        sleep_enable();
        sei();
        sleep_cpu();
        sleep_disable();
        TIMSK2 = wd_bits;
        /* TCNT2 reads stale until one TOSC cycle passed after wake-up: write a
         * register and wait for its update to go through */
        TCCR2A = 0;
        if (!wait_sync(_BV(TCR2AUB), 100)) { ok = false; break; }
        total += (uint8_t)(TCNT2 - t0);
    }
    uint32_t slept = total * 1000 / T2_HZ;
    clock_advance_ms(slept);
    return slept;
}
