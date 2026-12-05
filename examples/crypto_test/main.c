/* On-target crypto self-test: hardware AES engine vs. software AES, published vectors,
 * OpenSSL CCM* vectors, Zigbee frame secure/unsecure, and timings. Prints a report on
 * the console (CONSOLE_BAUD: 115200 at 16 MHz) and ends with PASSED/FAILED. LED on = passed. */
#include <avr/io.h>
#include <avr/interrupt.h>
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "clock.h"
#include "uart.h"
#include "radio.h"
#include "hal_aes.h"
#include "zb_aes.h"
#include "zb_crypto.h"
#include "zb_sec.h"
#include "ccm_vectors.h"

static int put(char c, FILE *f) { (void)f; if (c == '\n') uart_putc('\r'); uart_putc((uint8_t)c); return 0; }
static FILE out = FDEV_SETUP_STREAM(put, NULL, _FDEV_SETUP_WRITE);

static uint16_t fails, checks;
static void check(uint8_t ok, const char *what)
{
    checks++;
    if (!ok) { fails++; printf("FAIL %s\n", what); }
}

static uint32_t rng = 0x12345678;
static uint8_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return (uint8_t)rng; }

static uint8_t eq(const uint8_t *a, const uint8_t *b, uint8_t n) { return memcmp(a, b, n) == 0; }

int main(void)
{
    board_init();
    clock_init();
    uart_init(CONSOLE_BAUD);
    sei();
    stdout = &out;
    radio_init(RADIO_MODE_PROMISC);         /* AES engine lives in the transceiver: keep it out of SLEEP */
    radio_off();
    clock_delay_ms(50);
    printf("\nsparrow crypto test\n");

    /* FIPS-197 C.1 on the hardware engine */
    static const uint8_t fips_ct[16] = { 0x69,0xc4,0xe0,0xd8,0x6a,0x7b,0x04,0x30,0xd8,0xcd,0xb7,0x80,0x70,0xb4,0xc5,0x5a };
    uint8_t key[16], pt[16], a[16], b[16];
    for (uint8_t i = 0; i < 16; i++) { key[i] = i; pt[i] = (uint8_t)(i * 0x11); }
    hal_aes128_encrypt(key, pt, a);
    check(eq(a, fips_ct, 16), "HW AES FIPS-197");
    zb_aes128_soft(key, pt, b);
    check(eq(b, fips_ct, 16), "SW AES FIPS-197");

    /* hardware == software on random keys/blocks */
    uint16_t mism = 0;
    for (uint16_t n = 0; n < 2000; n++) {
        for (uint8_t i = 0; i < 16; i++) { key[i] = rnd(); pt[i] = rnd(); }
        hal_aes128_encrypt(key, pt, a);
        zb_aes128_soft(key, pt, b);
        if (!eq(a, b, 16)) mism++;
    }
    printf("HW vs SW AES, 2000 random blocks: %u mismatches\n", mism);
    check(mism == 0, "HW == SW AES");

    /* timings */
    uint32_t t0 = clock_us();
    for (uint8_t n = 0; n < 200; n++) hal_aes128_encrypt(key, pt, a);
    uint32_t t_hw = clock_us() - t0;
    t0 = clock_us();
    for (uint8_t n = 0; n < 200; n++) zb_aes128_soft(key, pt, b);
    uint32_t t_sw = clock_us() - t0;
    printf("AES block: HW %lu us, SW %lu us\n", (unsigned long)(t_hw / 200), (unsigned long)(t_sw / 200));

    /* hashes / derived keys (through zb_aes128_encrypt = hardware) */
    static const uint8_t ic[18] = { 0x83,0xFE,0xD3,0x40,0x7A,0x93,0x97,0x23,0xA5,0xC6,0x39,0xB2,0x69,0x16,0xD5,0x05,0xC3,0xB5 };
    static const uint8_t ic_key[16] = { 0x66,0xb6,0x90,0x09,0x81,0xe1,0xee,0x3c,0xa4,0x20,0x6b,0x6b,0x86,0x1c,0x02,0xbb };
    static const uint8_t ktk[16] = { 0x4b,0xab,0x0f,0x17,0x3e,0x14,0x34,0xa2,0xd5,0x72,0xe1,0xc1,0xef,0x47,0x87,0x82 };
    static const uint8_t klk[16] = { 0xc5,0xa4,0x70,0x35,0xc3,0x32,0xcc,0xbf,0x25,0x15,0x71,0xd8,0xba,0xde,0xd1,0x88 };
    zb_install_code_key(ic, 18, a);
    check(eq(a, ic_key, 16), "MMO install-code key");
    t0 = clock_us();
    zb_key_transport_key(zb_key_za09, a);
    uint32_t t_hmac = clock_us() - t0;
    check(eq(a, ktk, 16), "key-transport key");
    zb_key_load_key(zb_key_za09, a);
    check(eq(a, klk, 16), "key-load key");
    printf("HMAC-MMO (one derived key): %lu us\n", (unsigned long)t_hmac);

    /* OpenSSL CCM* vectors */
    static uint8_t buf[128];
    uint8_t mic[16];
    for (uint8_t v = 0; v < CCM_VECTOR_COUNT; v++) {
        const ccm_vec_t *t = &ccm_vectors[v];
        memcpy(buf, t->m, t->mlen);
        zb_ccm_encrypt(t->key, t->nonce, t->a, t->alen, buf, t->mlen, t->mic_len, mic);
        uint8_t ok = eq(buf, t->ct, t->mlen) && eq(mic, t->ct + t->mlen, t->mic_len);
        memcpy(buf, t->ct, t->mlen);
        ok &= zb_ccm_decrypt(t->key, t->nonce, t->a, t->alen, buf, t->mlen, t->mic_len, t->ct + t->mlen)
              && eq(buf, t->m, t->mlen);
        check(ok, "CCM* vector");
    }

    /* Zigbee NWK frame: secure then unsecure a 60-byte payload, timed */
    static uint8_t frame[127], plain[60];
    static const uint8_t src64[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    for (uint8_t i = 0; i < 60; i++) plain[i] = rnd();
    for (uint8_t i = 0; i < 16; i++) key[i] = rnd();
    uint8_t hdr[8] = { 0x08, 0x02, 0x00, 0x00, 0xfc, 0x18, 0x1e, 0x42 };
    zb_aux_t aux, aux2;
    zb_aux_init(&aux, ZB_KEYID_NWK, 1234, src64, true, 0);
    memcpy(frame, hdr, 8);
    memcpy(frame + 8 + zb_aux_len(&aux), plain, 60);
    t0 = clock_us();
    uint8_t flen = zb_sec_secure(frame, 8, 60, &aux, key, NULL);
    uint32_t t_enc = clock_us() - t0;
    t0 = clock_us();
    int16_t plen = zb_sec_unsecure(frame, 8, flen, key, NULL, &aux2);
    uint32_t t_dec = clock_us() - t0;
    check(plen == 60 && eq(frame + 8 + zb_aux_len(&aux2), plain, 60), "NWK secure/unsecure round trip");
    printf("NWK frame (60 B payload): secure %lu us, unsecure %lu us\n", (unsigned long)t_enc, (unsigned long)t_dec);

    printf("%s: %u checks, %u failures\n", fails ? "FAILED" : "PASSED", checks, fails);
    if (!fails) led_on();
    uart_flush();
    for (;;) { }
}
