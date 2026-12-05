/* Supply monitor of the megaRF transceiver (BATMON): compares the supply (EVDD) with a
 * threshold and latches a dip in an interrupt. On a board powered straight from its battery
 * the threshold is the battery voltage. Behind a boost converter (the Sparrow) the rail stays
 * at 3.3 V until the cell can no longer supply the load (about 1.0 V on an alkaline cell, peaks
 * during TX first), so a dip means "battery nearly empty", with no level before that.
 * The monitor works only while the transceiver is awake (not in SLEEP). */
#ifndef MEGARF_BATMON_H
#define MEGARF_BATMON_H
#include <stdint.h>
#include <stdbool.h>

/* Arm the monitor; threshold in mV, 2550..3675 (75 mV steps, rounded down). */
void batmon_init(uint16_t threshold_mv);
uint16_t batmon_threshold_mv(void);
/* true if the rail dipped below the threshold since the last call (interrupt on the falling
 * crossing) or is below it now; re-arms the monitor */
bool batmon_dipped(void);
/* comparator right now: true while the rail is above the threshold */
bool batmon_ok_now(void);

#endif
