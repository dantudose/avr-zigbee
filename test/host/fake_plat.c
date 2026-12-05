/* zb_platform.h for host tests: records transmitted frames, replays queued RX frames. */
#include "fake_plat.h"
#include <string.h>

fake_frame_t fake_tx[FAKE_N];
uint8_t fake_tx_n;
static fake_frame_t rxq[FAKE_N];
static uint8_t rx_head, rx_tail;
static uint32_t now;
uint32_t fake_persisted;
zb_tx_status_t fake_tx_status = ZB_TX_OK;

static fake_frame_t pending_push;
static uint8_t push_after;

/* queue psdu for RX once 'after' frames have been transmitted (to answer a request) */
void fake_on_tx_push(uint8_t after, const uint8_t *psdu, uint8_t len)
{
    memcpy(pending_push.b, psdu, len);
    pending_push.len = len;
    push_after = after;
}

zb_tx_status_t zb_plat_tx(const uint8_t *psdu, uint8_t len)
{
    if (push_after && fake_tx_n + 1 == push_after) {
        fake_rx_push(pending_push.b, pending_push.len);
        push_after = 0;
    }
    if (fake_tx_n < FAKE_N) {
        memcpy(fake_tx[fake_tx_n].b, psdu, len);
        fake_tx[fake_tx_n].len = len;
        fake_tx_n++;
    }
    return fake_tx_status;
}

void fake_rx_push(const uint8_t *psdu, uint8_t len)
{
    memcpy(rxq[rx_head].b, psdu, len);
    rxq[rx_head].len = len;
    rx_head = (uint8_t)((rx_head + 1) % FAKE_N);
}

bool zb_plat_rx(zb_rx_frame_t *f)
{
    if (rx_head == rx_tail) return false;
    f->psdu = rxq[rx_tail].b;
    f->len = rxq[rx_tail].len;
    f->rssi = -50;
    f->lqi = 255;
    return true;
}

void zb_plat_rx_done(void) { if (rx_head != rx_tail) rx_tail = (uint8_t)((rx_tail + 1) % FAKE_N); }
void zb_plat_set_channel(uint8_t ch) { (void)ch; }
void zb_plat_set_promisc(bool p) { (void)p; }
void zb_plat_set_addr(uint16_t pan, uint16_t s, const uint8_t ieee[8]) { (void)pan; (void)s; (void)ieee; }
uint32_t zb_plat_ms(void) { return now++; }
void fake_advance(uint32_t ms) { now += ms; }
uint8_t zb_plat_rand(void) { return 0x42; }
void zb_plat_persist_fc(uint32_t limit) { fake_persisted = limit; }

uint8_t fake_nv[1024];
uint16_t fake_nv_writes;
void zb_plat_nv_read(uint16_t off, void *buf, uint16_t len) { memcpy(buf, fake_nv + off, len); }
void zb_plat_nv_write(uint16_t off, const void *buf, uint16_t len)
{
    memcpy(fake_nv + off, buf, len);
    fake_nv_writes++;
}
