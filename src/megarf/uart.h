/* Interrupt-driven USART0 (PE0 = RXD0, PE1 = TXD0). */
#ifndef MEGARF_UART_H
#define MEGARF_UART_H
#include <stdint.h>

void uart_init(uint32_t baud);
void uart_putc(uint8_t c);                 /* blocks only when the TX ring is full */
void uart_write(const void *p, uint16_t n);
void uart_puts(const char *s);
void uart_puts_P(const char *s);           /* string in flash */
int16_t uart_getc(void);                   /* -1 when empty */
void uart_flush(void);

/* A console rate the UART hits within ~2 % at this F_CPU (U2X): 115200 at 16 MHz (+2.1 %),
 * else 38400 (8 MHz: +0.2 %). Override with -DCONSOLE_BAUD=... */
#ifndef CONSOLE_BAUD
#if F_CPU >= 16000000UL
#define CONSOLE_BAUD 115200UL
#else
#define CONSOLE_BAUD 38400UL
#endif
#endif

#endif
