/* Host tests for src/zigbee crypto: published vectors, OpenSSL-generated CCM* vectors,
 * and (optional) every secured frame of a real capture (tools/export_vectors.py).
 *   make -C test/host test                       (uses captures/vectors_real.txt if present)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zb_aes.h"
#include "zb_crypto.h"
#include "zb_sec.h"
#include "ccm_vectors.h"

static int fails, checks;

static void hex2bin(const char *h, uint8_t *out, size_t *n)
{
    size_t i = 0;
    while (h[0] && h[1]) {
        unsigned v;
        sscanf(h, "%2x", &v);
        out[i++] = (uint8_t)v;
        h += 2;
    }
    *n = i;
}

static void check(int ok, const char *what)
{
    checks++;
    if (!ok) { fails++; printf("FAIL %s\n", what); }
}

static int eqhex(const uint8_t *b, size_t n, const char *hex)
{
    uint8_t e[256];
    size_t en;
    hex2bin(hex, e, &en);
    return en == n && memcmp(b, e, n) == 0;
}

static void test_aes(void)
{
    uint8_t key[16], pt[16], ct[16];
    for (int i = 0; i < 16; i++) { key[i] = (uint8_t)i; pt[i] = (uint8_t)(i * 0x11); }
    zb_aes128_encrypt(key, pt, ct);                  /* FIPS-197 appendix C.1 */
    check(eqhex(ct, 16, "69c4e0d86a7b0430d8cdb78070b4c55a"), "AES FIPS-197 C.1");
    zb_aes128_encrypt(key, pt, pt);                  /* in == out must work */
    check(memcmp(ct, pt, 16) == 0, "AES in-place");
}

static void test_hashes(void)
{
    uint8_t out[16], ic[18];
    size_t n;
    hex2bin("83FED3407A939723A5C639B26916D505C3B5", ic, &n);   /* Silicon Labs AN1089 */
    zb_install_code_key(ic, (uint8_t)n, out);
    check(eqhex(out, 16, "66b6900981e1ee3ca4206b6b861c02bb"), "MMO install-code key");

    zb_key_transport_key(zb_key_za09, out);                     /* as shown by Wireshark */
    check(eqhex(out, 16, "4bab0f173e1434a2d572e1c1ef478782"), "key-transport key(ZA09)");
    zb_key_load_key(zb_key_za09, out);
    check(eqhex(out, 16, "c5a47035c332ccbf251571d8baded188"), "key-load key(ZA09)");

    /* streaming == one shot, across block boundaries */
    uint8_t msg[70], a[16], b[16];
    for (int i = 0; i < 70; i++) msg[i] = (uint8_t)(i * 7 + 3);
    zb_mmo_hash(msg, 70, a);
    zb_mmo_t c;
    zb_mmo_init(&c);
    zb_mmo_update(&c, msg, 13);
    zb_mmo_update(&c, msg + 13, 40);
    zb_mmo_update(&c, msg + 53, 17);
    zb_mmo_final(&c, b);
    check(memcmp(a, b, 16) == 0, "MMO streaming");
}

static void test_ccm(void)
{
    for (unsigned v = 0; v < CCM_VECTOR_COUNT; v++) {
        const ccm_vec_t *t = &ccm_vectors[v];
        uint8_t buf[256], mic[16];
        char name[64];
        memcpy(buf, t->m, t->mlen);
        zb_ccm_encrypt(t->key, t->nonce, t->a, t->alen, buf, t->mlen, t->mic_len, mic);
        snprintf(name, sizeof name, "CCM vec %u encrypt (M=%u a=%u m=%u)", v, t->mic_len, t->alen, t->mlen);
        check(memcmp(buf, t->ct, t->mlen) == 0 && memcmp(mic, t->ct + t->mlen, t->mic_len) == 0, name);

        memcpy(buf, t->ct, t->mlen);
        snprintf(name, sizeof name, "CCM vec %u decrypt", v);
        check(zb_ccm_decrypt(t->key, t->nonce, t->a, t->alen, buf, t->mlen, t->mic_len, t->ct + t->mlen)
              && memcmp(buf, t->m, t->mlen) == 0, name);

        uint8_t badmic[16];
        memcpy(badmic, t->ct + t->mlen, t->mic_len);
        badmic[0] ^= 0x01;
        memcpy(buf, t->ct, t->mlen);
        snprintf(name, sizeof name, "CCM vec %u tamper rejected + restored", v);
        check(!zb_ccm_decrypt(t->key, t->nonce, t->a, t->alen, buf, t->mlen, t->mic_len, badmic)
              && memcmp(buf, t->ct, t->mlen) == 0, name);
    }
}

static void test_real(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { printf("skip real-capture vectors (%s not found)\n", path); return; }
    char line[1200];
    int n = 0, nf = 0;
    while (fgets(line, sizeof line, f)) {
        char kind[16], k[64], fr[600], fb[40], pt[600];
        uint8_t key[16], frame[256], orig[256], src[8], plain[256], exp[16];
        size_t kl, fl, sl, pl, el;
        unsigned hl;
        if (sscanf(line, "verify %63s %39s", k, fb) == 2) {
            hex2bin(k, key, &kl);
            hex2bin(fb, exp, &el);
            zb_verify_key_hash(key, plain);
            check(memcmp(plain, exp, 16) == 0, "real VerifyKey hash");
            n++;
            continue;
        }
        if (sscanf(line, "%15s %63s %u %599s %39s %599s", kind, k, &hl, fr, fb, pt) != 6) continue;
        hex2bin(k, key, &kl);
        hex2bin(fr, frame, &fl);
        memcpy(orig, frame, fl);
        hex2bin(pt, plain, &pl);
        int have_fb = strcmp(fb, "-") != 0;
        if (have_fb) hex2bin(fb, src, &sl);

        zb_aux_t aux;
        int16_t r = zb_sec_unsecure(frame, (uint8_t)hl, (uint8_t)fl, key, have_fb ? src : NULL, &aux);
        uint8_t off = (uint8_t)(hl + zb_aux_len(&aux));
        int ok = r == (int16_t)pl && memcmp(frame + off, plain, pl) == 0;

        /* re-secure the plaintext: must reproduce the exact on-air bytes */
        uint8_t again[256];
        memcpy(again, orig, hl);
        memcpy(again + off, plain, pl);
        uint8_t tl = zb_sec_secure(again, (uint8_t)hl, (uint8_t)pl, &aux, key, have_fb ? src : NULL);
        int ok2 = tl == fl && memcmp(again, orig, fl) == 0;

        /* wrong key must fail and leave the frame untouched */
        uint8_t wrong[16];
        memcpy(wrong, key, 16);
        wrong[15] ^= 0x80;
        memcpy(frame, orig, fl);
        int ok3 = zb_sec_unsecure(frame, (uint8_t)hl, (uint8_t)fl, wrong, have_fb ? src : NULL, &aux) < 0
                  && memcmp(frame, orig, fl) == 0;

        if (!(ok && ok2 && ok3)) {
            nf++;
            if (nf <= 5) printf("FAIL real frame hdr=%u len=%zu dec=%d resecure=%d wrongkey=%d\n", hl, fl, ok, ok2, ok3);
        }
        checks++;
        if (!(ok && ok2 && ok3)) fails++;
        n++;
    }
    fclose(f);
    printf("real-capture vectors: %d checked, %d failed\n", n, nf);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    test_aes();
    test_hashes();
    test_ccm();
    test_real(argc > 1 ? argv[1] : "../../captures/vectors_real.txt");
    printf("%s: %d checks, %d failures\n", fails ? "FAILED" : "PASSED", checks, fails);
    return fails ? 1 : 0;
}
