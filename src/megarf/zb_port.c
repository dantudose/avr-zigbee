/* zb_platform.h for the megaRF chips: radio.c, clock.c and the EEPROM. */
#include "zb_platform.h"
#include "radio.h"
#include "board.h"
#include "clock.h"
#include <stddef.h>

static radio_mode_t mode = RADIO_MODE_PROMISC;

zb_tx_status_t zb_plat_tx(const uint8_t *psdu, uint8_t len)
{
    /* the LED is off except for a short flash per data frame (not for polls / MAC commands) */
    bool flash = len && (psdu[0] & 0x07) == 0x01 && !led_is_on();
    if (flash) led_on();
    radio_tx_status_t r = radio_tx(psdu, len, true);
    if (flash) { clock_delay_ms(5); led_off(); }   /* 5 ms at 4 mA: visible, and cheap */
    switch (r) {
    case RADIO_TX_OK:           return ZB_TX_OK;
    case RADIO_TX_OK_PENDING:   return ZB_TX_OK_PENDING;
    case RADIO_TX_NO_ACK:       return ZB_TX_NO_ACK;
    case RADIO_TX_CHANNEL_BUSY: return ZB_TX_BUSY;
    default:                    return ZB_TX_ERROR;
    }
}

bool zb_plat_rx(zb_rx_frame_t *f)
{
    radio_frame_t *r;
    while ((r = radio_rx_peek()) != NULL && (!r->crc_ok || r->len < 5)) radio_rx_pop();
    if (!r) return false;
    f->psdu = r->psdu;
    f->len = (uint8_t)(r->len - 2);
    f->rssi = r->rssi;
    f->lqi = r->lqi;
    return true;
}

void zb_plat_rx_done(void) { radio_rx_pop(); }

void zb_plat_set_channel(uint8_t ch) { radio_set_channel(ch); }

void zb_plat_set_promisc(bool promisc)
{
    radio_mode_t m = promisc ? RADIO_MODE_PROMISC : RADIO_MODE_AACK;
    if (m == mode) return;
    radio_off();                /* RX_ON <-> RX_AACK_ON goes through TRX_OFF */
    radio_set_mode(m);
    mode = m;
    radio_rx_on();
}

void zb_plat_set_addr(uint16_t pan, uint16_t short_addr, const uint8_t ieee_le[8])
{
    radio_set_addr(pan, short_addr, ieee_le);
}

uint32_t zb_plat_ms(void) { return clock_ms(); }
uint8_t zb_plat_rand(void) { return radio_random_byte(); }

#include <avr/eeprom.h>
#define EE_FC_ADDR ((uint32_t *)0x30)

void zb_plat_persist_fc(uint32_t limit) { eeprom_update_dword(EE_FC_ADDR, limit); }

uint32_t port_load_fc(void)
{
    uint32_t v = eeprom_read_dword(EE_FC_ADDR);
    return v == 0xFFFFFFFFUL ? 0 : v;
}

/* Network state record (zb_stack.c), after the EUI (0x20) and frame counter (0x30). */
#define EE_NV_BASE 0x40

void zb_plat_nv_read(uint16_t off, void *buf, uint16_t len)
{
    eeprom_read_block(buf, (const void *)(EE_NV_BASE + off), len);
}

void zb_plat_nv_write(uint16_t off, const void *buf, uint16_t len)
{
    eeprom_update_block(buf, (void *)(EE_NV_BASE + off), len);
}
