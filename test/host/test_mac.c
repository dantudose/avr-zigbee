/* Host test for zb_mac_frame: our builder must reproduce the TH01's captured frames byte for
 * byte, and the parser must read the hub's beacon and association response. The addresses and
 * PAN IDs are made-up test values in place of the captured ones. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "zb_mac_frame.h"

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
    int ok = (m == n) && memcmp(got, want, (size_t)n) == 0;
    check(ok, what);
    if (!ok) {
        printf("  got  ");
        for (int i = 0; i < n; i++) printf("%02x", got[i]);
        printf("\n  want %s\n", hex);
    }
}

int main(void)
{
    const uint8_t th01[8] = { 0x11, 0x00, 0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa };
    zb_mac_addr_t me = zb_addr_ext(th01), coord = zb_addr_short(0x0000), bc = zb_addr_short(0xffff);
    uint8_t b[128];
    int n;

    n = zb_mac_build_hdr(b, ZB_MAC_CMD, 0, 0x2e, 0xffff, &bc, 0, NULL);
    b[n++] = ZB_MAC_CMD_BEACON_REQ;
    expect("beacon request", b, n, "03082effffffff07");

    n = zb_mac_build_hdr(b, ZB_MAC_CMD, 1, 0x1a, 0x1a2b, &coord, 0xffff, &me);
    b[n++] = ZB_MAC_CMD_ASSOC_REQ; b[n++] = ZB_CAP_ALLOC_ADDR;
    expect("association request", b, n, "23c81a2b1a0000ffff1100ffeeddccbbaa0180");

    n = zb_mac_build_hdr(b, ZB_MAC_CMD, 1, 0x1b, 0x1a2b, &coord, 0x1a2b, &me);
    b[n++] = ZB_MAC_CMD_DATA_REQ;
    expect("data request (ext src)", b, n, "63c81b2b1a00001100ffeeddccbbaa04");

    zb_mac_addr_t s = zb_addr_short(0x18fc);
    n = zb_mac_build_hdr(b, ZB_MAC_CMD, 1, 0x71, 0x1a2b, &coord, 0x1a2b, &s);
    b[n++] = ZB_MAC_CMD_DATA_REQ;
    expect("data request (short src)", b, n, "6388712b1a0000fc1804");

    /* gateway beacon */
    n = unhex("0080b42b1a0000ff4f0000002284efcdab8967452301ffffff00", b);
    zb_mac_hdr_t h;
    zb_beacon_t bc_;
    check(zb_mac_parse(b, (uint8_t)n, &h), "parse beacon hdr");
    check(zb_mac_parse_beacon(&h, &bc_), "parse beacon");
    const uint8_t xp[8] = { 0xef, 0xcd, 0xab, 0x89, 0x67, 0x45, 0x23, 0x01 };
    check(bc_.pan == 0x1a2b && bc_.coord.mode == ZB_ADDR_SHORT && bc_.coord.short_addr == 0, "beacon src");
    check(bc_.zigbee && bc_.stack_profile == 2 && bc_.proto_ver == 2, "beacon stack");
    check(bc_.permit_join == 0 && bc_.pan_coord == 1, "beacon superframe");
    check(bc_.router_cap == 1 && bc_.ed_cap == 1 && bc_.depth == 0, "beacon caps");
    check(memcmp(bc_.ext_pan, xp, 8) == 0 && bc_.update_id == 0, "beacon ext pan");

    /* association response */
    n = unhex("63cc1b2b1a1100ffeeddccbbaa04030201004b120002fc1800", b);
    check(zb_mac_parse(b, (uint8_t)n, &h), "parse assoc rsp");
    check(h.type == ZB_MAC_CMD && h.ack_req && h.panc && h.dst_pan == 0x1a2b, "assoc rsp fcf");
    check(h.dst.mode == ZB_ADDR_EXT && memcmp(h.dst.ext, th01, 8) == 0, "assoc rsp dst");
    check(h.src.mode == ZB_ADDR_EXT && h.src.ext[5] == 0x4b, "assoc rsp src");
    check(h.payload_len == 4 && h.payload[0] == 2 && h.payload[1] == 0xfc && h.payload[2] == 0x18 && h.payload[3] == 0, "assoc rsp payload");

    printf("mac: %d checks, %d failures\n", checks, fails);
    return fails != 0;
}
