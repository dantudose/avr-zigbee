#include "temp_sensor.h"
#include <avr/io.h>

#define N 16

/* ADC clock at most 500 kHz: 16 MHz / 32, 8 MHz / 16, ... */
#if F_CPU > 8000000UL
#define ADPS_BITS (_BV(ADPS2) | _BV(ADPS0))                  /* /32 */
#elif F_CPU > 4000000UL
#define ADPS_BITS _BV(ADPS2)                                 /* /16 */
#elif F_CPU > 2000000UL
#define ADPS_BITS (_BV(ADPS1) | _BV(ADPS0))                  /* /8 */
#else
#define ADPS_BITS _BV(ADPS1)                                 /* /4 */
#endif

static uint16_t convert(void)
{
    ADCSRA |= _BV(ADSC);
    while (ADCSRA & _BV(ADSC)) { }
    return ADC;
}

int16_t temp_sensor_read(uint16_t *raw_sum)
{
    ADCSRB = _BV(MUX5);                                     /* MUX5 before ADMUX: the ADMUX write applies both */
    ADMUX = _BV(REFS1) | _BV(REFS0) | 0x09;                 /* 1.6 V internal reference, MUX4:0 = 01001 */
    ADCSRA = _BV(ADEN) | ADPS_BITS;                         /* <= 500 kHz */
    /* ADEN switches on the analog supply (AVDD); wait for it and for the reference */
    for (uint16_t i = 0; i < 20000 && (ADCSRB & (_BV(AVDDOK) | _BV(REFOK))) != (_BV(AVDDOK) | _BV(REFOK)); i++) { }
    (void)convert();                                        /* first result after a channel change: discard */
    uint16_t sum = 0;
    for (uint8_t i = 0; i < N; i++) sum += convert();
    ADCSRA = 0;                                             /* ADC and AVDD off */
    if (raw_sum) *raw_sum = sum;
    /* hundredths of °C: 113 * (sum / N) - 27280 */
    return (int16_t)((int32_t)((113UL * sum) / N) - 27280);
}
