/* Zigbee 3.0 sleepy end device. Its behaviour copies a commercial sensor (an eWeLink TH01)
 * captured joining a SmartThings hub, which "the TH01" refers to below (docs/ROADMAP.md).
 *  join:   associate -> network key -> Device_annce + EdTimeoutReq + Node_Desc_req ->
 *          Request-Key -> unique TC link key -> Verify-Key -> Confirm-Key
 *  keep:   network state in NV; after a reset resume (one poll) or rejoin (secured
 *          NWK rejoin); rejoin when the parent stops answering or asks us to
 *  sleep:  fast polling only around activity, otherwise a long poll interval */
#ifndef ZB_STACK_H
#define ZB_STACK_H
#include <stdint.h>
#include <stdbool.h>
#include "zb_mac.h"

typedef enum {
    ZB_ST_IDLE = 0,
    ZB_ST_WAIT_NWK_KEY,
    ZB_ST_WAIT_TCLK,
    ZB_ST_WAIT_CONFIRM,
    ZB_ST_JOINED,
    ZB_ST_FAILED,
    ZB_ST_LEFT,
    ZB_ST_RESUMING,       /* restored from NV: checking the parent still knows us */
    ZB_ST_REJOINING,      /* secured rejoin in progress / retrying */
} zb_state_t;

#define ZB_CAPABILITY          ZB_CAP_ALLOC_ADDR   /* RFD, battery, sleepy */
#define ZB_ED_TIMEOUT_IDX      8                   /* 256 minutes, as the TH01 */
#define ZB_POLL_FAST_MS        250
#define ZB_POLL_LONG_MS        60000UL             /* keep-alive poll when idle */
#define ZB_NWK_KEY_WAIT_MS     2000UL              /* SmartThings offers the key on 3 polls (~0.75 s) */
#define ZB_FAST_AFTER_JOIN_MS  30000UL             /* the hub's interview: 250 ms polls */
#define ZB_INTERVIEW_MS        300000UL            /* then 1 s polls this long after a (re)join: */
#define ZB_POLL_INTERVIEW_MS   1000UL              /*   SmartThings queues requests ~7.7 s at most */
#define ZB_FAST_AFTER_RX_MS    2000UL              /* the hub's next request comes within ~0.6 s */
#define ZB_FAST_AFTER_REPORT_MS 1000UL             /* the report's Default Response */
#define ZB_FAST_AFTER_REJOIN_MS 10000UL            /* the hub re-interviews after a rejoin */
#define ZB_CHANNELS_ALL        0x07FFF800UL        /* 11..26 */
#define ZB_PARENT_LOST_MS      30000UL             /* no poll ACKed for this long (and 4 polls failed): rejoin */

void zb_stack_init(const uint8_t ieee_le[8], uint32_t out_fc);
/* Associate with the network of beacon b and start the security handshake. */
zb_state_t zb_stack_join(const zb_beacon_t *b);
/* Restore the network from NV; true if there was one (state becomes RESUMING). */
bool zb_stack_resume(void);
/* Rejoin now (secured), keeping keys and address. */
void zb_stack_rejoin(void);
/* Rejoin now, starting with an unsecured trust-center rejoin (fetches the current key). */
void zb_stack_tc_rejoin(void);
/* Forget the network (NV erased); state IDLE. */
void zb_stack_factory_reset(void);
/* Leave for good: announce it to the parent (NWK Leave) if we're on the network, then forget
 * the network as zb_stack_factory_reset(). A hub then drops the device. */
void zb_stack_leave(void);
/* Call continuously while awake: polls the parent, processes frames, drives the state. */
void zb_stack_task(void);
/* 0 = run zb_stack_task() now; otherwise ms until it needs to run again: until then the
 * radio and MCU may sleep (also between fast polls). */
uint32_t zb_stack_sleep_ms(void);
zb_state_t zb_stack_state(void);
const char *zb_stack_state_name(zb_state_t s);

/* hooks used by the other layers */
void zb_stack_nv_dirty(void);                   /* network state changed: save it soon */
void zb_stack_activity(uint32_t fast_ms);       /* poll fast for at least fast_ms */

#endif
