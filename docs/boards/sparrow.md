# Sparrow boards

The Sparrow is the author's own board; only a few were made. avr-zigbee was developed on it.
Schematics and board files (Eagle) are in [sparrow-v4.2/](sparrow-v4.2/) and [sparrow-v/](sparrow-v/),
with pin tables in their `PINOUT.md`.

| | Sparrow v4.2 (`BOARD_SPARROW_V42`) | Sparrow V (`BOARD_SPARROW_V`) |
|---|---|---|
| MCU | ATmega128RFA1 (128 KB flash, 16 KB RAM, 4 KB EEPROM) | ATmega644RFR2 (64 KB flash, 8 KB RAM, 2 KB EEPROM) |
| Clocks | 16 MHz + 32.768 kHz crystals | same |
| Console | FT231XS USB-serial on USART0 (PE0/PE1), DTR auto-reset | same |
| LED | D10 = PB6, active high | PB7, active high |
| Power | USB → NCP1117 3.3 V; battery → TLV61225 boost → 3.3 V | same |
| Sensors | none on board | none |
| Bootloader | ATmegaBOOT (stk500v1) at 57600 | same |
| Firmware | `pio run -e zed`, `-e sniffer`, `-e crypto_test` | `pio run -e zed_v`, `-e sniffer_v` |

Upload: `pio run -e zed -t upload --upload-port /dev/cu.usbserial-XXXX` (opening the port resets
the board into the bootloader).

## Console and USB

The FT231X runs from USB only and drives its TXD (the MCU's PE0) high when idle. Without USB,
PE0 sits near ground (the unpowered chip's clamp diodes), and anything driven high on PE1 leaks
into the FT231X. So `board_console_present()` checks PE0, and without USB `board_console_park()`
drives PE1 low and powers USART0 down; the firmware then runs without a console.

The console can't wake the board: it stays awake for 30 s after boot and 30 s after each key,
then sleeps and ignores input. Reopen the port to reset it and talk to it again.

## Battery

The battery level can't be measured: the cell isn't wired to any MCU pin, and the boost converter
regulates the 3.3 V rail. The transceiver's supply monitor (BATMON) watches that rail instead.
When it dips below 3.0 V in 3 separate 10 s windows, the boost converter can no longer hold the
rail up from the cell (about 1.0 V on an alkaline cell), and the sensor reports 10 % instead of
100 %. That report ignores the hub's minimum interval; the alarm is latched until reset, and every
join or resume reports the battery state again, so a battery swap clears it in the app. `b` on the
console tests it (it raises the threshold above the rail). For a real level, wire the battery +
clip to A0 (PF0).

## Low power notes

- The brown-out detector can't be switched off in sleep on this chip. The boards ship with efuse
  0xF6 (BODLEVEL 1.8 V); for the lowest sleep current program BODLEVEL = 111 (BOD off). `i` on the
  console prints the fuses.
- The hardware watchdog can't be used: ATmegaBOOT doesn't clear it after a watchdog reset, so the
  board would reset-loop inside the bootloader. The firmware uses a software watchdog on Timer2.
- The radio link from a hub on the other side of a house can be marginal (the hub's frames arrive
  at the bottom of the RSSI scale, ≤ -90 dBm, with ~27 % corrupted). Joining retries quickly to
  cope; a mains-powered Zigbee router (e.g. a smart plug) in between fixes it properly.

## Many boards

Every board makes up its own IEEE address on first start (kept in EEPROM, so reflashing keeps it;
the frame counter and temperature offset are per board too). Pair them one at a time: power one
board, add it in the app, and rename it there at once. Record it:

```sh
python3 tools/boards.py /dev/cu.usbserial-XXXXXXXX kitchen   # resets the board, reads IEEE/state/offset
python3 tools/boards.py --list                                # captures/boards.csv
```

The port name holds the FT231X serial number, which stays with the board. The script won't touch a
port another program has open (the sniffer, a console).

## Sniffing

```sh
# flash one board as the sniffer
pio run -e sniffer -t upload --upload-port /dev/cu.usbserial-XXXX

# 1. find the hub: channel, PAN id, extended PAN id
python3 tools/sniff.py -p /dev/cu.usbserial-XXXX --scan

# 2. capture on that channel
python3 tools/sniff.py -p /dev/cu.usbserial-XXXX -c <channel>
```

While step 2 runs, put the sniffer within a couple of metres of the hub and the device, open
joining in the hub's app (SmartThings: **Add device**), and factory-reset the device so it pairs.
A `*** LEARNED NETWORK KEY` line appears when the hub sends the key to the device; from then on
all traffic is decrypted. The pcap lands in `captures/` and the key in `captures/keys.json`, so
older captures can be decoded again with `python3 tools/sniff.py --read captures/<file>.pcap`.
Type `c <ch>`, `s`, `h <ms>`, `e` (energy scan) or `i` while it runs to send commands to the
sniffer. The LED toggles for every captured frame.

Wireshark:

```sh
python3 tools/sniff.py -p /dev/cu.usbserial-XXXX -c <ch> -w - \
  | /Applications/Wireshark.app/Contents/MacOS/Wireshark -k -i -
```

In Preferences → Protocols → ZigBee set Security Level *AES-128 Encryption, 32-bit Integrity
Protection* and add the key `5A:69:67:42:65:65:41:6C:6C:69:61:6E:63:65:30:39` (ZigBeeAlliance09,
byte order Normal); Wireshark then also learns the network key from the Transport-Key frame.

The console runs at 115200, which is +2.1 % off at 16 MHz and usually fine. If status lines show
`dropped=` or the output is garbled, add `-DSNIFFER_BAUD=250000UL` to `[env:sniffer]` and run
`sniff.py -b 250000` (250000 and 500000 divide exactly; the FT231X supports them).
