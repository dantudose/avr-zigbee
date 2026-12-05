/* Board selection: build with one BOARD_* flag. A board file provides:
 *
 *   BOARD_NAME                       a string for logs
 *   led_on / led_off / led_toggle / led_is_on   one status LED (no-ops if there is none)
 *   board_init()                     called first in main(): power-reduction off, LED pin
 *   board_console_release()          USART0 off (asleep, or before the check below): put its
 *                                    pins where an unpowered adapter draws nothing and a
 *                                    powered one stays idle
 *   board_console_present()          true if the console (USART0) has something listening;
 *                                    called with USART0 off, at least ~70 ms after release
 *                                    (zed checks at start-up and after each nap, so a console
 *                                    unplugged while running is noticed)
 *   board_console_park()             no console: put the USART pins / module in their
 *                                    lowest-power state
 *
 * To add a board: copy the closest file, adjust it, and add it below. */
#ifndef BOARD_H
#define BOARD_H

#if defined(BOARD_SPARROW_V42) || defined(BOARD_SPARROW_V)
#include "sparrow.h"
#elif defined(BOARD_GENERIC)
#include "generic.h"
#else
#error "no board selected: build with -DBOARD_<NAME> (see src/boards/board.h)"
#endif

#endif
