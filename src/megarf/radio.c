#include "radio.h"
#include "clock.h"
#include <avr/io.h>
#include <avr/interrupt.h>
#include <util/atomic.h>
#include <util/delay.h>
#include <string.h>

/* TRX_STATE commands / TRX_STATUS values (datasheet ch. 9) */
#define TC_NOP           0x00
#define TC_TX_START      0x02
#define TC_FORCE_TRX_OFF 0x03
#define TC_FORCE_PLL_ON  0x04
#define TC_RX_ON         0x06
#define TC_TRX_OFF       0x08
#define TC_PLL_ON        0x09
#define TC_RX_AACK_ON    0x16
#define TC_TX_ARET_ON    0x19

#define TS_BUSY_RX        0x01
#define TS_BUSY_TX        0x02
#define TS_RX_ON          0x06
#define TS_TRX_OFF        0x08
#define TS_PLL_ON         0x09
#define TS_SLEEP          0x0F
#define TS_BUSY_RX_AACK   0x11
#define TS_BUSY_TX_ARET   0x12
#define TS_RX_AACK_ON     0x16
#define TS_TX_ARET_ON     0x19
#define TS_IN_TRANSITION  0x1F

#define RSSI_BASE_DBM     (-90)
#define RXQ_LEN           6          /* power of two not required */

static radio_frame_t rxq[RXQ_LEN];
static volatile uint8_t rxq_head, rxq_tail, rxq_count;
static volatile uint16_t rx_dropped;
static volatile uint32_t rx_start_us;
static volatile uint8_t tx_done, ed_done, awake;
static radio_mode_t cur_mode;

static inline uint8_t trx_status(void) { return TRX_STATUS & 0x1F; }

static bool wait_status(uint8_t want, uint16_t timeout_us)
{
    while (trx_status() != want) {
        if (timeout_us-- == 0) return false;
        _delay_us(1);
    }
    return true;
}

static void set_state(uint8_t cmd, uint8_t want)
{
    TRX_STATE = cmd;
    /* a frame in reception (up to 4.3 ms) completes before the transition */
    if (!wait_status(want, 6000)) {
        /* Stuck (e.g. mid-frame): force through PLL_ON / TRX_OFF. */
        TRX_STATE = (want == TS_TRX_OFF) ? TC_FORCE_TRX_OFF : TC_FORCE_PLL_ON;
        wait_status(want == TS_TRX_OFF ? TS_TRX_OFF : TS_PLL_ON, 1000);
        if (want != TS_TRX_OFF && want != TS_PLL_ON) {
            TRX_STATE = cmd;
            wait_status(want, 1000);
        }
    }
}

/* ---- interrupts ------------------------------------------------------- */

ISR(TRX24_RX_START_vect) { rx_start_us = clock_us(); }

ISR(TRX24_RX_END_vect)
{
    uint8_t len = TST_RX_LENGTH;
    uint8_t crc_ok = (PHY_RSSI & _BV(RX_CRC_VALID)) ? 1 : 0;
    uint8_t ed = PHY_ED_LEVEL;

    if (len < 2 || len > RADIO_MAX_PSDU) return;
    if (rxq_count >= RXQ_LEN) { rx_dropped++; return; }

    radio_frame_t *f = &rxq[rxq_head];
    const volatile uint8_t *fb = &TRXFBST;     /* PSDU starts at TRXFBST on RX */
    for (uint8_t i = 0; i < len; i++) f->psdu[i] = fb[i];
    f->lqi = fb[len];                          /* LQI follows the PSDU */
    f->len = len;
    f->crc_ok = crc_ok;
    f->rssi = (ed == 0xFF) ? -127 : (int8_t)(RSSI_BASE_DBM + ed);
    f->channel = PHY_CC_CCA & 0x1F;
    f->ts_us = rx_start_us;

    rxq_head = (uint8_t)((rxq_head + 1) % RXQ_LEN);
    rxq_count++;
}

ISR(TRX24_TX_END_vect)      { tx_done = 1; }
ISR(TRX24_CCA_ED_DONE_vect) { ed_done = 1; }
ISR(TRX24_AWAKE_vect)       { awake = 1; }

/* ---- API ---------------------------------------------------------------- */

void radio_init(radio_mode_t mode)
{
    TRXPR |= _BV(TRXRST);                       /* reset transceiver registers */
    _delay_us(10);
    IRQ_MASK = 0;
    IRQ_STATUS = 0xFF;
    TRX_STATE = TC_FORCE_TRX_OFF;
    wait_status(TS_TRX_OFF, 2000);

    TRX_CTRL_1 = _BV(TX_AUTO_CRC_ON);
    TRX_CTRL_2 = 0;                             /* 250 kb/s O-QPSK */
    PHY_TX_PWR = (PHY_TX_PWR & 0xF0) | 0;       /* +3.5 dBm */
    PHY_CC_CCA = (PHY_CC_CCA & 0xE0) | 11;      /* CCA mode kept, channel 11 */

#if defined(TRX_RPC) && !defined(MEGARF_NO_RPC)
    /* RFR2 only: reduced power consumption in RX (smart receiving), PLL, preamble detection and
     * extended operating modes, plus dropping frames for other PANs early in RX_AACK. The RFA1
     * has no such register. -DMEGARF_NO_RPC leaves it at its reset value. */
    TRX_RPC = 0xFF;
#endif

    /* TX_ARET: 5 frame retries (a far parent's ACKs often arrive weak), 4 CSMA retries, BE 3..5 */
    XAH_CTRL_0 = (5 << MAX_FRAME_RETRIES0) | (4 << MAX_CSMA_RETRIES0);
    CSMA_BE = (5 << MAX_BE0) | (3 << MIN_BE0);

    rxq_head = rxq_tail = rxq_count = 0;
    IRQ_STATUS = 0xFF;
    IRQ_MASK = _BV(RX_START_EN) | _BV(RX_END_EN) | _BV(TX_END_EN) |
               _BV(CCA_ED_DONE_EN) | _BV(AWAKE_EN);
    radio_set_mode(mode);
}

void radio_set_mode(radio_mode_t mode)
{
    cur_mode = mode;
    if (mode == RADIO_MODE_PROMISC) {
        XAH_CTRL_1 = 0;
    } else {
        /* frame versions 0 and 1 accepted, ACK frames not passed up */
        CSMA_SEED_1 = (CSMA_SEED_1 & 0x07) | (1 << AACK_FVN_MODE0);
        XAH_CTRL_1 = 0;
    }
}

bool radio_set_channel(uint8_t ch)
{
    if (ch < 11 || ch > 26) return false;
    PHY_CC_CCA = (PHY_CC_CCA & 0xE0) | ch;
    _delay_us(200);                             /* PLL settles (< 120 us in datasheet) */
    return true;
}

uint8_t radio_get_channel(void) { return PHY_CC_CCA & 0x1F; }

void radio_set_tx_power(uint8_t tx_pwr) { PHY_TX_PWR = (PHY_TX_PWR & 0xF0) | (tx_pwr & 0x0F); }

void radio_set_addr(uint16_t pan_id, uint16_t short_addr, const uint8_t ieee_le[8])
{
    PAN_ID_0 = (uint8_t)pan_id;      PAN_ID_1 = (uint8_t)(pan_id >> 8);
    SHORT_ADDR_0 = (uint8_t)short_addr; SHORT_ADDR_1 = (uint8_t)(short_addr >> 8);
    if (ieee_le) {
        IEEE_ADDR_0 = ieee_le[0]; IEEE_ADDR_1 = ieee_le[1];
        IEEE_ADDR_2 = ieee_le[2]; IEEE_ADDR_3 = ieee_le[3];
        IEEE_ADDR_4 = ieee_le[4]; IEEE_ADDR_5 = ieee_le[5];
        IEEE_ADDR_6 = ieee_le[6]; IEEE_ADDR_7 = ieee_le[7];
    }
}

void radio_rx_on(void)
{
    uint8_t st = trx_status();
    if (st == TS_TX_ARET_ON || st == TS_BUSY_TX_ARET) set_state(TC_PLL_ON, TS_PLL_ON);
    if (cur_mode == RADIO_MODE_AACK) set_state(TC_RX_AACK_ON, TS_RX_AACK_ON);
    else                            set_state(TC_RX_ON, TS_RX_ON);
}

void radio_off(void) { set_state(TC_TRX_OFF, TS_TRX_OFF); }

void radio_sleep(void)
{
    set_state(TC_TRX_OFF, TS_TRX_OFF);
    TRXPR |= _BV(SLPTR);
}

void radio_wake(void)
{
    if (!(TRXPR & _BV(SLPTR))) return;
    awake = 0;
    TRXPR &= (uint8_t)~_BV(SLPTR);
    for (uint16_t i = 0; i < 1000 && !awake; i++) _delay_us(1);   /* ~240 us typical */
    wait_status(TS_TRX_OFF, 1000);
}

radio_tx_status_t radio_tx(const uint8_t *psdu, uint8_t len, bool want_aret)
{
    if (len > RADIO_MAX_PSDU - 2) return RADIO_TX_INVALID;

    /* RX_ON/RX_AACK_ON -> PLL_ON; a frame being received completes first. */
    set_state(TC_PLL_ON, TS_PLL_ON);
    if (want_aret) set_state(TC_TX_ARET_ON, TS_TX_ARET_ON);

    volatile uint8_t *fb = &TRXFBST;            /* TX: PHR then PSDU */
    fb[0] = (uint8_t)(len + 2);
    for (uint8_t i = 0; i < len; i++) fb[1 + i] = psdu[i];

    tx_done = 0;
    TRX_STATE = TC_TX_START;

    uint32_t t0 = clock_ms();
    radio_tx_status_t rc;
    while (!tx_done) {
        if ((uint32_t)(clock_ms() - t0) > 200) { rc = RADIO_TX_TIMEOUT; goto out; }
    }
    rc = want_aret ? (radio_tx_status_t)(TRX_STATE >> TRAC_STATUS0) : RADIO_TX_OK;
out:
    if (want_aret || rc == RADIO_TX_TIMEOUT) set_state(TC_PLL_ON, TS_PLL_ON);
    radio_rx_on();
    return rc;
}

radio_frame_t *radio_rx_peek(void)
{
    return rxq_count ? &rxq[rxq_tail] : NULL;
}

void radio_rx_pop(void)
{
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) {
        if (rxq_count) {
            rxq_tail = (uint8_t)((rxq_tail + 1) % RXQ_LEN);
            rxq_count--;
        }
    }
}

uint16_t radio_rx_dropped(void)
{
    uint16_t d;
    ATOMIC_BLOCK(ATOMIC_RESTORESTATE) { d = rx_dropped; }
    return d;
}

int8_t radio_ed_dbm(void)
{
    ed_done = 0;
    PHY_ED_LEVEL = 0;                           /* any write starts a measurement (8 symbols) */
    for (uint16_t i = 0; i < 1000 && !ed_done; i++) _delay_us(1);
    uint8_t ed = PHY_ED_LEVEL;
    return (ed == 0xFF) ? -127 : (int8_t)(RSSI_BASE_DBM + ed);
}

uint8_t radio_random_byte(void)
{
#if defined(TRX_RPC)
    /* RFR2: with the reduced-power modes on (TRX_RPC = 0xFF) RND_VALUE reads 0 (seen on an
     * ATmega644RFR2): switch them back to the reset value while reading */
    uint8_t rpc = TRX_RPC;
    TRX_RPC = 0xC1;
    _delay_us(10);
#endif
    uint8_t r = 0;
    for (uint8_t i = 0; i < 4; i++) {
        _delay_us(2);                           /* RND_VALUE updates every 1 us */
        r = (uint8_t)((r << 2) | ((PHY_RSSI >> RND_VALUE0) & 0x03));
    }
#if defined(TRX_RPC)
    TRX_RPC = rpc;
#endif
    return r;
}
