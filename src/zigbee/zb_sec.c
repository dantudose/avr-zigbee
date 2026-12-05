#include "zb_sec.h"
#include "zb_crypto.h"
#include <string.h>

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

uint8_t zb_aux_len(const zb_aux_t *aux)
{
    return (uint8_t)(5 + (aux->ext_nonce ? 8 : 0) + (aux->key_id == ZB_KEYID_NWK ? 1 : 0));
}

uint8_t zb_aux_parse(const uint8_t *p, uint8_t avail, zb_aux_t *aux)
{
    if (avail < 5) return 0;
    aux->ctrl = p[0];
    aux->key_id = (p[0] >> 3) & 3;
    aux->ext_nonce = (p[0] & ZB_SEC_CTRL_EXT_NONCE) ? 1 : 0;
    aux->frame_counter = rd32(&p[1]);
    uint8_t len = zb_aux_len(aux);
    if (avail < len) return 0;
    uint8_t i = 5;
    if (aux->ext_nonce) { memcpy(aux->src64, &p[i], 8); i += 8; }
    aux->key_seq = (aux->key_id == ZB_KEYID_NWK) ? p[i] : 0;
    return len;
}

void zb_aux_init(zb_aux_t *aux, uint8_t key_id, uint32_t fc, const uint8_t src64[8],
                 bool ext_nonce, uint8_t key_seq)
{
    aux->key_id = key_id & 3;
    aux->ext_nonce = ext_nonce ? 1 : 0;
    aux->ctrl = (uint8_t)((aux->key_id << 3) | (ext_nonce ? ZB_SEC_CTRL_EXT_NONCE : 0));
    aux->frame_counter = fc;
    aux->key_seq = key_seq;
    if (src64) memcpy(aux->src64, src64, 8);
    else memset(aux->src64, 0, 8);
}

static void make_nonce(uint8_t nonce[13], const uint8_t src64[8], uint32_t fc, uint8_t ctrl)
{
    memcpy(nonce, src64, 8);
    wr32(&nonce[8], fc);
    nonce[12] = ctrl;
}

int16_t zb_sec_unsecure(uint8_t *frame, uint8_t hdr_len, uint8_t frame_len,
                        const uint8_t key[16], const uint8_t *src64_fallback, zb_aux_t *aux)
{
    if (frame_len < hdr_len) return -1;
    uint8_t alen = zb_aux_parse(frame + hdr_len, (uint8_t)(frame_len - hdr_len), aux);
    if (!alen) return -1;
    uint8_t aad_len = (uint8_t)(hdr_len + alen);
    if (frame_len < aad_len + ZB_SEC_MIC_LEN) return -1;

    const uint8_t *src = aux->ext_nonce ? aux->src64 : src64_fallback;
    if (!src) return -1;
    if (!aux->ext_nonce) memcpy(aux->src64, src, 8);

    uint8_t ctrl_ota = frame[hdr_len];
    uint8_t ctrl = (uint8_t)((ctrl_ota & ~0x07) | ZB_SEC_LEVEL);
    uint8_t nonce[13];
    make_nonce(nonce, src, aux->frame_counter, ctrl);

    uint8_t clen = (uint8_t)(frame_len - aad_len - ZB_SEC_MIC_LEN);
    frame[hdr_len] = ctrl;                                  /* authenticate with the real level */
    bool ok = zb_ccm_decrypt(key, nonce, frame, aad_len, frame + aad_len, clen,
                             ZB_SEC_MIC_LEN, frame + aad_len + clen);
    frame[hdr_len] = ctrl_ota;
    return ok ? (int16_t)clen : -1;
}

uint8_t zb_sec_secure(uint8_t *frame, uint8_t hdr_len, uint8_t payload_len,
                      const zb_aux_t *aux, const uint8_t key[16], const uint8_t *src64_nonce)
{
    uint8_t *p = frame + hdr_len;
    uint8_t ctrl = (uint8_t)((aux->ctrl & ~0x07) | ZB_SEC_LEVEL);
    uint8_t i = 0;

    p[i++] = ctrl;
    wr32(&p[i], aux->frame_counter);
    i += 4;
    if (aux->ext_nonce) { memcpy(&p[i], aux->src64, 8); i += 8; }
    if (aux->key_id == ZB_KEYID_NWK) p[i++] = aux->key_seq;

    uint8_t aad_len = (uint8_t)(hdr_len + i);
    uint8_t nonce[13];
    make_nonce(nonce, aux->ext_nonce ? aux->src64 : src64_nonce, aux->frame_counter, ctrl);
    zb_ccm_encrypt(key, nonce, frame, aad_len, frame + aad_len, payload_len,
                   ZB_SEC_MIC_LEN, frame + aad_len + payload_len);
    p[0] = (uint8_t)(ctrl & ~0x07);                          /* level 0 on the air */
    return (uint8_t)(aad_len + payload_len + ZB_SEC_MIC_LEN);
}
