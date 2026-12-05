#ifndef DEVICE_H
#define DEVICE_H
#include <stdint.h>
#include "zb_zcl.h"

typedef struct {
    uint8_t  zcl_version, app_version, stack_version, hw_version, power_source;
    uint8_t  battery_voltage, battery_percent;
    uint32_t battery_alarm_state;  /* bit 0: below BatteryVoltageMinThreshold */
    uint16_t identify_time;
    int16_t  temperature, temperature_min, temperature_max;
    uint16_t temperature_tolerance;
} sensor_values_t;

extern sensor_values_t sensor;
extern const zb_device_t sensor_device;

/* The application writes sensor.temperature (0.01 °C); reporting picks the changes up. */

/* Call while awake: runs the Identify blink/countdown. Returns ms until it needs to run
 * again (UINT32_MAX when not identifying). */
uint32_t sensor_identify_task(void);

#endif
