/* Integrated 802.15.4 transceiver driver for the megaRF family (ATmega128RFA1,
 * ATmega644RFR2 / 1284RFR2 / 2564RFR2 / 64RFR2 / 128RFR2 / 256RFR2). The register map,
 * frame buffer and TRX24_* interrupts are the same across the family.
 *
 * Two operating modes:
 *  - RADIO_MODE_PROMISC: basic RX_ON, every frame delivered (bad FCS included,
 *    flagged). Used by the sniffer.
 *  - RADIO_MODE_AACK: RX_AACK_ON with hardware address filtering and auto-ACK;
 *    TX through TX_ARET (CSMA-CA + retries + ACK wait). Used by the Zigbee stack.
 */
#ifndef MEGARF_RADIO_H
#define MEGARF_RADIO_H

#include <stdint.h>
#include <stdbool.h>

#define RADIO_MAX_PSDU 127

typedef struct {
    uint32_t ts_us;     /* SFD reception time, clock_us() base */
    uint8_t  len;       /* PSDU length including the 2-byte FCS */
    uint8_t  channel;
    int8_t   rssi;      /* dBm, from ED measurement of this frame */
    uint8_t  lqi;
    uint8_t  crc_ok;
    uint8_t  psdu[RADIO_MAX_PSDU];
} radio_frame_t;

typedef enum {
    RADIO_MODE_PROMISC = 0,
    RADIO_MODE_AACK    = 1,
} radio_mode_t;

typedef enum {
    RADIO_TX_OK = 0,
    RADIO_TX_OK_PENDING = 1,       /* ACK received with frame-pending bit set */
    RADIO_TX_CHANNEL_BUSY = 3,
    RADIO_TX_NO_ACK = 5,
    RADIO_TX_INVALID = 7,
    RADIO_TX_TIMEOUT = 0x80,
} radio_tx_status_t;

void radio_init(radio_mode_t mode);
void radio_set_mode(radio_mode_t mode);
bool radio_set_channel(uint8_t ch);          /* 11..26 */
uint8_t radio_get_channel(void);
void radio_set_tx_power(uint8_t tx_pwr);     /* PHY_TX_PWR.TX_PWR: 0 = +3.5 dBm .. 15 = -16.5 dBm */
void radio_set_addr(uint16_t pan_id, uint16_t short_addr, const uint8_t ieee_le[8]);

void radio_rx_on(void);                      /* RX_ON or RX_AACK_ON depending on mode */
void radio_off(void);                        /* TRX_OFF */
void radio_sleep(void);                      /* lowest power, registers kept */
void radio_wake(void);                       /* back to TRX_OFF; call radio_rx_on() after */

/* Send a PSDU (without FCS; hardware appends it). Blocking.
 * want_aret=false: single shot, no CSMA, no ACK handling (sniffer probes).
 * want_aret=true : CSMA-CA + automatic retries; ACK requested if FCF says so.
 * Returns to receive state afterwards. */
radio_tx_status_t radio_tx(const uint8_t *psdu, uint8_t len, bool want_aret);

/* RX queue (filled from the RX_END interrupt). */
radio_frame_t *radio_rx_peek(void);           /* NULL if empty */
void radio_rx_pop(void);
uint16_t radio_rx_dropped(void);             /* frames lost because the queue was full */

int8_t radio_ed_dbm(void);                   /* one energy-detect sample on current channel */
uint8_t radio_random_byte(void);             /* from PHY_RSSI.RND_VALUE, needs RX on */

#endif
