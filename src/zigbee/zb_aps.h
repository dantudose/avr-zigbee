/* Zigbee APS layer: data, acknowledgements, link-key security, key-exchange commands. */
#ifndef ZB_APS_H
#define ZB_APS_H
#include <stdint.h>
#include <stdbool.h>
#include "zb_platform.h"

enum {
    ZB_APS_CMD_TRANSPORT_KEY = 0x05, ZB_APS_CMD_UPDATE_DEVICE = 0x06,
    ZB_APS_CMD_REQUEST_KEY = 0x08, ZB_APS_CMD_SWITCH_KEY = 0x09,
    ZB_APS_CMD_VERIFY_KEY = 0x0F, ZB_APS_CMD_CONFIRM_KEY = 0x10,
};
enum { ZB_KEYTYPE_NWK = 0x01, ZB_KEYTYPE_TC_LINK = 0x04 };

typedef struct {
    uint16_t src;              /* NWK source */
    uint8_t  src_ep, dst_ep;
    uint16_t cluster, profile;
    uint8_t  counter;
    uint8_t  bcast;            /* APS broadcast delivery or NWK broadcast destination */
    const uint8_t *payload;
    uint8_t  len;
} zb_apsde_ind_t;

/* Receive hook for ZDO and ZCL frames (set by zb_stack.c). */
extern void (*zb_aps_data_handler)(const zb_apsde_ind_t *ind);

void zb_aps_input(uint16_t nwk_src, uint8_t *a, uint8_t len, bool nwk_secured, bool nwk_bcast);
/* retransmissions of unacknowledged frames (call regularly) */
void zb_aps_task(void);
/* forget retransmissions and duplicate history (on join / leave) */
void zb_aps_reset(void);
/* frames still waiting for an APS ack */
uint8_t zb_aps_pending(void);

/* Data to dst (unicast, or a broadcast address 0xFFF8..0xFFFF) */
zb_tx_status_t zb_aps_data_req(uint16_t dst, uint8_t dst_ep, uint16_t cluster, uint16_t profile,
                               uint8_t src_ep, bool ack_req, const uint8_t *payload, uint8_t len);
/* Request-Key (TC link key), APS-secured with the current TC link key (ZigBeeAlliance09) */
zb_tx_status_t zb_aps_request_tclk(void);
/* Verify-Key for the unique TC link key we received */
zb_tx_status_t zb_aps_verify_tclk(void);

#endif
