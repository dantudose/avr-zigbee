#!/usr/bin/env python3
"""Keep track of many Sparrow end devices: which USB serial is which Zigbee node.

    python3 tools/boards.py /dev/cu.usbserial-XXXXXXXX [NAME]
    python3 tools/boards.py --list

Opening the port resets the board (DTR). The script reads the boot banner (IEEE address,
network state), asks for `i` (short address, temperature offset) and records the board in
captures/boards.csv, keyed by the FT231X serial number in the port name. Give NAME to label
it, e.g. the room you will name it after in the SmartThings app.

Pair boards one at a time: power one, press Add device, rename the new device in the app
right away, and record the same name here. The IEEE address printed here is what the app
shows as the device's MAC (reversed byte order on some app versions).

The port must not be in use by another program (e.g. the sniffer): the script refuses.
"""
import csv, os, re, subprocess, sys, time

DB = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'captures', 'boards.csv')
FIELDS = ['usb_serial', 'ieee', 'name', 'state', 'short', 'temp_offset', 'firmware', 'last_seen']


def load():
    if not os.path.exists(DB):
        return {}
    with open(DB, newline='') as f:
        return {r['usb_serial']: r for r in csv.DictReader(f)}


def save(rows):
    os.makedirs(os.path.dirname(DB), exist_ok=True)
    with open(DB, 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=FIELDS)
        w.writeheader()
        for k in sorted(rows):
            w.writerow({x: rows[k].get(x, '') for x in FIELDS})


def in_use(port):
    r = subprocess.run(['lsof', '-t', port], capture_output=True, text=True)
    return [p for p in r.stdout.split() if p.strip()]


def read_board(port):
    import serial
    s = serial.Serial(port, 115200, timeout=0.1)   # resets the board
    out, t0, asked = '', time.time(), False
    while time.time() - t0 < 12:
        out += s.read(4096).decode(errors='replace')
        if not asked and 'console open' in out:
            s.write(b'i')
            asked, t_ask = True, time.time()
        if asked and time.time() - t_ask > 1.5:
            break
        if not asked and 'scan 11..26' in out and time.time() - t0 > 6:
            break                                   # not on a network: searching
    s.close()
    return out


def parse(text):
    info = {}
    m = (re.search(r'\(avr-zigbee ([\w.]+)\) on [^,]+, ieee ([0-9a-f:]{23})', text)
         or re.search(r'sparrow zed \((\w+)\) ieee ([0-9a-f:]{23})', text))   # before 0.1.0
    if m:
        info['firmware'], info['ieee'] = m.group(1), m.group(2)
    m = re.search(r'state (\S+), pan 0x[0-9a-f]+ ch\d+ short (0x[0-9a-f]+)', text)
    if m:
        info['state'], info['short'] = m.group(1), m.group(2)
    elif 'scan 11..26' in text:
        info['state'] = 'not paired (searching)'
    m = re.search(r'\(offset (-?\d+)\)', text)
    if m:
        info['temp_offset'] = m.group(1)
    return info


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == '--list':
        rows = load()
        for r in rows.values():
            print(f"{r['usb_serial']:10} {r['ieee']:24} {r['name']:16} {r['state']:12} "
                  f"short {r['short'] or '?':7} offset {r['temp_offset'] or '?':5} seen {r['last_seen']}")
        if not rows:
            print('no boards recorded yet')
        return
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    port = sys.argv[1]
    name = sys.argv[2] if len(sys.argv) > 2 else None
    pids = in_use(port)
    if pids:
        sys.exit(f'{port} is open in process {", ".join(pids)} (sniffer or console?): not touching it')
    m = re.search(r'usbserial-(\w+)', port)
    serial_no = m.group(1) if m else os.path.basename(port)
    info = parse(read_board(port))
    if 'ieee' not in info:
        sys.exit(f'{port}: no avr-zigbee end-device banner seen (wrong port, or not the zed firmware?)')
    rows = load()
    row = rows.get(serial_no, {'usb_serial': serial_no})
    if row.get('ieee') and row['ieee'] != info['ieee']:
        print(f"note: IEEE changed from {row['ieee']} (EEPROM erased?)")
    row.update(info)
    if name:
        row['name'] = name
    row['last_seen'] = time.strftime('%Y-%m-%d %H:%M')
    rows[serial_no] = row
    save(rows)
    print(f"{serial_no}: ieee {row['ieee']} name {row.get('name') or '-'} state {row.get('state', '?')} "
          f"short {row.get('short', '?')} offset {row.get('temp_offset', '?')} ({row.get('firmware')})")


if __name__ == '__main__':
    main()
