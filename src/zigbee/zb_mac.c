#include "zb_mac.h"
#include "zb_log.h"
#include <string.h>

zb_mac_pib_t zb_mac;

void zb_mac_init(const uint8_t ieee_le[8])
{
    memset(&zb_mac, 0, sizeof zb_mac);
    memcpy(zb_mac.ieee, ieee_le, 8);
    zb_mac.pan = ZB_PAN_BROADCAST;
    zb_mac.short_addr = ZB_SHORT_NONE;
    zb_mac.seq = zb_plat_rand();
    zb_plat_set_addr(zb_mac.pan, zb_mac.short_addr, zb_mac.ieee);
}

static void rx_flush(void)
{
    zb_rx_frame_t r;
    while (zb_plat_rx(&r)) zb_plat_rx_done();
}

static zb_mac_addr_t our_src(void)
{
    if (zb_mac.short_addr < ZB_SHORT_NONE) return zb_addr_short(zb_mac.short_addr);
    return zb_addr_ext(zb_mac.ieee);
}

bool zb_mac_recv(zb_mac_frame_t *f, uint16_t timeout_ms)
{
    uint32_t t0 = zb_plat_ms();
    do {
        zb_rx_frame_t r;
        if (!zb_plat_rx(&r)) continue;
        memcpy(f->buf, r.psdu, r.len);
        f->len = r.len;
        f->rssi = r.rssi;
        f->lqi = r.lqi;
        zb_plat_rx_done();
        if (!zb_mac_parse(f->buf, f->len, &f->h)) continue;
        if (f->h.type == ZB_MAC_DATA || f->h.type == ZB_MAC_CMD) return true;
    } while ((uint32_t)(zb_plat_ms() - t0) < timeout_ms);
    return false;
}

uint8_t zb_mac_active_scan(uint32_t channel_mask, uint16_t dwell_ms, zb_scan_cb_t cb, void *ctx)
{
    uint8_t found = 0, buf[8];
    zb_plat_set_promisc(true);
    for (uint8_t ch = 11; ch <= 26; ch++) {
        if (!(channel_mask & (1UL << ch))) continue;
        zb_plat_set_channel(ch);
        rx_flush();
        zb_mac_addr_t bcast = zb_addr_short(ZB_SHORT_BROADCAST);
        uint8_t n = zb_mac_build_hdr(buf, ZB_MAC_CMD, false, zb_mac.seq++,
                                     ZB_PAN_BROADCAST, &bcast, 0, NULL);
        buf[n++] = ZB_MAC_CMD_BEACON_REQ;
        zb_tx_status_t st = zb_plat_tx(buf, n);
        if (st != ZB_TX_OK) ZB_LOG("scan ch%u: beacon request tx status %u", ch, st);

        uint32_t t0 = zb_plat_ms();
        while ((uint32_t)(zb_plat_ms() - t0) < dwell_ms) {
            zb_rx_frame_t r;
            if (!zb_plat_rx(&r)) continue;
            zb_mac_hdr_t h;
            zb_beacon_t b;
            if (zb_mac_parse(r.psdu, r.len, &h) && zb_mac_parse_beacon(&h, &b)) {
                b.channel = ch;
                b.rssi = r.rssi;
                b.lqi = r.lqi;
                found++;
                if (cb) cb(&b, ctx);
            }
            zb_plat_rx_done();
        }
    }
    return found;
}

static zb_tx_status_t send_cmd(const zb_mac_addr_t *dst, uint16_t src_pan,
                               const zb_mac_addr_t *src, const uint8_t *cmd, uint8_t cmd_len)
{
    uint8_t buf[32];
    uint8_t n = zb_mac_build_hdr(buf, ZB_MAC_CMD, true, zb_mac.seq++, zb_mac.pan, dst, src_pan, src);
    memcpy(buf + n, cmd, cmd_len);
    return zb_plat_tx(buf, (uint8_t)(n + cmd_len));
}

zb_assoc_status_t zb_mac_associate(const zb_beacon_t *b, uint8_t capability)
{
    zb_mac.channel = b->channel;
    zb_mac.pan = b->pan;
    zb_mac.parent = b->coord;
    zb_mac.short_addr = ZB_SHORT_NONE;
    zb_plat_set_channel(b->channel);
    zb_plat_set_addr(zb_mac.pan, ZB_SHORT_NONE, zb_mac.ieee);
    zb_plat_set_promisc(false);
    rx_flush();

    /* Association Request: dst = coordinator in its PAN, src = our IEEE in PAN 0xFFFF
     * (no PAN-ID compression), exactly as the TH01 sends it. */
    zb_mac_addr_t me = zb_addr_ext(zb_mac.ieee);
    uint8_t cmd[2] = { ZB_MAC_CMD_ASSOC_REQ, capability };
    zb_tx_status_t st = send_cmd(&zb_mac.parent, ZB_PAN_BROADCAST, &me, cmd, 2);
    if (st == ZB_TX_NO_ACK) return ZB_ASSOC_NO_ACK;
    if (st != ZB_TX_OK && st != ZB_TX_OK_PENDING) return ZB_ASSOC_CHANNEL_BUSY;
    ZB_LOG("assoc: request acked, waiting %u ms", ZB_MAC_RESPONSE_WAIT_MS);

    uint32_t t0 = zb_plat_ms();
    while ((uint32_t)(zb_plat_ms() - t0) < ZB_MAC_RESPONSE_WAIT_MS) rx_flush();

    for (uint8_t attempt = 0; attempt < 4; attempt++) {
        uint8_t dreq = ZB_MAC_CMD_DATA_REQ;
        st = send_cmd(&zb_mac.parent, zb_mac.pan, &me, &dreq, 1);
        ZB_LOG("assoc: data request %u -> tx status %u", attempt, st);
        if (st == ZB_TX_OK_PENDING || st == ZB_TX_OK) {
            zb_mac_frame_t f;
            uint16_t wait = (st == ZB_TX_OK_PENDING) ? 100 : 20;
            while (zb_mac_recv(&f, wait)) {
                const zb_mac_hdr_t *h = &f.h;
                if (h->type == ZB_MAC_CMD && h->dst.mode == ZB_ADDR_EXT &&
                    memcmp(h->dst.ext, zb_mac.ieee, 8) == 0 &&
                    h->payload_len >= 4 && h->payload[0] == ZB_MAC_CMD_ASSOC_RSP) {
                    uint16_t a = (uint16_t)(h->payload[1] | (h->payload[2] << 8));
                    uint8_t status = h->payload[3];
                    if (status != ZB_ASSOC_SUCCESS) return (zb_assoc_status_t)status;
                    if (h->src.mode == ZB_ADDR_EXT) memcpy(zb_mac.parent_ieee, h->src.ext, 8);
                    zb_mac.short_addr = a;
                    zb_plat_set_addr(zb_mac.pan, a, zb_mac.ieee);
                    return ZB_ASSOC_SUCCESS;
                }
            }
        } else if (st == ZB_TX_NO_ACK) {
            /* keep trying: the coordinator may be busy */
        }
        t0 = zb_plat_ms();
        while ((uint32_t)(zb_plat_ms() - t0) < 100) rx_flush();
    }
    return ZB_ASSOC_NO_DATA;
}

zb_tx_status_t zb_mac_poll(void)
{
    zb_mac_addr_t me = our_src();
    uint8_t dreq = ZB_MAC_CMD_DATA_REQ;
    return send_cmd(&zb_mac.parent, zb_mac.pan, &me, &dreq, 1);
}

zb_tx_status_t zb_mac_send(uint16_t dst_short, const uint8_t *payload, uint8_t len, bool ack_req)
{
    uint8_t buf[127];
    zb_mac_addr_t dst = zb_addr_short(dst_short), me = our_src();
    uint8_t n = zb_mac_build_hdr(buf, ZB_MAC_DATA, ack_req, zb_mac.seq++, zb_mac.pan, &dst, zb_mac.pan, &me);
    if (n + len > 125) return ZB_TX_ERROR;
    memcpy(buf + n, payload, len);
    return zb_plat_tx(buf, (uint8_t)(n + len));
}
