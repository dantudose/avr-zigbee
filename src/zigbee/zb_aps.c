#include "zb_aps.h"
#include "zb_nwk.h"
#include "zb_sec.h"
#include "zb_crypto.h"
#include "zb_log.h"
#include <string.h>

void (*zb_aps_data_handler)(const zb_apsde_ind_t *ind);

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

#define APS_DUP_N 8
static struct { uint16_t src; uint8_t counter, kind, used; } dup_tab[APS_DUP_N];
static uint8_t dup_next;

static bool is_dup(uint16_t src, uint8_t counter, uint8_t kind)
{
    for (uint8_t k = 0; k < APS_DUP_N; k++)
        if (dup_tab[k].used && dup_tab[k].src == src && dup_tab[k].counter == counter &&
            dup_tab[k].kind == kind) return true;
    dup_tab[dup_next].src = src;
    dup_tab[dup_next].counter = counter;
    dup_tab[dup_next].kind = kind;
    dup_tab[dup_next].used = 1;
    dup_next = (uint8_t)((dup_next + 1) % APS_DUP_N);
    return false;
}

/* APS retransmission (apsMaxFrameRetries = 3). The ack reaches a sleepy device only
 * through polling, so the wait is generous. */
#define APS_RETRY_N       8
#define APS_ACK_WAIT_MS   4000      /* acks queue behind other indirect frames at the parent */
#define APS_MAX_RETRIES   3
#define APS_MAX_FRAME     90
static struct {
    uint8_t used, counter, tries, len;
    uint16_t dst;
    uint32_t t;
    uint8_t a[APS_MAX_FRAME];
} rtx[APS_RETRY_N];

static void rtx_add(uint16_t dst, uint8_t counter, const uint8_t *a, uint8_t len)
{
    for (uint8_t k = 0; k < APS_RETRY_N; k++) {
        if (rtx[k].used) continue;
        rtx[k].used = 1;
        rtx[k].counter = counter;
        rtx[k].tries = 0;
        rtx[k].len = len;
        rtx[k].dst = dst;
        rtx[k].t = zb_plat_ms();
        memcpy(rtx[k].a, a, len);
        return;
    }
    ZB_LOG("aps: retry table full, #%u sent once", counter);
}

static void rtx_acked(uint16_t src, uint8_t counter)
{
    for (uint8_t k = 0; k < APS_RETRY_N; k++)
        if (rtx[k].used && rtx[k].dst == src && rtx[k].counter == counter) rtx[k].used = 0;
}

void zb_aps_reset(void)
{
    memset(rtx, 0, sizeof rtx);
    memset(dup_tab, 0, sizeof dup_tab);
    dup_next = 0;
}

uint8_t zb_aps_pending(void)
{
    uint8_t n = 0;
    for (uint8_t k = 0; k < APS_RETRY_N; k++) n += rtx[k].used;
    return n;
}

static zb_tx_status_t send_aps(uint16_t dst, const uint8_t *a, uint8_t n);

void zb_aps_task(void)
{
    uint32_t now = zb_plat_ms();
    for (uint8_t k = 0; k < APS_RETRY_N; k++) {
        if (!rtx[k].used || (uint32_t)(now - rtx[k].t) < APS_ACK_WAIT_MS) continue;
        if (rtx[k].tries == APS_MAX_RETRIES) {
            ZB_LOG("aps: no ack for #%u after %u retries", rtx[k].counter, APS_MAX_RETRIES);
            rtx[k].used = 0;
            continue;
        }
        rtx[k].tries++;
        rtx[k].t = now;
        ZB_LOG("aps: retry #%u (%u)", rtx[k].counter, rtx[k].tries);
        send_aps(rtx[k].dst, rtx[k].a, rtx[k].len);
    }
}

static const uint8_t *current_tclk(void)
{
    return zb_nib.have_tclk ? zb_nib.tclk : zb_key_za09;
}

/* Candidate keys for an APS-secured frame: unique TCLK (if we have one), then ZA09. */
static int16_t aps_unsecure(uint8_t *a, uint8_t hdr_len, uint8_t len, uint8_t *key_id)
{
    zb_aux_t aux;
    if (!zb_aux_parse(a + hdr_len, (uint8_t)(len - hdr_len), &aux)) return -1;
    *key_id = aux.key_id;
    const uint8_t *src64 = zb_nib.have_nwk_key ? zb_nib.tc_ieee : zb_mac.parent_ieee;
    for (uint8_t c = 0; c < 2; c++) {
        const uint8_t *link = (c == 0) ? (zb_nib.have_tclk ? zb_nib.tclk : NULL) : zb_key_za09;
        if (!link) continue;
        uint8_t k[16];
        switch (aux.key_id) {
        case ZB_KEYID_LINK:      memcpy(k, link, 16); break;
        case ZB_KEYID_TRANSPORT: zb_key_transport_key(link, k); break;
        case ZB_KEYID_LOAD:      zb_key_load_key(link, k); break;
        default: return -1;     /* network key at APS level: not used by Z3 */
        }
        int16_t r = zb_sec_unsecure(a, hdr_len, len, k, src64, &aux);
        if (r >= 0) return r;
    }
    return -1;
}

static zb_tx_status_t send_aps(uint16_t dst, const uint8_t *a, uint8_t n)
{
    bool bcast = dst >= 0xFFF8;
    return zb_nwk_send(ZB_NWK_DATA, dst, ZB_NWK_RADIUS, bcast ? 0 : ZB_NWK_F_DISCOVER, a, n);
}

static void send_ack(uint16_t dst, bool is_cmd, uint8_t req_dst_ep, uint16_t cluster,
                     uint16_t profile, uint8_t req_src_ep, uint8_t counter)
{
    uint8_t a[8], n = 0;
    if (is_cmd) {
        a[n++] = 0x12;                       /* ACK, ack format = command */
    } else {
        a[n++] = 0x02;
        a[n++] = req_src_ep;                 /* dst ep of the ack = src ep of the request */
        wr16(a + n, cluster); n += 2;
        wr16(a + n, profile); n += 2;
        a[n++] = req_dst_ep;
    }
    a[n++] = counter;
    send_aps(dst, a, n);
}

static void aps_cmd(uint16_t src, const uint8_t *c, uint8_t len, bool aps_secured, uint8_t key_id)
{
    if (len < 1) return;
    switch (c[0]) {
    case ZB_APS_CMD_TRANSPORT_KEY:
        if (!aps_secured || len < 2) return;
        if (c[1] == ZB_KEYTYPE_NWK && len >= 35 && key_id == ZB_KEYID_TRANSPORT) {
            const uint8_t *dst64 = c + 19;
            static const uint8_t zero[8];
            if (memcmp(dst64, zb_mac.ieee, 8) && memcmp(dst64, zero, 8)) return;
            if (zb_nib.have_nwk_key && !zb_nib.tc_rejoin) {
                /* key update while on the network: keep it until the trust center's Switch-Key */
                if (memcmp(c + 27, zb_nib.tc_ieee, 8)) return;
                if (c[18] == zb_nib.key_seq) { ZB_LOG("aps: network key %u again", c[18]); return; }
                memcpy(zb_nib.alt_key, c + 2, 16);
                zb_nib.alt_seq = c[18];
                zb_nib.have_alt = 1;
                ZB_LOG("aps: next network key (%u) received, waiting for Switch-Key", c[18]);
                return;
            }
            memcpy(zb_nib.nwk_key, c + 2, 16);
            zb_nib.key_seq = c[18];
            memcpy(zb_nib.tc_ieee, c + 27, 8);
            zb_nib.have_nwk_key = 1;
            zb_nib.events |= ZB_EV_NWK_KEY;
            ZB_LOG("aps: network key received (seq %u)", c[18]);
        } else if (c[1] == ZB_KEYTYPE_TC_LINK && len >= 34 && key_id == ZB_KEYID_LOAD) {
            if (memcmp(c + 18, zb_mac.ieee, 8)) return;
            memcpy(zb_nib.tclk, c + 2, 16);
            zb_nib.have_tclk = 1;
            zb_nib.events |= ZB_EV_TCLK;
            ZB_LOG("aps: unique TC link key received");
        } else {
            ZB_LOG("aps: transport-key type %u key id %u ignored", c[1], key_id);
        }
        break;
    case ZB_APS_CMD_SWITCH_KEY:
        if (len < 2 || src != 0x0000) return;         /* from the trust center (coordinator) */
        ZB_LOG("aps: switch-key to %u", c[1]);
        if (zb_nib.have_alt && c[1] == zb_nib.alt_seq) zb_nwk_switch_key();
        break;
    case ZB_APS_CMD_CONFIRM_KEY:
        if (len < 11 || !aps_secured) return;
        zb_nib.confirm_status = c[1];
        zb_nib.events |= ZB_EV_CONFIRM;
        ZB_LOG("aps: confirm-key status %u type %u", c[1], c[2]);
        break;
    default:
        ZB_LOG("aps: cmd 0x%02x from 0x%04x (ignored)", c[0], src);
    }
}

void zb_aps_input(uint16_t nwk_src, uint8_t *a, uint8_t len, bool nwk_secured, bool nwk_bcast)
{
    if (len < 2) return;
    uint8_t fcf = a[0];
    uint8_t type = fcf & 3, dmode = (fcf >> 2) & 3;
    bool ackfmt = fcf & 0x10, sec = fcf & 0x20, ackreq = fcf & 0x40, exth = fcf & 0x80;
    zb_apsde_ind_t ind;
    memset(&ind, 0, sizeof ind);
    ind.src = nwk_src;
    ind.bcast = nwk_bcast || dmode == 2;
    uint8_t i = 1;
    if (type == 3) return;                       /* inter-PAN */
    if (type == 0 || (type == 2 && !ackfmt)) {
        if (dmode == 3) i += 2;                  /* group address */
        else ind.dst_ep = a[i++];
        if (i + 5 > len) return;
        ind.cluster = rd16(a + i);
        ind.profile = rd16(a + i + 2);
        ind.src_ep = a[i + 4];
        i += 5;
    }
    if (i >= len) return;
    ind.counter = a[i++];
    if (exth) {
        if (i >= len) return;
        if (a[i] & 3) { ZB_LOG("aps: fragmented frame dropped"); return; }
        i++;
    }
    if (i > len) return;

    uint8_t *pl = a + i;
    uint8_t plen = (uint8_t)(len - i), key_id = 0xFF;
    if (sec) {
        int16_t r = aps_unsecure(a, i, len, &key_id);
        if (r < 0) { ZB_LOG("aps: MIC failure (from 0x%04x, #%u)", nwk_src, ind.counter); return; }
        zb_aux_t aux;
        zb_aux_parse(a + i, (uint8_t)(len - i), &aux);
        pl = a + i + zb_aux_len(&aux);
        plen = (uint8_t)r;
    } else if (!nwk_secured) {
        return;                                  /* never act on a completely unsecured frame */
    }

    bool dup = is_dup(nwk_src, ind.counter, type);
    if (ackreq && type != 2 && dmode != 2)
        send_ack(nwk_src, type == 1, ind.dst_ep, ind.cluster, ind.profile, ind.src_ep, ind.counter);
    if (dup) return;

    switch (type) {
    case 0:
        ind.payload = pl;
        ind.len = plen;
        if (zb_aps_data_handler) zb_aps_data_handler(&ind);
        break;
    case 1:
        aps_cmd(nwk_src, pl, plen, sec, key_id);
        break;
    case 2:
        rtx_acked(nwk_src, ind.counter);
        break;
    }
}

zb_tx_status_t zb_aps_data_req(uint16_t dst, uint8_t dst_ep, uint16_t cluster, uint16_t profile,
                               uint8_t src_ep, bool ack_req, const uint8_t *payload, uint8_t len)
{
    uint8_t a[APS_MAX_FRAME + 8];
    bool bcast = dst >= 0xFFF8;
    if (len > sizeof a - 8) return ZB_TX_ERROR;
    uint8_t n = 0;
    a[n++] = (uint8_t)((bcast ? 0x08 : 0x00) | (ack_req && !bcast ? 0x40 : 0));
    a[n++] = dst_ep;
    wr16(a + n, cluster); n += 2;
    wr16(a + n, profile); n += 2;
    a[n++] = src_ep;
    uint8_t counter = zb_nib.aps_counter++;
    a[n++] = counter;
    memcpy(a + n, payload, len);
    n = (uint8_t)(n + len);
    if (n > APS_MAX_FRAME) return ZB_TX_ERROR;
    if (ack_req && !bcast) rtx_add(dst, counter, a, n);
    return send_aps(dst, a, n);
}

/* APS command to the trust center; key_id 0xFF = no APS security */
static zb_tx_status_t aps_cmd_send(const uint8_t *c, uint8_t len, uint8_t key_id, bool ack_req)
{
    uint8_t a[80];
    bool sec = key_id != 0xFF;
    a[0] = (uint8_t)(0x01 | (sec ? 0x20 : 0) | (ack_req ? 0x40 : 0));
    a[1] = zb_nib.aps_counter++;
    uint8_t n;
    if (sec) {
        zb_aux_t aux;
        zb_aux_init(&aux, key_id, zb_nwk_next_fc(), zb_mac.ieee, true, 0);
        uint8_t al = zb_aux_len(&aux);
        memcpy(a + 2 + al, c, len);
        n = zb_sec_secure(a, 2, len, &aux, current_tclk(), NULL);
    } else {
        memcpy(a + 2, c, len);
        n = (uint8_t)(2 + len);
    }
    return send_aps(0x0000, a, n);
}

zb_tx_status_t zb_aps_request_tclk(void)
{
    uint8_t c[2] = { ZB_APS_CMD_REQUEST_KEY, ZB_KEYTYPE_TC_LINK };
    return aps_cmd_send(c, sizeof c, ZB_KEYID_LINK, false);
}

zb_tx_status_t zb_aps_verify_tclk(void)
{
    uint8_t c[26];
    c[0] = ZB_APS_CMD_VERIFY_KEY;
    c[1] = ZB_KEYTYPE_TC_LINK;
    memcpy(c + 2, zb_mac.ieee, 8);
    zb_verify_key_hash(zb_nib.tclk, c + 10);
    return aps_cmd_send(c, sizeof c, 0xFF, false);
}
