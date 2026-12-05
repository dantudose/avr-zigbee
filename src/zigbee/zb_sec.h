/* Zigbee NWK/APS frame security (auxiliary header + CCM* level 5).
 *
 * Secured frame layout (NWK or APS):  header | aux header | ciphertext | MIC(4)
 * Aux header: ctrl(1) frame_counter(4) [src64(8) if ext nonce] [key_seq(1) if NWK key]
 *
 * Over the air the security-level bits of ctrl are 0; the real level (5, ENC-MIC-32)
 * is substituted in both the nonce and the authenticated header (spec 4.3.1.1 / 4.4.1.1).
 * The nonce is src64(8) || frame_counter(4) || ctrl(1), all little-endian as on the air.
 */
#ifndef ZB_SEC_H
#define ZB_SEC_H
#include <stdint.h>
#include <stdbool.h>

#define ZB_SEC_LEVEL    5
#define ZB_SEC_MIC_LEN  4

enum {
    ZB_KEYID_LINK      = 0,   /* data key: TC link key or application link key */
    ZB_KEYID_NWK       = 1,
    ZB_KEYID_TRANSPORT = 2,   /* key-transport key = HMAC(link key, 0x00) */
    ZB_KEYID_LOAD      = 3,   /* key-load key      = HMAC(link key, 0x02) */
};

#define ZB_SEC_CTRL_EXT_NONCE 0x20

typedef struct {
    uint8_t  ctrl;           /* as on the air (level bits 0) */
    uint8_t  key_id;
    uint8_t  ext_nonce;      /* src64 present in the aux header */
    uint8_t  key_seq;        /* valid when key_id == ZB_KEYID_NWK */
    uint32_t frame_counter;
    uint8_t  src64[8];       /* little-endian, as on the air */
} zb_aux_t;

uint8_t zb_aux_len(const zb_aux_t *aux);
/* Parse an aux header; returns its length or 0 if truncated. */
uint8_t zb_aux_parse(const uint8_t *p, uint8_t avail, zb_aux_t *aux);
/* Fill aux for an outgoing frame (ctrl is computed from key_id/ext_nonce). */
void zb_aux_init(zb_aux_t *aux, uint8_t key_id, uint32_t fc, const uint8_t src64[8],
                 bool ext_nonce, uint8_t key_seq);

/* Verify and decrypt a secured frame in place.
 *   frame[0..hdr_len) = NWK or APS header (its security bit set), frame_len = whole frame
 *   src64_fallback    = sender IEEE (LE) when the aux header has no extended nonce
 * On success returns the plaintext length (plaintext at frame + hdr_len + aux len)
 * and fills *aux. Returns -1 if malformed or the MIC doesn't verify; the frame is then
 * unchanged, so another key can be tried. */
int16_t zb_sec_unsecure(uint8_t *frame, uint8_t hdr_len, uint8_t frame_len,
                        const uint8_t key[16], const uint8_t *src64_fallback, zb_aux_t *aux);

/* Secure a frame in place. On entry: frame[0..hdr_len) = header (security bit already
 * set), and the plaintext payload sits at frame + hdr_len + zb_aux_len(aux). Writes the
 * aux header, encrypts, appends the MIC. src64_nonce = sender IEEE when aux has no
 * extended nonce (else NULL). Returns the total frame length. */
uint8_t zb_sec_secure(uint8_t *frame, uint8_t hdr_len, uint8_t payload_len,
                      const zb_aux_t *aux, const uint8_t key[16], const uint8_t *src64_nonce);

#endif
