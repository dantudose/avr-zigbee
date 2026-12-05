/* Zigbee cryptographic primitives (Zigbee spec annex A/B), all built on the AES-128
 * forward cipher in zb_aes.h:
 *   - CCM* with a 13-byte nonce (L = 2), MIC length 0/4/8/16, in-place
 *   - AES-MMO hash and the keyed hash HMAC-MMO
 *   - the derived keys used by APS security and the Zigbee 3.0 TCLK exchange
 */
#ifndef ZB_CRYPTO_H
#define ZB_CRYPTO_H
#include <stdint.h>
#include <stdbool.h>

#define ZB_KEY_LEN   16
#define ZB_NONCE_LEN 13

extern const uint8_t zb_key_za09[ZB_KEY_LEN];   /* "ZigBeeAlliance09", default global TCLK */

/* CCM* encryption: encrypts m[0..mlen) in place and writes mic_len bytes of MIC to mic.
 * a = additional authenticated data (headers). mic_len 0 = encryption only. */
void zb_ccm_encrypt(const uint8_t key[16], const uint8_t nonce[13],
                    const uint8_t *a, uint8_t alen,
                    uint8_t *m, uint8_t mlen,
                    uint8_t mic_len, uint8_t *mic);

/* CCM* decryption: decrypts c[0..clen) in place and checks the MIC.
 * Returns false on MIC mismatch, and then restores c to the ciphertext so the
 * caller can try another key. */
bool zb_ccm_decrypt(const uint8_t key[16], const uint8_t nonce[13],
                    const uint8_t *a, uint8_t alen,
                    uint8_t *c, uint8_t clen,
                    uint8_t mic_len, const uint8_t *mic);

/* AES-MMO hash, streaming (messages shorter than 8 KiB) */
typedef struct {
    uint8_t h[16];
    uint8_t blk[16];
    uint8_t n;
    uint16_t total;
} zb_mmo_t;

void zb_mmo_init(zb_mmo_t *c);
void zb_mmo_update(zb_mmo_t *c, const uint8_t *p, uint16_t len);
void zb_mmo_final(zb_mmo_t *c, uint8_t out[16]);
void zb_mmo_hash(const uint8_t *p, uint16_t len, uint8_t out[16]);

/* HMAC-MMO(key, msg), 16-byte key */
void zb_hmac_mmo(const uint8_t key[16], const uint8_t *msg, uint16_t len, uint8_t out[16]);

/* Derived keys (Zigbee spec 4.5.3 / R21 TCLK update) */
void zb_key_transport_key(const uint8_t link_key[16], uint8_t out[16]);  /* HMAC(K, 0x00) */
void zb_key_load_key(const uint8_t link_key[16], uint8_t out[16]);       /* HMAC(K, 0x02) */
void zb_verify_key_hash(const uint8_t link_key[16], uint8_t out[16]);    /* HMAC(K, 0x03) */

/* Install code (with its 2-byte CRC) -> link key */
void zb_install_code_key(const uint8_t *code_with_crc, uint8_t len, uint8_t out[16]);

#endif
