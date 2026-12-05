#include "hal_aes.h"
#include <avr/io.h>

void hal_aes128_encrypt(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    /* AES_KEY / AES_STATE are 16-byte windows with an auto-incrementing pointer;
     * always moving exactly 16 bytes keeps the pointer aligned. */
    for (uint8_t i = 0; i < 16; i++) AES_KEY = key[i];
    for (uint8_t i = 0; i < 16; i++) AES_STATE = in[i];
    AES_CTRL = _BV(AES_REQUEST);                 /* ECB, encrypt (AES_DIR=0), no IRQ */
    while (!(AES_STATUS & _BV(AES_DONE))) { }
    for (uint8_t i = 0; i < 16; i++) out[i] = AES_STATE;
}
