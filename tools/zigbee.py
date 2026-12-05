"""Zigbee PRO reference implementation (host side).

Crypto (AES-MMO hash, HMAC-MMO, CCM* level 5) and a decoder for
IEEE 802.15.4 MAC / Zigbee NWK / APS / ZDO / ZCL, with network-key learning
from APS Transport-Key commands. This is the oracle the firmware stack is
tested against, so keep it close to the spec and free of shortcuts.

All multi-byte fields are little-endian on the air. IEEE addresses are kept as
ints and printed big-endian (aa:bb:..), as Wireshark and Zigbee2MQTT do.
"""

from __future__ import annotations

import json
import struct
from dataclasses import dataclass, field
from pathlib import Path

from cryptography.exceptions import InvalidTag
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.ciphers.aead import AESCCM

ZB_ALLIANCE_09 = b"ZigBeeAlliance09"          # default global Trust Center link key
SEC_LEVEL_ENC_MIC32 = 5                       # nwkSecurityLevel used by every Zigbee PRO stack
MIC_LEN = 4

# --------------------------------------------------------------------------
# crypto


def aes_ecb(key: bytes, block: bytes) -> bytes:
    enc = Cipher(algorithms.AES(key), modes.ECB()).encryptor()
    return enc.update(block) + enc.finalize()


def mmo_hash(data: bytes) -> bytes:
    """Matyas-Meyer-Oseas hash over AES-128 (Zigbee spec B.6), messages < 8 KiB."""
    nbits = len(data) * 8
    if nbits >= 1 << 16:
        raise ValueError("long-message MMO padding not implemented")
    m = data + b"\x80"
    while len(m) % 16 != 14:
        m += b"\x00"
    m += nbits.to_bytes(2, "big")
    h = bytes(16)
    for i in range(0, len(m), 16):
        blk = m[i:i + 16]
        h = bytes(a ^ b for a, b in zip(aes_ecb(h, blk), blk))
    return h


def hmac_mmo(key: bytes, msg: bytes) -> bytes:
    """Keyed hash for message authentication (Zigbee spec B.1.4), block = 16 bytes."""
    ipad = bytes(k ^ 0x36 for k in key)
    opad = bytes(k ^ 0x5C for k in key)
    return mmo_hash(opad + mmo_hash(ipad + msg))


def key_transport_key(link_key: bytes) -> bytes:
    return hmac_mmo(link_key, b"\x00")


def key_load_key(link_key: bytes) -> bytes:
    return hmac_mmo(link_key, b"\x02")


def install_code_key(code_with_crc: bytes) -> bytes:
    return mmo_hash(code_with_crc)


def sec_nonce(src64: int, frame_counter: int, sec_ctrl: int) -> bytes:
    return struct.pack("<QIB", src64, frame_counter, sec_ctrl)


def ccm_decrypt(key: bytes, nonce: bytes, aad: bytes, ct_and_mic: bytes) -> bytes | None:
    try:
        return AESCCM(key, tag_length=MIC_LEN).decrypt(nonce, ct_and_mic, aad)
    except InvalidTag:
        return None


def ccm_encrypt(key: bytes, nonce: bytes, aad: bytes, pt: bytes) -> bytes:
    return AESCCM(key, tag_length=MIC_LEN).encrypt(nonce, pt, aad)


def crc16_kermit(data: bytes) -> int:
    """802.15.4 FCS: CRC-16/KERMIT, transmitted little-endian."""
    crc = 0
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0x8408 if crc & 1 else crc >> 1
    return crc


# --------------------------------------------------------------------------
# helpers


def u16(b: bytes, i: int) -> int:
    return b[i] | (b[i + 1] << 8)


def u32(b: bytes, i: int) -> int:
    return struct.unpack_from("<I", b, i)[0]


def u64(b: bytes, i: int) -> int:
    return struct.unpack_from("<Q", b, i)[0]


def eui(v: int | None) -> str:
    if v is None:
        return "?"
    return ":".join(f"{(v >> (8 * k)) & 0xFF:02x}" for k in range(7, -1, -1))


def addr_str(a) -> str:
    if a is None:
        return "-"
    if isinstance(a, tuple):              # ("64", value)
        return eui(a[1])
    return f"0x{a:04x}"


class Truncated(Exception):
    pass


def need(b: bytes, n: int):
    if len(b) < n:
        raise Truncated()


# --------------------------------------------------------------------------
# names

MAC_CMDS = {1: "AssocReq", 2: "AssocRsp", 3: "Disassoc", 4: "DataReq", 5: "PanIdConflict",
            6: "Orphan", 7: "BeaconReq", 8: "CoordRealign", 9: "GtsReq"}
ASSOC_STATUS = {0: "success", 1: "PAN at capacity", 2: "access denied"}
NWK_CMDS = {1: "RouteReq", 2: "RouteRep", 3: "NwkStatus", 4: "Leave", 5: "RouteRecord",
            6: "RejoinReq", 7: "RejoinRsp", 8: "LinkStatus", 9: "NwkReport", 10: "NwkUpdate",
            11: "EdTimeoutReq", 12: "EdTimeoutRsp", 13: "LinkPowerDelta"}
APS_CMDS = {5: "TransportKey", 6: "UpdateDevice", 7: "RemoveDevice", 8: "RequestKey",
            9: "SwitchKey", 14: "Tunnel", 15: "VerifyKey", 16: "ConfirmKey"}
KEY_TYPES = {0: "TC-master", 1: "network", 2: "app-master", 3: "app-link", 4: "TC-link"}
PROFILES = {0x0000: "ZDO", 0x0104: "HA", 0xC05E: "ZLL", 0xA1E0: "GP"}
ZDO = {0x0000: "NWK_addr", 0x0001: "IEEE_addr", 0x0002: "Node_Desc", 0x0003: "Power_Desc",
       0x0004: "Simple_Desc", 0x0005: "Active_EP", 0x0006: "Match_Desc", 0x0013: "Device_annce",
       0x0015: "System_Server_Disc", 0x001F: "Parent_annce", 0x0021: "Bind", 0x0022: "Unbind",
       0x0031: "Mgmt_Lqi", 0x0032: "Mgmt_Rtg", 0x0033: "Mgmt_Bind", 0x0034: "Mgmt_Leave",
       0x0036: "Mgmt_Permit_Joining", 0x0038: "Mgmt_NWK_Update"}
CLUSTERS = {0x0000: "Basic", 0x0001: "PowerCfg", 0x0003: "Identify", 0x0004: "Groups",
            0x0005: "Scenes", 0x0006: "OnOff", 0x0008: "Level", 0x000A: "Time", 0x0019: "OTA",
            0x0020: "PollCtrl", 0x0400: "Illuminance", 0x0402: "Temperature", 0x0403: "Pressure",
            0x0405: "Humidity", 0x0406: "Occupancy", 0x0500: "IASZone", 0x0B05: "Diagnostics",
            0x1000: "Touchlink", 0xE000: "TuyaE000", 0xE001: "TuyaE001", 0xEF00: "TuyaEF00"}
ZCL_GLOBAL = {0x00: "ReadAttr", 0x01: "ReadAttrRsp", 0x02: "WriteAttr", 0x03: "WriteAttrUndiv",
              0x04: "WriteAttrRsp", 0x05: "WriteAttrNoRsp", 0x06: "ConfigReport",
              0x07: "ConfigReportRsp", 0x08: "ReadReportCfg", 0x09: "ReadReportCfgRsp",
              0x0A: "Report", 0x0B: "DefaultRsp", 0x0C: "DiscoverAttr", 0x0D: "DiscoverAttrRsp"}
BASIC_ATTRS = {0x0000: "zclVersion", 0x0001: "appVersion", 0x0002: "stackVersion",
               0x0003: "hwVersion", 0x0004: "manufacturerName", 0x0005: "modelId",
               0x0006: "dateCode", 0x0007: "powerSource", 0x4000: "swBuildId",
               0xFFFD: "clusterRevision", 0xFFFE: "attrReportingStatus"}
ATTR_NAMES = {
    0x0000: BASIC_ATTRS,
    0x0001: {0x0020: "batteryVoltage", 0x0021: "batteryPercentRemaining"},
    0x0402: {0x0000: "measuredValue", 0x0001: "minMeasured", 0x0002: "maxMeasured"},
    0x0405: {0x0000: "measuredValue", 0x0001: "minMeasured", 0x0002: "maxMeasured"},
}
ZCL_STATUS = {0x00: "SUCCESS", 0x01: "FAILURE", 0x7E: "NOT_AUTHORIZED", 0x81: "UNSUP_CLUSTER_CMD",
              0x82: "UNSUP_GENERAL_CMD", 0x86: "UNSUPPORTED_ATTRIBUTE", 0x87: "INVALID_VALUE",
              0x88: "READ_ONLY", 0x8C: "UNREPORTABLE_ATTRIBUTE", 0xC3: "UNSUP_CLUSTER"}

# ZCL data type -> fixed size (strings handled separately)
ZCL_SIZES = {0x08: 1, 0x09: 2, 0x0A: 3, 0x0B: 4, 0x0C: 5, 0x0D: 6, 0x0E: 7, 0x0F: 8,
             0x10: 1, 0x18: 1, 0x19: 2, 0x1A: 3, 0x1B: 4, 0x1C: 5, 0x1D: 6, 0x1E: 7, 0x1F: 8,
             0x20: 1, 0x21: 2, 0x22: 3, 0x23: 4, 0x24: 5, 0x25: 6, 0x26: 7, 0x27: 8,
             0x28: 1, 0x29: 2, 0x2A: 3, 0x2B: 4, 0x2C: 5, 0x2D: 6, 0x2E: 7, 0x2F: 8,
             0x30: 1, 0x31: 2, 0x38: 2, 0x39: 4, 0x3A: 8, 0xE0: 4, 0xE1: 4, 0xE2: 4,
             0xE8: 2, 0xE9: 2, 0xEA: 4, 0xF0: 8, 0xF1: 16}


def zcl_value(t: int, b: bytes, i: int) -> tuple[str, int]:
    """Return (text, new_index). Raises Truncated / ValueError on unknown types."""
    if t in (0x41, 0x42):
        need(b, i + 1)
        n = b[i]
        need(b, i + 1 + n)
        raw = b[i + 1:i + 1 + n]
        s = repr(raw.decode("latin-1")) if t == 0x42 else raw.hex()
        return s, i + 1 + n
    if t in (0x43, 0x44):
        need(b, i + 2)
        n = u16(b, i)
        need(b, i + 2 + n)
        raw = b[i + 2:i + 2 + n]
        return (repr(raw.decode("latin-1")) if t == 0x44 else raw.hex()), i + 2 + n
    if t not in ZCL_SIZES:
        raise ValueError(f"type 0x{t:02x}")
    n = ZCL_SIZES[t]
    need(b, i + n)
    v = int.from_bytes(b[i:i + n], "little", signed=0x28 <= t <= 0x2F)
    if t == 0x10:
        s = str(bool(v))
    elif t == 0x39:
        s = f"{struct.unpack_from('<f', b, i)[0]:g}"
    elif t in (0xF0,):
        s = eui(v)
    elif 0x28 <= t <= 0x2F or 0x20 <= t <= 0x27:
        s = f"{v}"
    else:
        s = f"0x{v:0{2 * n}x}"
    return s, i + n


ZCL_TYPE_NAMES = {0x10: "bool", 0x18: "map8", 0x19: "map16", 0x20: "u8", 0x21: "u16", 0x23: "u32",
                  0x28: "i8", 0x29: "i16", 0x2B: "i32", 0x30: "enum8", 0x31: "enum16",
                  0x42: "str", 0x41: "octets", 0xE2: "utc", 0xF0: "eui64"}


def tname(t: int) -> str:
    return ZCL_TYPE_NAMES.get(t, f"t{t:02x}")


# --------------------------------------------------------------------------
# key store


@dataclass
class Keys:
    tc_link_keys: list[bytes] = field(default_factory=lambda: [ZB_ALLIANCE_09])
    nwk_keys: dict[int, bytes] = field(default_factory=dict)          # key seq -> key
    link_keys: dict[int, bytes] = field(default_factory=dict)         # device IEEE -> unique TCLK
    path: Path | None = None

    def load(self, path: Path):
        self.path = path
        if path.exists():
            d = json.loads(path.read_text())
            for s, k in d.get("nwk_keys", {}).items():
                self.nwk_keys[int(s)] = bytes.fromhex(k)
            for a, k in d.get("link_keys", {}).items():
                self.link_keys[int(a, 16)] = bytes.fromhex(k)
            for k in d.get("tc_link_keys", []):
                kb = bytes.fromhex(k)
                if kb not in self.tc_link_keys:
                    self.tc_link_keys.append(kb)

    def save(self):
        if not self.path:
            return
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self.path.write_text(json.dumps({
            "nwk_keys": {str(s): k.hex() for s, k in self.nwk_keys.items()},
            "link_keys": {f"{a:016x}": k.hex() for a, k in self.link_keys.items()},
            "tc_link_keys": [k.hex() for k in self.tc_link_keys if k != ZB_ALLIANCE_09],
        }, indent=2) + "\n")


# --------------------------------------------------------------------------
# decoder


@dataclass
class Beacon:
    channel: int
    pan: int
    src: object
    permit_join: bool
    pan_coord: bool
    stack_profile: int | None = None
    proto_ver: int | None = None
    router_cap: bool | None = None
    ed_cap: bool | None = None
    depth: int | None = None
    ext_pan: int | None = None
    update_id: int | None = None
    rssi: int = 0
    lqi: int = 0


class Decoder:
    def __init__(self, keys: Keys | None = None, verbose: bool = False):
        self.keys = keys or Keys()
        self.verbose = verbose
        self.short_to_ieee: dict[int, int] = {}
        self.beacons: dict[tuple[int, int], Beacon] = {}
        self.events: list[str] = []          # notable things (keys learned, joins)

    # ---- entry ---------------------------------------------------------
    def decode(self, psdu: bytes, crc_ok: bool = True, channel: int = 0,
               rssi: int = 0, lqi: int = 0) -> str:
        """psdu includes the 2-byte FCS. Returns a one-line summary."""
        self.events = []
        if not crc_ok:
            return f"BAD-FCS len={len(psdu)} {psdu.hex()}"
        p = psdu[:-2]
        try:
            return self._mac(p, channel, rssi, lqi)
        except Truncated:
            return f"TRUNCATED {p.hex()}"

    # ---- MAC -----------------------------------------------------------
    def _mac(self, p: bytes, channel: int, rssi: int, lqi: int) -> str:
        need(p, 3)
        fcf = u16(p, 0)
        seq = p[2]
        ftype = fcf & 7
        security = (fcf >> 3) & 1
        pending = (fcf >> 4) & 1
        ackreq = (fcf >> 5) & 1
        panc = (fcf >> 6) & 1
        dm = (fcf >> 10) & 3
        sm = (fcf >> 14) & 3
        i = 3
        dpan = dst = span = src = None
        if dm:
            need(p, i + 2)
            dpan = u16(p, i)
            i += 2
            if dm == 2:
                need(p, i + 2)
                dst = u16(p, i)
                i += 2
            elif dm == 3:
                need(p, i + 8)
                dst = ("64", u64(p, i))
                i += 8
        if sm:
            if not panc:
                need(p, i + 2)
                span = u16(p, i)
                i += 2
            else:
                span = dpan
            if sm == 2:
                need(p, i + 2)
                src = u16(p, i)
                i += 2
            elif sm == 3:
                need(p, i + 8)
                src = ("64", u64(p, i))
                i += 8

        flags = "".join(f for f, on in (("P", pending), ("A", ackreq), ("S", security)) if on)
        flags = f" [{flags}]" if flags else ""
        pan = dpan if dpan is not None else span
        hdr = f"#{seq:<3d}"

        if ftype == 2:
            return f"MAC ACK {hdr}{flags}"
        if security:
            return f"MAC {['BCN', 'DATA', 'ACK', 'CMD'][ftype & 3]} {hdr} (MAC-layer security, not Zigbee) {p[i:].hex()}"
        route = f"{addr_str(src)}->{addr_str(dst)}" + (f" pan 0x{pan:04x}" if pan is not None else "")

        if ftype == 0:
            return self._beacon(p, i, span, src, channel, rssi, lqi, hdr)
        if ftype == 3:
            need(p, i + 1)
            cmd = p[i]
            name = MAC_CMDS.get(cmd, f"cmd{cmd:02x}")
            extra = ""
            if cmd == 1 and len(p) > i + 1:
                cap = p[i + 1]
                extra = (f" cap=0x{cap:02x}({'FFD' if cap & 2 else 'RFD'},"
                         f"{'mains' if cap & 4 else 'battery'},"
                         f"{'rxOnIdle' if cap & 8 else 'sleepy'},{'allocAddr' if cap & 0x80 else ''})")
            elif cmd == 2 and len(p) >= i + 4:
                short = u16(p, i + 1)
                st = p[i + 3]
                extra = f" short=0x{short:04x} status={ASSOC_STATUS.get(st, hex(st))}"
                if isinstance(dst, tuple) and st == 0:
                    self.short_to_ieee[short] = dst[1]
                    self.events.append(f"ASSOCIATED {eui(dst[1])} -> 0x{short:04x}")
            return f"MAC CMD {hdr} {route}{flags} {name}{extra}"
        if ftype == 1:
            nwk = self._nwk(p[i:])
            return f"MAC {hdr} {route}{flags} | {nwk}"
        return f"MAC type{ftype} {hdr} {p.hex()}"

    def _beacon(self, p, i, pan, src, channel, rssi, lqi, hdr) -> str:
        need(p, i + 4)
        sf = u16(p, i)
        i += 2
        gts = p[i]
        i += 1
        if gts & 7:
            i += 1 + 3 * (gts & 7)
        need(p, i + 1)
        pas = p[i]
        i += 1 + 2 * (pas & 7) + 8 * ((pas >> 4) & 7)
        b = Beacon(channel=channel, pan=pan or 0, src=src, permit_join=bool(sf >> 15 & 1),
                   pan_coord=bool(sf >> 14 & 1), rssi=rssi, lqi=lqi)
        pl = p[i:]
        if len(pl) >= 15 and pl[0] == 0:
            b.stack_profile = pl[1] & 0x0F
            b.proto_ver = pl[1] >> 4
            b.router_cap = bool(pl[2] & 0x04)
            b.depth = (pl[2] >> 3) & 0x0F
            b.ed_cap = bool(pl[2] & 0x80)
            b.ext_pan = u64(pl, 3)
            if len(pl) >= 15:
                b.update_id = pl[14] if len(pl) > 14 else None
        self.beacons[(channel, b.pan, src if not isinstance(src, tuple) else src[1])] = b
        z = ""
        if b.ext_pan is not None:
            z = (f" zigbee prof={b.stack_profile} ver={b.proto_ver} depth={b.depth}"
                 f" router={'Y' if b.router_cap else 'n'} ed={'Y' if b.ed_cap else 'n'}"
                 f" extpan={eui(b.ext_pan)}")
        return (f"BEACON {hdr} pan 0x{b.pan:04x} from {addr_str(src)}"
                f"{' COORD' if b.pan_coord else ''} permitJoin={'YES' if b.permit_join else 'no'}{z}")

    # ---- NWK -----------------------------------------------------------
    def _nwk(self, f: bytes) -> str:
        need(f, 8)
        fcf = u16(f, 0)
        ftype = fcf & 3
        ver = (fcf >> 2) & 0x0F
        mcast = (fcf >> 8) & 1
        sec = (fcf >> 9) & 1
        srcroute = (fcf >> 10) & 1
        dext = (fcf >> 11) & 1
        sext = (fcf >> 12) & 1
        dst = u16(f, 2)
        src = u16(f, 4)
        radius = f[6]
        seq = f[7]
        i = 8
        dst64 = src64 = None
        if dext:
            need(f, i + 8)
            dst64 = u64(f, i)
            i += 8
            self.short_to_ieee.setdefault(dst, dst64)
        if sext:
            need(f, i + 8)
            src64 = u64(f, i)
            i += 8
            self.short_to_ieee[src] = src64
        if mcast:
            i += 1
        if srcroute:
            need(f, i + 2)
            i += 2 + 2 * f[i]
        if ftype == 3:
            return f"NWK inter-PAN {f.hex()}"
        head = (f"NWK {'CMD' if ftype == 1 else 'DATA'} 0x{src:04x}->0x{dst:04x} r{radius} #{seq}"
                + ("" if ver == 2 else f" v{ver}"))

        payload = f[i:]
        if sec:
            res = self._unsecure(f, i, kind="nwk", src16=src)
            if isinstance(res, str):
                return f"{head} SEC {res}"
            payload, note = res
            head += f" SEC{note}"
        if ftype == 1:
            return f"{head} | {self._nwk_cmd(payload, src)}"
        return f"{head} | {self._aps(payload, src)}"

    def _nwk_cmd(self, c: bytes, src: int) -> str:
        need(c, 1)
        cmd = c[0]
        name = NWK_CMDS.get(cmd, f"cmd{cmd:02x}")
        extra = ""
        if cmd == 8 and len(c) >= 2:
            n = c[1] & 0x1F
            links = []
            for k in range(n):
                o = 2 + 3 * k
                if o + 3 <= len(c):
                    links.append(f"0x{u16(c, o):04x}(in{c[o + 2] & 7}/out{(c[o + 2] >> 4) & 7})")
            extra = " " + " ".join(links)
        elif cmd == 4 and len(c) >= 2:
            o = c[1]
            extra = f" {'rejoin' if o & 0x20 else ''}{' request' if o & 0x40 else ''}{' children' if o & 0x80 else ''}"
        elif cmd == 11 and len(c) >= 3:
            extra = f" timeout_idx={c[1]} cfg=0x{c[2]:02x}"
        elif cmd == 12 and len(c) >= 3:
            extra = f" status={c[1]} parent_info=0x{c[2]:02x}"
        elif cmd == 6 and len(c) >= 2:
            extra = f" cap=0x{c[1]:02x}"
        elif cmd == 7 and len(c) >= 4:
            extra = f" short=0x{u16(c, 1):04x} status={c[3]}"
        elif cmd == 3 and len(c) >= 4:
            extra = f" code=0x{c[1]:02x} dest=0x{u16(c, 2):04x}"
        return name + extra

    # ---- security ------------------------------------------------------
    def _unsecure(self, frame: bytes, hdr_len: int, kind: str, src16: int | None = None,
                  outer_src64: int | None = None):
        """frame = header || aux || ciphertext || MIC. Returns (plaintext, note) or a reason str."""
        i = hdr_len
        need(frame, i + 5)
        ctrl = frame[i]
        fc = u32(frame, i + 1)
        key_id = (ctrl >> 3) & 3
        ext_nonce = (ctrl >> 5) & 1
        j = i + 5
        src64 = None
        if ext_nonce:
            need(frame, j + 8)
            src64 = u64(frame, j)
            j += 8
        key_seq = None
        if key_id == 1:
            need(frame, j + 1)
            key_seq = frame[j]
            j += 1
        if src64 is None:
            src64 = outer_src64 if outer_src64 is not None else self.short_to_ieee.get(src16)
        elif src16 is not None:
            self.short_to_ieee[src16] = src64
        if src64 is None:
            return f"fc={fc} (no source IEEE for nonce)"
        if len(frame) - j < MIC_LEN:
            raise Truncated()

        level_ctrl = (ctrl & ~0x07) | SEC_LEVEL_ENC_MIC32
        aad = bytearray(frame[:j])
        aad[i] = level_ctrl
        nonce = sec_nonce(src64, fc, level_ctrl)
        body = frame[j:]

        for label, key in self._candidate_keys(key_id, key_seq, src64):
            pt = ccm_decrypt(key, nonce, bytes(aad), body)
            if pt is not None:
                note = "" if (kind == "nwk" and key_id == 1) else f"[{label}]"
                if self.verbose:
                    note += f" fc={fc}"
                return pt, note
        kname = {0: "link", 1: f"nwk#{key_seq}", 2: "key-transport", 3: "key-load"}[key_id]
        return f"fc={fc} key={kname} from {eui(src64)} (no matching key) {body.hex()}"

    def _candidate_keys(self, key_id: int, key_seq: int | None, peer64: int):
        if key_id == 1:
            if key_seq in self.keys.nwk_keys:
                yield f"nwk#{key_seq}", self.keys.nwk_keys[key_seq]
            for s, k in self.keys.nwk_keys.items():
                if s != key_seq:
                    yield f"nwk#{s}?", k
            return
        links = []
        if peer64 in self.keys.link_keys:
            links.append(("unique-TCLK", self.keys.link_keys[peer64]))
        for k in self.keys.link_keys.values():
            links.append(("unique-TCLK?", k))
        for k in self.keys.tc_link_keys:
            links.append(("ZigBeeAlliance09" if k == ZB_ALLIANCE_09 else "TCLK", k))
        for label, lk in links:
            if key_id == 0:
                yield label, lk
            elif key_id == 2:
                yield f"KTK({label})", key_transport_key(lk)
            elif key_id == 3:
                yield f"KLK({label})", key_load_key(lk)

    # ---- APS -----------------------------------------------------------
    def _aps(self, a: bytes, nwk_src: int) -> str:
        need(a, 2)
        fcf = a[0]
        ftype = fcf & 3
        dmode = (fcf >> 2) & 3
        ackfmt = (fcf >> 4) & 1
        sec = (fcf >> 5) & 1
        ackreq = (fcf >> 6) & 1
        exth = (fcf >> 7) & 1
        i = 1
        dst_ep = group = cluster = profile = src_ep = None
        if ftype == 0 or (ftype == 2 and not ackfmt):
            if dmode == 3:
                need(a, i + 2)
                group = u16(a, i)
                i += 2
            else:
                need(a, i + 1)
                dst_ep = a[i]
                i += 1
            need(a, i + 5)
            cluster = u16(a, i)
            profile = u16(a, i + 2)
            src_ep = a[i + 4]
            i += 5
        need(a, i + 1)
        counter = a[i]
        i += 1
        if exth:
            need(a, i + 1)
            frag = a[i] & 3
            i += 1
            if frag:
                i += 1
                if ftype == 2:
                    i += 1
        tag = ["DATA", "CMD", "ACK", "INTERPAN"][ftype] + (" ackreq" if ackreq else "")
        where = ""
        if cluster is not None:
            to = f"grp 0x{group:04x}" if group is not None else f"ep{dst_ep}"
            where = (f" {PROFILES.get(profile, f'0x{profile:04x}')} ep{src_ep}->{to} "
                     f"{self._cluster_name(profile, cluster)}")
        head = f"APS {tag} #{counter}{where}"
        payload = a[i:]
        if sec:
            res = self._unsecure(a, i, kind="aps", src16=nwk_src)
            if isinstance(res, str):
                return f"{head} APS-SEC {res}"
            payload, note = res
            head += f" APS-SEC{note}"
        if ftype == 2:
            return head
        if ftype == 1:
            return f"{head} | {self._aps_cmd(payload)}"
        if profile == 0x0000:
            return f"{head} | {self._zdo(cluster, payload, nwk_src)}"
        return f"{head} | {self._zcl(cluster, payload)}"

    @staticmethod
    def _cluster_name(profile, cluster):
        if profile == 0x0000:
            base = ZDO.get(cluster & 0x7FFF, f"0x{cluster:04x}")
            return base + ("_rsp" if cluster & 0x8000 else ("" if cluster == 0x0013 else "_req"))
        return CLUSTERS.get(cluster, f"cluster 0x{cluster:04x}")

    def _aps_cmd(self, c: bytes) -> str:
        need(c, 1)
        cmd = c[0]
        name = APS_CMDS.get(cmd, f"cmd{cmd:02x}")
        if cmd == 5 and len(c) >= 2:
            kt = c[1]
            kname = KEY_TYPES.get(kt, str(kt))
            if kt == 1 and len(c) >= 2 + 16 + 1 + 16:
                key = c[2:18]
                seq = c[18]
                dst64 = u64(c, 19)
                src64 = u64(c, 27)
                new = self.keys.nwk_keys.get(seq) != key
                self.keys.nwk_keys[seq] = key
                if new:
                    self.keys.save()
                    self.events.append(f"LEARNED NETWORK KEY #{seq}: {key.hex()}")
                return (f"{name} {kname} key={key.hex()} seq={seq} "
                        f"dst={eui(dst64)} src(TC)={eui(src64)}")
            if kt == 4 and len(c) >= 2 + 16 + 16:
                key = c[2:18]
                dst64 = u64(c, 18)
                src64 = u64(c, 26)
                if self.keys.link_keys.get(dst64) != key:
                    self.keys.link_keys[dst64] = key
                    self.keys.save()
                    self.events.append(f"LEARNED UNIQUE TCLK for {eui(dst64)}: {key.hex()}")
                return f"{name} {kname} key={key.hex()} dst={eui(dst64)} src(TC)={eui(src64)}"
            return f"{name} {kname} {c[2:].hex()}"
        if cmd == 6 and len(c) >= 12:
            dev64 = u64(c, 1)
            dev16 = u16(c, 9)
            self.short_to_ieee[dev16] = dev64
            st = {0: "secured rejoin", 1: "unsecured join", 2: "left", 3: "TC rejoin"}.get(c[11], c[11])
            return f"{name} {eui(dev64)} 0x{dev16:04x} {st}"
        if cmd == 8 and len(c) >= 2:
            return f"{name} type={KEY_TYPES.get(c[1], c[1])}" + (f" partner={eui(u64(c, 2))}" if c[1] == 2 and len(c) >= 10 else "")
        if cmd == 15 and len(c) >= 26:
            return f"{name} type={KEY_TYPES.get(c[1], c[1])} src={eui(u64(c, 2))} hash={c[10:26].hex()}"
        if cmd == 16 and len(c) >= 11:
            return f"{name} status={c[1]} type={KEY_TYPES.get(c[2], c[2])} dst={eui(u64(c, 3))}"
        return f"{name} {c[1:].hex()}"

    # ---- ZDO -----------------------------------------------------------
    def _zdo(self, cluster: int, z: bytes, nwk_src: int) -> str:
        need(z, 1)
        tsn = z[0]
        b = z[1:]
        name = self._cluster_name(0, cluster)
        out = f"ZDO {name} tsn={tsn}"
        try:
            if cluster == 0x0013:
                short, ieee, cap = u16(b, 0), u64(b, 2), b[10]
                self.short_to_ieee[short] = ieee
                return f"{out} 0x{short:04x} {eui(ieee)} cap=0x{cap:02x}"
            if cluster in (0x0002, 0x0005, 0x0003):
                return f"{out} nwk=0x{u16(b, 0):04x}"
            if cluster == 0x0004:
                return f"{out} nwk=0x{u16(b, 0):04x} ep={b[2]}"
            if cluster == 0x8002:
                st, nwk = b[0], u16(b, 1)
                if st:
                    return f"{out} status=0x{st:02x}"
                nd = b[3:]
                lt = ["coordinator", "router", "end-device"][nd[0] & 7] if (nd[0] & 7) < 3 else nd[0] & 7
                return (f"{out} nwk=0x{nwk:04x} type={lt} macCap=0x{nd[2]:02x} mfr=0x{u16(nd, 3):04x} "
                        f"maxBuf={nd[5]} maxIn={u16(nd, 6)} serverMask=0x{u16(nd, 8):04x} "
                        f"maxOut={u16(nd, 10)} descCap=0x{nd[12]:02x}")
            if cluster == 0x8005:
                st, nwk, n = b[0], u16(b, 1), b[3]
                return f"{out} status={st} nwk=0x{nwk:04x} eps={list(b[4:4 + n])}"
            if cluster == 0x8004:
                st, nwk = b[0], u16(b, 1)
                if st:
                    return f"{out} status=0x{st:02x}"
                sd = b[4:]
                ep, prof, dev, ver = sd[0], u16(sd, 1), u16(sd, 3), sd[5]
                k = 6
                nin = sd[k]
                k += 1
                cin = [u16(sd, k + 2 * x) for x in range(nin)]
                k += 2 * nin
                nout = sd[k]
                k += 1
                cout = [u16(sd, k + 2 * x) for x in range(nout)]
                fmt = lambda cl: ",".join(f"0x{c:04x}" for c in cl)
                return (f"{out} ep={ep} profile=0x{prof:04x} device=0x{dev:04x} v{ver} "
                        f"in=[{fmt(cin)}] out=[{fmt(cout)}]")
            if cluster in (0x0021, 0x0022):
                s64, sep, cl, mode = u64(b, 0), b[8], u16(b, 9), b[11]
                tgt = f"grp 0x{u16(b, 12):04x}" if mode == 1 else f"{eui(u64(b, 12))} ep{b[20]}"
                return f"{out} {eui(s64)} ep{sep} {CLUSTERS.get(cl, hex(cl))} -> {tgt}"
            if cluster & 0x8000 and len(b) >= 1:
                return f"{out} status=0x{b[0]:02x} {b[1:].hex()}"
            if cluster == 0x0036:
                return f"{out} duration={b[0]}s tcSig={b[1]}"
        except (IndexError, struct.error):
            pass
        return f"{out} {b.hex()}"

    # ---- ZCL -----------------------------------------------------------
    def _zcl(self, cluster: int, z: bytes) -> str:
        need(z, 3)
        fc = z[0]
        ftype = fc & 3
        mfr = (fc >> 2) & 1
        to_client = (fc >> 3) & 1
        ddr = (fc >> 4) & 1
        i = 1
        mcode = None
        if mfr:
            need(z, i + 2)
            mcode = u16(z, i)
            i += 2
        need(z, i + 2)
        tsn, cmd = z[i], z[i + 1]
        i += 2
        b = z[i:]
        dirs = "S->C" if to_client else "C->S"
        m = f" mfr=0x{mcode:04x}" if mcode is not None else ""
        if ftype == 1:
            if cluster == 0xEF00:
                return f"ZCL {dirs} tsn={tsn}{m} Tuya cmd=0x{cmd:02x} {self._tuya_dp(b)}"
            return f"ZCL {dirs} tsn={tsn}{m} cluster-cmd 0x{cmd:02x} {b.hex()}"
        name = ZCL_GLOBAL.get(cmd, f"global 0x{cmd:02x}")
        head = f"ZCL {dirs} tsn={tsn}{m}{' noDefRsp' if ddr else ''} {name}"
        try:
            return f"{head} {self._zcl_global(cluster, cmd, b)}"
        except (Truncated, ValueError, IndexError, struct.error) as e:
            return f"{head} {b.hex()} ({e.__class__.__name__} {e})"

    def _attr(self, cluster, aid):
        n = ATTR_NAMES.get(cluster, {}).get(aid)
        return f"{n}(0x{aid:04x})" if n else f"0x{aid:04x}"

    def _zcl_global(self, cluster: int, cmd: int, b: bytes) -> str:
        parts = []
        i = 0
        if cmd == 0x00:
            while i + 2 <= len(b):
                parts.append(self._attr(cluster, u16(b, i)))
                i += 2
        elif cmd == 0x01:
            while i + 3 <= len(b):
                aid, st = u16(b, i), b[i + 2]
                i += 3
                if st:
                    parts.append(f"{self._attr(cluster, aid)}={ZCL_STATUS.get(st, hex(st))}")
                    continue
                t = b[i]
                v, i = zcl_value(t, b, i + 1)
                parts.append(f"{self._attr(cluster, aid)}:{tname(t)}={v}")
        elif cmd in (0x0A, 0x02, 0x03, 0x05):
            while i + 3 <= len(b):
                aid, t = u16(b, i), b[i + 2]
                v, i = zcl_value(t, b, i + 3)
                parts.append(f"{self._attr(cluster, aid)}:{tname(t)}={v}")
        elif cmd == 0x04:
            while i < len(b):
                st = b[i]
                i += 1
                if st and i + 2 <= len(b):
                    parts.append(f"0x{u16(b, i):04x}={ZCL_STATUS.get(st, hex(st))}")
                    i += 2
                else:
                    parts.append(ZCL_STATUS.get(st, hex(st)))
        elif cmd == 0x06:
            while i + 3 <= len(b):
                d, aid = b[i], u16(b, i + 1)
                i += 3
                if d == 0:
                    t, mn, mx = b[i], u16(b, i + 1), u16(b, i + 3)
                    i += 5
                    ch = ""
                    analog = (0x20 <= t <= 0x2F) or (0x38 <= t <= 0x3A) or (0xE0 <= t <= 0xE2)
                    if analog:
                        ch, i = zcl_value(t, b, i)
                        ch = f" change={ch}"
                    parts.append(f"{self._attr(cluster, aid)}:{tname(t)} min={mn}s max={mx}s{ch}")
                else:
                    parts.append(f"{self._attr(cluster, aid)} timeout={u16(b, i)}s")
                    i += 2
        elif cmd == 0x07:
            while i < len(b):
                st = b[i]
                if i + 4 <= len(b):
                    parts.append(f"{ZCL_STATUS.get(st, hex(st))} dir={b[i + 1]} {self._attr(cluster, u16(b, i + 2))}")
                    i += 4
                else:
                    parts.append(ZCL_STATUS.get(st, hex(st)))
                    i += 1
        elif cmd == 0x0B:
            parts.append(f"cmd=0x{b[0]:02x} status={ZCL_STATUS.get(b[1], hex(b[1]))}")
            i = 2
        elif cmd == 0x0C:
            parts.append(f"start=0x{u16(b, 0):04x} max={b[2]}")
            i = 3
        elif cmd == 0x0D:
            parts.append(f"complete={b[0]}")
            i = 1
            while i + 3 <= len(b):
                parts.append(f"{self._attr(cluster, u16(b, i))}:{tname(b[i + 2])}")
                i += 3
        else:
            return b.hex()
        rest = f" +{b[i:].hex()}" if i < len(b) else ""
        return " ".join(parts) + rest

    @staticmethod
    def _tuya_dp(b: bytes) -> str:
        if len(b) < 2:
            return b.hex()
        out = [f"seq={int.from_bytes(b[0:2], 'big')}"]
        i = 2
        while i + 4 <= len(b):
            dp, t, n = b[i], b[i + 1], int.from_bytes(b[i + 2:i + 4], "big")
            v = b[i + 4:i + 4 + n]
            if t in (0x02,) and n == 4:
                vs = str(int.from_bytes(v, "big", signed=True))
            elif t in (0x01, 0x04) and n == 1:
                vs = str(v[0])
            else:
                vs = v.hex()
            out.append(f"dp{dp}(t{t})={vs}")
            i += 4 + n
        return " ".join(out)
