#!/usr/bin/env python3
"""make_ab_uf2.py - the Pico 2 W's firmware file with the two-slot layout in it (firmware updates over Wi-Fi).

    python3 make_ab_uf2.py <firmware.uf2> <ab_layout.uf2> <npl_ota.h> <ab_layout.json> <out.uf2>

firmware.uf2   the build as pico-sdk makes it (RP2350 ARM blocks from 0x10000000)
ab_layout.uf2  the partition table, from `picotool partition create ab_layout.json ab_layout.uf2`

The result has only "absolute" blocks (written where they say, with or without a partition table already on the
Pico), so one drag of it (with the settings block the browser page adds) sets the whole adapter up:
    0x10000000  the partition table            (its own 4 KB sector)
    0x10001000  one empty page                 (empties the table's second slot: nothing old is read as a table)
    0x10002000  the firmware, in slot A        (the boot ROM runs it from there, mapped to 0x10000000)
The settings (the last 4 KB of flash) are added by the page. Slot B is left alone: updates over Wi-Fi use it.
The layout's numbers are checked against npl_ota.h (OTA_SLOT_A, OTA_SLOT_SIZE) and ab_layout.json.
"""
import json
import re
import struct
import sys

UF2_M0, UF2_M1, UF2_END = 0x0A324655, 0x9E5D5157, 0x0AB16F30
FLAG_FAMILY = 0x2000
ABSOLUTE, RP2350_ARM_S = 0xE48BFF57, 0xE48BFF59
FLASH = 0x10000000


def blocks(path):
    d = open(path, 'rb').read()
    if len(d) % 512:
        sys.exit(path + ': not a UF2 file')
    out = []
    for i in range(0, len(d), 512):
        m0, m1, flags, addr, size, no, num, fam = struct.unpack('<IIIIIIII', d[i:i + 32])
        if m0 != UF2_M0 or m1 != UF2_M1 or struct.unpack('<I', d[i + 508:i + 512])[0] != UF2_END:
            sys.exit(path + ': not a UF2 file')
        out.append({'flags': flags, 'addr': addr, 'fam': fam, 'data': d[i + 32:i + 32 + size]})
    return out


def kb(v):
    m = re.fullmatch(r'(\d+)([kKmM]?)', str(v))
    return int(m.group(1)) * {'': 1, 'k': 1024, 'K': 1024, 'm': 1 << 20, 'M': 1 << 20}[m.group(2)]


def main():
    fw_path, pt_path, hdr_path, json_path, out_path = sys.argv[1:6]
    hdr = open(hdr_path).read()
    slot_a = int(re.search(r'#define OTA_SLOT_A\s+(0x[0-9a-fA-F]+)u', hdr).group(1), 16)
    slot_size = eval(re.search(r'#define OTA_SLOT_SIZE\s+\((.*?)\)', hdr).group(1).replace('u', ''))
    parts = json.load(open(json_path))['partitions']
    assert kb(parts[0]['start']) == slot_a and kb(parts[0]['size']) == slot_size and kb(parts[1]['size']) == slot_size, \
        'ab_layout.json and npl_ota.h disagree about the slots'

    fw = [b for b in blocks(fw_path) if b['fam'] == RP2350_ARM_S]
    if not fw:
        sys.exit(fw_path + ': no RP2350 firmware in it')
    lo = min(b['addr'] for b in fw)
    hi = max(b['addr'] + len(b['data']) for b in fw)
    if lo != FLASH:
        sys.exit('the firmware should start at 0x10000000 (it starts at 0x%08x)' % lo)
    if hi - FLASH > slot_size:
        sys.exit('the firmware (%d KB) is bigger than a slot (%d KB)' % ((hi - FLASH) // 1024, slot_size // 1024))
    pt = [b for b in blocks(pt_path) if b['fam'] == ABSOLUTE]
    if not pt or any(not (FLASH <= b['addr'] < FLASH + 0x1000) for b in pt):
        sys.exit(pt_path + ': expected the partition table in the first 4 KB')

    out = [(b['addr'], b['data']) for b in pt]
    out.append((FLASH + 0x1000, b'\xff' * 256))
    out += [(b['addr'] + slot_a, b['data']) for b in sorted(fw, key=lambda b: b['addr'])]
    n = len(out)
    with open(out_path, 'wb') as f:
        for i, (addr, data) in enumerate(out):
            assert len(data) == 256
            f.write(struct.pack('<IIIIIIII', UF2_M0, UF2_M1, FLAG_FAMILY, addr, 256, i, n, ABSOLUTE)
                    + data + b'\x00' * (476 - 256) + struct.pack('<I', UF2_END))
    print('%s: partition table, firmware %d KB in slot A at 0x%08x (%d blocks)' % (out_path, (hi - FLASH) // 1024, FLASH + slot_a, n))


if __name__ == '__main__':
    main()
