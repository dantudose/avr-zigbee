/* IEEE 802.15.4-2003/2006 MAC frame build/parse (portable, no I/O). */
#ifndef ZB_MAC_FRAME_H
#define ZB_MAC_FRAME_H
#include <stdint.h>
#include <stdbool.h>

enum { ZB_MAC_BEACON = 0, ZB_MAC_DATA = 1, ZB_MAC_ACK = 2, ZB_MAC_CMD = 3 };
enum { ZB_ADDR_NONE = 0, ZB_ADDR_SHORT = 2, ZB_ADDR_EXT = 3 };
enum {
    ZB_MAC_CMD_ASSOC_REQ = 0x01, ZB_MAC_CMD_ASSOC_RSP = 0x02, ZB_MAC_CMD_DISASSOC = 0x03,
    ZB_MAC_CMD_DATA_REQ = 0x04, ZB_MAC_CMD_BEACON_REQ = 0x07,
};
#define ZB_PAN_BROADCAST   0xFFFF
#define ZB_SHORT_BROADCAST 0xFFFF
#define ZB_SHORT_NONE      0xFFFE      /* "no short address yet" */

/* MAC capability bits; a sleepy end device sends only ZB_CAP_ALLOC_ADDR (RFD, battery, rx off) */
#define ZB_CAP_ALLOC_ADDR  0x80
#define ZB_CAP_RX_ON_IDLE  0x08
#define ZB_CAP_MAINS       0x04
#define ZB_CAP_FFD         0x02

typedef struct {
    uint8_t  mode;               /* ZB_ADDR_* */
    uint16_t short_addr;
    uint8_t  ext[8];             /* little-endian, as on the air */
} zb_mac_addr_t;

typedef struct {
    uint8_t type, security, pending, ack_req, panc, version;
    uint8_t seq;
    uint16_t dst_pan, src_pan;
    zb_mac_addr_t dst, src;
    uint8_t hdr_len;
    const uint8_t *payload;
    uint8_t payload_len;
} zb_mac_hdr_t;

typedef struct {
    uint8_t  channel;
    uint16_t pan;
    zb_mac_addr_t coord;
    int8_t   rssi;
    uint8_t  lqi;
    uint8_t  permit_join, pan_coord;
    uint8_t  zigbee;             /* Zigbee beacon payload present */
    uint8_t  stack_profile, proto_ver, router_cap, ed_cap, depth, update_id;
    uint8_t  ext_pan[8];         /* little-endian */
} zb_beacon_t;

/* Parse a PSDU without its FCS. */
bool zb_mac_parse(const uint8_t *p, uint8_t len, zb_mac_hdr_t *h);
bool zb_mac_parse_beacon(const zb_mac_hdr_t *h, zb_beacon_t *b);

/* Write a MAC header; PAN-ID compression is used when both addresses are present
 * and the PAN ids are equal. Returns the header length. */
uint8_t zb_mac_build_hdr(uint8_t *p, uint8_t type, bool ack_req, uint8_t seq,
                         uint16_t dst_pan, const zb_mac_addr_t *dst,
                         uint16_t src_pan, const zb_mac_addr_t *src);

static inline zb_mac_addr_t zb_addr_short(uint16_t a)
{
    zb_mac_addr_t r = { ZB_ADDR_SHORT, a, { 0 } };
    return r;
}
zb_mac_addr_t zb_addr_ext(const uint8_t ext_le[8]);

#endif
