/* ZDO (profile 0x0000, endpoint 0): what an end device sends while joining, and the
 * server side a hub interviews: descriptors, address lookups, binding table, leave. */
#ifndef ZB_ZDO_H
#define ZB_ZDO_H
#include <stdint.h>
#include "zb_aps.h"

enum {
    ZB_ZDO_NWK_ADDR_REQ = 0x0000, ZB_ZDO_IEEE_ADDR_REQ = 0x0001, ZB_ZDO_NODE_DESC_REQ = 0x0002,
    ZB_ZDO_POWER_DESC_REQ = 0x0003, ZB_ZDO_SIMPLE_DESC_REQ = 0x0004, ZB_ZDO_ACTIVE_EP_REQ = 0x0005,
    ZB_ZDO_MATCH_DESC_REQ = 0x0006, ZB_ZDO_DEVICE_ANNCE = 0x0013, ZB_ZDO_BIND_REQ = 0x0021,
    ZB_ZDO_UNBIND_REQ = 0x0022, ZB_ZDO_MGMT_LQI_REQ = 0x0031, ZB_ZDO_MGMT_BIND_REQ = 0x0033,
    ZB_ZDO_MGMT_LEAVE_REQ = 0x0034, ZB_ZDO_MGMT_PERMIT_JOIN_REQ = 0x0036, ZB_ZDO_RSP = 0x8000,
};
enum { ZB_ZDO_SUCCESS = 0x00, ZB_ZDO_INV_REQUESTTYPE = 0x80, ZB_ZDO_DEVICE_NOT_FOUND = 0x81,
       ZB_ZDO_INVALID_EP = 0x82, ZB_ZDO_NOT_ACTIVE = 0x83, ZB_ZDO_NOT_SUPPORTED = 0x84,
       ZB_ZDO_NO_MATCH = 0x86, ZB_ZDO_NO_ENTRY = 0x88, ZB_ZDO_TABLE_FULL = 0x8C };

typedef struct {
    uint8_t  src_ep;
    uint16_t cluster;
    uint8_t  dst_mode;          /* 0x01 group, 0x03 IEEE + endpoint */
    uint8_t  dst_ieee[8];       /* group address in the first two bytes when dst_mode == 1 */
    uint8_t  dst_ep;
} zb_binding_t;

#define ZB_MAX_BINDINGS 8

zb_tx_status_t zb_zdo_device_annce(uint8_t capability);
zb_tx_status_t zb_zdo_node_desc_req(uint16_t nwk_addr);
void zb_zdo_input(const zb_apsde_ind_t *ind);
const zb_binding_t *zb_zdo_binding(uint8_t i);   /* NULL past the end */
void zb_zdo_reset(void);                          /* forget bindings (new join) */
uint8_t zb_zdo_export(zb_binding_t *out, uint8_t max);
void zb_zdo_import(const zb_binding_t *in, uint8_t n);

#endif
