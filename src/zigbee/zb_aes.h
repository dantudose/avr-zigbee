/* AES-128 forward cipher, the only block operation Zigbee needs (CCM* and MMO).
 * On the megaRF chips it runs on the transceiver's hardware AES engine (the radio
 * must not be in SLEEP). Elsewhere, or with -DZB_AES_SOFT, it uses zb_aes128_soft(). */
#ifndef ZB_AES_H
#define ZB_AES_H
#include <stdint.h>

void zb_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);
void zb_aes128_soft(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);

#endif
