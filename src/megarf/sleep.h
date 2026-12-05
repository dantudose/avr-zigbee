/* Power-save sleep with a timed wake-up from Timer2, which runs asynchronously on the
 * board's 32.768 kHz crystal (TOSC1/TOSC2). Timer1 (clock.c) stops while asleep;
 * sleep_ms() adds the slept time to clock_ms(). The caller puts the radio to sleep first
 * and flushes the UART. The console is deaf while asleep (a pin-change wake-up on RXD0,
 * PE0/PCINT8, didn't fire in power-save on the Sparrow). */
#ifndef MEGARF_SLEEP_H
#define MEGARF_SLEEP_H
#include <stdint.h>
#include <stdbool.h>

/* Start Timer2 on the 32 kHz crystal; false if the crystal doesn't oscillate. */
bool sleep_init(void);
bool sleep_available(void);
/* Sleep up to ms (31.25 ms resolution). Returns the ms slept (also added to the clock). */
uint32_t sleep_ms(uint32_t ms);

/* Software watchdog on Timer2's 8 s wrap (free: the timer runs anyway). The hardware WDT
 * isn't used because some bootloaders (ATmegaBOOT, on the Sparrow) don't clear it after a
 * watchdog reset, so the board would reset-loop inside the bootloader. If watchdog_kick() isn't called for `periods` wraps
 * (sleeping counts as kicked), every interrupt source is switched off and the firmware
 * starts over from address 0. Catches hangs with interrupts enabled. Needs sleep_init(). */
void watchdog_start(uint8_t periods);
void watchdog_kick(void);
/* Call first thing in main(): why we (re)started. Clears MCUSR, so a later software
 * restart (MCUSR still 0) can be told apart from a real reset. */
typedef enum { BOOT_POWER_ON, BOOT_EXTERNAL, BOOT_BROWN_OUT, BOOT_WATCHDOG_HW, BOOT_JTAG,
               BOOT_SOFT_WATCHDOG, BOOT_UNKNOWN } boot_cause_t;
boot_cause_t boot_cause(void);
const char *boot_cause_name(boot_cause_t c);

#endif
