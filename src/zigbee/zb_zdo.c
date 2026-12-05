#include "zb_zdo.h"
#include "zb_zcl.h"
#include "zb_nwk.h"
#include "zb_stack.h"
#include "zb_log.h"
#include <string.h>

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static zb_binding_t binds[ZB_MAX_BINDINGS];
static uint8_t n_binds;

const zb_binding_t *zb_zdo_binding(uint8_t i) { return i < n_binds ? &binds[i] : NULL; }
void zb_zdo_reset(void) { n_binds = 0; }

uint8_t zb_zdo_export(zb_binding_t *out, uint8_t max)
{
    uint8_t n = n_binds < max ? n_binds : max;
    memcpy(out, binds, n * sizeof *binds);
    return n;
}

void zb_zdo_import(const zb_binding_t *in, uint8_t n)
{
    n_binds = n < ZB_MAX_BINDINGS ? n : ZB_MAX_BINDINGS;
    memcpy(binds, in, n_binds * sizeof *binds);
}

zb_tx_status_t zb_zdo_device_annce(uint8_t capability)
{
    uint8_t z[12];
    z[0] = zb_nib.zdo_tsn++;
    wr16(z + 1, zb_mac.short_addr);
    memcpy(z + 3, zb_mac.ieee, 8);
    z[11] = capability;
    return zb_aps_data_req(ZB_NWK_BCAST_RXON, 0, ZB_ZDO_DEVICE_ANNCE, 0x0000, 0, false, z, sizeof z);
}

zb_tx_status_t zb_zdo_node_desc_req(uint16_t nwk_addr)
{
    uint8_t z[3] = { zb_nib.zdo_tsn++, (uint8_t)nwk_addr, (uint8_t)(nwk_addr >> 8) };
    return zb_aps_data_req(nwk_addr, 0, ZB_ZDO_NODE_DESC_REQ, 0x0000, 0, true, z, sizeof z);
}

static void reply(const zb_apsde_ind_t *ind, const uint8_t *z, uint8_t len)
{
    zb_aps_data_req(ind->src, 0, (uint16_t)(ind->cluster | ZB_ZDO_RSP), 0x0000, 0, true, z, len);
}

static bool cluster_in(uint16_t c, const uint16_t *list, uint8_t n)
{
    for (uint8_t i = 0; i < n; i++) if (list[i] == c) return true;
    return false;
}

/* Bind/Unbind: src64 src_ep cluster dst_mode (dst64 dst_ep | group16) */
static uint8_t bind(const uint8_t *p, uint8_t n, bool add)
{
    if (n < 14) return ZB_ZDO_NOT_SUPPORTED;
    if (memcmp(p, zb_mac.ieee, 8)) return ZB_ZDO_NOT_SUPPORTED;
    zb_binding_t b;
    memset(&b, 0, sizeof b);
    b.src_ep = p[8];
    b.cluster = rd16(p + 9);
    b.dst_mode = p[11];
    if (b.dst_mode == 0x03 && n >= 21) { memcpy(b.dst_ieee, p + 12, 8); b.dst_ep = p[20]; }
    else if (b.dst_mode == 0x01) { memcpy(b.dst_ieee, p + 12, 2); }
    else return ZB_ZDO_NOT_SUPPORTED;
    const zb_device_t *d = zb_zcl_device();
    if (!d || b.src_ep != d->ep) return ZB_ZDO_INVALID_EP;
    for (uint8_t i = 0; i < n_binds; i++) {
        if (memcmp(&binds[i], &b, sizeof b)) continue;
        if (add) return ZB_ZDO_SUCCESS;
        binds[i] = binds[--n_binds];
        return ZB_ZDO_SUCCESS;
    }
    if (!add) return ZB_ZDO_NO_ENTRY;
    if (n_binds == ZB_MAX_BINDINGS) return ZB_ZDO_TABLE_FULL;
    binds[n_binds++] = b;
    return ZB_ZDO_SUCCESS;
}

void zb_zdo_input(const zb_apsde_ind_t *ind)
{
    const uint8_t *z = ind->payload;
    if (ind->len < 1) return;
    const uint8_t *p = z + 1;
    uint8_t n = (uint8_t)(ind->len - 1);
    const zb_device_t *d = zb_zcl_device();
    uint8_t r[80], o = 0;
    r[o++] = z[0];                                  /* transaction sequence number */

    if (ind->cluster & ZB_ZDO_RSP) {
        if (ind->cluster == (ZB_ZDO_RSP | ZB_ZDO_NODE_DESC_REQ) && n >= 16)
            ZB_LOG("zdo: Node_Desc_rsp from 0x%04x status %u mfr 0x%04x stack revision %u",
                   rd16(p + 1), p[0], rd16(p + 6), rd16(p + 11) >> 9);
        return;
    }

    switch (ind->cluster) {
    case ZB_ZDO_NWK_ADDR_REQ:
    case ZB_ZDO_IEEE_ADDR_REQ: {
        bool mine = ind->cluster == ZB_ZDO_IEEE_ADDR_REQ
                    ? (n >= 2 && rd16(p) == zb_mac.short_addr)
                    : (n >= 8 && memcmp(p, zb_mac.ieee, 8) == 0);
        if (!mine) { if (ind->bcast) return; r[o++] = ZB_ZDO_DEVICE_NOT_FOUND; break; }
        uint8_t type = ind->cluster == ZB_ZDO_IEEE_ADDR_REQ ? (n >= 3 ? p[2] : 0) : (n >= 9 ? p[8] : 0);
        r[o++] = ZB_ZDO_SUCCESS;
        memcpy(r + o, zb_mac.ieee, 8); o += 8;
        wr16(r + o, zb_mac.short_addr); o += 2;
        if (type == 1) { r[o++] = 0; r[o++] = 0; }  /* extended: no associated devices */
        break;
    }
    case ZB_ZDO_NODE_DESC_REQ:
        if (n < 2 || rd16(p) != zb_mac.short_addr) { r[o++] = ZB_ZDO_DEVICE_NOT_FOUND; wr16(r + o, n >= 2 ? rd16(p) : 0); o += 2; break; }
        r[o++] = ZB_ZDO_SUCCESS;
        wr16(r + o, zb_mac.short_addr); o += 2;
        r[o++] = 0x02;                              /* logical type: end device */
        r[o++] = 0x40;                              /* 2.4 GHz */
        r[o++] = ZB_CAPABILITY;
        wr16(r + o, d ? d->manufacturer_code : 0); o += 2;
        r[o++] = 82;                                /* max buffer size */
        wr16(r + o, 82); o += 2;                    /* max incoming transfer */
        wr16(r + o, 0x2C00); o += 2;                /* server mask: stack compliance rev 22 */
        wr16(r + o, 82); o += 2;                    /* max outgoing transfer */
        r[o++] = 0x00;                              /* descriptor capabilities */
        break;
    case ZB_ZDO_POWER_DESC_REQ:
        if (n < 2 || rd16(p) != zb_mac.short_addr) { r[o++] = ZB_ZDO_DEVICE_NOT_FOUND; wr16(r + o, n >= 2 ? rd16(p) : 0); o += 2; break; }
        r[o++] = ZB_ZDO_SUCCESS;
        wr16(r + o, zb_mac.short_addr); o += 2;
        r[o++] = 0x41;      /* receiver on periodically; available: disposable battery */
        r[o++] = 0xC4;      /* current source: battery; level 100 % */
        break;
    case ZB_ZDO_ACTIVE_EP_REQ:
        r[o++] = ZB_ZDO_SUCCESS;
        wr16(r + o, zb_mac.short_addr); o += 2;
        r[o++] = d ? 1 : 0;
        if (d) r[o++] = d->ep;
        break;
    case ZB_ZDO_SIMPLE_DESC_REQ: {
        if (n < 3 || !d || p[2] != d->ep) {
            r[o++] = (n >= 3 && p[2] == 0) || (n >= 3 && p[2] > 240) ? ZB_ZDO_INVALID_EP : ZB_ZDO_NOT_ACTIVE;
            wr16(r + o, zb_mac.short_addr); o += 2;
            r[o++] = 0;
            break;
        }
        r[o++] = ZB_ZDO_SUCCESS;
        wr16(r + o, zb_mac.short_addr); o += 2;
        uint8_t len_at = o++;
        r[o++] = d->ep;
        wr16(r + o, d->profile); o += 2;
        wr16(r + o, d->device_id); o += 2;
        r[o++] = d->device_version;
        r[o++] = d->n_in;
        for (uint8_t i = 0; i < d->n_in; i++) { wr16(r + o, d->in[i]); o += 2; }
        r[o++] = d->n_out;
        for (uint8_t i = 0; i < d->n_out; i++) { wr16(r + o, d->out[i]); o += 2; }
        r[len_at] = (uint8_t)(o - len_at - 1);
        break;
    }
    case ZB_ZDO_MATCH_DESC_REQ: {
        if (n < 5 || !d) return;
        uint16_t prof = rd16(p + 2);
        uint8_t i = 4, nin = p[i++];
        bool match = false;
        for (uint8_t k = 0; k < nin && i + 2 <= n; k++, i += 2)
            if (cluster_in(rd16(p + i), d->in, d->n_in)) match = true;
        uint8_t nout = i < n ? p[i++] : 0;
        for (uint8_t k = 0; k < nout && i + 2 <= n; k++, i += 2)
            if (cluster_in(rd16(p + i), d->out, d->n_out)) match = true;
        if (prof != d->profile && prof != 0xFFFF) match = false;
        if (!match && ind->bcast) return;
        r[o++] = ZB_ZDO_SUCCESS;
        wr16(r + o, zb_mac.short_addr); o += 2;
        r[o++] = match ? 1 : 0;
        if (match) r[o++] = d->ep;
        break;
    }
    case ZB_ZDO_BIND_REQ:
    case ZB_ZDO_UNBIND_REQ:
        r[o++] = bind(p, n, ind->cluster == ZB_ZDO_BIND_REQ);
        if (r[1] == ZB_ZDO_SUCCESS) zb_stack_nv_dirty();
        ZB_LOG("zdo: %s cluster 0x%04x -> status 0x%02x (%u bindings)",
               ind->cluster == ZB_ZDO_BIND_REQ ? "bind" : "unbind", n >= 11 ? rd16(p + 9) : 0,
               r[1], n_binds);
        break;
    case ZB_ZDO_MGMT_BIND_REQ: {
        uint8_t start = n ? p[0] : 0, cnt = 0;
        r[o++] = ZB_ZDO_SUCCESS;
        r[o++] = n_binds;
        r[o++] = start;
        uint8_t cnt_at = o++;
        for (uint8_t i = start; i < n_binds; i++) {
            const zb_binding_t *b = &binds[i];
            uint8_t need = b->dst_mode == 0x03 ? 21 : 14;
            if (o + need > sizeof r) break;
            memcpy(r + o, zb_mac.ieee, 8); o += 8;
            r[o++] = b->src_ep;
            wr16(r + o, b->cluster); o += 2;
            r[o++] = b->dst_mode;
            if (b->dst_mode == 0x03) { memcpy(r + o, b->dst_ieee, 8); o += 8; r[o++] = b->dst_ep; }
            else { memcpy(r + o, b->dst_ieee, 2); o += 2; }
            cnt++;
        }
        r[cnt_at] = cnt;
        break;
    }
    case ZB_ZDO_MGMT_LEAVE_REQ: {
        static const uint8_t zero[8];
        if (n >= 8 && memcmp(p, zb_mac.ieee, 8) && memcmp(p, zero, 8)) { r[o++] = ZB_ZDO_NOT_SUPPORTED; break; }
        r[o++] = ZB_ZDO_SUCCESS;
        reply(ind, r, o);
        /* options: bit 7 = rejoin, bit 6 = remove children (we have none). ZHA's "delete"
         * sends 0x40: a plain leave. */
        bool rejoin = n >= 9 && (p[8] & 0x80);
        ZB_LOG("zdo: Mgmt_Leave_req (options 0x%02x) -> leaving%s", n >= 9 ? p[8] : 0,
               rejoin ? " and rejoining" : "");
        zb_nib.events |= rejoin ? ZB_EV_LEAVE_REJOIN : ZB_EV_LEAVE;
        return;
    }
    case ZB_ZDO_DEVICE_ANNCE:
    case ZB_ZDO_MGMT_PERMIT_JOIN_REQ:
        return;                                     /* broadcasts with no answer */
    default:
        if (ind->bcast) return;
        ZB_LOG("zdo: request 0x%04x not supported", ind->cluster);
        r[o++] = ZB_ZDO_NOT_SUPPORTED;
        break;
    }
    if (ind->bcast && ind->cluster != ZB_ZDO_NWK_ADDR_REQ && ind->cluster != ZB_ZDO_IEEE_ADDR_REQ &&
        ind->cluster != ZB_ZDO_MATCH_DESC_REQ) return;
    ZB_LOG("zdo: answered 0x%04x (tsn %u)", ind->cluster, z[0]);
    reply(ind, r, o);
}
