#include "batmon.h"
#include <avr/io.h>
#include <avr/interrupt.h>

static volatile bool dipped;
static uint8_t vth;                         /* BATMON_VTH, high range: 2.55 V + 75 mV * vth */

/* The interrupt fires on the falling crossing only (tested): a rail that stays low gives one
 * interrupt, so batmon_dipped() also looks at the comparator level. */
ISR(BAT_LOW_vect)
{
    dipped = true;
    BATMON = (uint8_t)(_BV(BAT_LOW) | _BV(BATMON_HR) | vth);   /* clear flag, interrupt off */
}

void batmon_init(uint16_t threshold_mv)
{
    if (threshold_mv < 2550) threshold_mv = 2550;
    if (threshold_mv > 3675) threshold_mv = 3675;
    vth = (uint8_t)((threshold_mv - 2550) / 75);
    dipped = false;
    BATMON = (uint8_t)(_BV(BAT_LOW) | _BV(BAT_LOW_EN) | _BV(BATMON_HR) | vth);
}

uint16_t batmon_threshold_mv(void) { return (uint16_t)(2550 + 75u * vth); }

bool batmon_dipped(void)
{
    uint8_t s = SREG;
    cli();
    bool d = dipped || !(BATMON & _BV(BATMON_OK));   /* a transient dip, or low right now */
    dipped = false;
    BATMON = (uint8_t)(_BV(BAT_LOW) | _BV(BAT_LOW_EN) | _BV(BATMON_HR) | vth);
    SREG = s;
    return d;
}

bool batmon_ok_now(void) { return (BATMON & _BV(BATMON_OK)) != 0; }
