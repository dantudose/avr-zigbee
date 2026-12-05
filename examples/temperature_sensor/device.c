/* The device description: endpoint, clusters, attributes and default reporting. The
 * values live in `sensor` (device.h); main.c updates them and reporting picks up changes. */
#include "device.h"
#include "board.h"
#include "zb_platform.h"

/* A Zigbee 3.0 Temperature Sensor (HA device 0x0302, ZCL revision 8): the full Basic set,
 * ClusterRevision on every cluster, the sensor's real range, no Poll Control (optional for
 * this device), no manufacturer code or OTA image type.
 *
 * SMARTTHINGS_HUMIDITY (build flag): SmartThings has no generic fingerprint for a
 * temperature-only 0x0302. Its generic match ("Multipurpose Sensor", zigbee-humidity-sensor
 * driver) needs server clusters 0x0402 + 0x0405, else the device is a "Zigbee Thing" whose
 * reports are ignored. With the flag the Humidity cluster is advertised, but without
 * MeasuredValue: reads and reporting requests get UNSUPPORTED_ATTRIBUTE and the app's humidity
 * field stays empty. (The ZCL's "unknown" value 0xFFFF would show as 655 %: the driver doesn't
 * check it.) Leave it off for other hubs: Zigbee2MQTT tries to configure humidity reporting
 * for the cluster and marks the device as failed to configure. */
#define ZED_MANUFACTURER "Sparrow"
#define ZED_MODEL        "SPARROW-TEMP"
#define ZED_DATE_CODE    "20261205"
#define ZED_SW_BUILD     "0.1.0"          /* = the library version */

static const uint16_t in_clusters[] = {
    ZCL_CLUSTER_BASIC, ZCL_CLUSTER_POWER, ZCL_CLUSTER_IDENTIFY, ZCL_CLUSTER_TEMPERATURE,
#ifdef SMARTTHINGS_HUMIDITY
    ZCL_CLUSTER_HUMIDITY,
#endif
};
static const uint16_t out_clusters[] = { ZCL_CLUSTER_OTA };

sensor_values_t sensor = {
    .zcl_version = 8,              /* ZCL revision 8 (Zigbee 3.0) */
    .app_version = 0x01,           /* application version 0.1 (major << 4 | minor) */
    .stack_version = 1,
    .hw_version = 42,              /* board revision (Sparrow v4.2) */
    .power_source = 3,             /* battery */
    .battery_voltage = 30,         /* 100 mV units */
    .battery_percent = 200,        /* half-percent units: 100 % */
    .temperature = 2150,           /* 0.01 °C, from the on-chip sensor (main.c) */
    .temperature_min = -4000,      /* the on-chip sensor's range: -40 .. +125 °C */
    .temperature_max = 12500,
    .temperature_tolerance = 100,  /* +-1 °C after the offset calibration */
};

/* ClusterRevision (0xFFFD) values of ZCL revision 8 */
static const uint16_t rev_basic = 3, rev_power = 2, rev_identify = 2, rev_temperature = 4;
#ifdef SMARTTHINGS_HUMIDITY
static const uint16_t rev_humidity = 3;
#endif

static const zb_zcl_attr_t attrs[] = {
    { ZCL_CLUSTER_BASIC, 0x0000, ZCL_U8, 0, &sensor.zcl_version },
    { ZCL_CLUSTER_BASIC, 0x0001, ZCL_U8, 0, &sensor.app_version },
    { ZCL_CLUSTER_BASIC, 0x0002, ZCL_U8, 0, &sensor.stack_version },
    { ZCL_CLUSTER_BASIC, 0x0003, ZCL_U8, 0, &sensor.hw_version },
    { ZCL_CLUSTER_BASIC, 0x0004, ZCL_STR, 0, (void *)ZED_MANUFACTURER },
    { ZCL_CLUSTER_BASIC, 0x0005, ZCL_STR, 0, (void *)ZED_MODEL },
    { ZCL_CLUSTER_BASIC, 0x0006, ZCL_STR, 0, (void *)ZED_DATE_CODE },
    { ZCL_CLUSTER_BASIC, 0x0007, ZCL_ENUM8, 0, &sensor.power_source },
    { ZCL_CLUSTER_BASIC, 0x4000, ZCL_STR, 0, (void *)ZED_SW_BUILD },
    { ZCL_CLUSTER_BASIC, 0xFFFD, ZCL_U16, 0, (void *)&rev_basic },
    { ZCL_CLUSTER_POWER, 0x0020, ZCL_U8, ZCL_A_REPORTABLE, &sensor.battery_voltage },
    { ZCL_CLUSTER_POWER, 0x0021, ZCL_U8, ZCL_A_REPORTABLE, &sensor.battery_percent },
    { ZCL_CLUSTER_POWER, 0x003E, ZCL_BITMAP32, 0, &sensor.battery_alarm_state },   /* BATMON alarm */
    { ZCL_CLUSTER_POWER, 0xFFFD, ZCL_U16, 0, (void *)&rev_power },
    { ZCL_CLUSTER_IDENTIFY, 0x0000, ZCL_U16, ZCL_A_WRITABLE, &sensor.identify_time },
    { ZCL_CLUSTER_IDENTIFY, 0xFFFD, ZCL_U16, 0, (void *)&rev_identify },
    { ZCL_CLUSTER_TEMPERATURE, 0x0000, ZCL_I16, ZCL_A_REPORTABLE, &sensor.temperature },
    { ZCL_CLUSTER_TEMPERATURE, 0x0001, ZCL_I16, 0, &sensor.temperature_min },
    { ZCL_CLUSTER_TEMPERATURE, 0x0002, ZCL_I16, 0, &sensor.temperature_max },
    { ZCL_CLUSTER_TEMPERATURE, 0x0003, ZCL_U16, 0, &sensor.temperature_tolerance },
    { ZCL_CLUSTER_TEMPERATURE, 0xFFFD, ZCL_U16, 0, (void *)&rev_temperature },
#ifdef SMARTTHINGS_HUMIDITY
    { ZCL_CLUSTER_HUMIDITY, 0xFFFD, ZCL_U16, 0, (void *)&rev_humidity },   /* no sensor */
#endif
};

/* default reporting, used until a coordinator configures its own: temperature on a 0.5 °C
 * change (at most every 30 s) and hourly; battery on a 1 % change and every 12 h */
static const zb_zcl_report_cfg_t report_defaults[] = {
    { ZCL_CLUSTER_POWER, 0x0021, 3600, 43200, 2 },
    { ZCL_CLUSTER_TEMPERATURE, 0x0000, 30, 3600, 50 },
};
#define ZED_DEVICE_VERSION 1
#define ZED_MFR_CODE       0x0000      /* no CSA-assigned code: none claimed */
#define ZED_OTA_IMAGE_TYPE 0x0000
#define ZED_OTA_VERSION    0x00000100UL    /* 0.1.0 as 0x00MMmmpp */

/* Identify: blink the LED at 1 Hz for the requested time, counting identify_time down */
static uint32_t id_t0;
static uint16_t id_secs;

static void identify(uint16_t seconds)
{
    sensor.identify_time = id_secs = seconds;
    id_t0 = zb_plat_ms();
    if (!seconds) led_off();
}

uint32_t sensor_identify_task(void)
{
    if (!sensor.identify_time) return UINT32_MAX;
    uint32_t el = zb_plat_ms() - id_t0;
    if (el >= (uint32_t)id_secs * 1000UL) {
        sensor.identify_time = 0;
        led_off();
        return UINT32_MAX;
    }
    sensor.identify_time = (uint16_t)(id_secs - el / 1000UL);
    uint16_t phase = (uint16_t)(el % 1000UL);
    if (phase < 500) led_on(); else led_off();
    return 500U - phase % 500U;
}

const zb_device_t sensor_device = {
    .ep = 1,
    .profile = ZB_PROFILE_HA,
    .device_id = 0x0302,           /* temperature sensor */
    .device_version = ZED_DEVICE_VERSION,
    .in = in_clusters, .n_in = sizeof in_clusters / sizeof in_clusters[0],
    .out = out_clusters, .n_out = sizeof out_clusters / sizeof out_clusters[0],
    .attrs = attrs, .n_attrs = sizeof attrs / sizeof attrs[0],
    .report_defaults = report_defaults,
    .n_report_defaults = sizeof report_defaults / sizeof report_defaults[0],
    .manufacturer_code = ZED_MFR_CODE,
    .ota_image_type = ZED_OTA_IMAGE_TYPE,
    .ota_file_version = ZED_OTA_VERSION,
    .on_identify = identify,
};
