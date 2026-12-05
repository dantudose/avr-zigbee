#!/usr/bin/env python3
"""Self-tests for tools/zigbee.py. Run: python3 tools/test_zigbee.py"""

import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import zigbee as z  # noqa: E402


def fcs(b: bytes) -> bytes:
    return b + struct.pack("<H", z.crc16_kermit(b))


def test_mmo_install_code():
    # Silicon Labs AN1089 example: install code + CRC -> link key
    ic = bytes.fromhex("83FED3407A939723A5C639B26916D505C3B5")
    assert z.install_code_key(ic).hex().upper() == "66B6900981E1EE3CA4206B6B861C02BB"


def test_crc():
    # 802.15.4 ACK frame 02 00 seq=0x56 has FCS bytes 0x23 0x45? -> check against known CRC/KERMIT vector
    assert z.crc16_kermit(b"123456789") == 0x2189


TC64 = 0x00124B0001020304       # trust center IEEE
DEV64 = 0xA4C1380506070809      # joining device IEEE
NWK_KEY = bytes.fromhex("01030507090b0d0f00020406080a0c0d")


def secure(key: bytes, header: bytes, ctrl_ota: int, fc: int, src64: int, key_seq, payload: bytes):
    aux = bytes([ctrl_ota]) + struct.pack("<I", fc) + struct.pack("<Q", src64)
    if key_seq is not None:
        aux += bytes([key_seq])
    lvl = (ctrl_ota & ~7) | 5
    aad = header + bytes([lvl]) + aux[1:]
    ct = z.ccm_encrypt(key, z.sec_nonce(src64, fc, lvl), aad, payload)
    return header + aux + ct


def mac_data(dst16: int, src16: int, pan: int, nwk: bytes, seq=1) -> bytes:
    return fcs(struct.pack("<HBHHH", 0x8861, seq, pan, dst16, src16) + nwk)


def test_transport_key_then_nwk_decrypt():
    dec = z.Decoder(z.Keys())
    # --- APS Transport-Key (network key), APS secured with key-transport key, NWK unsecured
    tk_payload = bytes([0x05, 0x01]) + NWK_KEY + bytes([0]) + struct.pack("<QQ", DEV64, TC64)
    aps_hdr = bytes([0x21, 0x42])                        # cmd frame, security, counter 0x42
    aps = secure(z.key_transport_key(z.ZB_ALLIANCE_09), aps_hdr, 0x10 | 0x20, 7, TC64, None, tk_payload)
    nwk_hdr = struct.pack("<HHHBB", 0x0008, 0x1234, 0x0000, 30, 9)   # data, v2, no security
    line = dec.decode(mac_data(0x1234, 0x0000, 0xBEEF, nwk_hdr + aps))
    assert "TransportKey network key=" + NWK_KEY.hex() in line, line
    assert dec.keys.nwk_keys[0] == NWK_KEY
    assert any("LEARNED NETWORK KEY" in e for e in dec.events)

    # --- NWK-secured ZCL temperature report from the device
    zcl = bytes([0x18, 0x05, 0x0A]) + struct.pack("<HBh", 0x0000, 0x29, 2345)
    aps_data = bytes([0x00, 0x01]) + struct.pack("<HH", 0x0402, 0x0104) + bytes([0x01, 0x10]) + zcl
    nwk_hdr = struct.pack("<HHHBB", 0x0208 | 0x1000, 0x0000, 0x1234, 30, 10) + struct.pack("<Q", DEV64)
    frame = secure(NWK_KEY, nwk_hdr, 0x08 | 0x20, 1000, DEV64, 0, aps_data)
    line = dec.decode(mac_data(0x0000, 0x1234, 0xBEEF, frame, seq=2))
    assert "Temperature" in line and "measuredValue(0x0000):i16=2345" in line, line

    # --- tampered MIC must not decrypt
    bad = bytearray(mac_data(0x0000, 0x1234, 0xBEEF, frame, seq=3))
    bad[-3] ^= 1
    bad = fcs(bytes(bad[:-2]))
    assert "no matching key" in dec.decode(bad)


def test_beacon():
    dec = z.Decoder()
    sf = 0x0FFF | (1 << 14) | (1 << 15)
    pl = bytes([0x00, 0x22, 0x84]) + struct.pack("<Q", 0xDDDDDDDDDDDDDDDD) + b"\xff\xff\xff\x00"
    b = fcs(struct.pack("<HBHH", 0x8000, 7, 0x1A62, 0x0000) + struct.pack("<H", sf) + b"\x00\x00" + pl)
    line = dec.decode(b, channel=15)
    assert "permitJoin=YES" in line and "pan 0x1a62" in line and "router=Y" in line, line


if __name__ == "__main__":
    fails = 0
    for name, fn in list(globals().items()):
        if name.startswith("test_") and callable(fn):
            try:
                fn()
                print(f"ok   {name}")
            except AssertionError as e:
                fails += 1
                print(f"FAIL {name}: {e}")
    sys.exit(1 if fails else 0)
