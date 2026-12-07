# avr-zigbee: design notes and roadmap

## Why from scratch

There was no usable open Zigbee stack for the megaRF chips:

* Atmel's BitCloud (closed source) is no longer distributed for megaRF.
* FreakZ has no NWK/APS security.
* ZBOSS 1.0 has no transport-key security and almost no ZCL.

A sleepy end device needs only a small part of Zigbee PRO, so writing one is tractable. The
behaviour was modelled on a commercial sensor (an eWeLink TH01), captured joining a SmartThings
hub with the sniffer in this repository and decrypted with `tools/zigbee.py`; "the TH01" in
the code's comments refers to that capture. The capture itself isn't published.

## What a hub expects

A Zigbee 3.0 end device joining, in order (≈5 s on SmartThings):

1. Active scan → beacon with permitJoin=1 → **Association Request, capability 0x80** (RFD,
   battery, sleepy). Poll (Data Request) until the Association Response arrives (~0.6 s).
2. **Transport-Key (network key)**: NWK unsecured, APS-secured with the key-transport key =
   HMAC-MMO(ZigBeeAlliance09, 0x00), delivered as indirect data.
3. Broadcast **Device_annce** (to 0xfffd, NWK-secured) at once, then **End Device Timeout
   Request** idx 8 (256 min) → response status 0, parent info 0x03.
4. **Node_Desc_req** to the coordinator. Its server mask (stack revision ≥ 21) tells the device
   to run the Zigbee 3.0 trust-center link key (TCLK) exchange:
5. **Request-Key** (APS-secured with ZigBeeAlliance09, key id 0) → Transport-Key (TC link key,
   secured with the key-load key = HMAC-MMO(ZigBeeAlliance09, 0x02)) → **Verify-Key** (hash =
   HMAC-MMO(new TCLK, 0x03)) → Confirm-Key status 0, secured with the new TCLK, which must be
   stored.
6. The **interview**, every request with an APS ACK: Active_EP_req, Simple_Desc_req, Basic
   reads (manufacturer, model), Mgmt_Bind_req, OTA Image Notify → Query Next Image →
   NO_IMAGE_AVAILABLE, attribute reads, Bind_req per reported cluster, Configure Reporting,
   Read Reporting Configuration.
7. **Steady state**: the device sleeps and wakes to report. The hub answers each report with a
   ZCL Default Response (APS ack requested), so the device polls fast for about a second to
   collect it. The parent keeps the child for the End Device Timeout, so the device polls at
   least that often even with nothing to report (avr-zigbee: every 60 s).

## Stack shape

A portable C core (`src/zigbee`) on a thin chip layer (`src/megarf`), so the core also builds
on a PC and is tested there against `tools/zigbee.py` and captured traffic.

| Layer | Contents |
|---|---|
| chip | radio (RX_AACK / TX_ARET: ACKs, CSMA and retries in hardware), Timer1 clock, Timer2 sleep on the 32.768 kHz crystal + software watchdog, USART0, EEPROM, AES engine, temperature sensor, BATMON |
| crypto | AES-128 (hardware on AVR, software on the host), CCM* level 5, AES-MMO, HMAC-MMO |
| MAC | frame build/parse, active scan, association, data poll / indirect RX, duplicate filter |
| NWK | header, security (aux header, frame counters persisted in blocks), rejoin, leave, ED timeout, key update |
| APS | data + acks with retries, duplicate filter, Transport-Key / Request-Key / Verify-Key / Switch-Key |
| ZDO | Device_annce, Node/Power/Active_EP/Simple_Desc, IEEE/NWK_addr, Bind/Unbind, Mgmt_Bind, Mgmt_Leave |
| ZCL | one endpoint: read/write/discover attributes, configure and read reporting, reports, default responses, Identify, OTA "no image" |
| zed | the application skeleton: joining, sleeping, rejoining, factory reset, console, settings |

An end device needs no routing tables and only one neighbour, its parent: a full sensor is
~37 KB flash and ~4.4 KB RAM.

## Lessons from real hubs

Observed with SmartThings unless noted (Home Assistant ZHA and Zigbee2MQTT joined without trouble); the timing constants in `zb_stack.h` come from these.

- **Joining.** The app opens permit-join in 20 s windows that the hub often closes after
  6-10 s, and the hub answers only some Beacon Requests (2 of 20 at one point). So once our
  network is seen, its channel gets a beacon request about every second. The hub offers the
  network key on only 3 polls (~0.75 s); on a weak link all copies can be lost, so the key wait
  is 2 s and, while permit-join is known open, the device associates again at once.
- **Device_annce** must follow the key immediately: the hub starts the interview ~2 s after the
  key and, ~3 s after association, drops a child that stayed silent.
- **The interview is slow**: requests can be spread over minutes, and the parent holds a
  queued frame for a sleepy child only ~7.7 s. After a join or rejoin the device polls every
  250 ms for 30 s, then every second for 5 minutes.
- **APS acks** reach a sleepy child 3-4 s late (one queued frame per poll), so APS retries
  wait 4 s, and the device re-polls at once while the parent signals frame-pending.
- **MAC duplicates**: the hub retransmits even after an ACK; filter duplicates.
- **Rejoin**: the hub ignores a Rejoin Request sent from the MAC IEEE address; it answers one
  from the MAC short address with the NWK extended source (fcf 0x1209). The trust-center
  rejoin (unsecured) works the same way and brings the current network key.
- **A hub can go deaf** for about a minute while otherwise alive: the device rejoins only after
  30 s without an acknowledged poll. After a hub reboot, rejoin attempts back off (3 quick, then
  1/min for 10 min, every 5 min for an hour, then every 15 min).
- **Removing a device** in the app queues a Mgmt_Leave for the device's next poll. If the device
  was reset to factory state meanwhile, that stale Leave hits its new join seconds later. To
  re-pair: delete it in the app, let it poll and leave by itself, then add it.
- **Driver matching** (SmartThings): an unknown device pairs as a "Zigbee Thing" whose reports
  are ignored. The only generic match for a temperature sensor (HA device 0x0302) needs server
  clusters 0x0402 and 0x0405, hence the example's `SMARTTHINGS_HUMIDITY` option: a Humidity
  cluster without MeasuredValue (reads answer UNSUPPORTED_ATTRIBUTE; 0xFFFF would show as
  655 %). Other hubs don't need it, and Zigbee2MQTT is worse off with it: its generated
  definition configures reporting for every measurement cluster it finds, the humidity request
  fails, and it retries the whole configuration three times, then marks the device as failed to
  configure. ZHA just shows no humidity entity.
- **Removing a device** in ZHA sends Mgmt_Leave_req with options 0x40 (remove children), not
  0x80 (rejoin): the device must leave and stay away. Zigbee2MQTT sends 0x00.
- **Commands to a sleepy device** (Zigbee2MQTT on an EmberZNet coordinator): the parent holds a
  message for a child ~7.7 s and Zigbee2MQTT waits 15 s for the answer, so with a 60 s poll
  Remove and Reconfigure time out. The console's `p` key polls every 250 ms for 60 s; a remove
  then works, and the device announces its leave (NWK Leave, request bit 0, to 0xFFFD via the
  parent) as the spec asks, so the hub drops it even if its request timed out.
- **Zigbee2MQTT keeps a generated definition** for the model: after the device's clusters
  change, restart Zigbee2MQTT before reconfiguring or re-pairing it.
- **Radio**: at -90 dBm (the bottom of the RSSI scale) a quarter of the hub's frames arrived
  corrupted. Joining copes, but a mains-powered Zigbee router in between fixes it properly.

## Roadmap

- [x] Zigbee 3.0 join with the TCLK exchange, interview, reporting, sleep, persistence, rejoin,
      key update, trust-center rejoin; verified on SmartThings with an ATmega128RFA1.
- [x] Library layout (`src/zigbee`, `src/megarf`, `src/boards`, `src/zed`), `library.json`,
      every example built for all 7 megaRF chips in CI, generic board file, RFR2
      reduced-power receive mode, F_CPU 16/8/4/2/1 MHz.
- [x] Application API (`zed.h`): a sensor is a device description plus a short `main()`.
- [x] ATmega644RFR2 on hardware (Sparrow V): first-attempt join in 2.3 s with the TCLK exchange,
      interview, reports acknowledged, sleeps between polls. With the reduced-power modes on
      (TRX_RPC = 0xFF) the radio's random-number bits read 0, so every RFR2 board made up the
      same IEEE address: `radio_random_byte()` now turns them off while it reads.
- [ ] ATmega644RFR2 sleep current with reduced-power RX.
- [ ] A second, buyable board (e.g. Microchip ATmega256RFR2 Xplained Pro).
- [x] Home Assistant ZHA (2026.12, SONOFF ZBDongle-E): first-attempt join in 1.7 s with the
      TCLK exchange, interview, binds and reporting configured, temperature and battery shown,
      Identify works. ZHA creates no humidity entity for the cluster without MeasuredValue.
- [x] Zigbee2MQTT (2.14, SONOFF ZBDongle-E, `ember` driver): first-attempt join in 1.5 s, the
      interview, binds and reporting configured from its generated definition; Remove and
      Reconfigure with the device awake.
- [x] The SmartThings humidity-cluster workaround is a build option (`SMARTTHINGS_HUMIDITY`).
- [ ] Tuya gateways. Tuya Smart Gateway TYZB1 (Smart Life): the device joins (TCLK exchange
      included), the gateway reads its Basic attributes and descriptors and acknowledges its
      reports, but the app never lists it: the gateway only lists products Tuya's cloud knows,
      by manufacturer name and model.
- [ ] A wake-up without the console for deployed sensors (a button; a pin-change wake on RXD0
      didn't fire in power-save on the Sparrow).
- [ ] PlatformIO registry.
- [ ] Optionally: the hardware watchdog for boards whose bootloader handles it; measured sleep
      current.
