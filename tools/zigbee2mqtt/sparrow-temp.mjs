// Zigbee2MQTT external converter for the avr-zigbee temperature sensor example
// (examples/temperature_sensor), e.g. on a Sparrow board.
//
// Install (Zigbee2MQTT 2.11 or later):
//   1. In configuration.yaml:
//        advanced:
//          enable_external_js: true
//   2. Copy this file to the external_converters folder next to configuration.yaml
//      (data/external_converters/ in most installations) and restart Zigbee2MQTT.
//   3. Pair the sensor, or for one already paired: wake it (console key p) and press
//      Reconfigure in the frontend.
//
// Build the sensor without -DSMARTTHINGS_HUMIDITY: the empty Relative Humidity cluster that
// SmartThings needs makes Zigbee2MQTT try to set up humidity reporting, which fails.
//
// The sensor reports:
//   - temperature: Temperature Measurement (0x0402) MeasuredValue, from the chip's own sensor
//   - battery: Power Configuration (0x0001) BatteryPercentageRemaining: 100 %, or 10 % once
//     the supply monitor has seen the rail dip below 3.0 V (it can't measure the voltage)
//   - identify: Identify (0x0003); the device sleeps, so a command waits for its next poll

import {battery, identify, temperature} from "zigbee-herdsman-converters/lib/modernExtend";

export default {
    zigbeeModel: ["SPARROW-TEMP"],
    model: "SPARROW-TEMP",
    vendor: "Custom devices (DiY)",
    description: "Temperature sensor (avr-zigbee example on ATmega128RFA1 / ATmega RFR2)",
    extend: [temperature(), battery(), identify({isSleepy: true})],
};
