/* A battery temperature sensor on any megaRF board. The library (zed.h) joins, sleeps,
 * rejoins and runs the console; this file adds the measurements:
 *
 * Temperature: the chip's on-chip sensor (die temperature), sampled every 10 s with the
 * radio asleep, smoothed. Calibrate with the console: c<hundredths of °C>, e.g. c-150, kept
 * in EEPROM; -DZED_TEMP_OFFSET_CENTI sets the default.
 * Battery: 100 % until the transceiver's supply monitor (BATMON) sees the supply rail dip
 * below 3.0 V in 3 separate 10 s windows (on the Sparrow: the boost converter can no longer
 * hold up 3.3 V from the cell); then 10 % / BatteryAlarmState bit 0, latched until reset.
 *
 * Console keys added here: t = temperature reading, c<n> = temperature offset in 0.01 °C
 * (c alone shows it), b = battery alarm test (threshold 3.675 V, above the rail <-> 3.0 V).
 * Build flags: ZED_EXT_PAN (join only that network), ZED_IEEE (fixed address). */
#include <avr/pgmspace.h>
#include <stdio.h>
#include "zed.h"
#include "clock.h"
#include "temp_sensor.h"
#include "batmon.h"
#include "device.h"

#define SAMPLE_MS        10000UL
#define BATMON_MV        3000             /* below the Sparrow's 3.3 V rail; on a board without a
                                             regulator: the battery's "empty" voltage */
#define BATMON_TEST_MV   3675             /* above the rail: forces the alarm (key b) */
#define BAT_LOW_WINDOWS  3                /* 10 s windows with a dip before alarming */

#ifndef ZED_TEMP_OFFSET_CENTI
#define ZED_TEMP_OFFSET_CENTI 0
#endif

static struct { int16_t temp_offset; } settings = { ZED_TEMP_OFFSET_CENTI };

/* ---- temperature ------------------------------------------------------------------- */

static int32_t temp_ema_x16;              /* smoothed temperature, 0.01 °C x 16 */
static bool temp_have;
static uint32_t t_sample;

/* Sample the on-chip sensor into sensor.temperature. One ADC step is 1.13 °C, so the
 * reported value is smoothed (EMA, 1/4 per 10 s sample) and rounded to 0.1 °C, which keeps
 * single-step noise from triggering the hub's 0.5 °C report threshold. */
static void sample_temperature(bool verbose)
{
    uint16_t raw;
    int16_t t = (int16_t)(temp_sensor_read(&raw) + settings.temp_offset);
    if (!temp_have) { temp_ema_x16 = (int32_t)t * 16; temp_have = true; }
    else temp_ema_x16 += ((int32_t)t * 16 - temp_ema_x16) / 4;
    int32_t c = temp_ema_x16 / 16;
    sensor.temperature = (int16_t)((c >= 0 ? c + 5 : c - 5) / 10 * 10);
    t_sample = clock_ms();
    if (verbose)
        printf_P(PSTR("temperature: adc %u.%02u (sum %u), now %d.%02u C, reported %d.%02u C (offset %d)\n"),
                 raw / 16, (raw % 16) * 100 / 16, raw, t / 100, (uint16_t)(t < 0 ? -t : t) % 100,
                 sensor.temperature / 100, (uint16_t)(sensor.temperature < 0 ? -sensor.temperature : sensor.temperature) % 100,
                 settings.temp_offset);
}

static void set_temp_offset(void)
{
    int32_t v;
    if (!zed_console_number(&v)) {
        printf_P(PSTR("offset %d (0.01 C); set with e.g. c-150\n"), settings.temp_offset);
        return;
    }
    if (v < -10000 || v > 10000) { printf_P(PSTR("offset out of range\n")); return; }
    settings.temp_offset = (int16_t)v;
    zed_settings_save(&settings, sizeof settings);
    temp_have = false;                    /* restart the smoothing with the new offset */
    printf_P(PSTR("offset set to %d (0.01 C)\n"), settings.temp_offset);
}

/* ---- battery ------------------------------------------------------------------------ */

static uint8_t bat_dip_windows;
static uint16_t bat_dips_total;
static bool bat_low;
static uint32_t t_bat;

static void report_battery(void) { zb_zcl_report_now(ZCL_CLUSTER_POWER, 0x0021); }

/* while the radio is awake (BATMON only runs then), at most once per 10 s: count the
 * windows in which the rail dipped */
static void battery_check(void)
{
    if ((uint32_t)(clock_ms() - t_bat) < SAMPLE_MS) return;
    t_bat = clock_ms();
    if (!batmon_dipped()) return;
    bat_dips_total++;
    if (bat_low || ++bat_dip_windows < BAT_LOW_WINDOWS) return;
    bat_low = true;
    sensor.battery_percent = 20;          /* 10 % (half-percent units) */
    sensor.battery_voltage = 24;          /* 2.4 V: "low" on a 3 V coin-cell scale */
    sensor.battery_alarm_state |= 1;      /* BatteryMinThreshold */
    printf_P(PSTR("battery: supply dipped below %u mV in %u windows -> battery low\n"),
             batmon_threshold_mv(), bat_dip_windows);
    report_battery();                     /* an alarm shouldn't wait for the minimum interval */
}

/* ---- hooks for zed ---------------------------------------------------------------- */

static void start(void)
{
    batmon_init(BATMON_MV);
    zed_settings_load(&settings, sizeof settings);
    sample_temperature(false);            /* before reporting starts: no stale first report */
    t_bat = clock_ms();
}

static uint32_t task(void)
{
    if ((uint32_t)(clock_ms() - t_sample) >= SAMPLE_MS) sample_temperature(false);
    uint32_t to_sample = SAMPLE_MS - (clock_ms() - t_sample);
    if (to_sample > SAMPLE_MS) to_sample = 0;
    uint32_t to_identify = sensor_identify_task();
    return to_sample < to_identify ? to_sample : to_identify;
}

static bool key(char c)
{
    switch (c) {
    case 't': sample_temperature(true); return true;
    case 'c': set_temp_offset(); sample_temperature(true); return true;
    case 'b':
        batmon_init(batmon_threshold_mv() < BATMON_TEST_MV ? BATMON_TEST_MV : BATMON_MV);
        printf_P(PSTR("battery monitor threshold %u mV%S\n"), batmon_threshold_mv(),
                 batmon_threshold_mv() >= BATMON_TEST_MV ? PSTR(" (test: alarm in ~30 s)") : PSTR(""));
        return true;
    }
    return false;
}

static void info(void)
{
    printf_P(PSTR("battery: %S, monitor %u mV, rail %S now, %u dips seen\n"),
             bat_low ? PSTR("LOW") : PSTR("ok"), batmon_threshold_mv(),
             batmon_ok_now() ? PSTR("above") : PSTR("BELOW"), bat_dips_total);
    sample_temperature(true);
}

int main(void)
{
    static const zed_app_t app = {
        .device = &sensor_device,
        .name = "temperature sensor",
        .keys_help = "t=temperature c<n>=temp offset b=battery alarm test",
#ifdef ZED_EXT_PAN
        .ext_pan = ZED_EXT_PAN,
#endif
#ifdef ZED_IEEE
        .ieee = ZED_IEEE,
#endif
        .start = start,
        .task = task,
        .radio_on = battery_check,
        .joined = report_battery,          /* e.g. after a battery swap: clear the alarm now */
        .key = key,
        .info = info,
    };
    zed_run(&app);
}
