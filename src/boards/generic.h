/* A bare megaRF chip (BOARD_GENERIC): any ATmega128RFA1 / ATmega*RFR2 board without its own
 * board file. Options (build flags):
 *   -DBOARD_LED_PORT=B -DBOARD_LED_BIT=6   a status LED, active high, on PB6 (default: none)
 *   -DBOARD_LED_ACTIVE_LOW                 the LED lights when the pin is low
 *   -DBOARD_NO_CONSOLE                     leave USART0 off (nothing listens on it)
 * Without BOARD_NO_CONSOLE the console on USART0 is always on: printf works, but the UART
 * stays powered. The examples need the transceiver's 16 MHz crystal (every megaRF board has
 * it) and a 32.768 kHz crystal on TOSC1/TOSC2 to sleep; without the latter they run awake. */
#ifndef BOARD_GENERIC_H
#define BOARD_GENERIC_H

#include <avr/io.h>
#include <stdbool.h>

#define BOARD_NAME "generic megaRF"

#if defined(BOARD_LED_PORT) && defined(BOARD_LED_BIT)
#define BOARD_CAT_(a, b) a##b
#define BOARD_CAT(a, b)  BOARD_CAT_(a, b)
#define LED_PORT_REG BOARD_CAT(PORT, BOARD_LED_PORT)
#define LED_DDR_REG  BOARD_CAT(DDR, BOARD_LED_PORT)
#define LED_PIN_REG  BOARD_CAT(PIN, BOARD_LED_PORT)
#define LED_MASK     _BV(BOARD_LED_BIT)
#if defined(BOARD_LED_ACTIVE_LOW)
static inline void led_on(void)  { LED_PORT_REG &= (uint8_t)~LED_MASK; }
static inline void led_off(void) { LED_PORT_REG |= LED_MASK; }
static inline uint8_t led_is_on(void) { return (LED_PORT_REG & LED_MASK) == 0; }
#else
static inline void led_on(void)  { LED_PORT_REG |= LED_MASK; }
static inline void led_off(void) { LED_PORT_REG &= (uint8_t)~LED_MASK; }
static inline uint8_t led_is_on(void) { return (LED_PORT_REG & LED_MASK) != 0; }
#endif
static inline void led_toggle(void) { LED_PIN_REG = LED_MASK; }
static inline void board_led_init(void) { led_off(); LED_DDR_REG |= LED_MASK; }
#else
static inline void led_on(void)  { }
static inline void led_off(void) { }
static inline void led_toggle(void) { }
static inline uint8_t led_is_on(void) { return 0; }
static inline void board_led_init(void) { }
#endif

static inline void board_init(void)
{
    PRR0 = 0;                                /* after a software restart: modules back on */
    PRR1 = 0;
    board_led_init();
}

static inline void board_console_release(void) { }

static inline bool board_console_present(void)
{
#if defined(BOARD_NO_CONSOLE)
    return false;
#else
    return true;
#endif
}

static inline void board_console_park(void) { PRR0 |= _BV(PRUSART0); }

#endif
