/* What the portable Zigbee core needs from the board (implemented per platform:
 * src/megarf/zb_port.c on the AVR megaRF chips, a simulator for host tests). */
#ifndef ZB_PLATFORM_H
#define ZB_PLATFORM_H
#include <stdint.h>
#include <stdbool.h>

typedef enum {
    ZB_TX_OK = 0,
    ZB_TX_OK_PENDING,      /* ACK received with frame-pending set */
    ZB_TX_NO_ACK,
    ZB_TX_BUSY,            /* CSMA-CA failed */
    ZB_TX_ERROR,
} zb_tx_status_t;

typedef struct {
    const uint8_t *psdu;   /* without FCS */
    uint8_t len;
    int8_t  rssi;
    uint8_t lqi;
} zb_rx_frame_t;

/* Transmit with CSMA-CA; waits for an ACK (with retries) if the FCF requests one. */
zb_tx_status_t zb_plat_tx(const uint8_t *psdu, uint8_t len);
/* Next received frame with a valid FCS, or false. Release it with zb_plat_rx_done(). */
bool zb_plat_rx(zb_rx_frame_t *f);
void zb_plat_rx_done(void);
void zb_plat_set_channel(uint8_t ch);
/* promisc = true: receive everything (scanning). false: hardware address filter + auto-ACK. */
void zb_plat_set_promisc(bool promisc);
void zb_plat_set_addr(uint16_t pan, uint16_t short_addr, const uint8_t ieee_le[8]);
uint32_t zb_plat_ms(void);
uint8_t zb_plat_rand(void);
/* Outgoing security frame counters up to 'limit' may be used: store it so that after a
 * reset the stack starts at or above it (frame counters must never repeat). */
void zb_plat_persist_fc(uint32_t limit);
/* Non-volatile storage for the network state (a few hundred bytes). */
void zb_plat_nv_read(uint16_t off, void *buf, uint16_t len);
void zb_plat_nv_write(uint16_t off, const void *buf, uint16_t len);

#endif
