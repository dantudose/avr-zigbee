#include "zb_stack.h"
#include "zb_nwk.h"
#include "zb_aps.h"
#include "zb_zdo.h"
#include "zb_zcl.h"
#include "zb_log.h"
#include <string.h>
#include <stddef.h>

static zb_state_t state;
static uint32_t t_state, t_poll, t_req, fast_until, t_dirty, t_parent_ok, t_joined;
static bool interview;                  /* (re)joined recently: the hub is interviewing us */
static uint8_t tries, poll_fail, dirty;
static bool rejoin_ext;                 /* last Rejoin Request went out from our IEEE */
static bool tc_first;                   /* start the rejoin with a trust-center rejoin */
static bool await_key;                  /* TC rejoin accepted, network key still to come */

/* ---- persistent network state ---------------------------------------------------- */

#define NV_MAGIC   0x5A42          /* "ZB" */
#define NV_VERSION 2               /* 2: + extended PAN ID (version 1 records still load) */

typedef struct {
    uint8_t  channel;
    uint16_t pan, short_addr;
    zb_mac_addr_t parent;
    uint8_t  parent_ieee[8];
    uint8_t  nwk_key[16], key_seq, tc_ieee[8], tclk[16], have_tclk;
    uint8_t  n_binds;
    zb_binding_t binds[ZB_MAX_BINDINGS];
    uint8_t  n_rcfg;
    zb_zcl_report_cfg_t rcfg[ZB_ZCL_MAX_REPORT_CFG];
} nv_body_t;

typedef struct {
    uint16_t magic;
    uint8_t  version, size_check;
    nv_body_t b;
    uint8_t  ext_pan[8];
    uint16_t crc;
} nv_t;

typedef struct {                   /* version 1: no extended PAN ID */
    uint16_t magic;
    uint8_t  version, size_check;
    nv_body_t b;
    uint16_t crc;
} nv1_t;

static uint16_t crc16(const uint8_t *p, uint16_t n)
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= *p++;
        for (uint8_t k = 0; k < 8; k++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1);
    }
    return c;
}

static nv_t nv;                    /* one buffer for load and save (RAM is tight) */

static void nv_save(void)
{
    nv_body_t *b = &nv.b;
    memset(&nv, 0, sizeof nv);
    nv.magic = NV_MAGIC;
    nv.version = NV_VERSION;
    nv.size_check = (uint8_t)sizeof nv;
    b->channel = zb_mac.channel;
    b->pan = zb_mac.pan;
    b->short_addr = zb_mac.short_addr;
    b->parent = zb_mac.parent;
    memcpy(b->parent_ieee, zb_mac.parent_ieee, 8);
    memcpy(b->nwk_key, zb_nib.nwk_key, 16);
    b->key_seq = zb_nib.key_seq;
    memcpy(b->tc_ieee, zb_nib.tc_ieee, 8);
    memcpy(b->tclk, zb_nib.tclk, 16);
    b->have_tclk = zb_nib.have_tclk;
    b->n_binds = zb_zdo_export(b->binds, ZB_MAX_BINDINGS);
    b->n_rcfg = zb_zcl_export_reporting(b->rcfg, ZB_ZCL_MAX_REPORT_CFG);
    memcpy(nv.ext_pan, zb_nib.ext_pan, 8);
    nv.crc = crc16((const uint8_t *)&nv, (uint16_t)offsetof(nv_t, crc));
    zb_plat_nv_write(0, &nv, sizeof nv);
    ZB_LOG("stack: network state saved (%u bindings, %u report configs)", b->n_binds, b->n_rcfg);
}

static void nv_erase(void)
{
    uint16_t z = 0;
    zb_plat_nv_write(0, &z, sizeof z);
}

static bool nv_load(void)
{
    zb_plat_nv_read(0, &nv, sizeof nv);
    if (nv.magic != NV_MAGIC) return false;
    const nv_body_t *b = &nv.b;
    if (nv.version == NV_VERSION && nv.size_check == (uint8_t)sizeof nv &&
        nv.crc == crc16((const uint8_t *)&nv, (uint16_t)offsetof(nv_t, crc))) {
        memcpy(zb_nib.ext_pan, nv.ext_pan, 8);
    } else {
        const nv1_t *v1 = (const nv1_t *)&nv;
        if (v1->version != 1 || v1->size_check != (uint8_t)sizeof(nv1_t) ||
            v1->crc != crc16((const uint8_t *)v1, (uint16_t)offsetof(nv1_t, crc)))
            return false;
        memset(zb_nib.ext_pan, 0, 8);          /* learnt from a beacon if we ever rescan */
        dirty = 1;                             /* rewrite as version 2 once joined */
    }
    zb_mac.channel = b->channel;
    zb_mac.pan = b->pan;
    zb_mac.short_addr = b->short_addr;
    zb_mac.parent = b->parent;
    memcpy(zb_mac.parent_ieee, b->parent_ieee, 8);
    memcpy(zb_nib.nwk_key, b->nwk_key, 16);
    zb_nib.key_seq = b->key_seq;
    zb_nib.have_nwk_key = 1;
    memcpy(zb_nib.tc_ieee, b->tc_ieee, 8);
    memcpy(zb_nib.tclk, b->tclk, 16);
    zb_nib.have_tclk = b->have_tclk;
    zb_zdo_import(b->binds, b->n_binds);
    if (zb_zcl_device()) zb_zcl_import_reporting(b->rcfg, b->n_rcfg);
    return true;
}

void zb_stack_nv_dirty(void)
{
    dirty = 1;
    t_dirty = zb_plat_ms();
}

void zb_stack_activity(uint32_t fast_ms)
{
    uint32_t until = zb_plat_ms() + fast_ms;
    if ((int32_t)(until - fast_until) > 0) fast_until = until;
}

/* ---- state ------------------------------------------------------------------------- */

static void set_state(zb_state_t s)
{
    if (s == ZB_ST_JOINED) {
        zb_zcl_reporting_start();
        zb_stack_nv_dirty();
        /* after a join or rejoin (not a resume) the hub interviews us, slowly */
        interview = state != ZB_ST_RESUMING;
        t_joined = zb_plat_ms();
    }
    state = s;
    t_state = zb_plat_ms();
    tries = 0;
    await_key = false;
    if (s != ZB_ST_REJOINING) zb_nib.tc_rejoin = 0;
    ZB_LOG("stack: -> %s", zb_stack_state_name(s));
}

const char *zb_stack_state_name(zb_state_t s)
{
    static const char *const n[] = { "idle", "wait network key", "wait TC link key",
                                     "wait confirm-key", "JOINED", "failed", "left",
                                     "resuming", "rejoining" };
    return s <= ZB_ST_REJOINING ? n[s] : "?";
}

zb_state_t zb_stack_state(void) { return state; }

static void data_handler(const zb_apsde_ind_t *ind)
{
    if (ind->dst_ep == 0) { if (ind->profile == 0x0000) zb_zdo_input(ind); return; }
    const zb_device_t *d = zb_zcl_device();
    if (d && (ind->dst_ep == d->ep || ind->dst_ep == 0xFF)) zb_zcl_input(ind);
    else ZB_LOG("aps: data ep%u->ep%u profile 0x%04x cluster 0x%04x, %u bytes",
                ind->src_ep, ind->dst_ep, ind->profile, ind->cluster, ind->len);
}

void zb_stack_init(const uint8_t ieee_le[8], uint32_t out_fc)
{
    zb_mac_init(ieee_le);
    zb_nwk_init(out_fc);
    zb_aps_data_handler = data_handler;
    state = ZB_ST_IDLE;
    dirty = 0;
}

static void start_session(zb_state_t s, uint32_t fast_ms)
{
    poll_fail = 0;
    t_parent_ok = zb_plat_ms();
    fast_until = zb_plat_ms();
    zb_stack_activity(fast_ms);
    t_poll = zb_plat_ms() - ZB_POLL_FAST_MS;   /* poll right away */
    set_state(s);
}

zb_state_t zb_stack_join(const zb_beacon_t *b)
{
    uint32_t fc = zb_nib.out_fc;
    zb_nwk_init(fc);                       /* forget old keys, keep the frame counter */
    zb_aps_reset();                        /* no retransmissions from an old session */
    zb_zdo_reset();                        /* the hub sets bindings and reporting again */
    if (zb_zcl_device()) zb_zcl_init(zb_zcl_device());
    nv_erase();
    zb_assoc_status_t st = zb_mac_associate(b, ZB_CAPABILITY);
    if (st != ZB_ASSOC_SUCCESS) {
        ZB_LOG("stack: association failed, status 0x%02x", st);
        set_state(ZB_ST_FAILED);
        return state;
    }
    ZB_LOG("stack: associated, short 0x%04x", zb_mac.short_addr);
    memcpy(zb_nib.ext_pan, b->ext_pan, 8);
    start_session(ZB_ST_WAIT_NWK_KEY, ZB_FAST_AFTER_JOIN_MS);
    return state;
}

static void radio_to_network(void)
{
    zb_plat_set_channel(zb_mac.channel);
    zb_plat_set_addr(zb_mac.pan, zb_mac.short_addr, zb_mac.ieee);
    zb_plat_set_promisc(false);
}

bool zb_stack_resume(void)
{
    if (!nv_load()) return false;
    zb_aps_reset();
    radio_to_network();
    ZB_LOG("stack: restored network: pan 0x%04x ch%u short 0x%04x, %s TC link key",
           zb_mac.pan, zb_mac.channel, zb_mac.short_addr, zb_nib.have_tclk ? "unique" : "global");
    start_session(ZB_ST_RESUMING, 5000);
    return true;
}

static void rejoin(bool tc)
{
    if (!zb_nib.have_nwk_key) return;
    zb_aps_reset();
    radio_to_network();
    start_session(ZB_ST_REJOINING, 5000);
    tc_first = tc;
    t_req = zb_plat_ms() - 60000UL;        /* first request right away */
}

void zb_stack_rejoin(void) { rejoin(false); }
void zb_stack_tc_rejoin(void) { rejoin(true); }

/* Tell the parent we're leaving (the NLME-LEAVE announcement), so it and the trust center
 * drop us even if the hub's own Leave request timed out on a sleeping device. Only while
 * we think we're on the network. */
static void announce_leave(void)
{
    if (state != ZB_ST_JOINED && state != ZB_ST_RESUMING && state != ZB_ST_REJOINING) return;
    if (!zb_nib.have_nwk_key) return;
    ZB_LOG("stack: Leave announced %u", zb_nwk_leave(false));
}

void zb_stack_leave(void)
{
    announce_leave();
    zb_stack_factory_reset();
}

void zb_stack_factory_reset(void)
{
    nv_erase();
    uint32_t fc = zb_nib.out_fc;
    zb_nwk_init(fc);
    zb_aps_reset();
    zb_zdo_reset();
    if (zb_zcl_device()) zb_zcl_init(zb_zcl_device());
    zb_mac.short_addr = ZB_SHORT_NONE;
    state = ZB_ST_IDLE;
    ZB_LOG("stack: network forgotten");
}

static zb_tx_status_t poll(void)
{
    zb_tx_status_t st;
    if (state == ZB_ST_REJOINING && rejoin_ext) {   /* asked as an unknown device: poll from IEEE */
        uint16_t me = zb_mac.short_addr;
        zb_mac.short_addr = ZB_SHORT_NONE;
        st = zb_mac_poll();
        zb_mac.short_addr = me;
    } else {
        st = zb_mac_poll();
    }
    if (st == ZB_TX_NO_ACK) { if (poll_fail < 255) poll_fail++; return st; }
    poll_fail = 0;
    t_parent_ok = zb_plat_ms();
    if (st == ZB_TX_OK_PENDING) {
        zb_mac_frame_t f;
        bool more = false;
        while (zb_mac_recv(&f, ZB_MAC_PENDING_WAIT_MS)) {
            more = f.h.pending;             /* parent has more frames queued for us */
            zb_nwk_input(&f);
        }
        if (more) t_poll = zb_plat_ms() - ZB_POLL_FAST_MS;   /* poll again right away */
    }
    return st;
}

static bool fast_polling(uint32_t now)
{
    if (state == ZB_ST_WAIT_NWK_KEY || state == ZB_ST_WAIT_TCLK || state == ZB_ST_WAIT_CONFIRM ||
        state == ZB_ST_RESUMING) return true;
    return (int32_t)(fast_until - now) > 0 || zb_aps_pending();
}

static uint32_t poll_interval(uint32_t now)
{
    if (fast_polling(now)) return ZB_POLL_FAST_MS;
    if (interview && state == ZB_ST_JOINED) {
        if ((uint32_t)(now - t_joined) < ZB_INTERVIEW_MS) return ZB_POLL_INTERVIEW_MS;
        interview = false;
    }
    return ZB_POLL_LONG_MS;
}

static bool may_poll(uint32_t now)
{
    /* rejoining: poll only for the response, shortly after each Rejoin Request */
    return state != ZB_ST_FAILED && (state != ZB_ST_REJOINING || (int32_t)(fast_until - now) > 0);
}

/* Rejoin schedule: 3 quick attempts, then one a minute for ~10 min, every 5 min for the
 * next hour, then every 15 min: the hub may be rebooting, or gone for a long time. */
static uint32_t rejoin_gap(void)
{
    if (tries < 3) return 3000UL;
    if (tries < 13) return 60000UL;
    if (tries < 25) return 300000UL;
    return 900000UL;
}

typedef enum { RJ_SHORT, RJ_IEEE, RJ_TC } rejoin_kind_t;

/* Attempt n (1-based): from our short address (what SmartThings answers), every third from
 * the IEEE (the parent may have lost our short address), and among the slow ones also an
 * unsecured trust-center rejoin (we may have missed a network key update). */
static rejoin_kind_t rejoin_kind(uint8_t n)
{
    if (n == 1 && tc_first) return RJ_TC;
    if (n <= 3) return n == 3 ? RJ_IEEE : RJ_SHORT;
    static const rejoin_kind_t cycle[4] = { RJ_SHORT, RJ_SHORT, RJ_IEEE, RJ_TC };
    return cycle[(n - 4) % 4];
}

/* every 6th slow attempt: has the network moved to another channel / PAN ID? */
static bool rescan_due(uint8_t n) { return n >= 4 && (n - 4) % 6 == 5; }

typedef struct { zb_beacon_t b; bool found; } rescan_t;

static void on_rescan_beacon(const zb_beacon_t *b, void *ctx)
{
    static const uint8_t zero[8];
    rescan_t *r = ctx;
    if (!b->zigbee || b->coord.mode != ZB_ADDR_SHORT || b->coord.short_addr != zb_mac.parent.short_addr)
        return;                             /* only our parent: rejoin keeps the parent */
    bool same = memcmp(zb_nib.ext_pan, zero, 8) ? !memcmp(b->ext_pan, zb_nib.ext_pan, 8)
                                                : b->pan == zb_mac.pan;
    if (same && (!r->found || b->lqi > r->b.lqi)) { r->b = *b; r->found = true; }
}

static void rescan(void)
{
    static rescan_t r;
    memset(&r, 0, sizeof r);
    ZB_LOG("stack: rejoin keeps failing: looking for our network on all channels");
    zb_mac_active_scan(ZB_CHANNELS_ALL, 100, on_rescan_beacon, &r);
    if (!r.found) {
        ZB_LOG("stack: our parent's beacon not heard");
    } else if (r.b.channel != zb_mac.channel || r.b.pan != zb_mac.pan) {
        ZB_LOG("stack: network moved: ch%u pan 0x%04x -> ch%u pan 0x%04x", zb_mac.channel,
               zb_mac.pan, r.b.channel, r.b.pan);
        zb_mac.channel = r.b.channel;
        zb_mac.pan = r.b.pan;
        dirty = 1;                          /* saved once joined again */
    } else {
        ZB_LOG("stack: network still on ch%u", zb_mac.channel);
    }
    if (r.found) memcpy(zb_nib.ext_pan, r.b.ext_pan, 8);
    radio_to_network();
}

static uint32_t until(uint32_t t, uint32_t now) { return (int32_t)(t - now) > 0 ? t - now : 0; }

uint32_t zb_stack_sleep_ms(void)
{
    if (zb_nib.events) return 0;
    if (state != ZB_ST_JOINED && state != ZB_ST_REJOINING) return 0;   /* handshakes: stay up */
    uint32_t now = zb_plat_ms(), w = UINT32_MAX, x;
    if (may_poll(now)) w = until(t_poll + poll_interval(now), now);
    if (state == ZB_ST_JOINED) {
        if (dirty && (x = until(t_dirty + 1001, now)) < w) w = x;    /* saved only while joined */
        if ((x = zb_zcl_report_wait_ms()) < w) w = x;
    } else if ((x = until(t_req + rejoin_gap() + 1, now)) < w) {
        w = x;                              /* the next attempt is due once now - t_req > gap */
    }
    return w;
}

static void announce(void)
{
    ZB_LOG("stack: Device_annce %u", zb_zdo_device_annce(ZB_CAPABILITY));
    ZB_LOG("stack: EdTimeoutReq %u", zb_nwk_ed_timeout_req(ZB_ED_TIMEOUT_IDX));
}

static void rejoined(void)
{
    zb_nib.tc_rejoin = 0;
    zb_nwk_reset_dups();
    announce();
    zb_stack_activity(ZB_FAST_AFTER_REJOIN_MS);
    set_state(ZB_ST_JOINED);
}

void zb_stack_task(void)
{
    if (state == ZB_ST_IDLE || state == ZB_ST_LEFT) return;
    uint32_t now = zb_plat_ms();

    zb_mac_frame_t f;
    while (zb_mac_recv(&f, 0)) zb_nwk_input(&f);
    zb_aps_task();
    uint32_t interval = poll_interval(now);
    bool polled = false;
    zb_tx_status_t pst = ZB_TX_OK;
    if (may_poll(now) && (uint32_t)(now - t_poll) >= interval) {
        t_poll = now;
        pst = poll();
        polled = true;
    }

    uint8_t ev = zb_nib.events;
    zb_nib.events = 0;
    now = zb_plat_ms();
    if (ev & ZB_EV_DATA) zb_stack_activity(ZB_FAST_AFTER_RX_MS);
    if (ev & ZB_EV_LEAVE) {
        announce_leave();
        zb_aps_reset();
        nv_erase();
        dirty = 0;
        set_state(ZB_ST_LEFT);
        return;
    }
    if (ev & ZB_EV_LEAVE_REJOIN) {
        /* no announcement: a hub may take it as "gone" (Zigbee2MQTT deletes the device),
         * but we're coming straight back */
        ZB_LOG("stack: asked to rejoin");
        zb_stack_rejoin();
        return;
    }

    if (dirty && state == ZB_ST_JOINED && (uint32_t)(now - t_dirty) > 1000) {
        dirty = 0;                          /* batch the interview's changes into one write */
        nv_save();
    }
    if (state == ZB_ST_JOINED) {
        if (zb_nib.key_unknown) {
            zb_nib.key_unknown = 0;
            ZB_LOG("stack: the network uses a key we don't have: trust-center rejoin");
            rejoin(true);
            return;
        }
        zb_zcl_report_task();
        /* a hub can go deaf for a minute (SmartThings does): don't rejoin over a short gap */
        if (poll_fail >= 4 && (uint32_t)(now - t_parent_ok) >= ZB_PARENT_LOST_MS) {
            ZB_LOG("stack: parent silent for %lu s, rejoining", (unsigned long)((now - t_parent_ok) / 1000));
            zb_stack_rejoin();
        }
        return;
    }

    switch (state) {
    case ZB_ST_WAIT_NWK_KEY:
        if (ev & ZB_EV_NWK_KEY) {
            /* the TH01 announces ~65 ms after the key; SmartThings drops a silent child */
            announce();
            ZB_LOG("stack: Node_Desc_req %u", zb_zdo_node_desc_req(0x0000));
            set_state(ZB_ST_WAIT_TCLK);
        } else if ((uint32_t)(now - t_state) > ZB_NWK_KEY_WAIT_MS) {
            ZB_LOG("stack: no network key within %u s", (unsigned)(ZB_NWK_KEY_WAIT_MS / 1000));
            set_state(ZB_ST_FAILED);
        }
        break;
    case ZB_ST_WAIT_TCLK:
        if (ev & ZB_EV_TCLK) {
            ZB_LOG("stack: Verify-Key %u", zb_aps_verify_tclk());
            set_state(ZB_ST_WAIT_CONFIRM);
            t_req = now;
            tries = 1;
        } else if ((tries == 0 && (uint32_t)(now - t_state) > 500) ||
                   (tries > 0 && (uint32_t)(now - t_req) > 3000)) {
            if (tries == 3) {
                ZB_LOG("stack: no TC link key from the trust center, keeping ZigBeeAlliance09");
                set_state(ZB_ST_JOINED);
                break;
            }
            ZB_LOG("stack: Request-Key %u", zb_aps_request_tclk());
            tries++;
            t_req = now;
        }
        break;
    case ZB_ST_WAIT_CONFIRM:
        if (ev & ZB_EV_CONFIRM) {
            if (zb_nib.confirm_status == 0) set_state(ZB_ST_JOINED);
            else { ZB_LOG("stack: confirm-key status %u", zb_nib.confirm_status); set_state(ZB_ST_FAILED); }
        } else if ((uint32_t)(now - t_req) > 3000) {
            if (tries == 3) { set_state(ZB_ST_FAILED); break; }
            ZB_LOG("stack: Verify-Key (retry) %u", zb_aps_verify_tclk());
            tries++;
            t_req = now;
        }
        break;
    case ZB_ST_RESUMING:
        /* the parent ACKs polls only from children it knows */
        if (polled && pst != ZB_TX_NO_ACK) {
            ZB_LOG("stack: parent still knows us");
            set_state(ZB_ST_JOINED);
        } else if (poll_fail >= 3) {
            ZB_LOG("stack: parent doesn't answer, rejoining");
            zb_stack_rejoin();
        }
        break;
    case ZB_ST_REJOINING:
        if (zb_nib.key_unknown) { zb_nib.key_unknown = 0; tc_first = true; }
        if (await_key) {                    /* trust-center rejoin: the key follows the response */
            if (ev & ZB_EV_NWK_KEY) { ZB_LOG("stack: network key %u after TC rejoin", zb_nib.key_seq); rejoined(); }
            else if ((uint32_t)(now - t_req) > 5000) { ZB_LOG("stack: no network key after TC rejoin"); await_key = false; }
            break;
        }
        if (ev & ZB_EV_REJOIN_RSP) {
            if (zb_nib.rejoin_status == 0) {
                zb_mac.short_addr = zb_nib.rejoin_short;
                zb_plat_set_addr(zb_mac.pan, zb_mac.short_addr, zb_mac.ieee);
                rejoin_ext = false;         /* we have a short address again: poll from it */
                if (zb_nib.tc_rejoin && !(ev & ZB_EV_NWK_KEY)) {
                    await_key = true;
                    t_req = now;
                    zb_stack_activity(5000);
                } else {
                    rejoined();
                }
            } else {
                ZB_LOG("stack: rejoin refused (status %u), network forgotten", zb_nib.rejoin_status);
                nv_erase();
                set_state(ZB_ST_LEFT);
            }
        } else if ((uint32_t)(now - t_req) > rejoin_gap()) {
            if (tries < 255) tries++;
            if (rescan_due(tries)) rescan();
            now = zb_plat_ms();
            t_req = now;
            rejoin_kind_t k = rejoin_kind(tries);
            if (tc_first && tries > 1 && k == RJ_SHORT) k = RJ_TC;   /* a key mismatch seen meanwhile */
            if (k == RJ_TC) tc_first = false;
            rejoin_ext = k == RJ_IEEE;
            zb_tx_status_t st;
            if (k == RJ_TC) {
                st = zb_nwk_tc_rejoin_req(ZB_CAPABILITY);
            } else {
                zb_nib.tc_rejoin = 0;
                st = zb_nwk_rejoin_req(ZB_CAPABILITY, rejoin_ext);
            }
            ZB_LOG("stack: Rejoin Request (attempt %u%s) %u", tries,
                   k == RJ_TC ? ", trust center" : k == RJ_IEEE ? ", from IEEE" : "", st);
            zb_stack_activity(3000);
            t_poll = now - ZB_POLL_FAST_MS + 100;   /* first poll ~100 ms after the request */
        }
        break;
    default:
        break;
    }
}
