#include "zb_nwk.h"
#include "zb_aps.h"
#include "zb_sec.h"
#include "zb_log.h"
#include "zb_stack.h"
#include <string.h>

zb_nib_t zb_nib;

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

#define DUP_N 8
static struct { uint16_t src; uint8_t seq; uint8_t used; } dup_tab[DUP_N];
static uint8_t dup_next;

void zb_nwk_init(uint32_t out_fc)
{
    memset(&zb_nib, 0, sizeof zb_nib);
    memset(dup_tab, 0, sizeof dup_tab);
    zb_nib.out_fc = out_fc;
    zb_nib.fc_limit = out_fc;          /* first use persists a new limit */
    zb_nib.nwk_seq = zb_plat_rand();
    zb_nib.aps_counter = zb_plat_rand();
    zb_nib.zdo_tsn = zb_plat_rand();
}

uint32_t zb_nwk_next_fc(void)
{
    if (zb_nib.out_fc >= zb_nib.fc_limit) {
        zb_nib.fc_limit = zb_nib.out_fc + ZB_FC_BLOCK;
        zb_plat_persist_fc(zb_nib.fc_limit);
    }
    return zb_nib.out_fc++;
}

zb_tx_status_t zb_nwk_send(uint8_t frame_type, uint16_t dst, uint8_t radius, uint8_t flags,
                           const uint8_t *payload, uint8_t len)
{
    uint8_t f[116];
    bool sec = !(flags & ZB_NWK_F_NOSEC);
    if (sec && !zb_nib.have_nwk_key) return ZB_TX_ERROR;
    uint16_t fcf = (uint16_t)(frame_type | (2 << 2) |
                              ((flags & ZB_NWK_F_DISCOVER) ? 0x0040 : 0) |
                              (sec ? 0x0200 : 0) |
                              ((flags & ZB_NWK_F_EXT_DST) ? 0x0800 : 0) |
                              ((flags & ZB_NWK_F_EXT_SRC) ? 0x1000 : 0) |
                              (zb_nib.ed_initiator ? 0x2000 : 0));
    uint8_t i = 0;
    wr16(f, fcf);
    wr16(f + 2, dst);
    wr16(f + 4, zb_mac.short_addr);
    f[6] = radius;
    f[7] = zb_nib.nwk_seq++;
    i = 8;
    if (flags & ZB_NWK_F_EXT_DST) { memcpy(f + i, zb_mac.parent_ieee, 8); i += 8; }
    if (flags & ZB_NWK_F_EXT_SRC) { memcpy(f + i, zb_mac.ieee, 8); i += 8; }
    uint8_t n;
    if (sec) {
        zb_aux_t aux;
        zb_aux_init(&aux, ZB_KEYID_NWK, zb_nwk_next_fc(), zb_mac.ieee, true, zb_nib.key_seq);
        uint8_t al = zb_aux_len(&aux);
        if ((unsigned)(i + al + len + ZB_SEC_MIC_LEN) > sizeof f) return ZB_TX_ERROR;
        memcpy(f + i + al, payload, len);
        n = zb_sec_secure(f, i, len, &aux, zb_nib.nwk_key, NULL);
    } else {
        if (i + len > sizeof f) return ZB_TX_ERROR;
        memcpy(f + i, payload, len);
        n = (uint8_t)(i + len);
    }
    if (flags & ZB_NWK_F_MAC_EXT) {
        uint16_t me = zb_mac.short_addr;
        zb_mac.short_addr = ZB_SHORT_NONE;       /* makes the MAC use our IEEE as source */
        zb_tx_status_t st = zb_mac_send(zb_mac.parent.short_addr, f, n, true);
        zb_mac.short_addr = me;
        return st;
    }
    return zb_mac_send(zb_mac.parent.short_addr, f, n, true);
}

void zb_nwk_reset_dups(void)
{
    memset(dup_tab, 0, sizeof dup_tab);
}

zb_tx_status_t zb_nwk_rejoin_req(uint8_t capability, bool mac_ext)
{
    uint8_t c[2] = { ZB_NWK_CMD_REJOIN_REQ, capability };
    return zb_nwk_send(ZB_NWK_CMD, zb_mac.parent.short_addr, 1,
                       mac_ext ? (ZB_NWK_F_EXT_DST | ZB_NWK_F_EXT_SRC | ZB_NWK_F_MAC_EXT) : ZB_NWK_F_EXT_SRC,
                       c, sizeof c);
}

zb_tx_status_t zb_nwk_tc_rejoin_req(uint8_t capability)
{
    uint8_t c[2] = { ZB_NWK_CMD_REJOIN_REQ, capability };
    zb_nib.tc_rejoin = 1;
    return zb_nwk_send(ZB_NWK_CMD, zb_mac.parent.short_addr, 1,
                       ZB_NWK_F_NOSEC | ZB_NWK_F_EXT_SRC, c, sizeof c);   /* addressed as the secured one */
}

void zb_nwk_switch_key(void)
{
    if (!zb_nib.have_alt) return;
    memcpy(zb_nib.nwk_key, zb_nib.alt_key, 16);
    zb_nib.key_seq = zb_nib.alt_seq;
    zb_nib.have_alt = 0;
    zb_nwk_reset_dups();
    ZB_LOG("nwk: switched to network key %u", zb_nib.key_seq);
    zb_stack_nv_dirty();
}

zb_tx_status_t zb_nwk_leave(bool rejoin)
{
    /* request bit 0: "I am leaving"; an end device's broadcasts go to its parent */
    uint8_t c[2] = { ZB_NWK_CMD_LEAVE, rejoin ? 0x20 : 0x00 };
    return zb_nwk_send(ZB_NWK_CMD, ZB_NWK_BCAST_RXON, 1, ZB_NWK_F_EXT_SRC, c, sizeof c);
}

zb_tx_status_t zb_nwk_ed_timeout_req(uint8_t timeout_idx)
{
    uint8_t c[3] = { ZB_NWK_CMD_ED_TIMEOUT_REQ, timeout_idx, 0x00 };
    return zb_nwk_send(ZB_NWK_CMD, zb_mac.parent.short_addr, 1,
                       ZB_NWK_F_EXT_DST | ZB_NWK_F_EXT_SRC, c, sizeof c);
}

static bool is_dup(uint16_t src, uint8_t seq)
{
    for (uint8_t k = 0; k < DUP_N; k++)
        if (dup_tab[k].used && dup_tab[k].src == src && dup_tab[k].seq == seq) return true;
    dup_tab[dup_next].src = src;
    dup_tab[dup_next].seq = seq;
    dup_tab[dup_next].used = 1;
    dup_next = (uint8_t)((dup_next + 1) % DUP_N);
    return false;
}

static void nwk_cmd(uint16_t src, const uint8_t *c, uint8_t len)
{
    if (len < 1) return;
    switch (c[0]) {
    case ZB_NWK_CMD_LEAVE: {
        uint8_t opt = len > 1 ? c[1] : 0;
        /* only our parent may tell us to leave (bit 6 = request, bit 5 = rejoin) */
        if (src != zb_mac.parent.short_addr || !(opt & 0x40)) return;
        ZB_LOG("nwk: LEAVE from 0x%04x options 0x%02x%s", src, opt, (opt & 0x20) ? " (rejoin)" : "");
        zb_nib.events |= (opt & 0x20) ? ZB_EV_LEAVE_REJOIN : ZB_EV_LEAVE;
        break;
    }
    case ZB_NWK_CMD_REJOIN_RSP:
        if (len < 4) return;
        zb_nib.rejoin_short = (uint16_t)(c[1] | (c[2] << 8));
        zb_nib.rejoin_status = c[3];
        zb_nib.events |= ZB_EV_REJOIN_RSP;
        ZB_LOG("nwk: rejoin response short 0x%04x status %u", zb_nib.rejoin_short, c[3]);
        break;
    case ZB_NWK_CMD_ED_TIMEOUT_RSP:
        if (len < 3) return;
        zb_nib.edt_status = c[1];
        zb_nib.parent_info = c[2];
        ZB_LOG("nwk: end-device timeout rsp status %u parent_info 0x%02x", c[1], c[2]);
        if (c[1] == 0) zb_nib.ed_initiator = 1;
        zb_nib.events |= ZB_EV_EDT_RSP;
        break;
    default:
        ZB_LOG("nwk: cmd 0x%02x from 0x%04x (ignored)", c[0], src);
    }
}

void zb_nwk_input(zb_mac_frame_t *f)
{
    if (f->h.type != ZB_MAC_DATA) return;
    uint8_t *n = (uint8_t *)f->h.payload;
    uint8_t len = f->h.payload_len;
    if (len < 8) return;
    uint16_t fcf = rd16(n);
    uint8_t type = fcf & 3;
    if (((fcf >> 2) & 0x0F) != 2 || type > 1) return;
    uint16_t dst = rd16(n + 2), src = rd16(n + 4);
    uint8_t seq = n[7], i = 8;
    bool for_my_ieee = false;
    if (fcf & 0x0800) { if (i + 8 <= len) for_my_ieee = !memcmp(n + i, zb_mac.ieee, 8); i += 8; }
    if (fcf & 0x1000) i += 8;
    if (fcf & 0x0100) i += 1;
    if (fcf & 0x0400) {
        if (i + 2 > len) return;
        i = (uint8_t)(i + 2 + 2 * n[i]);
    }
    if (i > len) return;
    if (dst != zb_mac.short_addr && dst != ZB_NWK_BCAST_ALL && !for_my_ieee) return;

    uint8_t *pl;
    uint8_t plen;
    bool secured = (fcf & 0x0200) != 0;
    if (secured) {
        if (!zb_nib.have_nwk_key) return;
        zb_aux_t aux;
        if (!zb_aux_parse(n + i, (uint8_t)(len - i), &aux)) return;
        /* the key sequence number picks the key: ours, or the update waiting for Switch-Key */
        const uint8_t *key = zb_nib.nwk_key;
        bool alt = false;
        if (aux.key_seq != zb_nib.key_seq) {
            if (!zb_nib.have_alt || aux.key_seq != zb_nib.alt_seq) {
                ZB_LOG("nwk: frame from 0x%04x uses network key %u, ours is %u: dropped", src,
                       aux.key_seq, zb_nib.key_seq);
                if (dst == zb_mac.short_addr) zb_nib.key_unknown = 1;   /* missed an update? */
                return;
            }
            key = zb_nib.alt_key;
            alt = true;
        }
        int16_t r = zb_sec_unsecure(n, i, len, key, NULL, &aux);
        if (r < 0) {
            ZB_LOG("nwk: MIC failure, frame from 0x%04x seq %u dropped", src, seq);
            return;
        }
        if (alt) zb_nwk_switch_key();       /* the network already uses the new key */
        pl = n + i + zb_aux_len(&aux);
        plen = (uint8_t)r;
    } else {
        pl = n + i;
        plen = (uint8_t)(len - i);
    }
    if (is_dup(src, seq)) return;

    if (type == ZB_NWK_CMD) {
        /* commands must be secured; only the answer to a trust-center rejoin can't be */
        if (secured || (zb_nib.tc_rejoin && plen >= 1 && pl[0] == ZB_NWK_CMD_REJOIN_RSP))
            nwk_cmd(src, pl, plen);
        return;
    }
    if (dst != ZB_NWK_BCAST_ALL) zb_nib.events |= ZB_EV_DATA;
    zb_aps_input(src, pl, plen, secured, dst == ZB_NWK_BCAST_ALL);
}
