/* zed: the application skeleton of a sleepy end device on a megaRF chip. It runs everything
 * a battery sensor needs besides its own measurements:
 *
 *   - start-up: board, clock, console (if the board has one), radio, IEEE address, the stack
 *   - joining: scans until a hub allows joining, retries quickly, follows the hub's short
 *     permit-join windows; resumes the saved network after a reset instead
 *   - rejoining and searching again when the hub removes the device or is lost
 *   - sleeping between polls (MCU in power-save on the 32 kHz crystal, radio off), waking for
 *     the stack and for the application's own work
 *   - factory reset without a console: 3 resets / power cycles in a row, each within 5 s
 *     (the device announces that it leaves, so the hub drops it)
 *   - a software watchdog, a serial console with the common keys, and settings in EEPROM
 *
 * The application describes its device (zb_device_t, see zb_zcl.h) and fills in a zed_app_t;
 * main() is then just zed_run(&app). See examples/temperature_sensor.
 *
 * Console keys handled here: j = leave + scan + join, s = scan only, q = stop/resume polling,
 * z = sleep on/off, r = rejoin now, R = trust-center rejoin now, f = leave the network (the
 * hub is told) and forget it, p = poll fast for 60 s (so the hub's commands reach the
 * sleeping device), i = info (+ fuses), o = off until reset (to measure the board's sleep
 * floor with USB unplugged), w = watchdog test (hangs). Other keys go to zed_app_t.key.
 *
 * The console is checked at start-up and after each nap: unplugged, the device carries on as
 * on battery (on the Sparrow a powered UART pin would otherwise feed the unpowered USB bridge).
 *
 * EEPROM: 0x20 IEEE address, 0x30 frame counter, 0x38 quick-reset counter, 0x40.. network
 * state (zb_stack.c), 0x200.. application settings (zed_settings_*). */
#ifndef ZED_H
#define ZED_H
#include <stdint.h>
#include <stdbool.h>
#include "zb_zcl.h"

#define AVR_ZIGBEE_VERSION "0.1.0"          /* = library.json */

typedef struct {
    /* the endpoint, its clusters and attributes */
    const zb_device_t *device;
    /* shown in the console banner */
    const char *name;
    /* the application's console keys, appended to the key list, e.g. "t=temperature";
     * may be NULL */
    const char *keys_help;

    /* network: only join this extended PAN ID (0: any network that allows joining) */
    uint64_t ext_pan;
    /* IEEE address (0: make up a random locally administered one, kept in EEPROM) */
    uint64_t ieee;

    /* All hooks may be NULL. They run in the main loop, never from an interrupt. */

    /* once, after the hardware is up and before the network starts: load settings, take a
     * first reading (so the first report isn't a placeholder) */
    void (*start)(void);
    /* every pass of the main loop, awake (the radio may be asleep). Returns how many ms it
     * can wait before it needs to run again: the device sleeps at most that long
     * (UINT32_MAX: no limit) */
    uint32_t (*task)(void);
    /* every pass while the radio is on (the supply monitor BATMON only runs then) */
    void (*radio_on)(void);
    /* joined: after a join, rejoin or resume. A good moment to report the battery state. */
    void (*joined)(void);
    /* a console key the library doesn't use; return false if unknown */
    bool (*key)(char c);
    /* key i: print application lines */
    void (*info)(void);
} zed_app_t;

/* Start up and run forever. */
void zed_run(const zed_app_t *app) __attribute__((noreturn));

/* true if a console is attached (board_console_present()); without one, printf output
 * is discarded */
bool zed_console(void);
/* Read a signed decimal number typed on the console (e.g. after a command letter); it ends
 * at a non-digit or after 1.5 s without input. false if no digits were typed. */
bool zed_console_number(int32_t *out);
/* print an IEEE address / extended PAN ID (little-endian bytes) as aa:bb:..:hh */
void zed_print_eui(const uint8_t le[8]);

/* Application settings in EEPROM (with a check byte): at most ZED_SETTINGS_MAX bytes.
 * load returns false (and leaves buf alone) if nothing valid of that size is stored. */
#define ZED_SETTINGS_MAX 64
bool zed_settings_load(void *buf, uint8_t len);
void zed_settings_save(const void *buf, uint8_t len);

#endif
