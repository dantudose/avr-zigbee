#include "zb_crypto.h"
#include "zb_aes.h"
#include <string.h>

const uint8_t zb_key_za09[ZB_KEY_LEN] = {
    'Z', 'i', 'g', 'B', 'e', 'e', 'A', 'l', 'l', 'i', 'a', 'n', 'c', 'e', '0', '9'
};

/* ---- CCM* (L = 2) -------------------------------------------------------- */

typedef struct {
    const uint8_t *key;
    uint8_t x[16];
    uint8_t n;
} cbcmac_t;

static void mac_byte(cbcmac_t *c, uint8_t b)
{
    c->x[c->n++] ^= b;
    if (c->n == 16) {
        zb_aes128_encrypt(c->key, c->x, c->x);
        c->n = 0;
    }
}

static void mac_bytes(cbcmac_t *c, const uint8_t *p, uint8_t len)
{
    while (len--) mac_byte(c, *p++);
}

static void mac_pad(cbcmac_t *c)
{
    if (c->n) {
        zb_aes128_encrypt(c->key, c->x, c->x);
        c->n = 0;
    }
}

/* T = first mic_len bytes of the CBC-MAC over B0 || (len(a) || a || pad) || (m || pad) */
static void ccm_tag(const uint8_t key[16], const uint8_t nonce[13],
                    const uint8_t *a, uint8_t alen,
                    const uint8_t *m, uint8_t mlen,
                    uint8_t mic_len, uint8_t tag[16])
{
    cbcmac_t c;
    c.key = key;
    c.n = 0;
    c.x[0] = (uint8_t)((alen ? 0x40 : 0) | (((mic_len - 2) / 2) << 3) | 0x01);
    memcpy(&c.x[1], nonce, 13);
    c.x[14] = 0;
    c.x[15] = mlen;
    zb_aes128_encrypt(key, c.x, c.x);
    if (alen) {
        mac_byte(&c, 0);
        mac_byte(&c, alen);
        mac_bytes(&c, a, alen);
        mac_pad(&c);
    }
    mac_bytes(&c, m, mlen);
    mac_pad(&c);
    memcpy(tag, c.x, 16);
}

/* A_i = 0x01 || nonce || i (16-bit big endian); S_i = E(K, A_i) */
static void ccm_ctr_block(const uint8_t key[16], const uint8_t nonce[13], uint8_t i, uint8_t s[16])
{
    uint8_t a[16];
    a[0] = 0x01;
    memcpy(&a[1], nonce, 13);
    a[14] = 0;
    a[15] = i;
    zb_aes128_encrypt(key, a, s);
}

static void ccm_ctr(const uint8_t key[16], const uint8_t nonce[13], uint8_t *m, uint8_t mlen)
{
    uint8_t s[16];
    for (uint8_t off = 0, i = 1; off < mlen; off += 16, i++) {
        ccm_ctr_block(key, nonce, i, s);
        uint8_t n = (uint8_t)((mlen - off) < 16 ? (mlen - off) : 16);
        for (uint8_t k = 0; k < n; k++) m[off + k] ^= s[k];
    }
}

void zb_ccm_encrypt(const uint8_t key[16], const uint8_t nonce[13],
                    const uint8_t *a, uint8_t alen,
                    uint8_t *m, uint8_t mlen,
                    uint8_t mic_len, uint8_t *mic)
{
    if (mic_len) {
        uint8_t t[16], s0[16];
        ccm_tag(key, nonce, a, alen, m, mlen, mic_len, t);
        ccm_ctr_block(key, nonce, 0, s0);
        for (uint8_t k = 0; k < mic_len; k++) mic[k] = t[k] ^ s0[k];
    }
    ccm_ctr(key, nonce, m, mlen);
}

bool zb_ccm_decrypt(const uint8_t key[16], const uint8_t nonce[13],
                    const uint8_t *a, uint8_t alen,
                    uint8_t *c, uint8_t clen,
                    uint8_t mic_len, const uint8_t *mic)
{
    ccm_ctr(key, nonce, c, clen);
    if (!mic_len) return true;

    uint8_t t[16], s0[16], diff = 0;
    ccm_tag(key, nonce, a, alen, c, clen, mic_len, t);
    ccm_ctr_block(key, nonce, 0, s0);
    for (uint8_t k = 0; k < mic_len; k++) diff |= (uint8_t)(t[k] ^ s0[k] ^ mic[k]);
    if (diff) {
        ccm_ctr(key, nonce, c, clen);      /* CTR is an involution: restore ciphertext */
        return false;
    }
    return true;
}

/* ---- AES-MMO hash ------------------------------------------------------------ */

static void mmo_compress(zb_mmo_t *c)
{
    uint8_t out[16];
    zb_aes128_encrypt(c->h, c->blk, out);
    for (uint8_t i = 0; i < 16; i++) c->h[i] = out[i] ^ c->blk[i];
    c->n = 0;
}

static void mmo_put(zb_mmo_t *c, uint8_t b)
{
    c->blk[c->n++] = b;
    if (c->n == 16) mmo_compress(c);
}

void zb_mmo_init(zb_mmo_t *c)
{
    memset(c->h, 0, 16);
    c->n = 0;
    c->total = 0;
}

void zb_mmo_update(zb_mmo_t *c, const uint8_t *p, uint16_t len)
{
    c->total += len;
    while (len--) mmo_put(c, *p++);
}

void zb_mmo_final(zb_mmo_t *c, uint8_t out[16])
{
    uint16_t bits = (uint16_t)(c->total * 8u);
    mmo_put(c, 0x80);
    while (c->n != 14) mmo_put(c, 0x00);
    mmo_put(c, (uint8_t)(bits >> 8));
    mmo_put(c, (uint8_t)bits);
    memcpy(out, c->h, 16);
}

void zb_mmo_hash(const uint8_t *p, uint16_t len, uint8_t out[16])
{
    zb_mmo_t c;
    zb_mmo_init(&c);
    zb_mmo_update(&c, p, len);
    zb_mmo_final(&c, out);
}

void zb_hmac_mmo(const uint8_t key[16], const uint8_t *msg, uint16_t len, uint8_t out[16])
{
    uint8_t pad[16], inner[16];
    zb_mmo_t c;

    for (uint8_t i = 0; i < 16; i++) pad[i] = key[i] ^ 0x36;
    zb_mmo_init(&c);
    zb_mmo_update(&c, pad, 16);
    zb_mmo_update(&c, msg, len);
    zb_mmo_final(&c, inner);

    for (uint8_t i = 0; i < 16; i++) pad[i] = key[i] ^ 0x5C;
    zb_mmo_init(&c);
    zb_mmo_update(&c, pad, 16);
    zb_mmo_update(&c, inner, 16);
    zb_mmo_final(&c, out);
}

static void hmac_byte(const uint8_t key[16], uint8_t b, uint8_t out[16])
{
    zb_hmac_mmo(key, &b, 1, out);
}

void zb_key_transport_key(const uint8_t k[16], uint8_t out[16]) { hmac_byte(k, 0x00, out); }
void zb_key_load_key(const uint8_t k[16], uint8_t out[16])      { hmac_byte(k, 0x02, out); }
void zb_verify_key_hash(const uint8_t k[16], uint8_t out[16])   { hmac_byte(k, 0x03, out); }

void zb_install_code_key(const uint8_t *code, uint8_t len, uint8_t out[16])
{
    zb_mmo_hash(code, len, out);
}
