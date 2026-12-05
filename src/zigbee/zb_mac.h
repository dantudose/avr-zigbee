/* Minimal 802.15.4 MAC for a Zigbee end device (non-beacon network, indirect data).
 * Blocking calls on top of zb_platform.h. */
#ifndef ZB_MAC_H
#define ZB_MAC_H
#include <stdint.h>
#include <stdbool.h>
#include "zb_mac_frame.h"
#include "zb_platform.h"

/* aResponseWaitTime = 32 * aBaseSuperframeDuration (960 symbols) * 16 us */
#define ZB_MAC_RESPONSE_WAIT_MS 492
/* how long to listen for the indirect frame after an ACK with frame-pending set */
#define ZB_MAC_PENDING_WAIT_MS  60

typedef struct {
    uint8_t  ieee[8];          /* little-endian */
    uint16_t pan;
    uint16_t short_addr;       /* ZB_SHORT_NONE until associated */
    uint8_t  channel;
    zb_mac_addr_t parent;      /* coordinator we associated with */
    uint8_t  parent_ieee[8];   /* from the association response */
    uint8_t  seq;
} zb_mac_pib_t;

extern zb_mac_pib_t zb_mac;

typedef struct {
    zb_mac_hdr_t h;            /* payload points into buf */
    uint8_t len;
    int8_t  rssi;
    uint8_t lqi;
    uint8_t buf[127];
} zb_mac_frame_t;

typedef enum {
    ZB_ASSOC_SUCCESS   = 0x00,
    ZB_ASSOC_PAN_FULL  = 0x01,
    ZB_ASSOC_DENIED    = 0x02,
    ZB_ASSOC_NO_ACK    = 0xE9,     /* MAC status codes */
    ZB_ASSOC_NO_DATA   = 0xEB,
    ZB_ASSOC_CHANNEL_BUSY = 0xE1,
} zb_assoc_status_t;

void zb_mac_init(const uint8_t ieee_le[8]);

/* Active scan: beacon request on every channel in mask (bit n = channel n),
 * listen dwell_ms, call cb for every beacon heard. Returns the number of beacons. */
typedef void (*zb_scan_cb_t)(const zb_beacon_t *b, void *ctx);
uint8_t zb_mac_active_scan(uint32_t channel_mask, uint16_t dwell_ms, zb_scan_cb_t cb, void *ctx);

/* Associate with the coordinator that sent beacon b. On success the radio has
 * our new short address and zb_mac.short_addr is set. */
zb_assoc_status_t zb_mac_associate(const zb_beacon_t *b, uint8_t capability);

/* Data Request to the parent. ZB_TX_OK_PENDING means a frame is waiting:
 * fetch it with zb_mac_recv(f, ZB_MAC_PENDING_WAIT_MS). */
zb_tx_status_t zb_mac_poll(void);

/* Next data/command frame (ACKs and beacons skipped), waiting up to timeout_ms. */
bool zb_mac_recv(zb_mac_frame_t *f, uint16_t timeout_ms);

/* Data frame from our short address to dst (PAN-compressed). */
zb_tx_status_t zb_mac_send(uint16_t dst_short, const uint8_t *payload, uint8_t len, bool ack_req);

#endif
