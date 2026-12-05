/* Host test for NWK/APS/ZDO and the join state machine.
 * 1. With the TH01's counters, our frames must have the exact headers and plaintexts of the
 *    captured TH01 frames. The addresses (device, hub, PAN IDs) are made-up test values in
 *    place of the captured ones. The APS-secured Request-Key uses the public ZigBeeAlliance09
 *    key: it is the captured frame with its MIC recomputed for the test address.
 * 2. A simulated gateway (built with the same primitives, independent keys) runs the whole
 *    join: Transport-Key (KTK) -> announce -> Request-Key -> Transport-Key (KLK) -> Verify-Key
 *    -> Confirm-Key, with duplicate frames thrown in. */
#include <stdio.h>
#include <string.h>
#include "fake_plat.h"
#include "zb_stack.h"
#include "zb_nwk.h"
#include "zb_aps.h"
#include "zb_zdo.h"
#include "zb_sec.h"
#include "zb_crypto.h"
#include "zb_zcl.h"
#include "device.h"

/* responses of the example device (examples/temperature_sensor/device.c); built twice, with
 * and without SMARTTHINGS_HUMIDITY */
#ifdef SMARTTHINGS_HUMIDITY
#define WANT_SIMPLE_DESC "2f00fc18140104010203010500000100030002040504011900"   /* + humidity */
#define WANT_HUMIDITY    "187f01000086"                    /* cluster, but no MeasuredValue */
#else
#define WANT_SIMPLE_DESC "2f00fc1812010401020301040000010003000204011900"
#define WANT_HUMIDITY    "187f0b00c3"                      /* Default Rsp UNSUPPORTED_CLUSTER */
#endif
#define WANT_BASIC_READ  "1879010100002001040000420753706172726f77050000420c53504152524f572d54454d50"
#define WANT_TEMP_MAX    "187b0102000029d430"              /* 125.00 C */
#define WANT_TEMP_MIN    "187c010100002960f0"              /* -40.00 C */
#define WANT_DISCOVER    "181d0d01000020010020020020030020040042050042060042070030004042fdff21"
#define WANT_OTA_QUERY   "000000000000010000"
#define WANT_NODE_DESC   "4300fc180240800000525200002c520000"

static int fails, checks;
static void check(int ok, const char *what) { checks++; if (!ok) { fails++; printf("FAIL %s\n", what); } }

static int unhex(const char *s, uint8_t *o)
{
    int n = 0;
    while (s[0] && s[1]) { unsigned v; sscanf(s, "%2x", &v); o[n++] = (uint8_t)v; s += 2; }
    return n;
}
static void expect(const char *what, const uint8_t *got, int n, const char *hex)
{
    uint8_t want[128];
    int m = unhex(hex, want);
    int ok = m == n && memcmp(got, want, (size_t)n) == 0;
    check(ok, what);
    if (!ok) {
        printf("  got  ");
        for (int i = 0; i < n; i++) printf("%02x", got[i]);
        printf("\n  want %s\n", hex);
    }
}

static const uint8_t TH01[8] = { 0x11, 0x00, 0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa };
static const uint8_t GW[8]   = { 0x04, 0x03, 0x02, 0x01, 0x00, 0x4b, 0x12, 0x00 };
static const uint8_t NWKKEY[16] = { 1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16 };
static const uint8_t EXTPAN[8] = { 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01 };
static const uint8_t NWKKEY2[16] = { 0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2a,0x2b,0x2c,0x2d,0x2e,0x2f,0x30 };
static const uint8_t NWKKEY3[16] = { 0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f,0x40 };
static const uint8_t TCLK[16]   = { 0xa0,0xa1,0xa2,0xa3,0xa4,0xa5,0xa6,0xa7,0xa8,0xa9,0xaa,0xab,0xac,0xad,0xae,0xaf };

/* split a transmitted frame: MAC header 9 bytes (short/short, PAN compressed) */
typedef struct { uint8_t *nwk; uint8_t nlen, nhdr; uint8_t pt[127]; int ptlen; } txf_t;

static int nwk_hdr_len(const uint8_t *n)
{
    uint16_t fcf = (uint16_t)(n[0] | (n[1] << 8));
    return 8 + ((fcf & 0x800) ? 8 : 0) + ((fcf & 0x1000) ? 8 : 0);
}

static void open_tx(int k, txf_t *t)
{
    fake_frame_t *f = &fake_tx[k];
    t->nwk = f->b + 9;
    t->nlen = (uint8_t)(f->len - 9);
    t->nhdr = (uint8_t)nwk_hdr_len(t->nwk);
    uint8_t tmp[127];
    memcpy(tmp, t->nwk, t->nlen);
    zb_aux_t aux;
    int16_t r = zb_sec_unsecure(tmp, t->nhdr, t->nlen, NWKKEY, NULL, &aux);
    t->ptlen = r;
    if (r >= 0) memcpy(t->pt, tmp + t->nhdr + zb_aux_len(&aux), (size_t)r);
}

static void setup_as_th01(void)
{
    zb_stack_init(TH01, 0);
    zb_mac.pan = 0x1a2b;
    zb_mac.short_addr = 0x18fc;
    zb_mac.parent = zb_addr_short(0x0000);
    memcpy(zb_mac.parent_ieee, GW, 8);
    memcpy(zb_nib.nwk_key, NWKKEY, 16);
    zb_nib.have_nwk_key = 1;
    memcpy(zb_nib.tc_ieee, GW, 8);
}

static void test_th01_frames(void)
{
    txf_t t;
    setup_as_th01();

    /* Device_annce: NWK #0x57, fc 0x41, APS #7, tsn 3 */
    zb_nib.nwk_seq = 0x57; zb_nib.out_fc = 0x41; zb_nib.aps_counter = 7; zb_nib.zdo_tsn = 3;
    zb_mac.seq = 0x3f;
    fake_tx_n = 0;
    zb_zdo_device_annce(ZB_CAP_ALLOC_ADDR);
    expect("annce MAC", fake_tx[0].b, 9, "61883f2b1a0000fc18");
    open_tx(0, &t);
    expect("annce NWK hdr", t.nwk, t.nhdr, "0802fdfffc181e57");
    expect("annce aux", t.nwk + t.nhdr, 14, "28410000001100ffeeddccbbaa00");
    check(t.ptlen > 0, "annce NWK MIC");
    expect("annce plaintext", t.pt, t.ptlen, "080013000000000703fc181100ffeeddccbbaa80");

    fake_tx_n = 0;
    zb_nwk_ed_timeout_req(8);
    open_tx(0, &t);
    expect("EdTimeoutReq NWK hdr", t.nwk, t.nhdr, "091a0000fc18015804030201004b12001100ffeeddccbbaa");
    expect("EdTimeoutReq plaintext", t.pt, t.ptlen, "0b0800");
    check(t.nwk[t.nhdr + 1] == 0x42, "EdTimeoutReq fc");

    fake_tx_n = 0;
    zb_zdo_node_desc_req(0x0000);
    open_tx(0, &t);
    expect("Node_Desc_req NWK hdr", t.nwk, t.nhdr, "48020000fc181e59");
    expect("Node_Desc_req plaintext", t.pt, t.ptlen, "4000020000000008040000");

    /* Request-Key as the TH01 sent it: NWK #0x5d, APS #0x0a, APS fc 0x47, NWK fc 0x48 */
    zb_nib.ed_initiator = 1; zb_nib.nwk_seq = 0x5d; zb_nib.aps_counter = 0x0a; zb_nib.out_fc = 0x47;
    fake_tx_n = 0;
    zb_aps_request_tclk();
    open_tx(0, &t);
    expect("Request-Key NWK hdr", t.nwk, t.nhdr, "48220000fc181e5d");
    check(t.nwk[t.nhdr + 1] == 0x48, "Request-Key NWK fc");
    /* the captured frame with the test address; the MIC was recomputed independently
     * (Python cryptography AES-CCM), which reproduces the captured MIC with the real address */
    expect("Request-Key APS (as captured, test address)", t.pt, t.ptlen, "210a20470000001100ffeeddccbbaa93534258cac7");

    /* Verify-Key: unsecured at APS, hash of the TCLK */
    memcpy(zb_nib.tclk, TCLK, 16); zb_nib.have_tclk = 1; zb_nib.aps_counter = 0x0c;
    fake_tx_n = 0;
    zb_aps_verify_tclk();
    open_tx(0, &t);
    uint8_t want[28] = { 0x01, 0x0c, 0x0f, 0x04 };
    memcpy(want + 4, TH01, 8);
    zb_verify_key_hash(TCLK, want + 12);
    check(t.ptlen == 28 && memcmp(t.pt, want, 28) == 0, "Verify-Key plaintext");
}

/* ---- simulated gateway ---------------------------------------------------------- */
static uint32_t gw_fc = 0x10000;
static uint8_t gw_seq = 0x80, gw_aps = 0x30, gw_mac = 0x60;

/* Build gateway -> device frame. aps = APS frame (already APS-secured if needed). */
static uint8_t gw_frame_k(uint8_t *out, uint16_t dst, const uint8_t *aps, uint8_t alen, int nwk_sec,
                          uint8_t nwk_type, const uint8_t key[16], uint8_t key_seq)
{
    zb_mac_addr_t d = zb_addr_short(dst), s = zb_addr_short(0x0000);
    uint8_t m = zb_mac_build_hdr(out, ZB_MAC_DATA, true, gw_mac++, 0x1a2b, &d, 0x1a2b, &s);
    uint8_t *n = out + m;
    uint16_t fcf = (uint16_t)(nwk_type | 0x08 | (nwk_sec ? 0x200 : 0));
    n[0] = (uint8_t)fcf; n[1] = (uint8_t)(fcf >> 8);
    n[2] = (uint8_t)dst; n[3] = (uint8_t)(dst >> 8); n[4] = 0; n[5] = 0; n[6] = 30; n[7] = gw_seq++;
    if (!nwk_sec) { memcpy(n + 8, aps, alen); return (uint8_t)(m + 8 + alen); }
    zb_aux_t aux;
    zb_aux_init(&aux, ZB_KEYID_NWK, gw_fc++, GW, true, key_seq);
    memcpy(n + 8 + zb_aux_len(&aux), aps, alen);
    return (uint8_t)(m + zb_sec_secure(n, 8, alen, &aux, key, NULL));
}

static uint8_t gw_frame(uint8_t *out, uint16_t dst, const uint8_t *aps, uint8_t alen, int nwk_sec, uint8_t nwk_type)
{
    return gw_frame_k(out, dst, aps, alen, nwk_sec, nwk_type, NWKKEY, 0);
}

static uint8_t gw_aps_cmd(uint8_t *a, const uint8_t *cmd, uint8_t clen, uint8_t key_id, const uint8_t key[16], int ackreq)
{
    a[0] = (uint8_t)(0x21 | (ackreq ? 0x40 : 0));
    a[1] = gw_aps++;
    zb_aux_t aux;
    zb_aux_init(&aux, key_id, gw_fc++, GW, true, 0);
    memcpy(a + 2 + zb_aux_len(&aux), cmd, clen);
    return zb_sec_secure(a, 2, clen, &aux, key, NULL);
}

static int find_tx(int from, const char *kind, txf_t *t)
{
    for (int k = from; k < fake_tx_n; k++) {
        if (fake_tx[k].len < 12 || (fake_tx[k].b[0] & 7) != 1) continue;
        open_tx(k, t);
        if (t->ptlen <= 0) continue;
        if (!strcmp(kind, "annce") && t->pt[0] == 0x08 && t->pt[2] == 0x13) return k;
        if (!strcmp(kind, "edt") && (t->nwk[0] & 3) == 1 && t->pt[0] == 0x0b) return k;
        if (!strcmp(kind, "reqkey") && t->pt[0] == 0x21) return k;
        if (!strcmp(kind, "verify") && t->pt[0] == 0x01 && t->pt[2] == 0x0f) return k;
        if (!strcmp(kind, "cmdack") && t->pt[0] == 0x12) return k;
        if (!strcmp(kind, "dataack") && t->pt[0] == 0x02) return k;
    }
    return -1;
}

static int count_tx(const char *kind)
{
    int n = 0, k = 0;
    txf_t t;
    while ((k = find_tx(k, kind, &t)) >= 0) { n++; k++; }
    return n;
}

static void run(int ms) { for (int i = 0; i < ms; i++) zb_stack_task(); }
static const uint8_t ME[8] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0x02 };
static int find_nwk_cmd(int cmd, zb_mac_hdr_t *h, uint8_t *pt);

/* our Leave announcement among the transmitted frames: NWK command 0x04 to 0xFFFD, radius 1,
 * from our short address + IEEE, options = want_opt; returns how many there are */
static int leave_announcements(uint8_t want_opt)
{
    zb_mac_hdr_t h;
    uint8_t pt[127];
    int k = find_nwk_cmd(0x04, &h, pt);
    if (k < 0) return 0;
    const uint8_t *n = h.payload;
    char m[80];
    snprintf(m, sizeof m, "Leave announcement options 0x%02x (want 0x%02x)", pt[1], want_opt);
    check(pt[1] == want_opt, m);
    check(n[2] == 0xfd && n[3] == 0xff && n[6] == 1 && (n[1] & 0x10) && memcmp(n + 8, ME, 8) == 0,
          "Leave announcement: to 0xFFFD, radius 1, with our IEEE");
    check(h.dst.mode == ZB_ADDR_SHORT && h.dst.short_addr == zb_mac.parent.short_addr,
          "Leave announcement: MAC unicast to the parent");
    return 1;
}

static uint8_t saved_nv[sizeof fake_nv];   /* network state right after the join */

static void test_join(void)
{
    uint8_t f[127], a[100], c[40];
    txf_t t;

    fake_persisted = 0;
    zb_stack_init(ME, 5000);
    check(fake_persisted == 0, "no persist before first use");

    /* association: beacon, then AssocRsp queued after the data request */
    zb_beacon_t b;
    memset(&b, 0, sizeof b);
    b.channel = 15; b.pan = 0x1a2b; b.coord = zb_addr_short(0);
    memcpy(b.ext_pan, EXTPAN, 8);
    zb_mac_addr_t me = zb_addr_ext(ME), gw = zb_addr_ext(GW);
    uint8_t m = zb_mac_build_hdr(f, ZB_MAC_CMD, true, 1, 0x1a2b, &me, 0x1a2b, &gw);
    f[m++] = 2; f[m++] = 0xed; f[m++] = 0x61; f[m++] = 0;
    fake_tx_status = ZB_TX_OK_PENDING;     /* ACKs with frame pending */
    fake_tx_n = 0;
    /* the AssocRsp arrives once the data request (2nd frame) has gone out */
    fake_on_tx_push(2, f, m);
    zb_state_t st = zb_stack_join(&b);
    check(st == ZB_ST_WAIT_NWK_KEY, "join -> wait network key");
    check(zb_mac.short_addr == 0x61ed, "short address from AssocRsp");
    check(memcmp(zb_mac.parent_ieee, GW, 8) == 0, "parent IEEE from AssocRsp");
    fake_tx_status = ZB_TX_OK;

    /* a Transport-Key with a wrong key must be ignored */
    uint8_t ktk[16], klk[16], bad[16];
    memset(bad, 0x77, 16);
    c[0] = 0x05; c[1] = 0x01; memcpy(c + 2, NWKKEY, 16); c[18] = 0; memcpy(c + 19, ME, 8); memcpy(c + 27, GW, 8);
    uint8_t al = gw_aps_cmd(a, c, 35, ZB_KEYID_TRANSPORT, bad, 0);
    fake_rx_push(f, gw_frame(f, 0x61ed, a, al, 0, 0));
    run(5);
    check(!zb_nib.have_nwk_key, "Transport-Key with wrong key rejected");

    /* real Transport-Key: KTK(ZA09), NWK unsecured. Delivered twice (MAC retry). */
    zb_key_transport_key(zb_key_za09, ktk);
    al = gw_aps_cmd(a, c, 35, ZB_KEYID_TRANSPORT, ktk, 0);
    uint8_t fl = gw_frame(f, 0x61ed, a, al, 0, 0);
    fake_rx_push(f, fl);
    fake_rx_push(f, fl);
    fake_tx_n = 0;
    run(5);
    check(zb_nib.have_nwk_key && memcmp(zb_nib.nwk_key, NWKKEY, 16) == 0, "network key learned");
    check(memcmp(zb_nib.tc_ieee, GW, 8) == 0, "TC IEEE learned");
    check(zb_stack_state() == ZB_ST_WAIT_TCLK, "-> wait TC link key");
    check(count_tx("annce") == 1, "exactly one Device_annce");
    check(find_tx(0, "edt", &t) >= 0, "EdTimeoutReq sent");
    check(fake_persisted == 5000 + ZB_FC_BLOCK, "frame counter block persisted");
    int k = find_tx(0, "annce", &t);
    check(k >= 0 && t.nwk[t.nhdr + 1] == (uint8_t)5000 && t.nwk[t.nhdr + 2] == (uint8_t)(5000 >> 8), "first fc = stored value");

    /* EdTimeoutRsp -> end device initiator bit afterwards */
    uint8_t er[3] = { 0x0c, 0x00, 0x03 };
    fake_rx_push(f, gw_frame(f, 0x61ed, er, 3, 1, 1));
    run(5);
    check(zb_nib.ed_initiator && zb_nib.parent_info == 3, "EdTimeoutRsp handled");

    /* an APS data request with ackreq (Active_EP_req), sent twice: two ACKs, one indication */
    uint8_t ae[] = { 0x40, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x2a, 0x75, 0xed, 0x61 };
    fake_tx_n = 0;
    fake_rx_push(f, gw_frame(f, 0x61ed, ae, sizeof ae, 1, 0));
    fake_rx_push(f, gw_frame(f, 0x61ed, ae, sizeof ae, 1, 0));
    run(5);
    check(count_tx("dataack") == 2, "APS ack for each copy");
    k = find_tx(0, "dataack", &t);
    expect("APS ack frame", t.pt, t.ptlen, "020005000000002a");
    check((t.nwk[1] & 0x20) != 0, "end device initiator set after EdTimeoutRsp");

    /* Request-Key goes out after 500 ms, APS-secured with ZA09 */
    fake_tx_n = 0;
    fake_advance(600);
    run(5);
    k = find_tx(0, "reqkey", &t);
    check(k >= 0, "Request-Key sent");
    if (k >= 0) {
        uint8_t tmp[64];
        memcpy(tmp, t.pt, (size_t)t.ptlen);
        zb_aux_t aux;
        int16_t r = zb_sec_unsecure(tmp, 2, (uint8_t)t.ptlen, zb_key_za09, NULL, &aux);
        check(r == 2 && tmp[2 + 13] == 0x08 && tmp[2 + 14] == 0x04, "Request-Key decrypts with ZA09");
    }

    /* TCLK Transport-Key secured with KLK(ZA09) */
    zb_key_load_key(zb_key_za09, klk);
    c[0] = 0x05; c[1] = 0x04; memcpy(c + 2, TCLK, 16); memcpy(c + 18, ME, 8); memcpy(c + 26, GW, 8);
    al = gw_aps_cmd(a, c, 34, ZB_KEYID_LOAD, klk, 0);
    fake_tx_n = 0;
    fake_rx_push(f, gw_frame(f, 0x61ed, a, al, 1, 0));
    run(5);
    check(zb_nib.have_tclk && memcmp(zb_nib.tclk, TCLK, 16) == 0, "unique TCLK learned");
    check(zb_stack_state() == ZB_ST_WAIT_CONFIRM, "-> wait confirm");
    k = find_tx(0, "verify", &t);
    uint8_t h[16];
    zb_verify_key_hash(TCLK, h);
    check(k >= 0 && memcmp(t.pt + 12, h, 16) == 0, "Verify-Key hash");

    /* Confirm-Key secured with the unique TCLK, ackreq */
    c[0] = 0x10; c[1] = 0x00; c[2] = 0x04; memcpy(c + 3, ME, 8);
    al = gw_aps_cmd(a, c, 11, ZB_KEYID_LINK, TCLK, 1);
    uint8_t ack_counter = a[1];
    fake_tx_n = 0;
    fake_rx_push(f, gw_frame(f, 0x61ed, a, al, 1, 0));
    run(5);
    check(zb_stack_state() == ZB_ST_JOINED, "-> JOINED");
    k = find_tx(0, "cmdack", &t);
    check(k >= 0 && t.ptlen == 2 && t.pt[1] == ack_counter, "APS command ack for Confirm-Key");

    /* the network state is written once things settle, not frame by frame */
    uint16_t w = fake_nv_writes;
    run(5);
    check(fake_nv_writes == w, "no NV write right after joining");
    fake_advance(1100);
    run(2);
    check(fake_nv_writes == w + 1, "network state saved ~1 s after joining");
    check(fake_nv[0] == 0x42 && fake_nv[1] == 0x5a, "NV record magic");
    memcpy(saved_nv, fake_nv, sizeof saved_nv);

    /* a NWK frame with a bad MIC is dropped silently */
    fl = gw_frame(f, 0x61ed, ae, sizeof ae, 1, 0);
    f[fl - 1] ^= 1;
    fake_tx_n = 0;
    fake_rx_push(f, fl);
    run(5);
    check(count_tx("dataack") == 0, "bad MIC: no ack");

    /* Leave */
    uint8_t lv[2] = { 0x04, 0x40 };   /* leave request, no rejoin */
    fake_tx_n = 0;
    fake_rx_push(f, gw_frame(f, 0x61ed, lv, 2, 1, 1));
    run(5);
    check(zb_stack_state() == ZB_ST_LEFT, "leave -> left");
    check(leave_announcements(0x00) == 1, "leave request -> we announce that we leave");
    check(fake_nv[0] == 0 && fake_nv[1] == 0, "leave erases the network state");
}

/* ---- interview: the gateway's requests to the TH01, and the TH01's answers ------------- */

/* APS payload of the k-th transmitted frame (unicast data frame, 8-byte APS header) */
static int tx_aps(int k, uint16_t *cluster, uint8_t *apsfcf, uint8_t *out)
{
    txf_t t;
    open_tx(k, &t);
    if (t.ptlen < 8 || (t.pt[0] & 3) != 0) return -1;
    *apsfcf = t.pt[0];
    *cluster = (uint16_t)(t.pt[2] | (t.pt[3] << 8));
    memcpy(out, t.pt + 8, (size_t)(t.ptlen - 8));
    return t.ptlen - 8;
}

/* deliver an APS data indication; expect exactly one data reply on cluster rsp_cluster */
static void ask(const char *what, uint8_t dst_ep, uint16_t cluster, uint16_t profile,
                const char *req_hex, uint16_t rsp_cluster, const char *rsp_hex)
{
    uint8_t req[100], out[127], fcf;
    uint16_t cl;
    zb_apsde_ind_t ind;
    memset(&ind, 0, sizeof ind);
    ind.src = 0x0000; ind.src_ep = dst_ep == 0 ? 0 : 1; ind.dst_ep = dst_ep;
    ind.cluster = cluster; ind.profile = profile;
    ind.len = (uint8_t)unhex(req_hex, req);
    ind.payload = req;
    fake_tx_n = 0;
    zb_aps_data_handler(&ind);
    int found = 0;
    for (int k = 0; k < fake_tx_n; k++) {
        int n = tx_aps(k, &cl, &fcf, out);
        if (n < 0 || cl != rsp_cluster) continue;
        found++;
        if (rsp_hex && *rsp_hex) expect(what, out, n, rsp_hex);
    }
    char m[120];
    snprintf(m, sizeof m, "%s: %d replies (want %d)", what, found, rsp_hex ? 1 : 0);
    check(found == (rsp_hex ? 1 : 0), m);
}

static void test_interview(void)
{
    setup_as_th01();
    zb_zcl_init(&sensor_device);
    sensor.temperature = 2528;

    ask("Active_EP_rsp", 0, 0x0005, 0, "2efc18", 0x8005, "2e00fc180101");
    ask("Simple_Desc_rsp", 0, 0x0004, 0, "2ffc1801", 0x8004, WANT_SIMPLE_DESC);
    ask("Simple_Desc bad ep", 0, 0x0004, 0, "30fc1802", 0x8004, "3083fc1800");
    ask("Basic read (identity)", 1, 0x0000, 0x0104, "007900010004000500", 0x0000, WANT_BASIC_READ);
    ask("Mgmt_Bind empty", 0, 0x0033, 0, "3000", 0x8033, "3000000000");
    ask("Temperature max", 1, 0x0402, 0x0104, "007b000200", 0x0402, WANT_TEMP_MAX);
    ask("Temperature min", 1, 0x0402, 0x0104, "007c000100", 0x0402, WANT_TEMP_MIN);
    ask("Battery %", 1, 0x0001, 0x0104, "007d002100", 0x0001, "187d0121000020c8");
    ask("Temperature value", 1, 0x0402, 0x0104, "007e000000", 0x0402, "187e0100000029e009");
    ask("Humidity measured value", 1, 0x0405, 0x0104, "007f000000", 0x0405, WANT_HUMIDITY);
    ask("Bind PowerCfg", 0, 0x0021, 0, "321100ffeeddccbbaa0101000304030201004b120001", 0x8021, "3200");
    ask("Bind Temperature", 0, 0x0021, 0, "331100ffeeddccbbaa0102040304030201004b120001", 0x8021, "3300");
    ask("Bind again (idempotent)", 0, 0x0021, 0, "341100ffeeddccbbaa0102040304030201004b120001", 0x8021, "3400");
    ask("Bind wrong IEEE", 0, 0x0021, 0, "351100ffeeddccbbab0102040304030201004b120001", 0x8021, "3584");
    ask("Mgmt_Bind two entries", 0, 0x0033, 0, "3600", 0x8033,
        "36000200021100ffeeddccbbaa0101000304030201004b1200011100ffeeddccbbaa0102040304030201004b120001");
    ask("ConfigReport battery", 1, 0x0001, 0x0104, "00000600210020100e201c10", 0x0001, "18000700");
    ask("ConfigReport temp", 1, 0x0402, 0x0104, "00150600000029" "0a00" "201c" "3200", 0x0402, "18150700");
    ask("ConfigReport truncated", 1, 0x0402, 0x0104, "0017060000002900000000", 0x0402, "18170b0680");
    ask("ConfigReport min-temp (not reportable)", 1, 0x0402, 0x0104, "00160600010029000000000000", 0x0402, "1816078c000100");
    ask("ReadReportCfg battery", 1, 0x0001, 0x0104, "00170800" "2100", 0x0001, "1817090000210020100e201c10");
    ask("ReadReportCfg temperature", 1, 0x0402, 0x0104, "00190800" "0000", 0x0402, "18190900000000290a00201c3200");
    ask("Read unsupported attr", 1, 0x0000, 0x0104, "001a00" "1000", 0x0000, "181a01" "1000" "86");
    ask("Write read-only", 1, 0x0000, 0x0104, "001b02" "0500" "42" "0141", 0x0000, "181b0488" "0500");
    ask("Write identify time", 1, 0x0003, 0x0104, "001c02" "0000" "21" "0500", 0x0003, "181c0400");
    check(sensor.identify_time == 5, "identify time written");
    ask("Discover attrs Basic", 1, 0x0000, 0x0104, "001d0c" "0000" "10", 0x0000, WANT_DISCOVER);
    ask("Unknown cluster", 1, 0x0006, 0x0104, "001e000000", 0x0006, "181e0b00c3");
    ask("Manufacturer-specific", 1, 0x0000, 0x0104, "0402101f00" "0000", 0x0000, "1c02101f0b0084");
    ask("Default rsp wanted on cluster cmd", 1, 0x0003, 0x0104, "0120000a00", 0x0003, "18200b0000");
    ask("No default rsp when disabled", 1, 0x0003, 0x0104, "1121000a00", 0x0003, NULL);
    ask("OTA image notify -> query", 0xff, 0x0019, 0x0104, "1921000064", 0x0019, "");
    /* the query is a client->server frame with its own tsn: check the body */
    {
        uint8_t out[127], fcf; uint16_t cl; int n = -1;
        for (int k = 0; k < fake_tx_n && n < 0; k++) n = tx_aps(k, &cl, &fcf, out);
        check(n == 12 && out[0] == 0x01 && out[2] == 0x01, "OTA query header");
        if (n == 12) expect("OTA query body", out + 3, 9, WANT_OTA_QUERY);
        check(fcf == 0x40, "OTA query wants an APS ack");
    }
    ask("OTA query rsp NO_IMAGE", 1, 0x0019, 0x0104, "1908" "02" "98", 0x0019, NULL);
    ask("IEEE_addr_req", 0, 0x0001, 0, "40fc180000", 0x8001, "40001100ffeeddccbbaafc18");
    ask("IEEE_addr_req other", 0, 0x0001, 0, "41fd180000", 0x8001, "4181");
    ask("NWK_addr_req", 0, 0x0000, 0, "421100ffeeddccbbaa0000", 0x8000, "42001100ffeeddccbbaafc18");
    ask("Node_Desc_rsp", 0, 0x0002, 0, "43fc18", 0x8002, WANT_NODE_DESC);
    ask("Power_Desc_rsp", 0, 0x0003, 0, "44fc18", 0x8003, "4400fc1841c4");
    ask("Match_Desc temp", 0, 0x0006, 0, "45fc1804010102040000", 0x8006, "4500fc180101");
    ask("Mgmt_Lqi not supported", 0, 0x0031, 0, "4600", 0x8031, "4684");

    /* APS retransmission: an unacked reply goes out 1 + 3 times, then is dropped */
    while (zb_aps_pending()) { fake_advance(4100); zb_aps_task(); }
    ask("Active_EP_rsp (retry test)", 0, 0x0005, 0, "50fc18", 0x8005, "5000fc180101");
    check(zb_aps_pending() == 1, "reply waits for APS ack");
    for (int i = 0; i < 5; i++) { fake_advance(4100); zb_aps_task(); }
    check(fake_tx_n == 4, "1 + 3 retransmissions");
    check(zb_aps_pending() == 0, "given up after 3 retries");

    /* an APS ack from the gateway stops the retransmission */
    ask("Active_EP_rsp (ack test)", 0, 0x0005, 0, "51fc18", 0x8005, "5100fc180101");
    uint8_t out[127], fcf; uint16_t cl;
    txf_t t;
    open_tx(0, &t);
    uint8_t counter = t.pt[7];
    (void)tx_aps(0, &cl, &fcf, out);
    uint8_t ack[8] = { 0x02, 0x00, 0x05, 0x80, 0x00, 0x00, 0x00, counter };
    zb_aps_input(0x0000, ack, sizeof ack, true, false);
    check(zb_aps_pending() == 0, "APS ack clears the retry");

    /* Mgmt_Leave_req options: bit 7 = rejoin, bit 6 = remove children (ZHA's delete: 0x40) */
    zb_nib.events = 0;
    ask("Mgmt_Leave_req (remove children)", 0, 0x0034, 0, "601100ffeeddccbbaa40", 0x8034, "6000");
    check((zb_nib.events & ZB_EV_LEAVE) && !(zb_nib.events & ZB_EV_LEAVE_REJOIN), "0x40 = leave, no rejoin");
    zb_nib.events = 0;
    ask("Mgmt_Leave_req (rejoin)", 0, 0x0034, 0, "611100ffeeddccbbaa80", 0x8034, "6100");
    check((zb_nib.events & ZB_EV_LEAVE_REJOIN) && !(zb_nib.events & ZB_EV_LEAVE), "0x80 = leave and rejoin");
    zb_nib.events = 0;
    ask("Mgmt_Leave_req (plain)", 0, 0x0034, 0, "621100ffeeddccbbaa00", 0x8034, "6200");
    check((zb_nib.events & ZB_EV_LEAVE) && !(zb_nib.events & ZB_EV_LEAVE_REJOIN), "0x00 = leave");
    zb_nib.events = 0;
}

/* ---- reporting --------------------------------------------------------------------- */

static int reports(uint16_t want_cluster, const char *want_hex)
{
    uint8_t out[127], fcf; uint16_t cl;
    int n = 0;
    for (int k = 0; k < fake_tx_n; k++) {
        int len = tx_aps(k, &cl, &fcf, out);
        if (len < 3 || out[2] != 0x0a) continue;
        if (cl == want_cluster) {
            n++;
            check(fcf == 0x00 && out[0] == 0x08, "report: no APS ack, ZCL fc 0x08 like the TH01");
            if (want_hex) expect("report body", out + 3, len - 3, want_hex);
        }
    }
    return n;
}

static void test_identify(void)
{
    setup_as_th01();
    zb_zcl_init(&sensor_device);
    ask("Identify 5 s", 1, 0x0003, 0x0104, "0190000500", 0x0003, "18900b0000");
    check(sensor.identify_time == 5, "identifying for 5 s");
    check(sensor_identify_task() <= 500, "blink: called again within half a second");
    fake_advance(2200);
    sensor_identify_task();
    check(sensor.identify_time == 3, "identify_time counts down");
    ask("Identify Query while identifying", 1, 0x0003, 0x0104, "019101", 0x0003, "1991000300");
    fake_advance(3000);
    check(sensor_identify_task() == UINT32_MAX && sensor.identify_time == 0, "identify ends on time");
    ask("Identify Query when not identifying", 1, 0x0003, 0x0104, "019201", 0x0003, "18920b0100");
}

static void step(int seconds) { for (int i = 0; i < seconds * 4; i++) { fake_advance(250); zb_zcl_report_task(); } }

static void test_reporting(void)
{
    setup_as_th01();
    zb_zcl_init(&sensor_device);
    sensor.temperature = 2150;
    zb_zdo_reset();
    ask("bind power", 0, 0x0021, 0, "5f1100ffeeddccbbaa0101000304030201004b120001", 0x8021, "5f00");
    /* the gateway binds the three clusters to itself and configures reporting */
    ask("bind temp", 0, 0x0021, 0, "601100ffeeddccbbaa0102040304030201004b120001", 0x8021, "6000");
    /* the configuration the gateway sets on a TH01 (independent of the profile's defaults) */
    static const zb_zcl_report_cfg_t gw_cfg[] = {
        { ZCL_CLUSTER_POWER, 0x0021, 3600, 7200, 16 },
        { ZCL_CLUSTER_TEMPERATURE, 0x0000, 10, 7200, 50 },
    };
    zb_zcl_import_reporting(gw_cfg, 2);     /* also starts reporting */

    fake_tx_n = 0;
    uint32_t w = zb_zcl_report_wait_ms();
    check(w > 9000 && w <= 10000, "report wait: the first report, at the 10 s min interval");
    step(9);
    check(reports(0x0402, NULL) == 0, "no report before min interval");
    step(2);
    check(reports(0x0402, "0000296608") == 1, "first temperature report after 10 s (21.50)");
    check(reports(0x0405, NULL) == 0, "no humidity reports");
    check(reports(0x0001, NULL) == 0, "battery: min 3600 s not reached");

    fake_tx_n = 0;
    sensor.temperature = 2190;                     /* +0.40: below the 0.50 threshold */
    step(30);
    check(reports(0x0402, NULL) == 0, "change below threshold: no report");
    w = zb_zcl_report_wait_ms();
    check(w > 3000000UL, "report wait: nothing changed, sleep until the battery's first (1 h)");
    sensor.temperature = 2201;                     /* +0.51 */
    step(1);
    check(reports(0x0402, "0000299908") == 1, "change >= threshold: report");
    fake_tx_n = 0;
    sensor.temperature = 2300;
    w = zb_zcl_report_wait_ms();
    check(w > 9000 && w <= 10000, "report wait: a change inside the min interval waits for its end");
    step(5);
    check(reports(0x0402, NULL) == 0, "min interval holds back a quick second change");
    step(6);
    check(reports(0x0402, NULL) == 1, "...then it goes out");

    /* max interval: nothing changes for 2 h -> one report each */
    fake_tx_n = 0;
    step(7200 - 300);       /* the fake clock also ticks 1 ms per read: keep a margin */
    check(reports(0x0402, NULL) == 0, "quiet before max interval");
    step(400);
    check(reports(0x0402, NULL) == 1, "periodic report at max interval");
    check(reports(0x0001, "210020c8") == 1, "battery report once its min interval (1 h) passed");

    /* an alarm can bypass the minimum interval once: battery % jumps to 10 % */
    zb_zcl_reporting_start();               /* battery's 1 h minimum interval starts now */
    sensor.battery_percent = 20;
    fake_tx_n = 0;
    step(60);
    check(reports(0x0001, NULL) == 0, "battery change held back by its 1 h minimum interval");
    check(zb_zcl_report_now(ZCL_CLUSTER_POWER, 0x0021), "report_now finds the battery config");
    check(zb_zcl_report_wait_ms() == 0, "report wait: a forced report is due now");
    fake_tx_n = 0;
    step(1);
    check(reports(0x0001, "21002014") == 1, "forced battery report goes out at once");
    fake_tx_n = 0;
    sensor.battery_percent = 10;
    step(60);
    check(reports(0x0001, NULL) == 0, "after it, the minimum interval applies again");
    sensor.battery_percent = 200;

    /* nothing bound: reports fall back to the coordinator */
    zb_zdo_reset();
    zb_zcl_reporting_start();
    fake_tx_n = 0;
    step(12);
    check(reports(0x0402, NULL) == 1, "fallback report without bindings");
    /* bound only to another device we can't address: no report for that cluster */
    ask("bind temp elsewhere", 0, 0x0021, 0, "621100ffeeddccbbaa010204031111111111111111" "01", 0x8021, "6200");
    zb_zcl_reporting_start();
    fake_tx_n = 0;
    step(12);
    check(reports(0x0402, NULL) == 0, "binding to an unknown device: not sent");
}

/* An unacknowledged reply from one session must never be retransmitted in the next one
 * (it once resent a stale Mgmt_Leave_rsp, and the gateway kicked the new session). */
static void test_no_stale_retransmissions(void)
{
    setup_as_th01();
    zb_zcl_init(&sensor_device);
    while (zb_aps_pending()) { fake_advance(5000); zb_aps_task(); }
    ask("Active_EP_rsp (left pending)", 0, 0x0005, 0, "70fc18", 0x8005, "7000fc180101");
    check(zb_aps_pending() == 1, "reply pending before leave");
    zb_beacon_t b;
    memset(&b, 0, sizeof b);
    b.channel = 15; b.pan = 0x1a2b; b.coord = zb_addr_short(0x0000);
    fake_tx_status = ZB_TX_NO_ACK;            /* the new association attempt itself may fail */
    zb_stack_join(&b);
    fake_tx_status = ZB_TX_OK;
    check(zb_aps_pending() == 0, "a new join clears pending retransmissions");
    fake_tx_n = 0;
    for (int i = 0; i < 4; i++) { fake_advance(5000); zb_aps_task(); }
    check(fake_tx_n == 0, "nothing from the old session is resent");
}

/* MAC payload (the NWK frame) of transmitted frame k, any address mode */
static const uint8_t *tx_nwk(int k, zb_mac_hdr_t *h)
{
    if (!zb_mac_parse(fake_tx[k].b, fake_tx[k].len, h)) return NULL;
    return h->payload;
}

/* decrypted NWK command id of frame k, or -1 */
static int tx_nwk_cmd(int k, zb_mac_hdr_t *h, uint8_t *pt)
{
    const uint8_t *n = tx_nwk(k, h);
    if (!n || h->type != ZB_MAC_DATA || (n[0] & 3) != 1) return -1;
    uint8_t tmp[127];
    memcpy(tmp, n, h->payload_len);
    uint8_t nh = (uint8_t)nwk_hdr_len(n);
    zb_aux_t aux;
    int16_t r = zb_sec_unsecure(tmp, nh, h->payload_len, NWKKEY, NULL, &aux);
    if (r <= 0) return -1;
    memcpy(pt, tmp + nh + zb_aux_len(&aux), (size_t)r);
    return pt[0];
}

static int find_nwk_cmd(int cmd, zb_mac_hdr_t *h, uint8_t *pt)
{
    for (int k = 0; k < fake_tx_n; k++) if (tx_nwk_cmd(k, h, pt) == cmd) return k;
    return -1;
}

static void resume_saved(void)
{
    memcpy(fake_nv, saved_nv, sizeof fake_nv);
    zb_stack_init(ME, 9000);
    zb_zcl_init(&sensor_device);
    zb_nwk_reset_dups();
}

/* resume from NV after a reset, rejoin when the parent forgot us, sleep timing. */
static void test_persistence(void)
{
    uint8_t f[127], pt[127];
    zb_mac_hdr_t h;

    /* 1. reset, the parent still knows us: one acked poll and we are back */
    resume_saved();
    fake_tx_status = ZB_TX_OK;
    fake_tx_n = 0;
    check(zb_stack_resume(), "resume finds the saved network");
    check(zb_stack_state() == ZB_ST_RESUMING, "-> resuming");
    check(zb_mac.short_addr == 0x61ed && zb_mac.pan == 0x1a2b, "address restored");
    check(zb_nib.have_tclk && memcmp(zb_nib.tclk, TCLK, 16) == 0, "unique TC link key restored");
    check(zb_nib.have_nwk_key && memcmp(zb_nib.nwk_key, NWKKEY, 16) == 0, "network key restored");
    check(zb_nib.out_fc == 9000, "frame counter from its own store");
    run(3);
    check(zb_stack_state() == ZB_ST_JOINED, "acked poll -> JOINED");
    check(fake_tx_n >= 1 && zb_mac_parse(fake_tx[0].b, fake_tx[0].len, &h) && h.type == ZB_MAC_CMD &&
          h.payload[0] == 0x04 && h.src.mode == ZB_ADDR_SHORT && h.src.short_addr == 0x61ed,
          "resume polls from the short address");
    check(count_tx("annce") == 0, "no Device_annce when nothing changed");

    /* 2. sleep: between fast polls while there is work, then until the next keep-alive poll */
    uint32_t sl0;
    sl0 = zb_stack_sleep_ms();
    check(sl0 > 0 && sl0 <= ZB_POLL_FAST_MS, "right after resume: naps only until the next fast poll");
    for (int i = 0; i < 30; i++) { fake_advance(250); run(1); }
    uint32_t sl = zb_stack_sleep_ms();
    check(sl > 50000 && sl <= ZB_POLL_LONG_MS, "then sleep until the next long poll");
    fake_tx_n = 0;
    fake_advance(sl);
    run(2);
    check(fake_tx_n == 1 && fake_tx[0].b[0] == 0x63, "one keep-alive poll after the sleep");
    sl = zb_stack_sleep_ms();
    check(sl > 59000 && sl <= ZB_POLL_LONG_MS, "back to sleep at once");

    /* 3a. a short gap (4 fast polls unacked within a second) is not enough to rejoin */
    fake_tx_status = ZB_TX_NO_ACK;
    zb_stack_activity(2000);
    for (int i = 0; i < 6; i++) { fake_advance(ZB_POLL_FAST_MS); run(1); }
    check(zb_stack_state() == ZB_ST_JOINED, "no rejoin over a 1.5 s gap in poll ACKs");

    /* 3. the parent forgot us (gateway reset): polls go unacked -> secured rejoin */
    for (int i = 0; i < 4; i++) { fake_advance(ZB_POLL_LONG_MS); run(2); }
    check(zb_stack_state() == ZB_ST_REJOINING, "4 unacked polls -> rejoining");
    int k = find_nwk_cmd(0x06, &h, pt);
    check(k >= 0, "Rejoin Request sent, NWK-secured");
    if (k >= 0) {
        /* as the real Telink sensor that the gateway answered: MAC short source, NWK fcf 0x1209 */
        check(h.src.mode == ZB_ADDR_SHORT && h.src.short_addr == 0x61ed, "Rejoin Request from our short (MAC)");
        check(pt[1] == ZB_CAPABILITY, "Rejoin Request capability");
        const uint8_t *n = h.payload;
        check(n[0] == 0x09 && n[1] == 0x12 && n[2] == 0x00 && n[3] == 0x00 && n[4] == 0xed && n[5] == 0x61 &&
              n[6] == 1 && memcmp(n + 8, ME, 8) == 0, "NWK fcf 0x1209, to the parent from our short + IEEE, radius 1");
    }
    fake_tx_status = ZB_TX_OK;
    fake_tx_n = 0;
    run(150);                    /* ~150 fake ms: the poll after the request */
    check(fake_tx_n >= 1 && zb_mac_parse(fake_tx[0].b, fake_tx[0].len, &h) && h.payload[0] == 0x04 &&
          h.src.mode == ZB_ADDR_SHORT, "rejoin poll from our short");

    /* Rejoin Response: new short address */
    uint8_t rr[4] = { 0x07, 0x34, 0x12, 0x00 };
    fake_tx_n = 0;
    fake_rx_push(f, gw_frame(f, 0x61ed, rr, 4, 1, 1));
    run(5);
    check(zb_stack_state() == ZB_ST_JOINED, "rejoin response -> JOINED");
    check(zb_mac.short_addr == 0x1234, "new short address from the rejoin response");
    txf_t t;
    k = find_tx(0, "annce", &t);
    check(k >= 0 && t.pt[9] == 0x34 && t.pt[10] == 0x12 && memcmp(t.pt + 11, ME, 8) == 0,
          "Device_annce with the new address");
    check(find_tx(0, "edt", &t) >= 0, "EdTimeoutReq after rejoin");
    fake_advance(1100);
    run(2);
    memcpy(saved_nv, fake_nv, sizeof saved_nv);
    resume_saved();
    check(zb_stack_resume() && zb_mac.short_addr == 0x1234, "new short address persisted");

    /* 4. Leave with rejoin (what the gateway sends to a child it lost track of) */
    check(zb_stack_resume() && (run(3), zb_stack_state() == ZB_ST_JOINED), "resume again");
    uint8_t lv[2] = { 0x04, 0x60 };
    fake_tx_n = 0;
    fake_rx_push(f, gw_frame(f, zb_mac.short_addr, lv, 2, 1, 1));
    run(5);
    check(zb_stack_state() == ZB_ST_REJOINING, "Leave(rejoin) -> rejoining");
    check(find_nwk_cmd(0x04, &h, pt) < 0, "Leave(rejoin): no leave announcement");
    /* a refused rejoin forgets the network */
    uint8_t rf[4] = { 0x07, 0xfe, 0xff, 0x01 };
    fake_rx_push(f, gw_frame(f, zb_mac.short_addr, rf, 4, 1, 1));
    run(5);
    check(zb_stack_state() == ZB_ST_LEFT, "rejoin refused -> left");
    check(fake_nv[0] == 0 && fake_nv[1] == 0, "refused rejoin erases the network state");

    /* 5. a leave not addressed as a request (someone else's leave indication) is ignored */
    resume_saved();
    zb_stack_resume();
    run(3);
    uint8_t li[2] = { 0x04, 0x00 };
    fake_rx_push(f, gw_frame(f, zb_mac.short_addr, li, 2, 1, 1));
    run(5);
    check(zb_stack_state() == ZB_ST_JOINED, "leave indication without request bit ignored");

    /* 6. the gateway is gone for good: quick rejoin attempts, then one a minute, asleep between */
    fake_tx_status = ZB_TX_NO_ACK;
    zb_stack_rejoin();
    fake_tx_n = 0;
    for (int i = 0; i < 40; i++) { fake_advance(250); run(1); }
    check(find_nwk_cmd(0x06, &h, pt) >= 0, "rejoin attempts while the gateway is down");
    {
        int n_short = 0, n_ext = 0;
        for (int j = 0; j < fake_tx_n; j++)
            if (tx_nwk_cmd(j, &h, pt) == 0x06) { if (h.src.mode == ZB_ADDR_EXT) n_ext++; else n_short++; }
        check(n_short >= 2 && n_ext >= 1, "two tries from the short address, the third from the IEEE");
    }
    check(zb_stack_sleep_ms() > 40000, "sleeps between slow rejoin attempts");
    fake_tx_n = 0;
    fake_advance(zb_stack_sleep_ms());
    run(2);
    check(find_nwk_cmd(0x06, &h, pt) >= 0, "next attempt after the sleep");
    fake_tx_status = ZB_TX_OK;

    /* 6b. leaving by ourselves (factory reset): announced, then forgotten */
    resume_saved();
    zb_stack_resume();
    run(3);
    fake_tx_n = 0;
    zb_stack_leave();
    check(leave_announcements(0x00) == 1, "zb_stack_leave announces the leave");
    check(zb_stack_state() == ZB_ST_IDLE && fake_nv[0] == 0 && fake_nv[1] == 0,
          "zb_stack_leave forgets the network");
    fake_tx_n = 0;
    zb_stack_leave();
    check(fake_tx_n == 0, "zb_stack_leave off the network: nothing sent");

    /* 7. a corrupted record is not used */
    memcpy(fake_nv, saved_nv, sizeof fake_nv);
    fake_nv[20] ^= 0x01;
    zb_stack_init(ME, 9000);
    check(!zb_stack_resume(), "corrupted NV record rejected");
    check(zb_stack_state() == ZB_ST_IDLE, "stays idle");
}

/* Transport-Key(network key) from the trust center, APS-secured with our TC link key */
static uint8_t gw_transport_nwk_key(uint8_t *a, const uint8_t key[16], uint8_t seq)
{
    uint8_t c[35], ktk[16];
    c[0] = 0x05; c[1] = 0x01;
    memcpy(c + 2, key, 16);
    c[18] = seq;
    memcpy(c + 19, ME, 8);
    memcpy(c + 27, GW, 8);
    zb_key_transport_key(TCLK, ktk);
    return gw_aps_cmd(a, c, 35, ZB_KEYID_TRANSPORT, ktk, 0);
}

static int decrypts_with(int k, const uint8_t key[16], uint8_t *seq)
{
    zb_mac_hdr_t h;
    const uint8_t *n = tx_nwk(k, &h);
    if (!n || h.type != ZB_MAC_DATA || !(n[1] & 0x02)) return 0;
    uint8_t tmp[127];
    memcpy(tmp, n, h.payload_len);
    zb_aux_t aux;
    if (zb_sec_unsecure(tmp, (uint8_t)nwk_hdr_len(n), h.payload_len, key, NULL, &aux) < 0) return 0;
    *seq = aux.key_seq;
    return 1;
}

/* network key update (Transport-Key + Switch-Key) and the trust-center rejoin fallback */
static void test_key_update(void)
{
    uint8_t f[127], a[100], seq = 0xFF;
    resume_saved();
    fake_tx_status = ZB_TX_OK;
    zb_stack_resume();
    run(3);
    check(zb_stack_state() == ZB_ST_JOINED, "key update: on the network");
    uint16_t me = zb_mac.short_addr;

    /* 1. the trust center distributes key 1 ... */
    uint8_t al = gw_transport_nwk_key(a, NWKKEY2, 1);
    fake_rx_push(f, gw_frame(f, me, a, al, 1, 0));
    run(5);
    check(zb_nib.have_alt && zb_nib.alt_seq == 1 && zb_nib.key_seq == 0 &&
          memcmp(zb_nib.nwk_key, NWKKEY, 16) == 0, "new key kept aside until Switch-Key");
    fake_tx_n = 0;
    zb_nwk_ed_timeout_req(8);
    check(fake_tx_n == 1 && decrypts_with(0, NWKKEY, &seq) && seq == 0, "still sending with key 0");
    /* ... and switches to it */
    a[0] = 0x01; a[1] = 0x55; a[2] = 0x09; a[3] = 1;       /* APS command Switch-Key(1), NWK-secured */
    fake_rx_push(f, gw_frame(f, me, a, 4, 1, 0));
    run(5);
    check(zb_nib.key_seq == 1 && memcmp(zb_nib.nwk_key, NWKKEY2, 16) == 0 && !zb_nib.have_alt,
          "Switch-Key -> key 1 active");
    fake_tx_n = 0;
    zb_nwk_ed_timeout_req(8);
    check(fake_tx_n == 1 && decrypts_with(0, NWKKEY2, &seq) && seq == 1, "now sending with key 1");
    fake_advance(1100);
    run(2);
    zb_stack_init(ME, 9000);
    zb_zcl_init(&sensor_device);
    check(zb_stack_resume() && zb_nib.key_seq == 1 && memcmp(zb_nib.nwk_key, NWKKEY2, 16) == 0,
          "the new key is saved");
    run(3);

    /* 2. a frame with the pending key switches to it without a Switch-Key */
    al = gw_transport_nwk_key(a, NWKKEY3, 2);
    fake_rx_push(f, gw_frame_k(f, me, a, al, 1, 0, NWKKEY2, 1));
    run(5);
    check(zb_nib.have_alt && zb_nib.alt_seq == 2, "key 2 received");
    uint8_t rd[] = { 0x00, 0x30, 0x01, 0x00, 0x00, 0x01, 0x01, 0x80, 0x00, 0x00, 0x00, 0x00 };
    fake_rx_push(f, gw_frame_k(f, me, rd, 5 + 7, 1, 0, NWKKEY3, 2));
    run(5);
    check(zb_nib.key_seq == 2 && memcmp(zb_nib.nwk_key, NWKKEY3, 16) == 0, "frame with key 2 -> switched");

    /* 3. an unsecured Rejoin Response is ignored unless we asked for a trust-center rejoin */
    uint8_t rr[4] = { 0x07, 0x99, 0x09, 0x00 };
    fake_rx_push(f, gw_frame(f, me, rr, 4, 0, 1));
    run(5);
    check(zb_stack_state() == ZB_ST_JOINED && zb_mac.short_addr == me, "unsecured rejoin response ignored");

    /* 4. we missed an update (gateway is on key 7): trust-center rejoin fetches it */
    fake_tx_n = 0;
    fake_rx_push(f, gw_frame_k(f, me, rd, 12, 1, 0, NWKKEY2, 7));
    run(5);
    check(zb_stack_state() == ZB_ST_REJOINING, "unknown key -> rejoining");
    zb_mac_hdr_t h;
    int k = -1;
    for (int j = 0; j < fake_tx_n; j++) {
        const uint8_t *n = tx_nwk(j, &h);
        if (n && h.type == ZB_MAC_DATA && (n[0] & 3) == 1 && !(n[1] & 0x02)) { k = j; break; }
    }
    check(k >= 0, "first attempt: an unsecured (trust-center) Rejoin Request");
    if (k >= 0) {
        const uint8_t *n = tx_nwk(k, &h);
        uint8_t nh = (uint8_t)nwk_hdr_len(n);
        check(h.src.mode == ZB_ADDR_SHORT && (n[1] & 0x18) == 0x10 && n[nh] == 0x06 && n[nh + 1] == ZB_CAPABILITY,
              "TC rejoin: MAC from our short, NWK ext source, Rejoin Request, capability");
    }
    uint8_t rr2[4] = { 0x07, (uint8_t)me, (uint8_t)(me >> 8), 0x00 };
    fake_rx_push(f, gw_frame(f, me, rr2, 4, 0, 1));
    run(5);
    check(zb_stack_state() == ZB_ST_REJOINING, "accepted, waiting for the network key");
    fake_tx_n = 0;
    al = gw_transport_nwk_key(a, NWKKEY, 7);
    fake_rx_push(f, gw_frame(f, me, a, al, 0, 0));
    run(5);
    check(zb_stack_state() == ZB_ST_JOINED && zb_nib.key_seq == 7 && memcmp(zb_nib.nwk_key, NWKKEY, 16) == 0,
          "network key 7 from the trust center -> JOINED");
    txf_t t;
    check(find_tx(0, "annce", &t) >= 0, "Device_annce after the TC rejoin");
    check(!zb_nib.tc_rejoin, "TC rejoin over");

    /* the gateway interviews a rejoined device slowly: poll every second for 5 min */
    for (int i = 0; i < 160; i++) { fake_advance(250); run(1); }
    uint32_t sl = zb_stack_sleep_ms();
    check(sl > 0 && sl <= ZB_POLL_INTERVIEW_MS, "40 s after the rejoin: still polling every second");
    for (int i = 0; i < 300; i++) { fake_advance(1000); run(1); }
    sl = zb_stack_sleep_ms();
    check(sl > 10000, "5 min after the rejoin: back to the long poll");
}

static uint16_t crc16_x25(const uint8_t *p, uint16_t n)
{
    uint16_t c = 0xFFFF;
    while (n--) { c ^= *p++; for (int k = 0; k < 8; k++) c = (c & 1) ? (uint16_t)((c >> 1) ^ 0x8408) : (uint16_t)(c >> 1); }
    return c;
}

/* rejoin backoff, rescan for a network that moved, NV version 1 records */
static void test_rejoin_schedule(void)
{
    uint8_t f[127], pt[127];
    zb_mac_hdr_t h;
    resume_saved();
    check(zb_stack_resume() && memcmp(zb_nib.ext_pan, EXTPAN, 8) == 0, "extended PAN ID saved");
    run(3);
    fake_tx_status = ZB_TX_NO_ACK;
    zb_stack_rejoin();
    /* the network moves to channel 20, PAN 0x7777: its beacon answers the 10th beacon request */
    static uint8_t bc[40];
    int bl = unhex("0080b477770000ff4f0000002284efcdab8967452301ffffff00", bc);
    uint32_t at[40];
    int kind[40], scan[40], na = 0;
    memset(scan, 0, sizeof scan);
    for (int it = 0; it < 3000 && na < 30; it++) {
        if (na == 8) fake_on_tx_push(10, bc, (uint8_t)bl);
        fake_tx_n = 0;
        uint32_t sl = zb_stack_sleep_ms();
        fake_advance(sl ? sl : 1);
        run(1);
        int beacons = 0;
        for (int j = 0; j < fake_tx_n; j++) {
            const uint8_t *n = tx_nwk(j, &h);
            if (h.type == ZB_MAC_CMD && h.payload[0] == ZB_MAC_CMD_BEACON_REQ) beacons++;
            if (!n || h.type != ZB_MAC_DATA || (n[0] & 3) != 1) continue;
            int kd = !(n[1] & 0x02) ? 3 : (tx_nwk_cmd(j, &h, pt) == 0x06 ? (h.src.mode == ZB_ADDR_EXT ? 2 : 1) : 0);
            if (kd && na < 40) { at[na] = zb_plat_ms(); scan[na] = beacons; kind[na++] = kd; }
        }
    }
    check(na == 30, "30 rejoin attempts");
    check(at[2] - at[0] < 8000, "3 quick attempts");
    check(at[5] - at[4] >= 60000 && at[5] - at[4] < 63000, "then one a minute");
    check(at[16] - at[15] >= 300000 && at[16] - at[15] < 303000, "after ~10 min: every 5 min");
    check(at[28] - at[27] >= 900000 && at[28] - at[27] < 903000, "after the first hour: every 15 min");
    check(kind[0] == 1 && kind[1] == 1 && kind[2] == 2, "quick ones: short, short, IEEE");
    check(kind[3] == 1 && kind[5] == 2 && kind[6] == 3, "slow ones include a trust-center rejoin");
    check(scan[8] == 16 && scan[7] == 0 && scan[14] == 16, "every 6th slow attempt rescans all 16 channels");
    check(zb_mac.channel == 20 && zb_mac.pan == 0x7777, "the network was found on its new channel / PAN");
    /* it answers there */
    fake_tx_status = ZB_TX_OK;
    zb_stack_rejoin();
    run(3);
    uint8_t rr[4] = { 0x07, (uint8_t)zb_mac.short_addr, (uint8_t)(zb_mac.short_addr >> 8), 0x00 };
    fake_rx_push(f, gw_frame(f, zb_mac.short_addr, rr, 4, 1, 1));
    run(200);
    check(zb_stack_state() == ZB_ST_JOINED, "rejoined on the new channel");
    fake_advance(1100);
    run(2);
    zb_stack_init(ME, 9000);
    zb_zcl_init(&sensor_device);
    check(zb_stack_resume() && zb_mac.channel == 20 && zb_mac.pan == 0x7777, "new channel / PAN saved");

    /* NV version 1 (no extended PAN ID) still loads, and is rewritten as version 2 */
    memcpy(fake_nv, saved_nv, sizeof fake_nv);
    uint8_t sz2 = fake_nv[3], sz1 = (uint8_t)(sz2 - 8);
    int off2 = -1;                       /* where the CRC sits (host structs have padding) */
    for (int o = 64; o < 1000 && off2 < 0; o++) {   /* size_check is the size mod 256 */
        uint16_t c2 = crc16_x25(fake_nv, (uint16_t)o);
        if (fake_nv[o] == (uint8_t)c2 && fake_nv[o + 1] == (uint8_t)(c2 >> 8)) off2 = o;
    }
    check(off2 > 0, "found the version 2 CRC");
    int off1 = off2 - 8;                 /* version 1: same, minus the extended PAN ID */
    fake_nv[2] = 1;
    fake_nv[3] = sz1;
    uint16_t c = crc16_x25(fake_nv, (uint16_t)off1);
    fake_nv[off1] = (uint8_t)c;
    fake_nv[off1 + 1] = (uint8_t)(c >> 8);
    zb_stack_init(ME, 9000);
    zb_zcl_init(&sensor_device);
    check(zb_stack_resume() && zb_mac.short_addr == 0x1234, "version 1 record loads");
    static const uint8_t zero[8];
    check(memcmp(zb_nib.ext_pan, zero, 8) == 0, "extended PAN ID unknown");
    run(3);
    fake_advance(1100);
    run(2);
    check(fake_nv[2] == 2 && fake_nv[3] == sz2, "rewritten as version 2");
}

/* The application runs the stack only when zb_stack_sleep_ms() says 0 (zed.c: the radio is
 * asleep after a nap and is woken only then); in between it sleeps, at most 10 s at a time
 * for its own sampling, and doesn't sleep at all below 70 ms. Rejoin attempts must keep
 * coming under that regime (a sleep time that never reached 0 once left the device silent). */
static void test_rejoin_when_gated(void)
{
    zb_mac_hdr_t h;
    uint8_t pt[127];
    resume_saved();
    check(zb_stack_resume(), "resumed");
    run(3);
    fake_tx_status = ZB_TX_NO_ACK;
    zb_stack_rejoin();
    int attempts = 0;
    uint32_t t0 = zb_plat_ms();
    while ((uint32_t)(zb_plat_ms() - t0) < 10UL * 60000UL) {
        fake_tx_n = 0;
        uint32_t sl = zb_stack_sleep_ms();
        if (sl == 0) zb_stack_task();
        else fake_advance(sl < 70 ? 1 : (sl > 10000 ? 10000 : sl));
        for (int j = 0; j < fake_tx_n; j++) {
            const uint8_t *n = tx_nwk(j, &h);
            if (n && h.type == ZB_MAC_DATA && (n[0] & 3) == 1 && tx_nwk_cmd(j, &h, pt) == 0x06) attempts++;
        }
    }
    /* 3 quick ones, then one a minute: ~12 in 10 minutes */
    check(attempts >= 10, "rejoin attempts continue when the stack only runs at sleep 0");
    fake_tx_status = ZB_TX_OK;
}

int main(void)
{
    test_th01_frames();
    test_join();
    test_interview();
    test_identify();
    test_reporting();
    test_no_stale_retransmissions();
    test_persistence();
    test_key_update();
    test_rejoin_schedule();
    test_rejoin_when_gated();
    printf("stack: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
