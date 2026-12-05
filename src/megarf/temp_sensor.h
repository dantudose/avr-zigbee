/* On-chip temperature sensor of the megaRF chips (datasheet, "Temperature Measurement"):
 * ADC channel MUX5:0 = 101001 with the internal 1.6 V reference, T = 1.13 * ADC - 272.8 °C.
 * It measures the die: ~1.13 °C per ADC step, uncalibrated (offset error of a few °C),
 * and a little above ambient while the CPU/radio are busy. */
#ifndef MEGARF_TEMP_SENSOR_H
#define MEGARF_TEMP_SENSOR_H
#include <stdint.h>

/* One measurement (16 conversions averaged, ~0.5 ms). Returns hundredths of °C;
 * *raw_sum (if not NULL) gets the sum of the 16 ADC values. The ADC is off afterwards. */
int16_t temp_sensor_read(uint16_t *raw_sum);

#endif
