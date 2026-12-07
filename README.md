# avr-zigbee

[![build](https://github.com/dantudose/avr-zigbee/actions/workflows/build.yml/badge.svg)](https://github.com/dantudose/avr-zigbee/actions/workflows/build.yml)
[![licence: MIT](https://img.shields.io/badge/licence-MIT-blue.svg)](LICENSE)

An open-source Zigbee 3.0 end-device stack for the AVR microcontrollers with a built-in
IEEE 802.15.4 radio: the ATmega128RFA1 and the ATmega RFR2 family.

A board with one of these chips can join an ordinary Zigbee hub as a standard device, for
example a battery-powered temperature sensor.

- **From scratch, in plain C.** It runs on avr-libc, with no vendor SDK and no Arduino core.
- **Small.** A complete temperature sensor takes about 38 KB of flash and 4.4 KB of RAM.
- **Tested with real hubs:** Samsung SmartThings, Home Assistant (ZHA) and Zigbee2MQTT.
- **Comes with its tools:** an 802.15.4 sniffer, a Zigbee decoder, and tests that run on a PC.

> **Status: early (0.1.0).** It works end to end on one chip and three hubs. It is not
> production code: expect changes and bugs.

## Contents

- [Status](#status)
- [Features](#features)
- [Getting started](#getting-started)
- [The temperature sensor example](#the-temperature-sensor-example)
- [Sniffer](#sniffer)
- [Tests](#tests)
- [Repository layout](#repository-layout)
- [Background](#background)
- [Licence](#licence)

## Status

### Chips

| Chip | State |
|---|---|
| ATmega128RFA1 | Runs on hardware (Sparrow v4.2): joins, reports, sleeps |
| ATmega644RFR2 | Runs on hardware (Sparrow V): joins, reports, sleeps |
| ATmega64/128/256RFR2, ATmega1284/2564RFR2 | Build on the generic board; not yet tested on hardware |

Every example is built for all seven chips, with warnings as errors, by `tools/build_all.sh`
and by CI.

- **Radio:** the RFR2 radio is a superset of the RFA1's. On the RFR2 the driver also turns on
  the reduced-power receive mode (`-DMEGARF_NO_RPC` leaves it off).
- **Clock:** 16, 8, 4, 2 or 1 MHz (`F_CPU`). The console runs at 115200 baud at 16 MHz and at
  38400 below (`-DCONSOLE_BAUD` changes it).

### Hubs

| Hub | State |
|---|---|
| Samsung SmartThings | Works: pairs in ~2 s, shown as a temperature and battery sensor. Build with `-DSMARTTHINGS_HUMIDITY` ([why](#smartthings)) |
| Home Assistant ZHA (SONOFF ZBDongle-E) | Works: pairs in ~2 s; temperature, battery and Identify |
| Zigbee2MQTT 2.14 (SONOFF ZBDongle-E, `ember`) | Works: pairs in ~2 s; temperature, battery and Identify. Wake the device (`p`) before Remove or Reconfigure. An [external converter](#zigbee2mqtt) names the device |
| Tuya Smart Gateway (TYZB1, Smart Life app) | Joins the network and its reports are acknowledged, but the app does not list the device: the gateway only lists products Tuya's cloud knows |

### Known limitations

- Only the ATmega128RFA1 and the ATmega644RFR2 have run on hardware.
- The sleep current has not been verified yet.
- It is an end device only: no router or coordinator role.

## Features

- **Joins a Zigbee 3.0 network:** association, network key transport, and the trust-center
  link-key exchange (Request-Key / Verify-Key).
- **Answers the hub's interview:** ZDO descriptors, binding, ZCL read, write, configure
  reporting and discover, Identify, and the OTA client's "no new image" handshake.
- **Reports attributes** to the bound hub, with minimum and maximum intervals and change
  thresholds.
- **Sleeps between polls** in power-save, woken by Timer2 on a 32.768 kHz crystal. The radio
  is woken only when the stack needs it.
- **Keeps the network in EEPROM:** a reset or a reflash resumes without pairing again.
- **Rejoins with backoff** when the parent is lost (secured and trust-center rejoin, channel
  rescan), and follows network key updates (Transport-Key and Switch-Key).
- **Uses the chip's AES engine** for all frame security.

**Not supported:** router or coordinator roles, install-code joining (it uses the standard
"ZigBeeAlliance09" link key, which hubs accept by default), downloading OTA images, more than
one endpoint, Green Power.

## Getting started

You need:

- [PlatformIO](https://platformio.org) Core.
- A board with one of the chips above, and a way to flash it (a serial bootloader or an ISP
  programmer).
- A Zigbee 3.0 hub.
- For sleeping: a 32.768 kHz crystal on TOSC1/TOSC2. Without it the examples still work, but
  stay awake.

### Use it in your own project

avr-zigbee is a PlatformIO library (`library.json`). Until it is published in the registry,
point your project at a local copy:

```ini
[env:my_sensor]
platform = atmelavr
board = sparkfun_satmega128rfa1        ; any ATmega128RFA1 board definition
board_build.mcu = atmega128rfa1
board_build.f_cpu = 16000000L
lib_deps = avr-zigbee=symlink:///path/to/avr-zigbee
build_flags = -std=gnu11 -DBOARD_GENERIC
```

Copy `examples/temperature_sensor/` into the project's `src/` as a starting point.

An application is a device description (its endpoint, clusters and attribute table: see
`examples/temperature_sensor/device.c` and `zb_zcl.h`) and a `main()` that hands it to the
library, with hooks for its own work:

```c
#include "zed.h"
#include "device.h"

static uint32_t task(void)             /* runs whenever the device is awake */
{
    sensor.temperature = read_my_sensor();     /* 0.01 °C; reporting picks up changes */
    return 10000;                      /* sleep up to 10 s before the next call */
}

int main(void)
{
    static const zed_app_t app = {
        .device = &sensor_device,
        .name = "my sensor",
        .task = task,
    };
    zed_run(&app);                     /* joins, sleeps, rejoins; never returns */
}
```

`zed_app_t` also has:

- `ext_pan`: join only the network with this extended PAN ID.
- `ieee`: a fixed IEEE address (otherwise the board makes one up and keeps it in EEPROM).
- Hooks for start-up, joining, extra console keys and the `i` listing.

`zed_settings_load()` and `zed_settings_save()` keep a few bytes of application settings in
EEPROM. See [src/zed/zed.h](src/zed/zed.h).

### Boards

Select the board with one build flag:

| Flag | Board | Notes |
|---|---|---|
| `BOARD_GENERIC` | Any megaRF board without its own file | `src/boards/generic.h` |
| `BOARD_SPARROW_V42` | Sparrow v4.2 (ATmega128RFA1) | [docs/boards/sparrow.md](docs/boards/sparrow.md) |
| `BOARD_SPARROW_V` | Sparrow V (ATmega644RFR2) | [docs/boards/sparrow.md](docs/boards/sparrow.md) |

Options for `BOARD_GENERIC`:

| Flags | Effect |
|---|---|
| `-DBOARD_LED_PORT=B -DBOARD_LED_BIT=6` | A status LED on PB6 (default: no LED) |
| `-DBOARD_LED_ACTIVE_LOW` | The LED lights when the pin is low |
| `-DBOARD_NO_CONSOLE` | Leave USART0 off (otherwise the console is always on) |

To add a board, copy `src/boards/generic.h` or `sparrow.h`, adapt the LED and console
functions, and list the new file in `src/boards/board.h`.

### Build the examples from this repository

This folder is itself a PlatformIO project that builds the examples against the library
(`platformio.ini`). Its targets are set up for the Sparrow boards:

| Target | What it builds |
|---|---|
| `zed` | The temperature sensor, with your own flags from `platformio_local.ini` |
| `zed_any` | The temperature sensor; joins any network that allows joining |
| `sniffer` | The 802.15.4 sniffer |
| `crypto_test` | An on-board check of the AES engine |
| `zed_v`, `sniffer_v` | The same for the Sparrow V (ATmega644RFR2) |

```sh
pio run -e zed_any -t upload --upload-port /dev/cu.usbserial-XXXX
```

## The temperature sensor example

Flash it, open the console at 115200 baud, and allow joining on the hub (SmartThings app:
**Add device**). The sensor searches until the hub allows joining, joins in about 2 s and
answers the hub's interview.

To the hub it is a standard Zigbee 3.0 temperature sensor:

| Item | Value |
|---|---|
| Device | Home Automation temperature sensor (0x0302), ZCL revision 8 |
| Manufacturer, model | "Sparrow", "SPARROW-TEMP" |
| Server clusters | Basic, Power Configuration, Identify, Temperature Measurement |
| Client clusters | OTA |

### Your own settings

The `zed` target takes extra flags from `platformio_local.ini`, which is git-ignored (see the
comment in `platformio.ini`):

```ini
[local]
flags = -DZED_EXT_PAN=0x0123456789abcdefULL -DSMARTTHINGS_HUMIDITY
```

| Flag | Effect |
|---|---|
| `-DZED_EXT_PAN=...` | Join only your network (`tools/sniff.py --scan` shows its extended PAN ID) |
| `-DSMARTTHINGS_HUMIDITY` | Add the cluster SmartThings needs (below) |

Without these flags `zed` is the same as `zed_any`.

### SmartThings

SmartThings needs one more cluster. Its only generic match for a temperature sensor (the
"Multipurpose Sensor") requires both Temperature (0x0402) and Relative Humidity (0x0405).
Without the humidity cluster the device pairs as a "Zigbee Thing" whose readings are ignored.

Build with `-DSMARTTHINGS_HUMIDITY`: the sensor then also lists a Relative Humidity cluster
without a MeasuredValue attribute, and SmartThings shows temperature, battery and an empty
humidity field.

Leave the flag out for other hubs. Zigbee2MQTT tries to set up humidity reporting for the
cluster and then marks the device as failed to configure.

### Zigbee2MQTT

Zigbee2MQTT doesn't know the sensor yet: it pairs it with a definition it generates from the
clusters, under which temperature, battery and Identify already work.
[tools/zigbee2mqtt/sparrow-temp.mjs](tools/zigbee2mqtt/sparrow-temp.mjs) is an external
converter that names it ("Custom devices (DiY)", SPARROW-TEMP) and declares those three
features, until the definition is part of Zigbee2MQTT. It is written for Zigbee2MQTT 2.11 and
later and not yet tested.

1. Set `advanced: enable_external_js: true` in `configuration.yaml` (2.11 and later load
   external converters only with it).
2. Copy the file to the `external_converters` folder next to `configuration.yaml` and restart
   Zigbee2MQTT.
3. Pair the sensor, built without `-DSMARTTHINGS_HUMIDITY`. One already paired: wake it (`p`)
   and press Reconfigure.

### Console keys

| Key | Action |
|---|---|
| `j` | Leave the current network (the hub is told), scan and join |
| `s` | Scan only |
| `q` | Stop or resume polling |
| `z` | Sleep on or off |
| `r` | Rejoin now |
| `R` | Trust-center rejoin now |
| `f` | Leave the network (the hub is told) and forget it |
| `p` | Poll every 250 ms for 60 s: use it before removing or reconfiguring the device from the hub |
| `i` | Status and fuses |
| `t` | Temperature reading |
| `c<n>` | Temperature offset in 0.01 °C (`c-150` = -1.5 °C; `c` alone shows it) |
| `b` | Battery alarm test |
| `o` | Power down until reset, to measure the board's floor current with USB unplugged |
| `w` | Watchdog test (hangs on purpose) |

The console stays awake for 30 s after a reset and after each key. While the device sleeps it
ignores input.

### How it behaves

- **Temperature** comes from the chip's own sensor, which measures the die. It is sampled
  every 10 s with the radio asleep and smoothed, so a change takes about a minute to show.
  Its offset error is a few °C: compare it with a thermometer after about 10 minutes asleep
  and set the difference with `c` (kept in EEPROM).
- **Battery:** the supply monitor (BATMON) watches the supply rail. When the rail dips below
  3.0 V in 3 separate 10 s windows, the sensor at once reports 10 % instead of 100 %, and
  sets BatteryAlarmState bit 0. What that means depends on the board's power path; see the
  board page.
- **Network state** (keys, address, bindings, reporting) is kept in EEPROM from 0x40.
- **Rejoining:** when the parent no longer answers, the sensor makes 3 quick attempts, then
  one a minute for 10 minutes, one every 5 minutes for the next hour, then one every
  15 minutes. Some are trust-center rejoins, and every 6th first rescans all channels.
- **Polling:** after joining it polls every 250 ms for 30 s, then every second for 5 minutes
  (the hub's interview), then once a minute. Between polls the MCU sleeps in power-save and
  the radio is off.
- **LED:** it flashes for 5 ms per transmitted data frame, and blinks while the hub asks the
  device to Identify.
- **Console detection:** the console is checked at start-up and after every nap. Unplugged,
  the board carries on as on battery. (On the Sparrow the UART would otherwise feed the
  unpowered USB-serial chip.)
- **Commands from the hub** reach a sleeping device only when it polls, and the parent keeps
  them for only about 7.7 s. Removing or reconfiguring the device from the hub therefore
  times out once it polls once a minute. Press `p` first, or do it within 5 minutes of a
  join.
- **Leaving:** when the hub removes the device, or the device is reset to factory state, it
  announces that it leaves (a NWK Leave command), so the hub drops it.
- **Watchdog:** a software watchdog on Timer2 restarts the firmware if the main loop stops
  for 24 to 32 s.

### Factory reset and pairing again

- **With a console:** `f` leaves and forgets the network; `j` does the same and joins again.
- **Without a console** (on battery): 3 resets or power cycles in a row, each within about
  5 s of the previous start. The hub is told. The device then searches for a network for
  5 minutes and otherwise powers down until the next reset.

To pair again, delete the device in the hub's app and wait for its next poll (up to a
minute). It receives the leave and starts searching by itself; then add it again. If the board
is told to forget first (`j`), the hub still delivers the queued leave to the new join.

## Sniffer

Any board running the sniffer example, with `tools/sniff.py` on the host, decodes Zigbee
traffic live and writes a pcap file for Wireshark. It learns the network key when a device
joins, and stores it in `captures/keys.json` (git-ignored).

```sh
pio run -e sniffer -t upload --upload-port /dev/cu.usbserial-XXXX
python3 tools/sniff.py -p /dev/cu.usbserial-XXXX --scan     # find the networks around you
python3 tools/sniff.py -p /dev/cu.usbserial-XXXX -c 15      # capture one channel, decode live
```

See [docs/boards/sparrow.md](docs/boards/sparrow.md#sniffing) for a walkthrough.

It is meant for your own network: only capture traffic you are allowed to.

## Tests

| Command | What it checks |
|---|---|
| `make -C test/host test` | The C code on a PC: crypto, MAC, and the stack (join, interview replay, reporting, rejoin) |
| `tools/build_all.sh` | Every example for every chip, on the generic board |
| `python3 tools/test_zigbee.py` | The Python reference decoder and crypto |
| `pio run -e crypto_test -t upload --upload-port <port>` | The AES engine on a board; then open the port at 115200 |

## Repository layout

| Path | Contents |
|---|---|
| `src/zigbee/` | The portable stack: MAC, NWK, APS, ZDO, ZCL, security (CCM*, MMO) and the join/rejoin state machine. It also builds on a PC, for the tests |
| `src/megarf/` | The chip layer: radio driver, AES engine, Timer1 clock, Timer2 sleep and software watchdog, USART0, on-chip temperature sensor, supply monitor (BATMON), and `zb_port.c`, which connects the stack to them |
| `src/boards/` | One header per board (LED, console detection); `board.h` picks one from a `BOARD_*` flag |
| `src/zed/` | The application skeleton (`zed.h`): start-up, joining, rejoining, sleeping, factory reset by quick resets, console, settings in EEPROM |
| `examples/temperature_sensor/` | A battery temperature sensor: `device.c` declares the endpoint, clusters and attributes; `main.c` samples the temperature and watches the supply |
| `examples/sniffer/` | 802.15.4 sniffer firmware, for `tools/sniff.py` |
| `examples/crypto_test/` | An on-board check of the AES engine against the software AES |
| `test/host/` | Tests for `src/zigbee` on a PC |
| `tools/` | `sniff.py` (live decoding and pcap), `zigbee.py` (the reference decoder the tests compare against), test-vector and board-inventory helpers, `zigbee2mqtt/` (an external converter for the temperature sensor) |
| `docs/` | [ROADMAP.md](docs/ROADMAP.md) (design notes, what hubs expect, plans) and `boards/` (board pages) |

## Background

- [docs/ROADMAP.md](docs/ROADMAP.md): why the stack was written from scratch, what a hub
  expects from a joining device, the lessons from real hubs, and what is planned.
- [Fifteen years later, my sensor nodes speak Zigbee](https://dantudose.github.io/articles/zigbee-stack-for-megarf/):
  the story of how it was built.

Bug reports and results from other boards and hubs are welcome: please open an issue.

## Licence

MIT, see [LICENSE](LICENSE).

Zigbee is a trademark of the Connectivity Standards Alliance. This project is not affiliated
with or endorsed by it, and devices built with it are not Zigbee certified.

The software is provided as is, without warranty. It is hobby-grade: don't use it where a
failure could hurt people or property, such as alarms, safety or medical devices.
