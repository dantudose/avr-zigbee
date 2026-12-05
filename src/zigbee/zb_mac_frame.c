#include "zb_mac_frame.h"
#include <string.h>

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

zb_mac_addr_t zb_addr_ext(const uint8_t ext_le[8])
{
    zb_mac_addr_t r;
    r.mode = ZB_ADDR_EXT;
    r.short_addr = 0;
    memcpy(r.ext, ext_le, 8);
    return r;
}

static bool rd_addr(const uint8_t *p, uint8_t len, uint8_t *i, uint8_t mode, zb_mac_addr_t *a)
{
    a->mode = mode;
    if (mode == ZB_ADDR_SHORT) {
        if (*i + 2 > len) return false;
        a->short_addr = rd16(p + *i);
        *i += 2;
    } else if (mode == ZB_ADDR_EXT) {
        if (*i + 8 > len) return false;
        memcpy(a->ext, p + *i, 8);
        *i += 8;
    } else if (mode != ZB_ADDR_NONE) {
        return false;
    }
    return true;
}

bool zb_mac_parse(const uint8_t *p, uint8_t len, zb_mac_hdr_t *h)
{
    if (len < 3) return false;
    uint16_t fcf = rd16(p);
    h->type = fcf & 7;
    h->security = (fcf >> 3) & 1;
    h->pending = (fcf >> 4) & 1;
    h->ack_req = (fcf >> 5) & 1;
    h->panc = (fcf >> 6) & 1;
    h->version = (fcf >> 12) & 3;
    uint8_t dm = (fcf >> 10) & 3, sm = (fcf >> 14) & 3;
    h->seq = p[2];
    uint8_t i = 3;
    h->dst_pan = h->src_pan = ZB_PAN_BROADCAST;
    if (dm) {
        if (i + 2 > len) return false;
        h->dst_pan = rd16(p + i);
        i += 2;
    }
    if (!rd_addr(p, len, &i, dm, &h->dst)) return false;
    if (sm) {
        if (!h->panc) {
            if (i + 2 > len) return false;
            h->src_pan = rd16(p + i);
            i += 2;
        } else {
            h->src_pan = h->dst_pan;
        }
    }
    if (!rd_addr(p, len, &i, sm, &h->src)) return false;
    h->hdr_len = i;
    h->payload = p + i;
    h->payload_len = (uint8_t)(len - i);
    return true;
}

bool zb_mac_parse_beacon(const zb_mac_hdr_t *h, zb_beacon_t *b)
{
    const uint8_t *p = h->payload;
    uint8_t n = h->payload_len, i = 0;
    if (h->type != ZB_MAC_BEACON || n < 4) return false;
    memset(b, 0, sizeof *b);
    uint16_t sf = rd16(p);
    b->pan = h->src_pan;
    b->coord = h->src;
    b->pan_coord = (sf >> 14) & 1;
    b->permit_join = (sf >> 15) & 1;
    i = 2;
    uint8_t gts = p[i++];
    if (gts & 7) i = (uint8_t)(i + 1 + 3 * (gts & 7));
    if (i >= n) return false;
    uint8_t pas = p[i++];
    i = (uint8_t)(i + 2 * (pas & 7) + 8 * ((pas >> 4) & 7));
    if (i + 15 <= n && p[i] == 0) {                     /* Zigbee beacon payload */
        b->zigbee = 1;
        b->stack_profile = p[i + 1] & 0x0F;
        b->proto_ver = p[i + 1] >> 4;
        b->router_cap = (p[i + 2] >> 2) & 1;
        b->depth = (p[i + 2] >> 3) & 0x0F;
        b->ed_cap = (p[i + 2] >> 7) & 1;
        memcpy(b->ext_pan, p + i + 3, 8);
        b->update_id = p[i + 14];
    }
    return true;
}

static uint8_t wr_addr(uint8_t *p, const zb_mac_addr_t *a)
{
    if (!a || a->mode == ZB_ADDR_NONE) return 0;
    if (a->mode == ZB_ADDR_SHORT) { wr16(p, a->short_addr); return 2; }
    memcpy(p, a->ext, 8);
    return 8;
}

uint8_t zb_mac_build_hdr(uint8_t *p, uint8_t type, bool ack_req, uint8_t seq,
                         uint16_t dst_pan, const zb_mac_addr_t *dst,
                         uint16_t src_pan, const zb_mac_addr_t *src)
{
    uint8_t dm = dst ? dst->mode : ZB_ADDR_NONE;
    uint8_t sm = src ? src->mode : ZB_ADDR_NONE;
    bool panc = dm && sm && dst_pan == src_pan;
    uint16_t fcf = (uint16_t)(type | (ack_req ? 0x20 : 0) | (panc ? 0x40 : 0) |
                              (dm << 10) | (sm << 14));
    uint8_t i = 0;
    wr16(p, fcf);
    i = 2;
    p[i++] = seq;
    if (dm) { wr16(p + i, dst_pan); i += 2; i += wr_addr(p + i, dst); }
    if (sm) {
        if (!panc) { wr16(p + i, src_pan); i += 2; }
        i += wr_addr(p + i, src);
    }
    return i;
}
