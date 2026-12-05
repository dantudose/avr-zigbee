/* 802.15.4 / Zigbee sniffer, for tools/sniff.py.
 *
 * Device -> host: SLIP-framed packets (END=0xC0) over USART0 at SNIFFER_BAUD.
 *   0x01 FRAME     ts_us:u32 ch:u8 rssi:i8 lqi:u8 flags:u8(bit0=FCS ok) psdu[len incl. FCS]
 *   0x02 LOG       ASCII text
 *   0x03 STATUS    ch:u8 mode:u8(0 fixed,1 hop) dropped:u16 uptime_ms:u32
 *   0x04 SCAN_DONE
 *   0x05 ED        16 x i8 dBm (channels 11..26)
 * Host -> device: ASCII lines
 *   c <11..26>   fix channel (saved to EEPROM)
 *   s            active scan: beacon request on every channel, 150 ms listen each
 *   h <ms>       hop all channels with <ms> dwell (h 0 stops)
 *   e            energy-detect scan
 *   i            status now
 * All values little-endian.
 */
#include <avr/io.h>
#include <avr/interrupt.h>
#include <avr/eeprom.h>
#include <avr/pgmspace.h>
#include <stdlib.h>
#include <string.h>
#include "board.h"
#include "clock.h"
#include "uart.h"
#include "radio.h"

#ifndef SNIFFER_BAUD
#define SNIFFER_BAUD CONSOLE_BAUD                /* 115200 at 16 MHz */
#endif

enum { PKT_FRAME = 1, PKT_LOG = 2, PKT_STATUS = 3, PKT_SCAN_DONE = 4, PKT_ED = 5 };
#define SLIP_END 0xC0
#define SLIP_ESC 0xDB
#define SLIP_ESC_END 0xDC
#define SLIP_ESC_ESC 0xDD

static uint8_t EEMEM ee_channel = 11;
static uint8_t channel;
static uint16_t hop_dwell_ms;
static uint32_t hop_t0, status_t0;
static uint8_t beacon_seq;

/* ---- SLIP output -------------------------------------------------------- */

static void slip_byte(uint8_t b)
{
    if (b == SLIP_END)      { uart_putc(SLIP_ESC); uart_putc(SLIP_ESC_END); }
    else if (b == SLIP_ESC) { uart_putc(SLIP_ESC); uart_putc(SLIP_ESC_ESC); }
    else uart_putc(b);
}
static void slip_begin(uint8_t type) { uart_putc(SLIP_END); slip_byte(type); }
static void slip_data(const void *p, uint8_t n) { const uint8_t *b = p; while (n--) slip_byte(*b++); }
static void slip_end(void) { uart_putc(SLIP_END); }

static void log_P(const char *s)
{
    slip_begin(PKT_LOG);
    char c;
    while ((c = (char)pgm_read_byte(s++))) slip_byte((uint8_t)c);
    slip_end();
}
#define LOG(s) log_P(PSTR(s))

static void log_num_P(const char *s, uint32_t v)
{
    char buf[11];
    uint8_t n = 0;
    do { buf[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    slip_begin(PKT_LOG);
    char c;
    while ((c = (char)pgm_read_byte(s++))) slip_byte((uint8_t)c);
    while (n) slip_byte((uint8_t)buf[--n]);
    slip_end();
}
#define LOGN(s, v) log_num_P(PSTR(s), (v))

static void send_status(void)
{
    uint16_t dropped = radio_rx_dropped();
    uint32_t up = clock_ms();
    uint8_t mode = hop_dwell_ms ? 1 : 0;
    slip_begin(PKT_STATUS);
    slip_data(&channel, 1);
    slip_data(&mode, 1);
    slip_data(&dropped, 2);
    slip_data(&up, 4);
    slip_end();
}

/* ---- radio -------------------------------------------------------------- */

static void forward_rx(void)
{
    radio_frame_t *f;
    while ((f = radio_rx_peek()) != NULL) {
        uint8_t flags = f->crc_ok ? 1 : 0;
        slip_begin(PKT_FRAME);
        slip_data(&f->ts_us, 4);
        slip_data(&f->channel, 1);
        slip_data(&f->rssi, 1);
        slip_data(&f->lqi, 1);
        slip_data(&flags, 1);
        slip_data(f->psdu, f->len);
        slip_end();
        radio_rx_pop();
        led_toggle();
    }
}

static void listen_ms(uint16_t ms)
{
    uint32_t t0 = clock_ms();
    while ((uint32_t)(clock_ms() - t0) < ms) forward_rx();
}

static void tune(uint8_t ch)
{
    radio_set_channel(ch);
    radio_rx_on();
}

static void active_scan(void)
{
    /* MAC beacon request: FCF 0x0803 (cmd, dst short, no src), seq, PAN ffff, addr ffff, cmd 7 */
    uint8_t req[8] = { 0x03, 0x08, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0x07 };
    uint8_t tx_ok = 0, tx_fail = 0, last_rc = 0;
    LOG("scan start");
    for (uint8_t ch = 11; ch <= 26; ch++) {
        tune(ch);
        req[2] = beacon_seq++;
        radio_tx_status_t rc = radio_tx(req, sizeof req, false);
        if (rc == RADIO_TX_OK) tx_ok++; else { tx_fail++; last_rc = rc; }
        listen_ms(150);
    }
    LOGN("scan beacon-req sent ok=", tx_ok);
    if (tx_fail) { LOGN("scan beacon-req FAILED n=", tx_fail); LOGN("last rc=", last_rc); }
    tune(channel);
    slip_begin(PKT_SCAN_DONE);
    slip_end();
}

static void ed_scan(void)
{
    int8_t lvl[16];
    for (uint8_t ch = 11; ch <= 26; ch++) {
        tune(ch);
        int8_t mx = -127;
        for (uint8_t i = 0; i < 32; i++) {          /* peak of 32 samples (~4 ms) */
            int8_t e = radio_ed_dbm();
            if (e > mx) mx = e;
        }
        lvl[ch - 11] = mx;
        forward_rx();
    }
    tune(channel);
    slip_begin(PKT_ED);
    slip_data(lvl, sizeof lvl);
    slip_end();
}

/* ---- commands ----------------------------------------------------------- */

static char line[24];
static uint8_t line_len;

static void handle_line(void)
{
    line[line_len] = 0;
    char *arg = line + 1;
    while (*arg == ' ') arg++;
    long v = atol(arg);

    switch (line[0]) {
    case 'c':
        if (v >= 11 && v <= 26) {
            hop_dwell_ms = 0;
            channel = (uint8_t)v;
            eeprom_update_byte(&ee_channel, channel);
            tune(channel);
        } else LOG("bad channel");
        send_status();
        break;
    case 's': active_scan(); break;
    case 'h':
        hop_dwell_ms = (v > 0 && v < 60000) ? (uint16_t)v : 0;
        if (!hop_dwell_ms) tune(channel);
        hop_t0 = clock_ms();
        send_status();
        break;
    case 'e': ed_scan(); break;
    case 'i': send_status(); break;
    case 0: break;
    default: LOG("? cmds: c <ch> | s | h <ms> | e | i");
    }
}

static void poll_uart(void)
{
    int16_t c;
    while ((c = uart_getc()) >= 0) {
        if (c == '\n' || c == '\r') { handle_line(); line_len = 0; }
        else if (line_len < sizeof line - 1) line[line_len++] = (char)c;
    }
}

int main(void)
{
    board_init();
    clock_init();
    uart_init(SNIFFER_BAUD);
    sei();

    channel = eeprom_read_byte(&ee_channel);
    if (channel < 11 || channel > 26) channel = 11;

    radio_init(RADIO_MODE_PROMISC);
    tune(channel);
    LOG("sparrow sniffer v1");
    send_status();

    for (;;) {
        forward_rx();
        poll_uart();

        uint32_t now = clock_ms();
        if (hop_dwell_ms && (uint32_t)(now - hop_t0) >= hop_dwell_ms) {
            hop_t0 = now;
            uint8_t ch = radio_get_channel() + 1;
            tune(ch > 26 ? 11 : ch);
        }
        if ((uint32_t)(now - status_t0) >= 5000) {
            status_t0 = now;
            send_status();
        }
    }
}
