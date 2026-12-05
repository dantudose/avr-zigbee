/* The megaRF transceiver's AES engine: ECB encryption of one block (~24 us).
 * The transceiver must be out of SLEEP (TRX_OFF or any active state).
 * Not reentrant: call from one context only (main loop, not ISRs). */
#ifndef MEGARF_HAL_AES_H
#define MEGARF_HAL_AES_H
#include <stdint.h>

void hal_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);

#endif
