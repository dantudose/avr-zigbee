/* Sparrow boards (the author's own design; few were made).
 *
 * Sparrow v4.2 (BOARD_SPARROW_V42), from docs/boards/sparrow-v4.2/sparrow_V2brd.sch/.brd
 * (schematic and PCB netlists cross-checked; table: docs/boards/sparrow-v4.2/PINOUT.md):
 *  MCU      ATmega128RFA1 (QFN64), 16 MHz crystal, 32.768 kHz crystal on TOSC1/TOSC2
 *  Console  USART0 PE0=RXD0 / PE1=TXD0 -> FT231XS USB-serial; FT231X DTR -> RESET (auto-reset)
 *  LED      D10 = PB6, active HIGH (330R, LED to GND). LED1/LED2 are the FT231X TX/RX LEDs.
 *  Headers  D0/RX=PD2 (RXD1)  D1/TX=PD3 (TXD1)  SCL=PD0  SDA=PD1
 *           D2=PE5 D3=PE6 D4=PB2 D5=PB3 D6=PE4 D7=PE7 D8=PB4 D9=PB7 D10=PB6 D13=PB1
 *           A0..A7 = PF0..PF7 (A4..A7 share JTAG TCK/TMS/TDO/TDI)
 *  Power    USB -> NCP1117-3.3; battery (IN_BAT / holder) -> TLV61225 boost -> 3V3
 *  No on-board sensors. Bootloader ATmegaBOOT (stk500v1) at 57600.
 *
 * Sparrow V (BOARD_SPARROW_V), from docs/boards/sparrow-v/sparrow_V1.sch (table:
 * docs/boards/sparrow-v/PINOUT.md): ATmega644RFR2 (64 KB flash, 8 KB RAM, 2 KB EEPROM),
 * 16 MHz + 32.768 kHz crystals, FT231XS on USART0 (PE0/PE1) with DTR auto-reset, LED4 on PB7
 * active high (330R to GND), same USB/battery power path as v4.2, no on-board sensors.
 * Bootloader ATmegaBOOT at 57600. */
#ifndef BOARD_SPARROW_H
#define BOARD_SPARROW_H

#include <avr/io.h>
#include <stdbool.h>
#include <util/delay.h>

#if defined(BOARD_SPARROW_V)
#if !defined(__AVR_ATmega644RFR2__)
#error "BOARD_SPARROW_V needs board_build.mcu = atmega644rfr2"
#endif
#define BOARD_NAME "Sparrow V"
#define LED_MASK _BV(PB7)
#else
#if !defined(__AVR_ATmega128RFA1__)
#error "BOARD_SPARROW_V42 needs board_build.mcu = atmega128rfa1"
#endif
#define BOARD_NAME "Sparrow v4.2"
#define LED_MASK _BV(PB6)
#endif

static inline void led_on(void)     { PORTB |= LED_MASK; }
static inline void led_off(void)    { PORTB &= (uint8_t)~LED_MASK; }
static inline void led_toggle(void) { PINB = LED_MASK; }
static inline uint8_t led_is_on(void) { return (PORTB & LED_MASK) != 0; }

static inline void board_init(void)
{
    PRR0 = 0;                                /* after a software restart: modules back on */
    PRR1 = 0;
    led_off();
    DDRB |= LED_MASK;
}

/* The console's USB-serial bridge (FT231X) runs from USB only (VUSB) and drives its TXD (our
 * PE0 = RXD0) high when idle. Without USB, PE0 is held near ground by the unpowered chip's
 * clamp diodes. Call with USART0 off. */
static inline bool board_console_present(void)
{
    PORTE &= (uint8_t)~_BV(PE0);             /* PE0 input, no pull-up */
    DDRE &= (uint8_t)~_BV(PE0);
    _delay_ms(2);
    return (PINE & _BV(PE0)) != 0;
}

/* No console: anything driven high on PE1 (TXD0 idles high) would leak into the unpowered
 * FT231X, so PE1 is driven low and USART0 powered down. */
static inline void board_console_park(void)
{
    PORTE &= (uint8_t)~_BV(PE1);
    DDRE |= _BV(PE1);
    PRR0 |= _BV(PRUSART0);
}

#endif
