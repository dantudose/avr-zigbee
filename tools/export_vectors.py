#!/usr/bin/env python3
"""Export every secured NWK/APS frame of a capture that tools/zigbee.py can decrypt
as a test vector for the C stack (test/host/test_crypto.c).

  python3 tools/export_vectors.py captures/<file>.pcap [-o captures/vectors_real.txt]

Lines (hex fields, '-' = none):
  sec <key> <hdr_len> <frame> <src64_fallback_le> <plaintext>
  verify <tclk> <hash>
The output contains real network keys: keep it in captures/ (git-ignored)."""
import argparse
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import zigbee as z                     # noqa: E402
from sniff import read_pcap            # noqa: E402

ROOT = Path(__file__).resolve().parent.parent


def mac_header_len(p):
    fcf = z.u16(p, 0)
    dm, sm, panc = (fcf >> 10) & 3, (fcf >> 14) & 3, (fcf >> 6) & 1
    i = 3
    if dm:
        i += 2 + (2 if dm == 2 else 8)
    if sm:
        i += (0 if panc else 2) + (2 if sm == 2 else 8)
    return i, fcf & 7, (fcf >> 3) & 1


def nwk_header_len(f):
    fcf = z.u16(f, 0)
    i = 8 + (8 if fcf & (1 << 11) else 0) + (8 if fcf & (1 << 12) else 0)
    src64 = z.u64(f, 8 + (8 if fcf & (1 << 11) else 0)) if fcf & (1 << 12) else None
    if fcf & (1 << 8):
        i += 1
    if fcf & (1 << 10):
        i += 2 + 2 * f[i]
    return i, fcf & 3, bool(fcf & (1 << 9)), z.u16(f, 4), src64


def aps_header_len(a):
    fcf = a[0]
    ftype, dmode, ackfmt, exth = fcf & 3, (fcf >> 2) & 3, (fcf >> 4) & 1, (fcf >> 7) & 1
    i = 1
    if ftype == 0 or (ftype == 2 and not ackfmt):
        i += (2 if dmode == 3 else 1) + 5
    i += 1
    if exth:
        frag = a[i] & 3
        i += 1 + (1 if frag else 0) + (1 if frag and ftype == 2 else 0)
    return i, bool(fcf & 0x20)


def try_keys(dec, frame, hdr_len, src64_fb):
    """Return (key, plaintext) for the first candidate key whose MIC verifies."""
    ctrl = frame[hdr_len]
    key_id, ext = (ctrl >> 3) & 3, (ctrl >> 5) & 1
    aux_len = 5 + (8 if ext else 0) + (1 if key_id == 1 else 0)
    src64 = z.u64(frame, hdr_len + 5) if ext else src64_fb
    key_seq = frame[hdr_len + aux_len - 1] if key_id == 1 else None
    if src64 is None:
        return None
    lvl = (ctrl & ~7) | 5
    aad = bytearray(frame[:hdr_len + aux_len])
    aad[hdr_len] = lvl
    nonce = z.sec_nonce(src64, z.u32(frame, hdr_len + 1), lvl)
    for _, key in dec._candidate_keys(key_id, key_seq, src64):
        pt = z.ccm_decrypt(key, nonce, bytes(aad), frame[hdr_len + aux_len:])
        if pt is not None:
            return key, pt
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("pcap")
    ap.add_argument("-o", "--out", default=str(ROOT / "captures" / "vectors_real.txt"))
    ap.add_argument("--keys-file", default=str(ROOT / "captures" / "keys.json"))
    args = ap.parse_args()

    keys = z.Keys()
    keys.load(Path(args.keys_file))
    dec = z.Decoder(keys)
    seen, out, nsec, naps, nver = set(), [], 0, 0, 0
    for ts, psdu, ch, rssi, lqi, _ in read_pcap(Path(args.pcap)):
        p = psdu[:-2]
        if z.crc16_kermit(p) != (psdu[-2] | psdu[-1] << 8) or len(p) < 3:
            continue
        dec.decode(psdu)                       # keeps the decoder's address map current
        try:
            mhl, ftype, msec = mac_header_len(p)
            if ftype != 1 or msec:
                continue
            nwk = p[mhl:]
            nhl, nftype, nsec_bit, src16, nsrc64 = nwk_header_len(nwk)
            if nftype != 0:
                aps = None
            else:
                aps = nwk[nhl:]
            if nsec_bit:
                r = try_keys(dec, nwk, nhl, None)
                if not r:
                    continue
                key, pt = r
                ext_src = z.u64(nwk, nhl + 5)
                if nwk not in seen:
                    seen.add(nwk)
                    out.append(f"sec {key.hex()} {nhl} {nwk.hex()} - {pt.hex()}")
                    nsec += 1
                aps = pt if nftype == 0 else None
                nsrc64 = ext_src
            if not aps or len(aps) < 2:
                continue
            ahl, asec = aps_header_len(aps)
            if not asec:
                # VerifyKey (APS cmd 0x0F, NWK security only): hash the sensor really sent
                if (aps[0] & 3) == 1 and len(aps) >= ahl + 26 and aps[ahl] == 0x0F:
                    dev = z.u64(aps, ahl + 2)
                    if dev in keys.link_keys:
                        line = f"verify {keys.link_keys[dev].hex()} {aps[ahl + 10:ahl + 26].hex()}"
                        if line not in seen:
                            seen.add(line)
                            out.append(line)
                            nver += 1
                continue
            fb = nsrc64 if nsrc64 is not None else dec.short_to_ieee.get(src16)
            r = try_keys(dec, aps, ahl, fb)
            if not r:
                continue
            key, pt = r
            if aps not in seen:
                seen.add(aps)
                fbs = fb.to_bytes(8, "little").hex() if fb is not None else "-"
                out.append(f"sec {key.hex()} {ahl} {aps.hex()} {fbs} {pt.hex()}")
                naps += 1
        except (IndexError, z.Truncated):
            continue
    Path(args.out).write_text("\n".join(out) + "\n")
    print(f"wrote {args.out}: {nsec} NWK-level, {naps} APS-level, {nver} verify-hash vectors")


if __name__ == "__main__":
    main()
