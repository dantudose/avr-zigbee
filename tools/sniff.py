#!/usr/bin/env python3
"""Host side of the Sparrow 802.15.4 / Zigbee sniffer.

  # find the Zigbee network(s) around you
  python3 tools/sniff.py -p /dev/cu.usbserial-XXXX --scan

  # capture one channel, decode live, save pcap (captures/ by default)
  python3 tools/sniff.py -p /dev/cu.usbserial-XXXX -c 15

  # live in Wireshark
  python3 tools/sniff.py -p /dev/cu.usbserial-XXXX -c 15 -w - \
      | /Applications/Wireshark.app/Contents/MacOS/Wireshark -k -i -

  # decode a saved capture again (e.g. after learning the network key)
  python3 tools/sniff.py --read captures/join.pcap

While running you can type device commands: c <ch>, s, h <ms>, e, i.
Learned keys are kept in captures/keys.json.
"""

from __future__ import annotations

import argparse
import datetime as dt
import os
import select
import struct
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from zigbee import Decoder, Keys, eui  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
PKT_FRAME, PKT_LOG, PKT_STATUS, PKT_SCAN_DONE, PKT_ED = 1, 2, 3, 4, 5
SLIP_END, SLIP_ESC, SLIP_ESC_END, SLIP_ESC_ESC = 0xC0, 0xDB, 0xDC, 0xDD

LINKTYPE_IEEE802_15_4_WITHFCS = 195
LINKTYPE_IEEE802_15_4_NOFCS = 230
LINKTYPE_IEEE802_15_4_TAP = 283


# --------------------------------------------------------------------------
# pcap

class PcapWriter:
    def __init__(self, fh):
        self.fh = fh
        fh.write(struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 65535, LINKTYPE_IEEE802_15_4_TAP))
        fh.flush()

    def write(self, ts: float, psdu: bytes, channel: int, rssi: int, lqi: int):
        tlvs = b"".join([
            struct.pack("<HHB3x", 0, 1, 1),               # FCS type: 16-bit CRC
            struct.pack("<HHf", 1, 4, float(rssi)),       # RSS dBm
            struct.pack("<HHHBx", 3, 3, channel, 0),      # channel, page 0
            struct.pack("<HHB3x", 10, 1, lqi),            # LQI
        ])
        hdr = struct.pack("<BBH", 0, 0, 4 + len(tlvs)) + tlvs
        rec = hdr + psdu
        sec = int(ts)
        self.fh.write(struct.pack("<IIII", sec, int((ts - sec) * 1e6), len(rec), len(rec)) + rec)
        self.fh.flush()


def read_pcap(path: Path):
    """Yield (ts, psdu_with_fcs_or_None, channel, rssi, lqi, has_fcs)."""
    data = path.read_bytes()
    magic = struct.unpack_from("<I", data, 0)[0]
    if magic == 0xA1B2C3D4:
        e, nano = "<", False
    elif magic == 0xD4C3B2A1:
        e, nano = ">", False
    elif magic == 0xA1B23C4D:
        e, nano = "<", True
    else:
        raise SystemExit(f"{path}: not a classic pcap (save as 'pcap', not pcapng)")
    linktype = struct.unpack_from(e + "I", data, 20)[0]
    off = 24
    while off + 16 <= len(data):
        s, frac, incl, _ = struct.unpack_from(e + "IIII", data, off)
        off += 16
        rec = data[off:off + incl]
        off += incl
        ts = s + frac / (1e9 if nano else 1e6)
        ch, rssi, lqi = 0, 0, 0
        if linktype == LINKTYPE_IEEE802_15_4_TAP:
            hl = struct.unpack_from("<H", rec, 2)[0]
            j = 4
            while j + 4 <= hl:
                t, ln = struct.unpack_from("<HH", rec, j)
                v = rec[j + 4:j + 4 + ln]
                if t == 1:
                    rssi = int(struct.unpack("<f", v)[0])
                elif t == 3:
                    ch = struct.unpack_from("<H", v)[0]
                elif t == 10:
                    lqi = v[0]
                j += 4 + ((ln + 3) & ~3)
            yield ts, rec[hl:], ch, rssi, lqi, True
        elif linktype == LINKTYPE_IEEE802_15_4_WITHFCS:
            yield ts, rec, ch, rssi, lqi, True
        elif linktype == LINKTYPE_IEEE802_15_4_NOFCS:
            yield ts, rec + b"\0\0", ch, rssi, lqi, False
        else:
            raise SystemExit(f"{path}: unsupported linktype {linktype}")


# --------------------------------------------------------------------------
# output


class Console:
    def __init__(self, to_stderr: bool, quiet_acks: bool, pan: int | None):
        self.out = sys.stderr if to_stderr else sys.stdout
        self.quiet_acks = quiet_acks
        self.pan = pan
        self.t0 = None

    def frame(self, ts: float, ch: int, rssi: int, line: str, events):
        if self.t0 is None:
            self.t0 = ts
        if self.quiet_acks and line.startswith("MAC ACK"):
            return
        if self.pan is not None and f"pan 0x{self.pan:04x}" not in line and not line.startswith("MAC ACK"):
            return
        print(f"{ts - self.t0:9.3f} ch{ch:<2d} {rssi:4d}dBm  {line}", file=self.out, flush=True)
        for ev in events:
            print(f"          *** {ev}", file=self.out, flush=True)

    def info(self, msg: str):
        print(f"# {msg}", file=self.out, flush=True)


def print_beacons(con: Console, dec: Decoder):
    if not dec.beacons:
        con.info("no beacons heard (is the coordinator powered and on 2.4 GHz?)")
        return
    con.info("ch  PAN     from     permitJoin  router ED   depth  RSSI  extPAN")
    for b in sorted(dec.beacons.values(), key=lambda b: (b.channel, b.pan)):
        src = b.src if isinstance(b.src, int) else 0
        con.info(f"{b.channel:<3d} 0x{b.pan:04x}  0x{src:04x}   {'YES' if b.permit_join else 'no ':<10s}  "
                 f"{'Y' if b.router_cap else 'n':<6s} {'Y' if b.ed_cap else 'n':<4s} "
                 f"{b.depth if b.depth is not None else '?':<6} {b.rssi:<5d} {eui(b.ext_pan)}")


# --------------------------------------------------------------------------
# live


def slip_packets(ser):
    buf = bytearray()
    esc = False
    while True:
        chunk = ser.read(ser.in_waiting or 1)
        for c in chunk:
            if c == SLIP_END:
                if buf:
                    yield bytes(buf)
                buf.clear()
                esc = False
            elif esc:
                buf.append(SLIP_END if c == SLIP_ESC_END else SLIP_ESC if c == SLIP_ESC_ESC else c)
                esc = False
            elif c == SLIP_ESC:
                esc = True
            else:
                buf.append(c)
                if len(buf) > 300:          # noise / wrong baud
                    buf.clear()


def stdin_commands(ser, con: Console):
    if not sys.stdin.isatty():
        return
    while True:
        r, _, _ = select.select([sys.stdin], [], [], 0.5)
        if r:
            line = sys.stdin.readline()
            if not line:
                return
            ser.write(line.strip().encode() + b"\n")


def live(args, dec: Decoder, con: Console):
    import serial  # pyserial

    ser = serial.Serial(args.port, args.baud, timeout=0.2)
    con.info(f"opened {args.port} @ {args.baud}")

    pcap_fh = None
    if args.write == "-":
        pcap_fh = sys.stdout.buffer
    else:
        path = Path(args.write) if args.write else ROOT / "captures" / f"sniff-{dt.datetime.now():%Y%m%d-%H%M%S}.pcap"
        path.parent.mkdir(parents=True, exist_ok=True)
        pcap_fh = open(path, "wb")
        con.info(f"writing {path}")
    pcap = PcapWriter(pcap_fh)

    pending = []
    if args.channel:
        pending.append(f"c {args.channel}")
    if args.ed:
        pending.append("e")
    if args.scan:
        pending.append("s")
    if args.hop:
        pending.append(f"h {args.hop}")
    started = time.time()
    hello = False

    threading.Thread(target=stdin_commands, args=(ser, con), daemon=True).start()

    base_wall = None
    last_dev = None
    wraps = 0
    for pkt in slip_packets(ser):
        if not hello and (pkt[0] in (PKT_STATUS, PKT_LOG) or time.time() - started > 3):
            hello = True
            for cmd in pending:
                ser.write(cmd.encode() + b"\n")
                time.sleep(0.05)
        t = pkt[0]
        if t == PKT_FRAME and len(pkt) >= 11:
            dev_us, ch, rssi, lqi, flags = struct.unpack_from("<IBbBB", pkt, 1)
            psdu = pkt[9:]
            if last_dev is not None and dev_us < last_dev and last_dev - dev_us > 1 << 31:
                wraps += 1
            last_dev = dev_us
            dev_s = (dev_us + (wraps << 32)) / 1e6
            if base_wall is None:
                base_wall = time.time() - dev_s
            ts = base_wall + dev_s
            pcap.write(ts, psdu, ch, rssi, lqi)
            line = dec.decode(psdu, crc_ok=bool(flags & 1), channel=ch, rssi=rssi, lqi=lqi)
            con.frame(ts, ch, rssi, line, dec.events)
        elif t == PKT_LOG:
            con.info("dev: " + pkt[1:].decode(errors="replace"))
        elif t == PKT_STATUS and len(pkt) >= 9:
            ch, mode, dropped, up = struct.unpack_from("<BBHI", pkt, 1)
            if args.verbose or dropped:
                con.info(f"status ch={ch} {'hop' if mode else 'fixed'} dropped={dropped} up={up / 1000:.0f}s")
        elif t == PKT_SCAN_DONE:
            print_beacons(con, dec)
            if args.scan and not args.channel and not args.hop:
                return
        elif t == PKT_ED and len(pkt) >= 17:
            lv = struct.unpack_from("<16b", pkt, 1)
            con.info("energy (dBm) " + "  ".join(f"{11 + k}:{v}" for k, v in enumerate(lv)))


def offline(args, dec: Decoder, con: Console):
    for ts, psdu, ch, rssi, lqi, _ in read_pcap(Path(args.read)):
        line = dec.decode(psdu, True, ch, rssi, lqi)
        con.frame(ts, ch, rssi, line, dec.events)
    if dec.beacons:
        print_beacons(con, dec)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-p", "--port", help="serial port, e.g. /dev/cu.usbserial-XXXX")
    ap.add_argument("-b", "--baud", type=int, default=115200)
    ap.add_argument("-c", "--channel", type=int, help="fix channel 11..26")
    ap.add_argument("--scan", action="store_true", help="active beacon scan of all channels")
    ap.add_argument("--hop", type=int, metavar="MS", help="hop channels with MS dwell")
    ap.add_argument("--ed", action="store_true", help="energy scan of all channels")
    ap.add_argument("-w", "--write", help="pcap output file, '-' for stdout (Wireshark pipe)")
    ap.add_argument("--read", help="decode an existing pcap instead of a live port")
    ap.add_argument("--key", action="append", default=[], help="network key hex (repeatable)")
    ap.add_argument("--tclk", action="append", default=[], help="extra TC link key hex")
    ap.add_argument("--keys-file", default=str(ROOT / "captures" / "keys.json"))
    ap.add_argument("--pan", type=lambda s: int(s, 0), help="only show this PAN id")
    ap.add_argument("--acks", action="store_true", help="show MAC ACKs")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    keys = Keys()
    keys.load(Path(args.keys_file))
    for k in args.key:
        keys.nwk_keys.setdefault(len(keys.nwk_keys) + 100, bytes.fromhex(k.replace(":", "")))
    for k in args.tclk:
        keys.tc_link_keys.append(bytes.fromhex(k.replace(":", "")))
    dec = Decoder(keys, verbose=args.verbose)
    con = Console(to_stderr=(args.write == "-"), quiet_acks=not args.acks, pan=args.pan)
    if keys.nwk_keys:
        con.info(f"known network keys: {len(keys.nwk_keys)}")

    try:
        if args.read:
            offline(args, dec, con)
        elif args.port:
            live(args, dec, con)
        else:
            ap.error("need --port or --read")
    except KeyboardInterrupt:
        pass
    except BrokenPipeError:
        os._exit(0)


if __name__ == "__main__":
    main()
