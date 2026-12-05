/* zed.h: start-up, joining, sleeping, quick reset, console and settings for a sleepy end
 * device. Build flag -DZED_QUICK_RESET_ON_USB: count quick resets with a console attached too
 * (on boards where opening the port resets the chip, as on the Sparrow: for testing). */
#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/eeprom.h>
#include <avr/pgmspace.h>
#include <avr/boot.h>
#include <avr/sleep.h>
#include <stdio.h>
#include <string.h>
#include "zed.h"
#include "board.h"
#include "clock.h"
#include "uart.h"
#include "radio.h"
#include "sleep.h"
#include "zb_mac.h"
#include "zb_nwk.h"
#include "zb_stack.h"

#define CHANNEL_MASK   0x07FFF800UL           /* 11..26 */
#define SCAN_DWELL_MS  200
#define WATCH_DWELL_MS 300                    /* one beacon request on our network's channel */
#define PAIR_WINDOW_MS 300000UL               /* no console: search this long, then power down */
#define FULL_SCAN_MS   30000UL                /* while watching one channel, rescan all this often */
#define REASSOC_MS     10000UL
#define JOIN_ATTEMPTS  40
#define AWAKE_MS       30000UL                /* console: stay awake this long after a key */
#define QUICK_RESET_MS 5000UL
#define CONSOLE_SETTLE_MS 100                /* start-up: TXD0 released this long before the check */
#define NAP_MIN_MS     70                     /* sleep_ms() works in 31.25 ms ticks, 2 at least */
#define WAKE_MS        60000UL                /* key p: poll fast this long */

#define EE_EUI_MAGIC   0x5A
#define EE_EUI_ADDR    ((uint8_t *)0x20)      /* magic + 8 bytes */
#define EE_RESETS      ((uint8_t *)0x38)      /* quick-reset counter */
#define EE_SETTINGS    ((uint8_t *)0x200)     /* magic, length, check, data */
#define EE_SET_MAGIC   0xA7

uint32_t port_load_fc(void);                 /* zb_port.c */

static const zed_app_t *app;
static bool usb;                             /* console available */
static bool paused, sleep_on, radio_up = true;
static uint32_t slept_total, sleeps, awake_until, radio_wakes;

/* ---- console ---------------------------------------------------------------------- */

static int put(char c, FILE *f) { (void)f; if (c == '\n') uart_putc('\r'); uart_putc((uint8_t)c); return 0; }
static int put_null(char c, FILE *f) { (void)c; (void)f; return 0; }
static FILE out = FDEV_SETUP_STREAM(put, NULL, _FDEV_SETUP_WRITE);
static FILE out_null = FDEV_SETUP_STREAM(put_null, NULL, _FDEV_SETUP_WRITE);

/* Console only if the board says something is listening (e.g. its USB-serial bridge is
 * powered); otherwise the UART pins are parked and printf goes into the void. */
static bool console_init(void)
{
    UCSR0B = 0;                              /* a bootloader may leave USART0 on */
    board_console_release();
    clock_delay_ms(CONSOLE_SETTLE_MS);       /* a bridge the bootloader half-powered runs down */
    if (board_console_present()) {
        uart_init(CONSOLE_BAUD);
        stdout = &out;
        return true;
    }
    board_console_park();
    stdout = &out_null;
    return false;
}

bool zed_console(void) { return usb; }

/* Asleep the console is deaf anyway: USART0 off and its pins released, so that nothing feeds
 * a USB-serial bridge that was unplugged meanwhile. */
static void console_sleep(void)
{
    uart_flush();
    clock_delay_ms(1);                       /* last character out of the shift register */
    UCSR0B = 0;
    board_console_release();
}

/* After a nap: the console back, or for good if it was unplugged (then the board runs as on
 * battery: pins parked, no output). */
static void console_wake(void)
{
    if (board_console_present()) { uart_init(CONSOLE_BAUD); return; }
    usb = false;
    board_console_park();
    stdout = &out_null;
}

static int16_t getc_console(void) { return usb ? uart_getc() : -1; }

bool zed_console_number(int32_t *out_v)
{
    int32_t v = 0;
    bool neg = false, any = false;
    uint32_t t0 = clock_ms();
    while ((uint32_t)(clock_ms() - t0) < 1500) {
        int16_t c = getc_console();
        if (c < 0) { if (!usb) break; continue; }
        t0 = clock_ms();
        if (c == '-' && !any && !neg) { neg = true; continue; }
        if (c >= '0' && c <= '9' && v < 100000000L) { v = v * 10 + (c - '0'); any = true; continue; }
        break;
    }
    if (any) *out_v = neg ? -v : v;
    return any;
}

void zed_print_eui(const uint8_t le[8])
{
    for (int8_t i = 7; i >= 0; i--) printf_P(i ? PSTR("%02x:") : PSTR("%02x"), le[i]);
}

/* ---- settings --------------------------------------------------------------------- */

static uint8_t check(const uint8_t *p, uint8_t n)
{
    uint8_t c = 0x5A;
    while (n--) c = (uint8_t)((c << 1 | c >> 7) ^ *p++);
    return c;
}

bool zed_settings_load(void *buf, uint8_t len)
{
    uint8_t tmp[ZED_SETTINGS_MAX];
    if (len > ZED_SETTINGS_MAX) return false;
    if (eeprom_read_byte(EE_SETTINGS) != EE_SET_MAGIC || eeprom_read_byte(EE_SETTINGS + 1) != len)
        return false;
    eeprom_read_block(tmp, EE_SETTINGS + 3, len);
    if (eeprom_read_byte(EE_SETTINGS + 2) != check(tmp, len)) return false;
    memcpy(buf, tmp, len);
    return true;
}

void zed_settings_save(const void *buf, uint8_t len)
{
    if (len > ZED_SETTINGS_MAX) return;
    eeprom_update_byte(EE_SETTINGS, 0xFF);   /* invalid while half written */
    eeprom_update_block(buf, EE_SETTINGS + 3, len);
    eeprom_update_byte(EE_SETTINGS + 1, len);
    eeprom_update_byte(EE_SETTINGS + 2, check(buf, len));
    eeprom_update_byte(EE_SETTINGS, EE_SET_MAGIC);
}

/* ---- identity --------------------------------------------------------------------- */

/* the app's address, else a random locally administered one, kept in EEPROM */
static void load_eui(uint8_t le[8])
{
    if (app->ieee) {
        uint64_t v = app->ieee;
        for (uint8_t i = 0; i < 8; i++) { le[i] = (uint8_t)v; v >>= 8; }
        return;
    }
    if (eeprom_read_byte(EE_EUI_ADDR) == EE_EUI_MAGIC) {
        eeprom_read_block(le, EE_EUI_ADDR + 1, 8);
        return;
    }
    for (uint8_t i = 0; i < 8; i++) le[i] = radio_random_byte();
    le[7] = (uint8_t)((le[7] & ~0x01) | 0x02);         /* unicast, locally administered */
    eeprom_write_block(le, EE_EUI_ADDR + 1, 8);
    eeprom_write_byte(EE_EUI_ADDR, EE_EUI_MAGIC);
}

/* ---- scanning and joining ---------------------------------------------------------- */

typedef struct { zb_beacon_t best; uint8_t have, home; } pick_t;   /* home: channel our network is on */

static bool ext_pan_ok(const zb_beacon_t *b)
{
    if (!app->ext_pan) return true;
    uint64_t v = 0;
    for (int8_t i = 7; i >= 0; i--) v = (v << 8) | b->ext_pan[i];
    return v == app->ext_pan;
}

static void on_beacon(const zb_beacon_t *b, void *ctx)
{
    pick_t *pk = ctx;
    printf_P(PSTR("  beacon ch%u pan 0x%04x from "), b->channel, b->pan);
    if (b->coord.mode == ZB_ADDR_SHORT) printf_P(PSTR("0x%04x"), b->coord.short_addr);
    else zed_print_eui(b->coord.ext);
    printf_P(PSTR(" %ddBm lqi %u"), b->rssi, b->lqi);
    if (b->zigbee) {
        printf_P(PSTR(" zb pro=%u stack=%u depth=%u permit=%u rcap=%u edcap=%u upd=%u ext "),
                 b->proto_ver, b->stack_profile, b->depth, b->permit_join, b->router_cap,
                 b->ed_cap, b->update_id);
        zed_print_eui(b->ext_pan);
    }
    bool ours = b->zigbee && b->stack_profile == 2 && b->ed_cap && ext_pan_ok(b);
    if (ours) pk->home = b->channel;
    bool ok = ours && b->permit_join;
    printf_P(ok ? PSTR("  <- joinable\n") : PSTR("\n"));
    if (ok && (!pk->have || b->lqi > pk->best.lqi)) { pk->best = *b; pk->have = 1; }
}

static bool scan(pick_t *pk)
{
    memset(pk, 0, sizeof *pk);
    printf_P(PSTR("scan 11..26, %u ms per channel\n"), SCAN_DWELL_MS);
    uint8_t n = zb_mac_active_scan(CHANNEL_MASK, SCAN_DWELL_MS, on_beacon, pk);
    printf_P(PSTR("scan done: %u beacons, %S\n"), n,
             pk->have ? PSTR("joinable network found") : PSTR("nothing joinable"));
    return pk->have;
}

/* one beacon request on ch; quiet unless a beacon comes back */
static bool scan_one(pick_t *pk, uint8_t ch)
{
    memset(pk, 0, sizeof *pk);
    zb_mac_active_scan(1UL << ch, WATCH_DWELL_MS, on_beacon, pk);
    return pk->have;
}

/* Scan + join, retrying. A hub opens permit-join in short windows (SmartThings: 20 s, often
 * closed again after 6-10 s) and answers only some beacon requests, so once our network has
 * been seen (permit-join closed or not) its channel gets a beacon request about every
 * second; a full scan still runs every 30 s. A failed association is normal on a marginal
 * link: retry. The hub offers the network key on only a few polls after associating; if all
 * are lost, associate again at once while permit-join is known to be open (a joinable beacon
 * or a granted association < REASSOC_MS ago) rather than wait for a beacon. Any key aborts.
 * Without a console the search ends after PAIR_WINDOW_MS. */
static void join(void)
{
    uint32_t t_start = clock_ms(), t_full = 0;
    uint8_t home = 0, attempt = 0;
    bool told = false, again = false;
    zb_beacon_t open_b = {0};                   /* last network seen with permit-join on... */
    uint32_t t_open = 0;                        /* ...and when it was last known to be open */
    for (;;) {
        pick_t pk;
        bool ok;
        if (again && (uint32_t)(clock_ms() - t_open) < REASSOC_MS) {
            memset(&pk, 0, sizeof pk);
            pk.best = open_b; pk.have = 1; pk.home = home;
            ok = true;
        } else {
            bool full = !home || (uint32_t)(clock_ms() - t_full) >= FULL_SCAN_MS;
            if (full) t_full = clock_ms();
            ok = full ? scan(&pk) : scan_one(&pk, home);
            if (ok) { open_b = pk.best; t_open = clock_ms(); }
        }
        again = false;
        if (pk.home && pk.home != home) {
            home = pk.home;
            printf_P(PSTR("our network is on ch%u: asking it for a beacon every second\n"), home);
        }
        watchdog_kick();
        if (getc_console() >= 0) { led_off(); printf_P(PSTR("aborted\n")); return; }
        if (!usb && (uint32_t)(clock_ms() - t_start) > PAIR_WINDOW_MS) { led_off(); return; }
        if (!ok) {
            if (!told) { printf_P(PSTR("waiting for permit-join: Add device in the app\n")); told = true; }
            led_toggle();
            clock_delay_ms(home ? 700 : 2000);
            continue;
        }
        attempt++;
        printf_P(PSTR("join attempt %u: pan 0x%04x on ch%u...\n"), attempt, pk.best.pan, pk.best.channel);
        zb_stack_factory_reset();
        uint32_t t0 = clock_ms();
        zb_stack_join(&pk.best);
        zb_state_t last = zb_stack_state();
        while (last == ZB_ST_WAIT_NWK_KEY || last == ZB_ST_WAIT_TCLK || last == ZB_ST_WAIT_CONFIRM) {
            watchdog_kick();
            zb_stack_task();
            last = zb_stack_state();
        }
        printf_P(PSTR("join attempt %u finished in %lu ms: %s, short 0x%04x, fc %lu\n"), attempt,
                 (unsigned long)(clock_ms() - t0), zb_stack_state_name(last), zb_mac.short_addr,
                 (unsigned long)zb_nib.out_fc);
        if (last == ZB_ST_JOINED) { led_off(); paused = false; return; }
        if (attempt >= JOIN_ATTEMPTS) break;
        again = zb_mac.short_addr != ZB_SHORT_NONE;   /* association granted: permit-join open */
        if (again) t_open = clock_ms();
        told = false;
    }
    led_off();
    printf_P(PSTR("giving up; press j to try again\n"));
}

/* ---- power ------------------------------------------------------------------------ */

static void radio_up_now(void)
{
    if (radio_up) return;
    radio_wake();
    radio_rx_on();
    radio_up = true;
    radio_wakes++;
}

/* Nothing to do without a network and no console, or the o key: power-down, only a reset
 * wakes us (Timer2 and the 32 kHz oscillator stop too; ~1 uA plus the regulator and the BOD). */
static void off_until_reset(void)
{
    printf_P(PSTR("powering down until reset\n"));
    if (usb) { console_sleep(); board_console_park(); }
    led_off();
    radio_up_now();
    radio_sleep();
    ADCSRA = 0;
    cli();
    set_sleep_mode(SLEEP_MODE_PWR_DOWN);
    sleep_enable();
    for (;;) sleep_cpu();                  /* interrupts off: only a reset ends this */
}

/* Power down the MCU (and the radio) until the stack or the application needs us (at most
 * max_ms). The radio stays asleep after the nap: the main loop wakes it when the stack needs
 * to run, so the application's own wake-ups (e.g. sampling) don't wake it. */
static void nap(uint32_t max_ms)
{
    uint32_t now = clock_ms();
    if (!sleep_on || (int32_t)(awake_until - now) > 0) return;
    zb_state_t st = zb_stack_state();
    if (st != ZB_ST_JOINED && st != ZB_ST_REJOINING) return;
    uint32_t ms = zb_stack_sleep_ms();
    if (ms > max_ms) ms = max_ms;
    if (ms < NAP_MIN_MS) return;
    if (radio_up) {
        radio_sleep();
        radio_up = false;
    }
    if (usb) console_sleep();
    slept_total += sleep_ms(ms);
    sleeps++;
    if (usb) console_wake();
}

/* A reset / power cycle within QUICK_RESET_MS of the previous start counts; the third one
 * in a row asks for a factory reset. The count is cleared once we've run QUICK_RESET_MS. */
static bool quick_reset_count(boot_cause_t why)
{
    uint8_t n = eeprom_read_byte(EE_RESETS);
    if (n == 0xFF || (why != BOOT_POWER_ON && why != BOOT_EXTERNAL && why != BOOT_BROWN_OUT)) n = 0;
    n++;
    eeprom_update_byte(EE_RESETS, n);
    return n >= 3;
}

/* ---- console commands ---------------------------------------------------------------- */

static void print_fuses(void)
{
    uint8_t lo = boot_lock_fuse_bits_get(GET_LOW_FUSE_BITS);
    uint8_t hi = boot_lock_fuse_bits_get(GET_HIGH_FUSE_BITS);
    uint8_t ex = boot_lock_fuse_bits_get(GET_EXTENDED_FUSE_BITS);
    /* BODLEVEL = efuse bits 2:0, 111 = off; the BOD can't be switched off in sleep */
    printf_P(PSTR("fuses: low 0x%02x high 0x%02x ext 0x%02x, brown-out detector %S\n"), lo, hi, ex,
             (ex & 0x07) == 0x07 ? PSTR("off") : PSTR("ON (costs ~20 uA in sleep)"));
}

static void info(void)
{
    printf_P(PSTR("state %s, pan 0x%04x ch%u short 0x%04x parent 0x%04x, fc %lu, sleep %S (%S), "
                  "slept %lu s in %lu naps, %lu radio wakes, up %lu s\n"),
             zb_stack_state_name(zb_stack_state()), zb_mac.pan, zb_mac.channel, zb_mac.short_addr,
             zb_mac.parent.short_addr, (unsigned long)zb_nib.out_fc, sleep_on ? PSTR("on") : PSTR("off"),
             sleep_available() ? PSTR("32 kHz ok") : PSTR("no 32 kHz crystal"),
             (unsigned long)(slept_total / 1000), (unsigned long)sleeps, (unsigned long)radio_wakes,
             (unsigned long)(clock_ms() / 1000));
    print_fuses();
    if (app->info) app->info();
}

static bool on_network(void)
{
    zb_state_t st = zb_stack_state();
    return st == ZB_ST_JOINED || st == ZB_ST_RESUMING || st == ZB_ST_REJOINING;
}

static void key(char c)
{
    switch (c) {
    case 'j': if (on_network()) zb_stack_leave(); join(); break;
    case 's': { pick_t pk; scan(&pk); if (zb_stack_resume()) printf_P(PSTR("back on the network\n")); break; }
    case 'q': paused = !paused; printf_P(paused ? PSTR("polling stopped\n") : PSTR("polling\n")); break;
    case 'z':
        sleep_on = !sleep_on && sleep_available();
        printf_P(sleep_on ? PSTR("sleep on\n") : PSTR("sleep off\n"));
        break;
    case 'r': zb_stack_rejoin(); break;
    case 'R': zb_stack_tc_rejoin(); break;
    case 'f': zb_stack_leave(); led_off(); printf_P(PSTR("press j to join\n")); break;
    case 'p':
        /* a sleepy device hears the hub only when it polls, and the parent keeps a message
         * for it ~7.7 s: wake it like this before removing or reconfiguring it in the app.
         * The console stays awake too (it is deaf while asleep), so p again extends it. */
        zb_stack_activity(WAKE_MS);
        awake_until = clock_ms() + WAKE_MS;
        printf_P(PSTR("polling every %u ms for %lu s\n"), ZB_POLL_FAST_MS, WAKE_MS / 1000);
        break;
    case 'i': info(); break;
    case 'o':
        /* the board's floor: unplug USB, the battery current is then everything but the MCU
         * and radio (~1 uA): regulators, leakage, the BOD */
        printf_P(PSTR("off (MCU power-down, radio asleep): unplug USB and measure, reset to restart\n"));
        off_until_reset();
        break;
    case 'w': printf_P(PSTR("hanging with interrupts on...\n")); for (;;) { } break;
    default:
        if (!app->key || !app->key(c)) {
            if (c > ' ') printf_P(PSTR("unknown key '%c'\n"), c);
        }
    }
}

static void joined(void)
{
    if (app->joined) app->joined();
}

/* ---- main loop ---------------------------------------------------------------------- */

void zed_run(const zed_app_t *a)
{
    app = a;
    boot_cause_t why = boot_cause();
    board_init();
    clock_init();
    sei();
    usb = console_init();
    led_on();                                /* one short blink: alive */
    clock_delay_ms(50);
    led_off();
    radio_init(RADIO_MODE_PROMISC);
    radio_rx_on();
    clock_delay_ms(20);

    uint8_t eui[8];
    load_eui(eui);
    uint32_t fc = port_load_fc();
    zb_stack_init(eui, fc);
    if (app->start) app->start();
    zb_zcl_init(app->device);
    printf_P(PSTR("\n%s (avr-zigbee " AVR_ZIGBEE_VERSION ") on " BOARD_NAME ", ieee "),
             app->name ? app->name : "end device");
    zed_print_eui(eui);
    printf_P(PSTR(" frame counter %lu\nkeys: j=join s=scan q=stop/resume polling z=sleep r=rejoin "
                  "R=TC rejoin f=leave + forget p=poll fast 60 s i=info o=off w=watchdog test %s\n"),
             (unsigned long)fc, app->keys_help ? app->keys_help : "");
    sleep_on = sleep_init();
    printf_P(sleep_on ? PSTR("32 kHz crystal running: sleep enabled, software watchdog on\n")
                      : PSTR("32 kHz crystal not running: sleep and watchdog disabled\n"));
    printf_P(PSTR("started by: %s\n"), boot_cause_name(why));
    watchdog_start(4);                       /* 24..32 s without a kick: restart */

    /* without a console: 3 quick resets / power cycles = factory reset */
#ifdef ZED_QUICK_RESET_ON_USB
    bool counting = true;
#else
    bool counting = !usb;
    if (usb) eeprom_update_byte(EE_RESETS, 0);
#endif
    if (counting && quick_reset_count(why)) {
        printf_P(PSTR("3 quick resets: factory reset\n"));
        for (uint8_t i = 0; i < 20; i++) { led_toggle(); clock_delay_ms(50); }
        eeprom_update_byte(EE_RESETS, 0);
        counting = false;
        if (zb_stack_resume()) zb_stack_leave();   /* tell the hub, then forget */
        else zb_stack_factory_reset();
    }
    if (zb_stack_resume()) printf_P(PSTR("network restored from EEPROM\n"));
    else join();
    if (!usb && zb_stack_state() != ZB_ST_JOINED && zb_stack_state() != ZB_ST_RESUMING) {
        printf_P(PSTR("not on a network: "));
        off_until_reset();
    }
    zb_state_t last = zb_stack_state();
    if (last == ZB_ST_JOINED) joined();
    if (usb) {
        awake_until = clock_ms() + AWAKE_MS;   /* time to type a key after opening the console */
        printf_P(PSTR("console open for 30 s (each key: 30 s more), then sleeping\n"));
    } else {
        awake_until = clock_ms();
    }
    for (;;) {
        watchdog_kick();
        if (counting && clock_ms() > QUICK_RESET_MS) { counting = false; eeprom_update_byte(EE_RESETS, 0); }
        uint32_t app_ms = app->task ? app->task() : UINT32_MAX;
        int16_t c = getc_console();
        if (c >= 0) {
            awake_until = clock_ms() + AWAKE_MS;
            radio_up_now();
            key((char)c);
        }
        if (!paused && (radio_up || zb_stack_sleep_ms() == 0)) {
            radio_up_now();
            zb_stack_task();
        }
        if (radio_up && app->radio_on) app->radio_on();
        if (zb_stack_state() != last) {
            last = zb_stack_state();
            radio_up_now();
            /* (re)joined, e.g. after a battery swap: e.g. tell the hub the battery state now */
            if (last == ZB_ST_JOINED) joined();
            if (last == ZB_ST_LEFT || last == ZB_ST_FAILED) {
                /* removed from the hub (or lost it): search again, like a reset sensor */
                printf_P(PSTR("%s: searching for a network again\n"), zb_stack_state_name(last));
                clock_delay_ms(3000);
                join();
                last = zb_stack_state();
                if (last == ZB_ST_JOINED) joined();
                else if (!usb) { printf_P(PSTR("not on a network: ")); off_until_reset(); }
            }
        }
        if (!paused) nap(app_ms);
    }
}
