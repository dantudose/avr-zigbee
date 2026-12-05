# avr-zigbee

A Zigbee 3.0 sleepy end-device stack for AVR microcontrollers with a built-in IEEE 802.15.4
radio: the ATmega128RFA1 and the ATmega256/128/64RFR2 and ATmega2564/1284/644RFR2. It is
written from scratch in plain C on avr-libc, with no vendor SDK. A board with one of these chips
can join an ordinary Zigbee 3.0 hub as a standard device, for example a battery-powered
temperature sensor.

**Status: early (0.1.0).** It works end to end on one board and one hub. Expect changes.

| Chip | State |
|---|---|
| ATmega128RFA1 | runs on hardware (Sparrow v4.2): joins, reports, sleeps |
| ATmega644RFR2 | builds (Sparrow V and generic board); hardware test pending |
| ATmega256/128/64RFR2, ATmega2564/1284RFR2 | build on the generic board; not yet tested on hardware |

Every example is built for all seven chips by `tools/build_all.sh` (and by CI), with warnings
as errors. The RFR2 radio is a superset of the RFA1's; on the RFR2 the driver also turns on its
reduced-power receive mode (`-DMEGARF_NO_RPC` to leave it off). System clock: 16, 8, 4, 2 or
1 MHz (`F_CPU`); the console runs at 115200 at 16 MHz and 38400 below (`-DCONSOLE_BAUD`).

| Hub | State |
|---|---|
| Samsung SmartThings | works: pairs in ~2 s, shown as a temperature + battery sensor (build with `-DSMARTTHINGS_HUMIDITY`) |
| Home Assistant ZHA (SONOFF ZBDongle-E) | works: pairs in ~2 s, temperature, battery and Identify |
| Zigbee2MQTT 2.14 (SONOFF ZBDongle-E, `ember`) | works: pairs in ~2 s, temperature, battery and Identify; wake it (`p`) before Remove or Reconfigure |
| Tuya gateways | not yet tried |

## What it does

- Joins a Zigbee 3.0 network: association, network key transport, and the Zigbee 3.0
  trust-center link-key exchange (Request-Key / Verify-Key).
- Answers the hub's interview: ZDO descriptors, binding, ZCL read / write / configure reporting /
  discover, Identify, the OTA client's "no new image" handshake.
- Attribute reporting to the bound hub, with minimum/maximum intervals and change thresholds.
- Sleeps between polls (power-save, woken by Timer2 on a 32.768 kHz crystal); the radio is
  woken only when the stack needs it.
- Keeps the network in EEPROM: a reset or reflash resumes without pairing again.
- Rejoins with backoff when the parent is lost (secured and trust-center rejoin, channel
  rescan), and follows network key updates (Transport-Key + Switch-Key).
- Hardware AES (the chip's AES engine) for all frame security.

Not supported: router or coordinator roles, install-code joining (it uses the standard
"ZigBeeAlliance09" link key, which hubs accept by default), downloading OTA images, more than
one endpoint, Green Power.

## Layout

| Path | What |
|---|---|
| `src/zigbee/` | portable stack: MAC, NWK, APS, ZDO, ZCL, security (CCM*, MMO), join/rejoin state machine. Builds on a PC too, for tests |
| `src/megarf/` | the chip layer: radio driver, AES engine, Timer1 clock, Timer2 sleep + software watchdog, USART0, on-chip temperature sensor, supply monitor (BATMON), and `zb_port.c`, which connects the stack to them |
| `src/boards/` | one header per board (LED, console detection); `board.h` picks one from a `BOARD_*` flag |
| `src/zed/` | the application skeleton (`zed.h`): start-up, joining, rejoining, sleeping, factory reset by quick resets, console, settings in EEPROM |
| `examples/temperature_sensor/` | a battery temperature sensor: `device.c` declares the endpoint, clusters and attributes; `main.c` samples the temperature and watches the supply |
| `examples/sniffer/` | 802.15.4 sniffer firmware, for `tools/sniff.py` |
| `examples/crypto_test/` | on-target check of the AES engine against the software AES |
| `test/host/` | tests for `src/zigbee` on a PC: `make -C test/host test` |
| `tools/` | `sniff.py` (live decode + pcap), `zigbee.py` (reference decoder, the test oracle), test-vector and board-inventory helpers |
| `docs/` | [ROADMAP.md](docs/ROADMAP.md) (design notes, what hubs expect, plans), `boards/` (board pages) |

## Using it

It is a [PlatformIO](https://platformio.org) library (`library.json`). Until it is published,
point a project at a local copy:

```ini
[env:my_sensor]
platform = atmelavr
board = sparkfun_satmega128rfa1        ; any ATmega128RFA1 board definition
board_build.mcu = atmega128rfa1
board_build.f_cpu = 16000000L
lib_deps = avr-zigbee=symlink:///path/to/avr-zigbee
build_flags = -std=gnu11 -DBOARD_SPARROW_V42
```

Copy `examples/temperature_sensor/` into the project's `src/` as a starting point.

An application is a device description (endpoint, clusters, attribute table: see
`examples/temperature_sensor/device.c` and `zb_zcl.h`) plus a `main()` that hands it to the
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

`zed_app_t` also has `ext_pan` (join only that network), `ieee` (a fixed address), and hooks
for start-up, joining, extra console keys and the `i` listing; `zed_settings_load/save` keep a
few bytes of application settings in EEPROM. See [src/zed/zed.h](src/zed/zed.h).

This folder is itself a PlatformIO project that builds the examples against the library
(`platformio.ini`): `pio run -e zed` (temperature sensor), `-e sniffer`, `-e crypto_test`, and
`-e zed_v` / `-e sniffer_v` for the ATmega644RFR2.

### Boards

| Flag | Board | Page |
|---|---|---|
| `BOARD_SPARROW_V42` | Sparrow v4.2 (ATmega128RFA1) | [docs/boards/sparrow.md](docs/boards/sparrow.md) |
| `BOARD_SPARROW_V` | Sparrow V (ATmega644RFR2) | [docs/boards/sparrow.md](docs/boards/sparrow.md) |
| `BOARD_GENERIC` | any megaRF board without its own file | `src/boards/generic.h` |

`BOARD_GENERIC` options: `-DBOARD_LED_PORT=B -DBOARD_LED_BIT=6` for a status LED (add
`-DBOARD_LED_ACTIVE_LOW` if it lights on low), `-DBOARD_NO_CONSOLE` to leave USART0 off. Its
console is otherwise always on.

To add a board, copy `src/boards/generic.h` or `sparrow.h`, adapt the LED and console
functions, and list it in `src/boards/board.h`. Sleeping needs a 32.768 kHz crystal on
TOSC1/TOSC2; without it the examples still work, but stay awake.

## The temperature sensor example

```sh
pio run -e zed -t upload --upload-port /dev/cu.usbserial-XXXX
# console at 115200: j = leave + scan + join, s = scan only, q = stop/resume polling,
#   z = sleep on/off, r = rejoin now, R = trust-center rejoin now,
#   f = leave the network (the hub is told) and forget it,
#   p = poll fast for 60 s (before removing or reconfiguring the device from the hub),
#   i = status + fuses, t = temperature reading,
#   c<n> = temperature offset in 0.01 °C (c-150 = -1.5 °C, c alone shows it),
#   b = battery alarm test, o = off until reset (measure the floor with USB unplugged),
#   w = watchdog test (hangs)
```

It searches until the hub allows joining (SmartThings app: **Add device**), joins in about
2 s and answers the hub's interview.

It is a standard Zigbee 3.0 temperature sensor: Home Automation device 0x0302, ZCL revision 8,
manufacturer "Sparrow", model "SPARROW-TEMP", server clusters Basic, Power Configuration,
Identify and Temperature Measurement, and OTA as a client.

SmartThings needs one more cluster: its only generic match for device 0x0302 (the
"Multipurpose Sensor") requires both 0x0402 and 0x0405, and without the humidity cluster the
device pairs as a "Zigbee Thing" whose readings are ignored. Build for SmartThings with
`-DSMARTTHINGS_HUMIDITY`: the sensor then also lists a Relative Humidity cluster without a
MeasuredValue attribute, and SmartThings shows temperature, battery and an empty humidity field.
Leave it out for other hubs: Zigbee2MQTT tries to set up humidity reporting for the cluster and
marks the device as failed to configure.

Builds: `zed_any` joins any network that allows joining. `zed` takes your own flags from
`platformio_local.ini` (git-ignored; see `platformio.ini`): `-DZED_EXT_PAN=...` to join only
your network, `-DSMARTTHINGS_HUMIDITY` for SmartThings. Without them it is the same as `zed_any`.

- **Temperature** comes from the chip's own sensor, which measures the die. It is sampled every
  10 s with the radio asleep and smoothed, so a change takes about a minute to show. Its offset
  error is a few °C: compare it with a thermometer after ~10 min asleep and set the difference
  with `c` (kept in EEPROM).
- **Battery**: the supply monitor (BATMON) watches the supply rail; when it dips below 3.0 V in
  3 separate 10 s windows the sensor reports 10 % instead of 100 % (and BatteryAlarmState bit 0),
  at once. What that means depends on the board's power path; see the board page.
- **Network** state (keys, address, bindings, reporting) is kept in EEPROM from 0x40. When the
  parent no longer answers, the sensor rejoins: 3 quick attempts, then one a minute for 10 min,
  every 5 min for the next hour, then every 15 min; some are trust-center rejoins, and every
  6th first rescans all channels.
- **Power**: between polls the MCU sleeps in power-save and the radio is off. After joining it
  polls every 250 ms for 30 s, then every second for 5 minutes (the hub's interview), then once
  a minute. The LED only flashes for 5 ms per transmitted data frame (and blinks while the hub
  asks it to Identify). The console stays awake for 30 s after reset and after each key. It is
  checked at start-up and after every nap: unplugged, the board carries on as on battery (on
  the Sparrow the UART would otherwise feed the unpowered USB-serial chip).
- **Commands from the hub** reach a sleeping device only when it polls, and the parent keeps
  them for it only ~7.7 s. Removing or reconfiguring the device from the hub therefore times
  out once it polls once a minute: press `p` first (it polls every 250 ms for 60 s), or do it
  within 5 minutes of a join.
- **Leaving**: when the hub removes the device, or it is reset to factory state (`f`, `j`, or
  3 quick resets), it announces that it leaves (a NWK Leave command), so the hub drops it.
- **Without a console** (on battery): 3 resets or power cycles in a row, each within ~5 s of the
  previous start, reset it to factory state (the hub is told); it then searches for a network for 5 minutes and
  otherwise powers down until the next reset.
- **Watchdog**: a software watchdog on Timer2 restarts the firmware if the main loop stops for
  24-32 s.

To re-pair: delete the device in the hub's app and wait for its next poll (up to a minute), so it
receives the leave and starts searching by itself; then add it again. If the board is told to
forget first (`j`), the hub still delivers the queued leave to the new join.

## Sniffing

Any board running the sniffer example, with `tools/sniff.py` on the host, decodes Zigbee traffic
live and writes a pcap; it learns the network key when a device joins and stores it in
`captures/keys.json` (git-ignored). See [docs/boards/sparrow.md](docs/boards/sparrow.md#sniffing)
for a walkthrough. It is meant for your own network: only capture traffic you are allowed to.

## Tests

```sh
make -C test/host test                       # C crypto, MAC, and the stack (join, interview replay,
                                             # reporting, rejoin)
tools/build_all.sh                           # every example for every chip (generic board)
python3 tools/test_zigbee.py                 # the Python reference decoder/crypto
pio run -e crypto_test -t upload --upload-port <port>   # on a board, then open the port at 115200
```

## Licence

MIT, see [LICENSE](LICENSE). Zigbee is a trademark of the Connectivity Standards Alliance. This
project is not affiliated with or endorsed by it, and devices built with it are not Zigbee
certified.

Provided as is, without warranty (see the licence). It is hobby-grade software: don't use it
where a failure could hurt people or property, such as alarms, safety or medical devices.
