/* ZCL engine for one Home Automation endpoint: attribute table, global commands
 * (read / write / configure reporting / read reporting config / discover), default
 * responses, and the OTA client handshake ("no new image"). */
#ifndef ZB_ZCL_H
#define ZB_ZCL_H
#include <stdint.h>
#include <stdbool.h>
#include "zb_aps.h"

#define ZB_PROFILE_HA 0x0104

enum {   /* data types */
    ZCL_BOOL = 0x10, ZCL_BITMAP8 = 0x18, ZCL_BITMAP16 = 0x19, ZCL_BITMAP32 = 0x1B, ZCL_U8 = 0x20, ZCL_U16 = 0x21,
    ZCL_U32 = 0x23, ZCL_I8 = 0x28, ZCL_I16 = 0x29, ZCL_I32 = 0x2B, ZCL_ENUM8 = 0x30,
    ZCL_ENUM16 = 0x31, ZCL_STR = 0x42,
};
enum {   /* status codes */
    ZCL_SUCCESS = 0x00, ZCL_FAILURE = 0x01, ZCL_MALFORMED = 0x80, ZCL_UNSUP_CLUSTER_CMD = 0x81,
    ZCL_UNSUP_GENERAL_CMD = 0x82, ZCL_UNSUP_MANUF_CLUSTER_CMD = 0x83,
    ZCL_UNSUP_MANUF_GENERAL_CMD = 0x84, ZCL_INVALID_FIELD = 0x85, ZCL_UNSUP_ATTRIBUTE = 0x86,
    ZCL_INVALID_VALUE = 0x87, ZCL_READ_ONLY = 0x88, ZCL_INVALID_DATA_TYPE = 0x8D,
    ZCL_NOT_FOUND = 0x8B, ZCL_UNREPORTABLE = 0x8C, ZCL_NO_IMAGE = 0x98,
};
enum {   /* global commands */
    ZCL_READ = 0x00, ZCL_READ_RSP = 0x01, ZCL_WRITE = 0x02, ZCL_WRITE_UNDIV = 0x03,
    ZCL_WRITE_RSP = 0x04, ZCL_WRITE_NORSP = 0x05, ZCL_CFG_REPORT = 0x06,
    ZCL_CFG_REPORT_RSP = 0x07, ZCL_READ_REPORT_CFG = 0x08, ZCL_READ_REPORT_CFG_RSP = 0x09,
    ZCL_REPORT = 0x0A, ZCL_DEFAULT_RSP = 0x0B, ZCL_DISCOVER_ATTRS = 0x0C,
    ZCL_DISCOVER_ATTRS_RSP = 0x0D,
};
enum {
    ZCL_CLUSTER_BASIC = 0x0000, ZCL_CLUSTER_POWER = 0x0001, ZCL_CLUSTER_IDENTIFY = 0x0003,
    ZCL_CLUSTER_OTA = 0x0019, ZCL_CLUSTER_POLL_CONTROL = 0x0020,
    ZCL_CLUSTER_TEMPERATURE = 0x0402, ZCL_CLUSTER_HUMIDITY = 0x0405,
};

#define ZCL_A_WRITABLE   0x01
#define ZCL_A_REPORTABLE 0x02

typedef struct {
    uint16_t cluster, id;
    uint8_t  type, flags;
    void    *value;          /* ZCL_STR: NUL-terminated char string */
} zb_zcl_attr_t;

typedef struct {
    uint16_t cluster, attr;
    uint16_t min_s, max_s;
    uint32_t change;
} zb_zcl_report_cfg_t;

typedef struct {
    uint8_t  ep;
    uint16_t profile, device_id;
    uint8_t  device_version;
    const uint16_t *in;  uint8_t n_in;
    const uint16_t *out; uint8_t n_out;
    const zb_zcl_attr_t *attrs; uint8_t n_attrs;
    const zb_zcl_report_cfg_t *report_defaults; uint8_t n_report_defaults;
    uint16_t manufacturer_code;              /* node descriptor + OTA query */
    uint16_t ota_image_type;
    uint32_t ota_file_version;
    void (*on_identify)(uint16_t seconds);   /* optional */
} zb_device_t;

#define ZB_ZCL_MAX_REPORT_CFG 8

void zb_zcl_init(const zb_device_t *dev);
const zb_device_t *zb_zcl_device(void);
void zb_zcl_input(const zb_apsde_ind_t *ind);
const zb_zcl_report_cfg_t *zb_zcl_report_cfg(uint8_t i);   /* NULL past the end */
const zb_zcl_attr_t *zb_zcl_find_attr(uint16_t cluster, uint16_t id);
uint8_t zb_zcl_type_len(uint8_t type, const uint8_t *data);  /* 0 = unknown/unsupported */
/* Send a ZCL frame from our endpoint (profile HA). */
zb_tx_status_t zb_zcl_send(uint16_t dst, uint8_t dst_ep, uint16_t cluster, uint8_t fc,
                           uint8_t tsn, uint8_t cmd, const uint8_t *payload, uint8_t len,
                           bool ack_req);
uint8_t zb_zcl_next_tsn(void);

/* Attribute reporting (ZCL 2.5.11): for every report configuration, send the attribute to
 * the bound destinations when it changed by at least 'change' and min_s has passed, or
 * when max_s has passed. The first report of each goes out min_s after start/configure. */
void zb_zcl_reporting_start(void);
/* Report this attribute at the next zb_zcl_report_task() call, ignoring its minimum interval
 * (for alarms such as a battery about to die). False if it has no reporting configuration. */
bool zb_zcl_report_now(uint16_t cluster, uint16_t attr);
uint8_t zb_zcl_export_reporting(zb_zcl_report_cfg_t *out, uint8_t max);
void zb_zcl_import_reporting(const zb_zcl_report_cfg_t *in, uint8_t n);
/* Call regularly while joined; sends at most one report per call. Returns true if it sent. */
bool zb_zcl_report_task(void);
/* ms until zb_zcl_report_task() would send something (0 = now, UINT32_MAX = nothing
 * planned) with the attributes' current values: lets the device sleep until then. */
uint32_t zb_zcl_report_wait_ms(void);

#endif
