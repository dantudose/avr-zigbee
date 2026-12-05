/* Hardware AES dispatch for the megaRF transceiver. */
#if defined(__AVR__) && !defined(ZB_AES_SOFT)
#include "zb_aes.h"
#include "hal_aes.h"

void zb_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    hal_aes128_encrypt(key, in, out);
}
#endif
