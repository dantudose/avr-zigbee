/* Zigbee NWK layer for an end device: everything goes through the parent. */
#ifndef ZB_NWK_H
#define ZB_NWK_H
#include <stdint.h>
#include <stdbool.h>
#include "zb_mac.h"

#define ZB_NWK_BCAST_ALL     0xFFFF
#define ZB_NWK_BCAST_RXON    0xFFFD
#define ZB_NWK_BCAST_ROUTERS 0xFFFC
#define ZB_NWK_RADIUS        30
#define ZB_FC_BLOCK          1024      /* frame counters reserved per EEPROM write */

enum { ZB_NWK_DATA = 0, ZB_NWK_CMD = 1 };
enum {
    ZB_NWK_F_DISCOVER = 0x01,          /* discover route (TH01 sets it on unicasts) */
    ZB_NWK_F_EXT_DST  = 0x02,          /* include the parent's IEEE */
    ZB_NWK_F_EXT_SRC  = 0x04,          /* include our IEEE */
    ZB_NWK_F_NOSEC    = 0x08,
    ZB_NWK_F_MAC_EXT  = 0x10,          /* MAC source = our IEEE (rejoin) */
};
enum {
    ZB_NWK_CMD_LEAVE = 0x04, ZB_NWK_CMD_REJOIN_REQ = 0x06, ZB_NWK_CMD_REJOIN_RSP = 0x07,
    ZB_NWK_CMD_ED_TIMEOUT_REQ = 0x0B, ZB_NWK_CMD_ED_TIMEOUT_RSP = 0x0C,
};

/* events raised by NWK/APS for the join state machine (zb_stack.c) */
enum {
    ZB_EV_NWK_KEY = 0x01,      /* Transport-Key with the network key */
    ZB_EV_TCLK    = 0x02,      /* Transport-Key with our unique TC link key */
    ZB_EV_CONFIRM = 0x04,      /* Confirm-Key received (status in confirm_status) */
    ZB_EV_LEAVE   = 0x08,      /* parent told us to leave */
    ZB_EV_EDT_RSP = 0x10,      /* End Device Timeout response */
    ZB_EV_LEAVE_REJOIN = 0x20, /* parent asked us to leave and rejoin */
    ZB_EV_REJOIN_RSP = 0x40,   /* Rejoin Response (rejoin_short / rejoin_status) */
    ZB_EV_DATA = 0x80,         /* any data frame for us (keeps fast polling going) */
};

typedef struct {
    uint8_t  nwk_key[16];
    uint8_t  key_seq;
    uint8_t  have_nwk_key;
    uint8_t  tclk[16];         /* unique TC link key from the Z3 key exchange */
    uint8_t  have_tclk;
    uint8_t  tc_ieee[8];       /* trust center (the hub) */
    uint32_t out_fc;           /* outgoing security frame counter, shared by NWK and APS */
    uint32_t fc_limit;
    uint8_t  nwk_seq, aps_counter, zdo_tsn;
    uint8_t  ed_initiator;     /* set "end device initiator" once the parent answered EdTimeoutReq */
    uint8_t  events;
    uint8_t  confirm_status;
    uint8_t  edt_status, parent_info;
    uint16_t rejoin_short;
    uint8_t  rejoin_status;
    uint8_t  ext_pan[8];       /* extended PAN ID of our network (all zero: unknown) */
    uint8_t  alt_key[16];      /* key update: the next network key, until Switch-Key */
    uint8_t  alt_seq, have_alt;
    uint8_t  tc_rejoin;        /* unsecured (trust-center) rejoin in progress */
    uint8_t  key_unknown;      /* a frame for us used a network key we don't have */
} zb_nib_t;

extern zb_nib_t zb_nib;

/* Clears keys/state; out_fc is the first counter value to use (from persistent storage). */
void zb_nwk_init(uint32_t out_fc);
uint32_t zb_nwk_next_fc(void);
zb_tx_status_t zb_nwk_send(uint8_t frame_type, uint16_t dst, uint8_t radius, uint8_t flags,
                           const uint8_t *payload, uint8_t len);
/* A received MAC frame (modified in place while decrypting). */
void zb_nwk_input(zb_mac_frame_t *f);
zb_tx_status_t zb_nwk_ed_timeout_req(uint8_t timeout_idx);
/* Secured rejoin request to the parent. mac_ext=false: from our short address, NWK ext source
 * only (what the TH01 sends; SmartThings answers it). mac_ext=true: MAC source
 * = IEEE and NWK ext dst too (for a parent that no longer knows our short address). */
zb_tx_status_t zb_nwk_rejoin_req(uint8_t capability, bool mac_ext);
/* Trust-center rejoin: the same request without NWK security (MAC source = our short address,
 * as the secured one: SmartThings ignores MAC-IEEE-sourced rejoins), for when we
 * missed a network key update (the trust center answers with the current key, APS-secured
 * with our TC link key). Sets zb_nib.tc_rejoin, which lets the unsecured response in. */
zb_tx_status_t zb_nwk_tc_rejoin_req(uint8_t capability);
/* Leave command announcing that we leave the network (request bit 0), to 0xFFFD. */
zb_tx_status_t zb_nwk_leave(bool rejoin);
/* Make the alternate (updated) network key the active one. */
void zb_nwk_switch_key(void);
/* Keys etc. survive this; only the duplicate filter is cleared. */
void zb_nwk_reset_dups(void);

#endif
