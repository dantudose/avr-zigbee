#include "uart.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/pgmspace.h>

#define TX_SIZE 1024u   /* power of two */
#define RX_SIZE 64u

static uint8_t tx_buf[TX_SIZE];
static volatile uint16_t tx_head, tx_tail;
static uint8_t rx_buf[RX_SIZE];
static volatile uint8_t rx_head, rx_tail;

void uart_init(uint32_t baud)
{
    /* U2X: baud = F_CPU / (8 * (UBRR + 1)); 115200 -> 16 (+2.1%), 250k -> 7, 500k -> 3, 1M -> 1 (exact) */
    uint16_t ubrr = (uint16_t)((F_CPU + baud * 4u) / (baud * 8u) - 1u);
    UBRR0 = ubrr;
    UCSR0A = _BV(U2X0);
    UCSR0C = _BV(UCSZ01) | _BV(UCSZ00);    /* 8N1 */
    UCSR0B = _BV(RXEN0) | _BV(TXEN0) | _BV(RXCIE0);
}

ISR(USART0_UDRE_vect)
{
    if (tx_head == tx_tail) {
        UCSR0B &= (uint8_t)~_BV(UDRIE0);
        return;
    }
    UDR0 = tx_buf[tx_tail];
    tx_tail = (tx_tail + 1u) & (TX_SIZE - 1u);
}

ISR(USART0_RX_vect)
{
    uint8_t c = UDR0;
    uint8_t n = (uint8_t)((rx_head + 1u) & (RX_SIZE - 1u));
    if (n != rx_tail) { rx_buf[rx_head] = c; rx_head = n; }
}

void uart_putc(uint8_t c)
{
    uint16_t n = (tx_head + 1u) & (TX_SIZE - 1u);
    while (n == tx_tail) { }          /* wait for room (UDRE ISR drains) */
    tx_buf[tx_head] = c;
    tx_head = n;
    UCSR0B |= _BV(UDRIE0);
}

void uart_write(const void *p, uint16_t n)
{
    const uint8_t *b = p;
    while (n--) uart_putc(*b++);
}

void uart_puts(const char *s) { while (*s) uart_putc((uint8_t)*s++); }

void uart_puts_P(const char *s)
{
    char c;
    while ((c = (char)pgm_read_byte(s++))) uart_putc((uint8_t)c);
}

int16_t uart_getc(void)
{
    if (rx_head == rx_tail) return -1;
    uint8_t c = rx_buf[rx_tail];
    rx_tail = (uint8_t)((rx_tail + 1u) & (RX_SIZE - 1u));
    return c;
}

void uart_flush(void)
{
    while (tx_head != tx_tail) { }
    while (!(UCSR0A & _BV(TXC0)) && (UCSR0B & _BV(UDRIE0))) { }
}
