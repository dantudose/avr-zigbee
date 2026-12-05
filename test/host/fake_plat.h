#ifndef FAKE_PLAT_H
#define FAKE_PLAT_H
#include "zb_platform.h"
#define FAKE_N 32
typedef struct { uint8_t b[127]; uint8_t len; } fake_frame_t;
extern fake_frame_t fake_tx[FAKE_N];
extern uint8_t fake_tx_n;
extern uint32_t fake_persisted;
extern zb_tx_status_t fake_tx_status;
extern uint8_t fake_nv[1024];
extern uint16_t fake_nv_writes;
void fake_rx_push(const uint8_t *psdu, uint8_t len);
void fake_advance(uint32_t ms);
void fake_on_tx_push(uint8_t after, const uint8_t *psdu, uint8_t len);
#endif
