#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# osrsnx: checks an NRO the way kaiHEN's hbloader and ounce-hbmenu read it, so
# a truncated, zero-filled or wrong file is caught before it reaches the console.
#   python3 nro_check.py osrsnx.nro [/mnt/e/switch/osrsnx.nro]
# With two paths, the second (e.g. the copy on the SD card) must match the first.
import hashlib, struct, sys

def check(path):
    errs = []
    try:
        d = open(path, 'rb').read()
    except OSError as e:
        return None, [str(e)]
    if len(d) < 0x80:
        return d, ['file is %d bytes; an NRO header alone is 0x80' % len(d)]
    if d[:4] == b'\x7fELF':
        errs.append('this is the .elf, not the .nro')
    if not any(d[:0x1000]):
        errs.append('the first 4 KiB are all zero (an interrupted copy or netload)')
    if d[0x10:0x14] != b'NRO0':
        errs.append('no NRO0 magic at 0x10 (hbloader returns 2345-0011)')
        return d, errs
    size = struct.unpack_from('<I', d, 0x18)[0]
    if size == 0 or size & 0xfff or size > len(d):
        errs.append('image size 0x%x does not fit the file (%d bytes): truncated' % (size, len(d)))
    mod = struct.unpack_from('<I', d, 4)[0]
    if d[mod:mod + 4] != b'MOD0':
        errs.append('no MOD0 at 0x%x' % mod)
    else:
        if d[mod + 0x34:mod + 0x38] != b'LNY2' or struct.unpack_from('<I', d, mod + 0x38)[0] < 1:
            errs.append('no LNY2 ABI revision 1 (hbmenu shows "does not support the current ABI")')
        o = d.find(b'OUN0', 0, 0x1000)
        if o < 0 or struct.unpack_from('<I', d, o + 4)[0] != 2:
            errs.append('no libounce Switch 2 platform mark (OUN0, platform 2)')
    if size <= len(d) - 0x38 and d[size:size + 4] == b'ASET':
        _, _, no, ns = struct.unpack_from('<QQQQ', d, size + 8)
        nacp = d[size + no:size + no + ns]
        if len(nacp) < 0x4000:
            errs.append('NACP is cut off: truncated')
        else:
            print('  title "%s", author "%s", version "%s"' % (
                nacp[0:0x200].split(b'\0')[0].decode(), nacp[0x200:0x300].split(b'\0')[0].decode(),
                nacp[0x3060:0x3070].split(b'\0')[0].decode()))
    else:
        errs.append('no ASET (icon/NACP) after the image: hbmenu shows "Unknown author", 1.0.0')
    return d, errs

ref = None
ok = True
for i, p in enumerate(sys.argv[1:]):
    print(p)
    d, errs = check(p)
    if d is not None:
        print('  %d bytes, sha256 %s' % (len(d), hashlib.sha256(d).hexdigest()))
    for e in errs:
        print('  BAD:', e)
    ok &= not errs
    if i == 0:
        ref = d
    elif d is not None and d != ref:
        print('  BAD: differs from %s' % sys.argv[1])
        ok = False
    if not errs:
        print('  OK')
sys.exit(0 if ok else 1)
