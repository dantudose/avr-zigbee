#include "zb_zcl.h"
#include "zb_nwk.h"
#include "zb_zdo.h"
#include "zb_stack.h"
#include "zb_log.h"
#include <string.h>

/* frame control */
#define FC_CLUSTER   0x01
#define FC_MANUF     0x04
#define FC_TO_CLIENT 0x08
#define FC_NO_DEFRSP 0x10

#define MAX_RSP 72      /* ZCL payload that still fits one secured frame with headroom */

static const zb_device_t *dev;
static zb_zcl_report_cfg_t rcfg[ZB_ZCL_MAX_REPORT_CFG];
static struct { int32_t last; uint32_t t_last; uint8_t first, force; } rst[ZB_ZCL_MAX_REPORT_CFG];
static uint8_t n_rcfg, tsn;

static void report_reset(uint8_t i)
{
    rst[i].first = 1;
    rst[i].force = 0;
    rst[i].t_last = zb_plat_ms();
}

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

void zb_zcl_init(const zb_device_t *d)
{
    dev = d;
    n_rcfg = 0;
    for (uint8_t i = 0; i < d->n_report_defaults && i < ZB_ZCL_MAX_REPORT_CFG; i++)
        rcfg[n_rcfg++] = d->report_defaults[i];
    tsn = zb_plat_rand();
}

const zb_device_t *zb_zcl_device(void) { return dev; }
uint8_t zb_zcl_next_tsn(void) { return tsn++; }

const zb_zcl_report_cfg_t *zb_zcl_report_cfg(uint8_t i) { return i < n_rcfg ? &rcfg[i] : NULL; }

const zb_zcl_attr_t *zb_zcl_find_attr(uint16_t cluster, uint16_t id)
{
    for (uint8_t i = 0; i < dev->n_attrs; i++)
        if (dev->attrs[i].cluster == cluster && dev->attrs[i].id == id) return &dev->attrs[i];
    return NULL;
}

static bool has_server_cluster(uint16_t c)
{
    for (uint8_t i = 0; i < dev->n_in; i++) if (dev->in[i] == c) return true;
    return false;
}

uint8_t zb_zcl_type_len(uint8_t type, const uint8_t *data)
{
    switch (type) {
    case ZCL_BOOL: case ZCL_BITMAP8: case ZCL_U8: case ZCL_I8: case ZCL_ENUM8: case 0x08:
        return 1;
    case ZCL_BITMAP16: case ZCL_U16: case ZCL_I16: case ZCL_ENUM16: case 0x09:
        return 2;
    case 0x0A: case 0x1A: case 0x22: case 0x2A:
        return 3;
    case 0x0B: case 0x1B: case ZCL_U32: case ZCL_I32: case 0x39: case 0xE2:
        return 4;
    case ZCL_STR: case 0x41:
        return data ? (uint8_t)(1 + data[0]) : 0;
    default:
        return 0;
    }
}

static bool is_analog(uint8_t type)
{
    return (type >= 0x20 && type <= 0x2F) || (type >= 0x38 && type <= 0x3A) ||
           (type >= 0xE0 && type <= 0xE2);
}

/* Serialize an attribute value; returns bytes written or 0 if it doesn't fit. */
static uint8_t put_value(uint8_t *p, uint8_t room, const zb_zcl_attr_t *a)
{
    if (a->type == ZCL_STR) {
        const char *s = a->value;
        uint8_t n = (uint8_t)strlen(s);
        if (room < n + 1) return 0;
        p[0] = n;
        memcpy(p + 1, s, n);
        return (uint8_t)(n + 1);
    }
    uint8_t n = zb_zcl_type_len(a->type, NULL);
    if (!n || room < n) return 0;
    memcpy(p, a->value, n);              /* little-endian host (AVR and x86/ARM) */
    return n;
}

zb_tx_status_t zb_zcl_send(uint16_t dst, uint8_t dst_ep, uint16_t cluster, uint8_t fc,
                           uint8_t t, uint8_t cmd, const uint8_t *payload, uint8_t len, bool ack_req)
{
    uint8_t z[3 + MAX_RSP + 8];
    if (len > MAX_RSP + 8) return ZB_TX_ERROR;
    z[0] = fc;
    z[1] = t;
    z[2] = cmd;
    memcpy(z + 3, payload, len);
    return zb_aps_data_req(dst, dst_ep, cluster, dev->profile, dev->ep, ack_req, z, (uint8_t)(3 + len));
}

/* ---- global commands ------------------------------------------------------------- */

static uint8_t do_read(uint16_t cl, const uint8_t *p, uint8_t n, uint8_t *r)
{
    uint8_t o = 0;
    for (uint8_t i = 0; i + 1 < n; i += 2) {
        uint16_t id = rd16(p + i);
        const zb_zcl_attr_t *a = zb_zcl_find_attr(cl, id);
        if (o + 4 > MAX_RSP) break;
        wr16(r + o, id);
        if (!a) { r[o + 2] = ZCL_UNSUP_ATTRIBUTE; o += 3; continue; }
        uint8_t v = put_value(r + o + 4, (uint8_t)(MAX_RSP - o - 4), a);
        if (!v) break;                   /* doesn't fit: the client reads the rest again */
        r[o + 2] = ZCL_SUCCESS;
        r[o + 3] = a->type;
        o = (uint8_t)(o + 4 + v);
    }
    return o;
}

static uint8_t do_write(uint16_t cl, const uint8_t *p, uint8_t n, uint8_t *r, bool *all_ok)
{
    uint8_t o = 0, i = 0;
    *all_ok = true;
    while (i + 3 <= n) {
        uint16_t id = rd16(p + i);
        uint8_t type = p[i + 2];
        uint8_t len = zb_zcl_type_len(type, p + i + 3);
        if (!len || i + 3 + len > n) break;
        const zb_zcl_attr_t *a = zb_zcl_find_attr(cl, id);
        uint8_t st = ZCL_SUCCESS;
        if (!a) st = ZCL_UNSUP_ATTRIBUTE;
        else if (a->type != type) st = ZCL_INVALID_DATA_TYPE;
        else if (!(a->flags & ZCL_A_WRITABLE) || type == ZCL_STR) st = ZCL_READ_ONLY;
        else memcpy(a->value, p + i + 3, len);
        if (st != ZCL_SUCCESS && o + 3 <= MAX_RSP) {
            *all_ok = false;
            r[o++] = st;
            wr16(r + o, id);
            o += 2;
        }
        if (st == ZCL_SUCCESS && cl == ZCL_CLUSTER_IDENTIFY && id == 0 && dev->on_identify)
            dev->on_identify(rd16(p + i + 3));
        i = (uint8_t)(i + 3 + len);
    }
    if (*all_ok) r[o++] = ZCL_SUCCESS;
    return o;
}

static zb_zcl_report_cfg_t *find_rcfg(uint16_t cl, uint16_t id)
{
    for (uint8_t i = 0; i < n_rcfg; i++)
        if (rcfg[i].cluster == cl && rcfg[i].attr == id) return &rcfg[i];
    return NULL;
}

static uint8_t do_cfg_report(uint16_t cl, const uint8_t *p, uint8_t n, uint8_t *r)
{
    uint8_t o = 0, i = 0;
    bool all_ok = true;
    while (i < n) {
        if (i + 3 > n) return 0xFF;
        uint8_t dir = p[i];
        uint16_t id = rd16(p + i + 1);
        uint8_t st = ZCL_SUCCESS;
        if (dir == 0) {
            if (i + 8 > n) return 0xFF;
            uint8_t type = p[i + 3];
            uint16_t mn = rd16(p + i + 4), mx = rd16(p + i + 6);
            uint8_t cl_len = is_analog(type) ? zb_zcl_type_len(type, NULL) : 0;
            if (i + 8 + cl_len > n) return 0xFF;
            uint32_t change = 0;
            for (uint8_t k = 0; k < cl_len; k++) change |= (uint32_t)p[i + 8 + k] << (8 * k);
            const zb_zcl_attr_t *a = zb_zcl_find_attr(cl, id);
            if (!a) st = ZCL_UNSUP_ATTRIBUTE;
            else if (!(a->flags & ZCL_A_REPORTABLE)) st = ZCL_UNREPORTABLE;
            else if (a->type != type) st = ZCL_INVALID_DATA_TYPE;
            else {
                zb_zcl_report_cfg_t *c = find_rcfg(cl, id);
                if (!c && n_rcfg < ZB_ZCL_MAX_REPORT_CFG) c = &rcfg[n_rcfg++];
                if (!c) st = ZCL_FAILURE;
                else {
                    c->cluster = cl; c->attr = id; c->min_s = mn; c->max_s = mx; c->change = change;
                    report_reset((uint8_t)(c - rcfg));
                    zb_stack_nv_dirty();
                }
                ZB_LOG("zcl: report cfg 0x%04x/0x%04x min %u max %u change %lu", cl, id, mn, mx,
                       (unsigned long)change);
            }
            i = (uint8_t)(i + 8 + cl_len);
        } else {
            st = ZCL_UNSUP_ATTRIBUTE;       /* we don't receive reports */
            i = (uint8_t)(i + 5);
        }
        if (st != ZCL_SUCCESS && o + 4 <= MAX_RSP) {
            all_ok = false;
            r[o++] = st;
            r[o++] = dir;
            wr16(r + o, id);
            o += 2;
        }
    }
    if (all_ok) r[o++] = ZCL_SUCCESS;
    return o;
}

static uint8_t do_read_report_cfg(uint16_t cl, const uint8_t *p, uint8_t n, uint8_t *r)
{
    uint8_t o = 0;
    for (uint8_t i = 0; i + 3 <= n; i += 3) {
        uint8_t dir = p[i];
        uint16_t id = rd16(p + i + 1);
        const zb_zcl_attr_t *a = zb_zcl_find_attr(cl, id);
        zb_zcl_report_cfg_t *c = find_rcfg(cl, id);
        if (o + 4 + 1 + 4 + 4 > MAX_RSP) break;
        uint8_t st = !a ? ZCL_UNSUP_ATTRIBUTE : !(a->flags & ZCL_A_REPORTABLE) ? ZCL_UNREPORTABLE
                   : (dir != 0 || !c) ? ZCL_NOT_FOUND : ZCL_SUCCESS;
        r[o++] = st;
        r[o++] = dir;
        wr16(r + o, id);
        o += 2;
        if (st != ZCL_SUCCESS) continue;
        r[o++] = a->type;
        wr16(r + o, c->min_s);
        wr16(r + o + 2, c->max_s);
        o += 4;
        if (is_analog(a->type)) {
            uint8_t k = zb_zcl_type_len(a->type, NULL);
            for (uint8_t b = 0; b < k; b++) r[o++] = (uint8_t)(c->change >> (8 * b));
        }
    }
    return o;
}

static uint8_t do_discover(uint16_t cl, const uint8_t *p, uint8_t n, uint8_t *r)
{
    if (n < 3) return 0;
    uint16_t start = rd16(p);
    uint8_t max = p[2], o = 1, cnt = 0;
    r[0] = 1;                                   /* discovery complete, unless we stop early */
    for (uint8_t i = 0; i < dev->n_attrs; i++) {
        const zb_zcl_attr_t *a = &dev->attrs[i];
        if (a->cluster != cl || a->id < start) continue;
        if (cnt == max || o + 3 > MAX_RSP) { r[0] = 0; break; }
        wr16(r + o, a->id);
        r[o + 2] = a->type;
        o += 3;
        cnt++;
    }
    return o;
}

/* ---- cluster-specific commands --------------------------------------------------- */

static uint8_t ota_query(uint16_t dst, uint8_t dst_ep)
{
    uint8_t q[9];
    q[0] = 0x00;                                /* field control: no hardware version */
    wr16(q + 1, dev->manufacturer_code);
    wr16(q + 3, dev->ota_image_type);
    for (uint8_t k = 0; k < 4; k++) q[5 + k] = (uint8_t)(dev->ota_file_version >> (8 * k));
    zb_zcl_send(dst, dst_ep, ZCL_CLUSTER_OTA, FC_CLUSTER, zb_zcl_next_tsn(), 0x01, q, sizeof q, true);
    return ZCL_SUCCESS;
}

/* returns a ZCL status for the default response, or 0xFF if a specific response was sent */
static uint8_t cluster_cmd(const zb_apsde_ind_t *ind, bool to_client, uint8_t t, uint8_t cmd,
                           const uint8_t *p, uint8_t n)
{
    if (ind->cluster == ZCL_CLUSTER_OTA && to_client) {
        if (cmd == 0x00) {                      /* Image Notify -> Query Next Image */
            ZB_LOG("zcl: OTA image notify, querying");
            ota_query(ind->src, ind->src_ep);
            return 0xFF;                        /* a broadcast/notify gets no default rsp */
        }
        if (cmd == 0x02) {                      /* Query Next Image Response */
            ZB_LOG("zcl: OTA query response status 0x%02x", n ? p[0] : 0xFF);
            return ZCL_SUCCESS;
        }
        return ZCL_UNSUP_CLUSTER_CMD;
    }
    if (to_client) return ZCL_UNSUP_CLUSTER_CMD;
    if (!has_server_cluster(ind->cluster)) return ZCL_UNSUP_CLUSTER_CMD;
    if (ind->cluster == ZCL_CLUSTER_IDENTIFY) {
        if (cmd == 0x00 && n >= 2) {            /* Identify(time) */
            const zb_zcl_attr_t *a = zb_zcl_find_attr(ZCL_CLUSTER_IDENTIFY, 0);
            if (a) memcpy(a->value, p, 2);
            if (dev->on_identify) dev->on_identify(rd16(p));
            ZB_LOG("zcl: identify %u s", rd16(p));
            return ZCL_SUCCESS;
        }
        if (cmd == 0x01) {                      /* Identify Query */
            const zb_zcl_attr_t *a = zb_zcl_find_attr(ZCL_CLUSTER_IDENTIFY, 0);
            uint16_t left = a ? *(const uint16_t *)a->value : 0;
            if (!left) return ZCL_SUCCESS;      /* not identifying: default rsp */
            uint8_t r[2];
            wr16(r, left);                      /* Identify Query Response(timeout) */
            zb_zcl_send(ind->src, ind->src_ep, ind->cluster, FC_CLUSTER | FC_TO_CLIENT | FC_NO_DEFRSP,
                        t, 0x00, r, 2, false);
            return 0xFF;
        }
    }
    return ZCL_UNSUP_CLUSTER_CMD;
}

void zb_zcl_input(const zb_apsde_ind_t *ind)
{
    const uint8_t *z = ind->payload;
    if (!dev || ind->len < 3 || ind->profile != dev->profile) return;
    uint8_t fc = z[0], i = 1;
    uint16_t mfr = 0;
    if (fc & FC_MANUF) {
        if (ind->len < 5) return;
        mfr = rd16(z + 1);
        i = 3;
    }
    uint8_t t = z[i], cmd = z[i + 1];
    const uint8_t *p = z + i + 2;
    uint8_t n = (uint8_t)(ind->len - i - 2);
    bool to_client = fc & FC_TO_CLIENT;
    bool specific = fc & FC_CLUSTER;
    uint8_t rsp_fc = (uint8_t)((to_client ? 0 : FC_TO_CLIENT) | FC_NO_DEFRSP);
    uint8_t r[MAX_RSP + 4], rl = 0, rcmd = 0xFF, status = ZCL_SUCCESS;
    bool rsp_ack = false;

    if (fc & FC_MANUF) {
        ZB_LOG("zcl: manufacturer-specific (0x%04x) cmd 0x%02x on 0x%04x", mfr, cmd, ind->cluster);
        status = specific ? ZCL_UNSUP_MANUF_CLUSTER_CMD : ZCL_UNSUP_MANUF_GENERAL_CMD;
    } else if (specific) {
        status = cluster_cmd(ind, to_client, t, cmd, p, n);
    } else if (cmd == ZCL_DEFAULT_RSP || cmd == ZCL_READ_RSP || cmd == ZCL_WRITE_RSP ||
               cmd == ZCL_CFG_REPORT_RSP || cmd == ZCL_READ_REPORT_CFG_RSP) {
        return;                                 /* responses to us: nothing to do */
    } else if (to_client || !has_server_cluster(ind->cluster)) {
        status = ZCL_UNSUP_GENERAL_CMD;
        if (!to_client) status = 0xC3;          /* UNSUPPORTED_CLUSTER */
    } else {
        switch (cmd) {
        case ZCL_READ:
            rl = do_read(ind->cluster, p, n, r); rcmd = ZCL_READ_RSP; rsp_ack = true;
            break;
        case ZCL_WRITE: case ZCL_WRITE_UNDIV: case ZCL_WRITE_NORSP: {
            bool ok;
            rl = do_write(ind->cluster, p, n, r, &ok);
            if (cmd != ZCL_WRITE_NORSP) rcmd = ZCL_WRITE_RSP;
            else status = 0xFF;
            break;
        }
        case ZCL_CFG_REPORT:
            rl = do_cfg_report(ind->cluster, p, n, r); rcmd = ZCL_CFG_REPORT_RSP;
            if (rl == 0xFF) { rcmd = 0xFF; status = ZCL_MALFORMED; }
            break;
        case ZCL_READ_REPORT_CFG:
            rl = do_read_report_cfg(ind->cluster, p, n, r); rcmd = ZCL_READ_REPORT_CFG_RSP;
            break;
        case ZCL_DISCOVER_ATTRS:
            rl = do_discover(ind->cluster, p, n, r); rcmd = ZCL_DISCOVER_ATTRS_RSP;
            break;
        default:
            status = ZCL_UNSUP_GENERAL_CMD;
        }
    }

    if (rcmd != 0xFF) {
        zb_zcl_send(ind->src, ind->src_ep, ind->cluster, rsp_fc, t, rcmd, r, rl, rsp_ack);
        return;
    }
    if (status == 0xFF) return;
    /* Default Response: on error always, on success only if the sender wants one */
    if (status == ZCL_SUCCESS && (fc & FC_NO_DEFRSP)) return;
    uint8_t d[2] = { cmd, status };
    if (fc & FC_MANUF) {
        uint8_t m[6] = { (uint8_t)(rsp_fc | FC_MANUF), (uint8_t)mfr, (uint8_t)(mfr >> 8), t,
                         ZCL_DEFAULT_RSP, cmd };
        uint8_t full[7];
        memcpy(full, m, 6);
        full[6] = status;
        zb_aps_data_req(ind->src, ind->src_ep, ind->cluster, dev->profile, dev->ep, false, full, 7);
        return;
    }
    zb_zcl_send(ind->src, ind->src_ep, ind->cluster, rsp_fc, t, ZCL_DEFAULT_RSP, d, 2, false);
}

/* ---- reporting ------------------------------------------------------------------- */

static int32_t attr_int(const zb_zcl_attr_t *a)
{
    switch (a->type) {
    case ZCL_I8:  return *(const int8_t *)a->value;
    case ZCL_I16: return *(const int16_t *)a->value;
    case ZCL_I32: return *(const int32_t *)a->value;
    case ZCL_U16: case ZCL_ENUM16: case ZCL_BITMAP16: return *(const uint16_t *)a->value;
    case ZCL_U32: return (int32_t)*(const uint32_t *)a->value;
    case ZCL_STR: return 0;
    default:      return *(const uint8_t *)a->value;
    }
}

uint8_t zb_zcl_export_reporting(zb_zcl_report_cfg_t *out, uint8_t max)
{
    uint8_t n = n_rcfg < max ? n_rcfg : max;
    memcpy(out, rcfg, n * sizeof *rcfg);
    return n;
}

void zb_zcl_import_reporting(const zb_zcl_report_cfg_t *in, uint8_t n)
{
    n_rcfg = n < ZB_ZCL_MAX_REPORT_CFG ? n : ZB_ZCL_MAX_REPORT_CFG;
    memcpy(rcfg, in, n_rcfg * sizeof *rcfg);
    zb_zcl_reporting_start();
}

bool zb_zcl_report_now(uint16_t cluster, uint16_t attr)
{
    for (uint8_t i = 0; i < n_rcfg; i++)
        if (rcfg[i].cluster == cluster && rcfg[i].attr == attr && rcfg[i].max_s != 0xFFFF) {
            rst[i].force = 1;
            return true;
        }
    return false;
}

void zb_zcl_reporting_start(void)
{
    for (uint8_t i = 0; i < n_rcfg; i++) report_reset(i);
}

static uint8_t send_report(const zb_zcl_attr_t *a)
{
    uint8_t p[3 + 8];
    wr16(p, a->id);
    p[2] = a->type;
    uint8_t v = put_value(p + 3, 8, a);
    if (!v) return 0;
    uint8_t t = zb_zcl_next_tsn(), sent = 0;
    /* to every binding of this cluster we can address: the coordinator (TC) by IEEE */
    const zb_binding_t *b;
    bool any_binding = false;
    for (uint8_t i = 0; (b = zb_zdo_binding(i)) != NULL; i++) {
        any_binding = true;
        if (b->cluster != a->cluster || b->src_ep != dev->ep || b->dst_mode != 0x03) continue;
        if (memcmp(b->dst_ieee, zb_nib.tc_ieee, 8) && memcmp(b->dst_ieee, zb_mac.parent_ieee, 8)) continue;
        zb_zcl_send(0x0000, b->dst_ep, a->cluster, FC_TO_CLIENT, t, ZCL_REPORT, p, (uint8_t)(3 + v), false);
        sent++;
    }
    if (!any_binding) {   /* nothing bound (e.g. after a reset): report to the coordinator */
        zb_zcl_send(0x0000, 1, a->cluster, FC_TO_CLIENT, t, ZCL_REPORT, p, (uint8_t)(3 + v), false);
        sent++;
    }
    return sent;
}

/* ms until report i should go out with the attribute's current value (0 = now) */
static uint32_t report_wait(uint8_t i, uint32_t now, int32_t *val)
{
    const zb_zcl_report_cfg_t *c = &rcfg[i];
    if (c->max_s == 0xFFFF) return UINT32_MAX;             /* reporting switched off */
    const zb_zcl_attr_t *a = zb_zcl_find_attr(c->cluster, c->attr);
    if (!a) return UINT32_MAX;
    uint32_t el = (uint32_t)(now - rst[i].t_last);
    uint32_t min_ms = (uint32_t)c->min_s * 1000UL;
    int32_t v = attr_int(a);
    if (val) *val = v;
    bool changed = rst[i].first || rst[i].force;
    if (!changed) {
        if (is_analog(a->type)) {
            int32_t d = v - rst[i].last;
            if (d < 0) d = -d;
            changed = (uint32_t)d >= (c->change ? c->change : 1);
        } else {
            changed = v != rst[i].last;
        }
    }
    if (rst[i].force) return 0;
    uint32_t wait = UINT32_MAX;
    if (changed) wait = el >= min_ms ? 0 : min_ms - el;
    if (c->max_s) {                                         /* periodic report */
        uint32_t max_ms = (uint32_t)c->max_s * 1000UL;
        if (max_ms < min_ms) max_ms = min_ms;
        uint32_t w = el >= max_ms ? 0 : max_ms - el;
        if (w < wait) wait = w;
    }
    return wait;
}

uint32_t zb_zcl_report_wait_ms(void)
{
    if (!dev) return UINT32_MAX;
    uint32_t now = zb_plat_ms(), best = UINT32_MAX;
    for (uint8_t i = 0; i < n_rcfg; i++) {
        uint32_t w = report_wait(i, now, NULL);
        if (w < best) best = w;
    }
    return best;
}

bool zb_zcl_report_task(void)
{
    if (!dev) return false;
    uint32_t now = zb_plat_ms();
    for (uint8_t i = 0; i < n_rcfg; i++) {
        int32_t v;
        if (report_wait(i, now, &v) != 0) continue;
        const zb_zcl_report_cfg_t *c = &rcfg[i];
        ZB_LOG("zcl: report 0x%04x/0x%04x = %ld", c->cluster, c->attr, (long)v);
        send_report(zb_zcl_find_attr(c->cluster, c->attr));
        zb_stack_activity(ZB_FAST_AFTER_REPORT_MS);   /* collect the Default Response, as the TH01 does */
        rst[i].last = v;
        rst[i].t_last = now;
        rst[i].first = 0;
        rst[i].force = 0;
        return true;
    }
    return false;
}
